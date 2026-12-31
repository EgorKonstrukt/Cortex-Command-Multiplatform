#!/usr/bin/env python3
"""Bounded loopback malformed/random packet fuzz test for the Phase 7 network surface.

Launches a dedicated/direct headless host AND one real headless `-net-join` client so the match
actually reaches the established lockstep state, then sends bounded malformed/truncated/oversize/
invalid-UTF-8/unknown-ID/random TCP frames and UDP datagrams to 127.0.0.1 only. Asserts that the
host and client stay alive, keep advancing ticks (determinism trace growth), log no crash marker,
and cleans up. Stdlib only; bounded duration.
"""

import argparse
import os
import random
import socket
import struct
import sys
import tempfile
import time
from pathlib import Path

from net_lockstep_test import launch_process, pick_shared_port, stop_process, tail, write_test_settings

MAGIC = 0x504E4343
PROTOCOL_VERSION = 2


def build_tcp_probes(rng):
    probes = []
    probes.append(b"\x00")
    probes.append(struct.pack("<IH", 0x100000, 0x0101))  # oversize payload length header
    probes.append(struct.pack("<IH", 4, 0x7777) + b"ABCD")  # unknown message type
    probes.append(struct.pack("<IH", 64, 0x0101) + b"short")  # truncated handshake payload
    probes.append(struct.pack("<IH", 8, 0x0101) + b"\xFF" * 8)  # invalid UTF-8 / malformed
    # Pre-handshake / established match-control probes (malformed payloads for real IDs).
    probes.append(struct.pack("<IH", 0, 0x0401))  # empty StartConfig payload
    probes.append(struct.pack("<IH", 12, 0x0411) + b"\xFF" * 12)  # malformed SlotControlOrder
    probes.append(struct.pack("<IH", 12, 0x0412) + b"\xFF" * 12)  # malformed MatchControlOrder
    probes.append(struct.pack("<IH", 12, 0x0410) + b"\xFF" * 12)  # malformed BundleNack
    probes.append(struct.pack("<IH", 8, 0x0413) + b"\xFF" * 8)  # malformed MatchControlRequest
    probes.append(struct.pack("<IH", 8, 0x0414) + b"\xFF" * 8)  # malformed OrderAck
    probes.append(struct.pack("<IH", 0, 0x0201))  # empty Ping
    for _ in range(8):
        size = rng.randrange(0, 96)
        probes.append(bytes(rng.randrange(0, 256) for _ in range(size)))
    return probes


def build_udp_probes(rng):
    probes = [b"", b"\x00", b"\xFF" * 16]
    # Oversized datagrams (beyond 1212-byte wire cap and beyond receive buffer).
    probes.append(b"A" * 1500)
    probes.append(b"B" * 3000)
    # Valid UDP header, unknown type.
    probes.append(struct.pack("<IHHI", MAGIC, PROTOCOL_VERSION, 0x7777, 1) + b"x")
    # Valid UDP header, InputPacket, malformed bundle payloads (asserted/established handler).
    probes.append(struct.pack("<IHHI", MAGIC, PROTOCOL_VERSION, 0x0001, 1))
    probes.append(struct.pack("<IHHI", MAGIC, PROTOCOL_VERSION, 0x0001, 1) + b"\xFF" * 20)
    probes.append(struct.pack("<IHHI", MAGIC, PROTOCOL_VERSION, 0x0001, 1) + struct.pack("<IHBB", 5, 0xFFFF, 0, 0) + b"\x00" * 48)
    for _ in range(16):
        size = rng.randrange(0, 1400)
        probes.append(bytes(rng.randrange(0, 256) for _ in range(size)))
    return probes


def running_markers(path):
    """Counts periodic structured `state=Running` liveness lines in a NetLog file."""
    try:
        if not path.is_file():
            return 0
        text = path.read_text(errors="replace")
    except OSError:
        return 0
    return sum(1 for line in text.splitlines() if "event=state" in line and "state=Running" in line)


def main():
    parser = argparse.ArgumentParser(description="Phase 7 bounded loopback network fuzz test.")
    parser.add_argument("--exe", default="Cortex Command.exe", help="path to the built game executable")
    parser.add_argument("--seconds", type=float, default=20.0, help="fuzz duration in seconds")
    parser.add_argument("--timeout", type=float, default=120.0, help="overall deadline in seconds covering startup, fuzz, and liveness")
    parser.add_argument("--port", type=int, default=0, help="host TCP/UDP port (0 = auto pick free loopback port)")
    parser.add_argument("--host-mode", choices=("dedicated", "direct"), default="dedicated", help="host CLI mode")
    parser.add_argument("--trace-dir", type=Path, help="keep logs in this directory instead of a temp dir")
    options = parser.parse_args()

    exe_path = Path(options.exe)
    if not exe_path.exists():
        print(f"FAILED: executable not found: {options.exe}", file=sys.stderr)
        return 1
    if options.seconds < 0.5:
        print("FAILED: --seconds must be >= 0.5", file=sys.stderr)
        return 1
    if options.timeout <= 0:
        print("FAILED: --timeout must be > 0", file=sys.stderr)
        return 1

    temp_context = None
    if options.trace_dir:
        work_dir = options.trace_dir.resolve()
        work_dir.mkdir(parents=True, exist_ok=True)
    else:
        temp_context = tempfile.TemporaryDirectory(prefix="cccp-net-fuzz-", ignore_cleanup_errors=True)
        work_dir = Path(temp_context.name)

    processes = []
    log_files = []
    udp_socket = None
    try:
        overall_deadline = time.time() + options.timeout
        port = options.port if options.port > 0 else pick_shared_port()
        host_settings = work_dir / "FuzzHost.Settings.ini"
        client_settings = work_dir / "FuzzClient.Settings.ini"
        write_test_settings(host_settings)
        write_test_settings(client_settings)
        host_netlog = work_dir / "Host.netlog"
        client_netlog = work_dir / "Client.netlog"
        host_log = work_dir / "Host.log"
        client_log = work_dir / "Client.log"
        if options.host_mode == "dedicated":
            host_args = [str(exe_path), "-headless", "-host", "-port", str(port), "-maxplayers", "2", "-autostart", "-seed", "0", "-net-log", str(host_netlog)]
        else:
            host_args = [str(exe_path), "-headless", "-net-host", str(port), "-net-slots", "2", "-net-humans", "2", "-seed", "0", "-net-join-timeout-ms", "60000", "-net-log", str(host_netlog)]
        def abort_overall_timeout(stage):
            """Stops child processes and reports an overall-deadline failure."""
            host_tail = tail(host_log)
            client_tail = tail(client_log)
            for process in processes:
                try:
                    stop_process(process)
                except Exception:  # pragma: no cover - best effort cleanup
                    pass
            print(f"FAILED: overall timeout ({options.timeout:.1f}s) expired {stage}", file=sys.stderr)
            print(f"--- host log tail ---\n{host_tail}", file=sys.stderr)
            print(f"--- client log tail ---\n{client_tail}", file=sys.stderr)
            return 1

        host_env = {**os.environ.copy(), "CCCP_SETTINGSPATH": str(host_settings)}
        host_proc, host_log_file = launch_process(host_args[0], host_args[1:], host_env, host_log)
        processes.append(host_proc)
        log_files.append(host_log_file)

        # Wait until the host has bound its TCP/UDP listeners (log marker) without consuming a client slot
        # with a probe connection (a probe would occupy the only remote slot in a 2-slot lobby).
        listen_deadline = min(time.time() + 30.0, overall_deadline)
        listening = False
        while time.time() < listen_deadline:
            if host_proc.poll() is not None:
                print(f"FAILED: host exited early with code {host_proc.returncode}", file=sys.stderr)
                print(f"--- host log tail ---\n{tail(host_log)}", file=sys.stderr)
                return 1
            try:
                host_log_text = host_log.read_text(errors="replace") if host_log.is_file() else ""
            except OSError:
                host_log_text = ""
            if "host started on port" in host_log_text:
                listening = True
                break
            time.sleep(0.05)
        if not listening:
            if time.time() >= overall_deadline:
                return abort_overall_timeout("waiting for the host to start listening")
            print("FAILED: host did not start listening in time", file=sys.stderr)
            print(f"--- host log tail ---\n{tail(host_log)}", file=sys.stderr)
            return 1

        # Launch one real headless client so the match reaches Established lockstep and tick handlers run.
        client_args = [str(exe_path), "-headless", "-net-port", str(port), "-net-slots", "2", "-net-humans", "2", "-net-join", f"127.0.0.1:{port}", "-net-name", "FuzzClient", "-seed", "0", "-sim-updates", "1000000", "-net-log", str(client_netlog), "-net-join-timeout-ms", "60000"]
        client_env = {**os.environ.copy(), "CCCP_SETTINGSPATH": str(client_settings)}
        client_proc, client_log_file = launch_process(client_args[0], client_args[1:], client_env, client_log)
        processes.append(client_proc)
        log_files.append(client_log_file)

        # Wait for the match to actually establish and advance (both netlogs emit state=Running at each
        # 60-tick checksum boundary).
        established = False
        establishment_deadline = min(time.time() + 90.0, overall_deadline)
        while time.time() < establishment_deadline:
            if host_proc.poll() is not None or client_proc.poll() is not None:
                break
            if running_markers(host_netlog) > 0 and running_markers(client_netlog) > 0:
                established = True
                break
            time.sleep(0.1)
        if not established:
            if time.time() >= overall_deadline:
                return abort_overall_timeout("before the match reached an established ticking state")
            print("FAILED: host/client did not reach an established ticking match before fuzzing", file=sys.stderr)
            print(f"--- host log tail ---\n{tail(host_log)}", file=sys.stderr)
            print(f"--- client log tail ---\n{tail(client_log)}", file=sys.stderr)
            return 1
        baseline_host_markers = running_markers(host_netlog)
        baseline_client_markers = running_markers(client_netlog)

        rng = random.Random(0x5EEDF022)
        tcp_probes = build_tcp_probes(rng)
        udp_probes = build_udp_probes(rng)
        udp = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        udp_socket = udp
        fuzz_started = time.time()
        fuzz_end = fuzz_started + options.seconds
        fuzz_deadline = min(fuzz_end, overall_deadline)
        iterations = 0
        tcp_packets = 0
        udp_packets = 0
        tcp_bytes = 0
        udp_bytes = 0
        while time.time() < fuzz_deadline:
            if host_proc.poll() is not None:
                print(f"FAILED: host crashed/exited during fuzz with code {host_proc.returncode}", file=sys.stderr)
                print(f"--- host log tail ---\n{tail(host_log)}", file=sys.stderr)
                return 1
            if client_proc.poll() is not None:
                print(f"FAILED: established client crashed/exited during fuzz with code {client_proc.returncode}", file=sys.stderr)
                print(f"--- client log tail ---\n{tail(client_log)}", file=sys.stderr)
                return 1
            # Send one bounded TCP probe on a short-lived connection (pre-handshake layer kept).
            payload = tcp_probes[iterations % len(tcp_probes)]
            sock = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
            sock.settimeout(0.2)
            try:
                sock.connect(("127.0.0.1", port))
                sock.sendall(payload)
                try:
                    sock.recv(256)
                except OSError:
                    pass
                tcp_packets += 1
                tcp_bytes += len(payload)
            except OSError:
                pass
            finally:
                try:
                    sock.close()
                except OSError:
                    pass
            # Send a burst of bounded UDP probes (random datagrams are rate-limited safely).
            for _ in range(4):
                datagram = udp_probes[iterations % len(udp_probes)]
                iterations += 1
                try:
                    udp.sendto(datagram, ("127.0.0.1", port))
                    udp_packets += 1
                    udp_bytes += len(datagram)
                except OSError:
                    pass
            time.sleep(0.01)
        try:
            udp.close()
        except OSError:
            pass
        udp_socket = None
        if fuzz_deadline < fuzz_end:
            return abort_overall_timeout(
                f"during fuzz after {time.time() - fuzz_started:.1f}s of {options.seconds:.1f}s "
                f"({tcp_packets} TCP packets, {udp_packets} UDP datagrams)"
            )

        # Give the host/client a brief settle window to process queued malformed input.
        settle_seconds = min(0.5, max(0.0, overall_deadline - time.time()))
        if settle_seconds > 0:
            time.sleep(settle_seconds)
        alive = host_proc.poll() is None and client_proc.poll() is None
        if not alive:
            print(f"FAILED: host/client exited after fuzz traffic (host={host_proc.poll()}, client={client_proc.poll()})", file=sys.stderr)
            print(f"--- host log tail ---\n{tail(host_log)}", file=sys.stderr)
            print(f"--- client log tail ---\n{tail(client_log)}", file=sys.stderr)
            return 1
        if time.time() >= overall_deadline:
            return abort_overall_timeout("before the post-fuzz liveness check")

        # Liveness: both peers must still advance simulation ticks AFTER the fuzz (new state=Running markers).
        post_fuzz_host_markers = running_markers(host_netlog)
        post_fuzz_client_markers = running_markers(client_netlog)
        liveness_deadline = min(time.time() + 15.0, overall_deadline)
        progressed = False
        while time.time() < liveness_deadline:
            if host_proc.poll() is not None or client_proc.poll() is not None:
                break
            if running_markers(host_netlog) > post_fuzz_host_markers and running_markers(client_netlog) > post_fuzz_client_markers:
                progressed = True
                break
            time.sleep(0.1)
        if not progressed:
            if time.time() >= overall_deadline:
                return abort_overall_timeout(
                    f"waiting for post-fuzz liveness (Running markers host {post_fuzz_host_markers}->{running_markers(host_netlog)}, "
                    f"client {post_fuzz_client_markers}->{running_markers(client_netlog)})"
                )
            print(
                f"FAILED: host/client did not advance ticks after fuzz (Running markers host {post_fuzz_host_markers}->{running_markers(host_netlog)}, "
                f"client {post_fuzz_client_markers}->{running_markers(client_netlog)})",
                file=sys.stderr,
            )
            print(f"--- host log tail ---\n{tail(host_log)}", file=sys.stderr)
            print(f"--- client log tail ---\n{tail(client_log)}", file=sys.stderr)
            return 1

        host_output = tail(host_log, 4000)
        netlog_output = tail(host_netlog, 4000)
        client_output = tail(client_log, 4000)
        client_netlog_output = tail(client_netlog, 4000)
        crash_markers = ("access violation", "segmentation fault", "unhandled exception", "fatal error", "abort()")
        lowered = (host_output + "\n" + netlog_output + "\n" + client_output + "\n" + client_netlog_output).lower()
        for marker in crash_markers:
            if marker in lowered:
                print(f"FAILED: crash marker '{marker}' found in host/client logs", file=sys.stderr)
                print(f"--- host log tail ---\n{host_output}", file=sys.stderr)
                print(f"--- client log tail ---\n{client_output}", file=sys.stderr)
                return 1
        print(
            f"PASS net_fuzz: host+client alive and ticking after {options.seconds:.1f}s fuzz, "
            f"{tcp_packets} TCP packets ({tcp_bytes} bytes), {udp_packets} UDP datagrams ({udp_bytes} bytes), "
            f"running_markers host={baseline_host_markers}->{running_markers(host_netlog)}, client={baseline_client_markers}->{running_markers(client_netlog)}, "
            f"port {port}, host_mode={options.host_mode}"
        )
        return 0
    except Exception as error:
        print(f"FAILED: net_fuzz error: {type(error).__name__}: {error}", file=sys.stderr)
        return 1
    finally:
        if udp_socket is not None:
            try:
                udp_socket.close()
            except OSError:
                pass
        for process in processes:
            try:
                stop_process(process)
            except Exception:  # pragma: no cover - best effort cleanup
                pass
        for log_file in log_files:
            try:
                log_file.close()
            except OSError:
                pass
        if temp_context is not None:
            try:
                temp_context.cleanup()
            except (OSError, PermissionError):
                pass


if __name__ == "__main__":
    sys.exit(main())
