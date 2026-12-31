#!/usr/bin/env python3
"""Headless Phase 6 lobby/discovery/chat/start-handoff loopback test.

Drives the game's test-only `-net-lobby-test <role>` mode on loopback with isolated temp
settings (CCCP_SETTINGSPATH). Covers:
  - LAN discovery UDP query/response responder on the host UDP port
  - happy path host + client: host-authoritative roster controls, color collision lowest-free
    resolution, client update request, chat validation/UTF-8/240-byte/rate limit, start handoff
    (StartConfig/StartReady/StartAck) and a few lockstep ticks on both peers
  - password-required typed reject (Phase 9 challenge-response/capability security handshake)
  - full lobby typed reject (holder is admitted before the late client is launched and keeps the only
    remote slot until the host closes after rejecting the late client; host holds the connection 3 s
    so the typed Full reject is flushed/read without a close race; the holder's own guard is 150 s so a
    slow late-client cold start can never free the slot before the reject)
  - connect timeout typed failure

The test is loopback-only, non-destructive, bounded and uses only the Python standard library.

Example:
    python Tools/net_lobby_test.py --exe "Cortex Command.exe"
"""

import argparse
import concurrent.futures
import os
import random
import secrets
import socket
import struct
import subprocess
import sys
import tempfile
import time
from pathlib import Path

PROTOCOL_MAGIC = 0x504E4343
PROTOCOL_VERSION = 2
UDP_DISCOVERY_QUERY = 0x0002
UDP_DISCOVERY_RESPONSE = 0x0003


_RESERVED_PORTS = set()


def _try_shared_port(port):
    if port in _RESERVED_PORTS:
        return False
    udp = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    try:
        udp.bind(("0.0.0.0", port))
    except OSError:
        udp.close()
        return False
    tcp = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    try:
        tcp.bind(("0.0.0.0", port))
    except OSError:
        tcp.close()
        udp.close()
        return False
    tcp.close()
    udp.close()
    _RESERVED_PORTS.add(port)
    return True


def pick_shared_port():
    """Picks a wildcard port available for both TCP and UDP binds.

    Windows excluded port ranges can reject many ephemeral allocations, so try a fixed safe set and
    then 256 random candidates across 20000-60000 (UDP bind first, then TCP on the same port).
    """
    candidates = [47600, 47700, 47800, 47900, 48000, 48100, 48200, 48300, 48600, 49000, 50000, 51234]
    for port in candidates:
        if _try_shared_port(port):
            return port
    rng = random.SystemRandom()
    for _ in range(256):
        port = rng.randrange(20000, 60001)
        if _try_shared_port(port):
            return port
    # Last resort: ephemeral UDP-first, then TCP on the same number.
    for _ in range(64):
        udp = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        try:
            udp.bind(("0.0.0.0", 0))
            port = udp.getsockname()[1]
        except OSError:
            udp.close()
            continue
        tcp = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
        try:
            tcp.bind(("0.0.0.0", port))
        except OSError:
            tcp.close()
            udp.close()
            continue
        tcp.close()
        udp.close()
        _RESERVED_PORTS.add(port)
        return port
    raise RuntimeError("could not find a free shared TCP/UDP port")


def pick_free_udp_port():
    """Returns a currently free shared TCP/UDP port (used as an unreachable loopback target)."""
    return pick_shared_port()


def write_test_settings(path):
    source = Path("Userdata/Settings.ini")
    if source.is_file():
        lines = source.read_text(errors="replace").splitlines()
        if not lines:
            lines = ["SettingsMan"]
    else:
        lines = ["SettingsMan"]
    path.write_text("\n".join(lines) + "\n")


def read_str16(data, offset):
    if offset + 2 > len(data):
        raise ValueError("truncated str16 length")
    length = struct.unpack_from("<H", data, offset)[0]
    offset += 2
    if offset + length > len(data):
        raise ValueError("truncated str16 data")
    return data[offset : offset + length].decode("utf-8"), offset + length


def parse_discovery_response(payload):
    if len(payload) < 5:
        raise ValueError("short discovery payload")
    flags, player_count, max_players, game_port = struct.unpack_from("<BBBH", payload, 0)
    offset = 5
    game_version, offset = read_str16(payload, offset)
    host_name, offset = read_str16(payload, offset)
    activity_type, offset = read_str16(payload, offset)
    activity_name, offset = read_str16(payload, offset)
    scenario_name, offset = read_str16(payload, offset)
    if offset + 32 != len(payload):
        raise ValueError("unexpected discovery digest length")
    return {
        "flags": flags,
        "player_count": player_count,
        "max_players": max_players,
        "game_port": game_port,
        "game_version": game_version,
        "host_name": host_name,
        "activity_type": activity_type,
        "activity_name": activity_name,
        "scenario_name": scenario_name,
    }


def query_discovery(port, expected_host_name, timeout=30.0):
    deadline = time.time() + timeout
    nonce = 0x51A2B3C4
    packet = struct.pack("<IHHI", PROTOCOL_MAGIC, PROTOCOL_VERSION, UDP_DISCOVERY_QUERY, nonce)
    last_error = ""
    while time.time() < deadline:
        sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        sock.settimeout(0.3)
        try:
            sock.sendto(packet, ("127.0.0.1", port))
            while True:
                try:
                    data, _source = sock.recvfrom(2048)
                except socket.timeout:
                    break
                if len(data) < 12:
                    continue
                magic, version, msg_type, token = struct.unpack_from("<IHHI", data, 0)
                if magic != PROTOCOL_MAGIC or version != PROTOCOL_VERSION or msg_type != UDP_DISCOVERY_RESPONSE or token != nonce:
                    continue
                parsed = parse_discovery_response(data[12:])
                if parsed["host_name"] == expected_host_name and parsed["game_port"] == port and parsed["max_players"] == 2:
                    return parsed
                last_error = f"unexpected discovery response: {parsed}"
        except OSError as exc:
            last_error = str(exc)
        finally:
            sock.close()
        time.sleep(0.1)
    raise AssertionError(f"no matching LAN discovery response from port {port}: {last_error}")


class ProcessHandle:
    def __init__(self, process, log_file, log_path, label):
        self.process = process
        self.log_file = log_file
        self.log_path = log_path
        self.label = label

    def wait(self, timeout):
        try:
            code = self.process.wait(timeout=timeout)
        except subprocess.TimeoutExpired:
            self.stop()
            raise AssertionError(f"{self.label} timed out after {timeout}s")
        finally:
            if not self.log_file.closed:
                self.log_file.close()
        return code

    def stop(self):
        if self.process.poll() is None:
            try:
                self.process.terminate()
            except OSError:
                pass
            try:
                self.process.wait(timeout=3)
            except subprocess.TimeoutExpired:
                try:
                    self.process.kill()
                except OSError:
                    pass
                try:
                    self.process.wait(timeout=2)
                except subprocess.TimeoutExpired:
                    pass
        if not self.log_file.closed:
            self.log_file.close()

    def output(self):
        try:
            return self.log_path.read_text(errors="replace")
        except OSError:
            return ""

    def wait_for_output(self, marker, timeout=None):
        """Waits until marker appears in the process log (without waiting for process exit)."""
        if timeout is None:
            timeout = PROCESS_TIMEOUT
        deadline = time.time() + timeout
        while time.time() < deadline:
            if marker in self.output():
                return
            if self.process.poll() is not None:
                raise AssertionError(f"{self.label} exited before emitting {marker!r} (exit {self.process.returncode}):\n{self.output()[-2500:]}")
            time.sleep(0.05)
        self.stop()
        raise AssertionError(f"{self.label} timed out waiting for {marker!r} after {timeout}s:\n{self.output()[-2500:]}")


def launch(exe, args, env, temp_dir, label):
    log_path = temp_dir / f"{label}.log"
    log_file = open(log_path, "wb")
    process = subprocess.Popen([exe, *args], stdout=log_file, stderr=subprocess.STDOUT, env=env, cwd=os.getcwd())
    return ProcessHandle(process, log_file, log_path, label)


PROCESS_TIMEOUT = 120.0


def assert_pass(handle, timeout=PROCESS_TIMEOUT):
    code = handle.wait(timeout)
    output = handle.output()
    if code != 0 or "LOBBY_TEST_PASS" not in output or "LOBBY_TEST_FAIL" in output:
        tail = output[-2500:]
        raise AssertionError(f"{handle.label} failed (exit {code}):\n{tail}")
    return output


def run_scenario_happy(exe, env, temp_dir, port):
    host = launch(
        exe,
        ["-headless", "-seed", "0", "-net-lobby-test", "host", "-net-port", str(port), "-net-slots", "4", "-net-humans", "2", "-net-name", "Host"],
        env,
        temp_dir,
        "happy_host",
    )
    time.sleep(0.3)
    client = launch(
        exe,
        ["-headless", "-seed", "0", "-net-lobby-test", "client", "-net-join", f"127.0.0.1:{port}", "-net-port", str(port), "-net-name", "Client"],
        env,
        temp_dir,
        "happy_client",
    )
    try:
        assert_pass(client)
        assert_pass(host)
    finally:
        client.stop()
        host.stop()
    print("PASS happy path: discovery/roster/controls/color-collision/chat/start/ticks")


def run_scenario_discovery_and_full(exe, env, temp_dir, port):
    host = launch(
        exe,
        ["-headless", "-seed", "0", "-net-lobby-test", "host-full", "-net-port", str(port), "-net-name", "FullHost"],
        env,
        temp_dir,
        "full_host",
    )
    try:
        discovered = query_discovery(port, "FullHost", timeout=45.0)
        if discovered["flags"] != 0 or discovered["activity_type"] != "NetGameActivity" or discovered["scenario_name"] != "Net Test Arena":
            raise AssertionError(f"unexpected discovery summary: {discovered}")
    except Exception:
        host.stop()
        raise
    holder = launch(
        exe,
        ["-headless", "-seed", "0", "-net-lobby-test", "client-hold", "-net-join", f"127.0.0.1:{port}", "-net-port", str(port), "-net-name", "Holder"],
        env,
        temp_dir,
        "full_holder",
    )
    try:
        # Wait until the holder is actually admitted to the only remote slot before launching the late
        # client; launching both concurrently allowed either process to win the slot, and the host exits
        # after rejecting one, which could close the other before its handshake completed (P3 flake).
        # The holder now holds the slot until the host closes (150 s guard in the game's client-hold role,
        # well above the 17-24 s late-client cold data load), so full_late is deterministic (P2).
        holder.wait_for_output("LOBBY_TEST_READY client-hold joined", timeout=PROCESS_TIMEOUT)
        rejected = launch(
            exe,
            ["-headless", "-seed", "0", "-net-lobby-test", "client-expect-full", "-net-join", f"127.0.0.1:{port}", "-net-port", str(port), "-net-name", "Late"],
            env,
            temp_dir,
            "full_late",
        )
        try:
            assert_pass(rejected)
        finally:
            rejected.stop()
        holder_output = assert_pass(holder)
        if "LOBBY_TEST_PASS client-hold host-closed" not in holder_output:
            raise AssertionError(f"full_holder did not observe host close: {holder_output[-1000:]}")
        assert_pass(host)
    finally:
        holder.stop()
        host.stop()
    print("PASS discovery query/response + full lobby typed reject")


def run_scenario_password(exe, env, temp_dir, port):
    host_env = dict(env)
    test_password = secrets.token_hex(16)  # Per-run test-only value; never a fixed literal.
    host_env["CCCP_LOBBY_TEST_PASSWORD"] = test_password
    host = launch(
        exe,
        ["-headless", "-seed", "0", "-net-lobby-test", "host-password", "-net-port", str(port), "-net-name", "LockedHost"],
        host_env,
        temp_dir,
        "password_host",
    )
    time.sleep(0.3)
    client = launch(
        exe,
        ["-headless", "-seed", "0", "-net-lobby-test", "client-expect-password", "-net-join", f"127.0.0.1:{port}", "-net-port", str(port), "-net-name", "Guest"],
        env,
        temp_dir,
        "password_client",
    )
    try:
        client_output = assert_pass(client)
        host_output = assert_pass(host)
        secret = test_password
        for label, output in (("password_client", client_output), ("password_host", host_output)):
            if secret in output or "CCCP_LOBBY_TEST_PASSWORD" in output:
                raise AssertionError(f"{label} log leaked the lobby test password value or env name")
    finally:
        client.stop()
        host.stop()
    print("PASS password-required typed reject (Phase 9 challenge-response security handshake)")


def run_scenario_timeout(exe, env, temp_dir):
    closed_port = pick_free_udp_port()
    client = launch(
        exe,
        ["-headless", "-seed", "0", "-net-lobby-test", "client-timeout", "-net-join", f"127.0.0.1:{closed_port}", "-net-port", str(closed_port), "-net-join-timeout-ms", "500"],
        env,
        temp_dir,
        "timeout_client",
    )
    try:
        assert_pass(client)
    finally:
        client.stop()
    print("PASS connect timeout typed failure")


def main():
    parser = argparse.ArgumentParser(description="Phase 6 headless lobby/discovery/chat loopback test.")
    parser.add_argument("--exe", default="Cortex Command.exe", help="path to the built game executable")
    parser.add_argument("--timeout", type=float, default=240.0, help="overall safety timeout in seconds")
    options = parser.parse_args()

    exe = str(Path(options.exe).resolve())
    if not Path(exe).is_file():
        print(f"Executable not found: {exe}", file=sys.stderr)
        return 2

    start_time = time.time()
    with tempfile.TemporaryDirectory(prefix="cccp-netlobby-") as temp_dir_name:
        temp_dir = Path(temp_dir_name)

        def run_isolated(name, func, port):
            scenario_dir = temp_dir / name
            scenario_dir.mkdir(parents=True, exist_ok=True)
            settings_path = scenario_dir / "Settings.ini"
            write_test_settings(settings_path)
            scenario_env = dict(os.environ)
            scenario_env["CCCP_SETTINGSPATH"] = str(settings_path)
            if port is None:
                func(exe, scenario_env, scenario_dir)
            else:
                func(exe, scenario_env, scenario_dir, port)

        # Scenarios are isolated by port, settings file and log directory, so run them concurrently
        # to keep total wall time bounded even under slow headless startup (~12-25s+ per process).
        # Ports are picked sequentially in the main thread to avoid concurrent duplicate picks.
        jobs = [
            ("happy", run_scenario_happy, True),
            ("discovery_full", run_scenario_discovery_and_full, True),
            ("password", run_scenario_password, True),
            ("timeout", run_scenario_timeout, False),
        ]
        prepared_jobs = [(name, func, pick_shared_port() if extra else None) for name, func, extra in jobs]
        errors = []
        with concurrent.futures.ThreadPoolExecutor(max_workers=2) as pool:
            futures = [pool.submit(run_isolated, name, func, port) for name, func, port in prepared_jobs]
            for future in futures:
                try:
                    future.result()
                except Exception as error:
                    errors.append(error)
        if errors:
            raise errors[0]

    elapsed = time.time() - start_time
    if elapsed > options.timeout:
        print(f"FAIL overall lobby test exceeded {options.timeout}s ({elapsed:.1f}s)", file=sys.stderr)
        return 1
    print(f"ALL PHASE 6 LOBBY TESTS PASSED in {elapsed:.1f}s")
    return 0


if __name__ == "__main__":
    try:
        sys.exit(main())
    except AssertionError as error:
        print(f"LOBBY TEST FAILED: {error}", file=sys.stderr)
        sys.exit(1)
