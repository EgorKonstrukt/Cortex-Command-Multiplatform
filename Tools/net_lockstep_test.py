#!/usr/bin/env python3
"""Loopback two-or-more-process lockstep test for Phase 5 direct-IP multiplayer.

Launches a headless host and N-1 headless clients on loopback with an identical
deterministic input script, fixed 60 Hz sim tick sequence (headless runs as fast as
bundles allow), and determinism trace recording. Asserts every process exits 0 and
all recorded traces are byte-identical.

Phase 5 seed contract: all peers MUST be launched with the same -seed value. The host
validates its seed in StartConfig; Lua initializes from each peer's local launch seed
before the host config arrives. (Reinitializing Lua from host config is deferred to
Phase 6/7.)

Examples:
    python Tools/net_lockstep_test.py --exe "Cortex Command.exe" --clients 2 --slots 16 --ticks 600 --seed 0
    python Tools/net_lockstep_test.py --exe "./Cortex Command.exe" --clients 2 --slots 16 --ticks 120 --port 47700
    python Tools/net_lockstep_test.py --exe "./Cortex Command.exe" --clients 2 --slots 8 --ticks 120 --drop-client
"""

import argparse
import os
import random
import socket
import secrets
import subprocess
import sys
import tempfile
import time
import zlib
from pathlib import Path

INPUT_L_LEFT = 2
INPUT_L_RIGHT = 3
INPUT_L_UP = 0
INPUT_FIRE = 10
INPUT_AIM = 11
INPUT_PIEMENU_ANALOG = 12
INPUT_PIEMENU_DIGITAL = 13
INPUT_JUMP = 14
MOUSE_LEFT_BIT = 1 << 1  # MouseButtons::MOUSE_LEFT (1)
MOUSE_RIGHT_BIT = 1 << 3  # MouseButtons::MOUSE_RIGHT (3)
MAX_ELEMENT_MASK = (1 << 34) - 1

TEST_SETTINGS = {
    "ForceImmediatePathingRequestCompletion": "1",
    "DisableCrashDialogs": "1",
}


def next_lcg(state):
    """Deterministic 32-bit linear congruential generator used for script generation."""
    state = (1664525 * state + 1013904223) & 0xFFFFFFFF
    return state


def write_test_settings(path):
    """Writes an isolated copy of Settings.ini with the settings lockstep tests need."""
    source = Path("Userdata/Settings.ini")
    if source.is_file():
        lines = source.read_text().splitlines()
        lines = [line for line in lines if line.split("=")[0].strip() not in TEST_SETTINGS]
        if not lines:
            lines = ["SettingsMan"]
        lines[1:1] = [f"\t{name} = {value}" for name, value in TEST_SETTINGS.items()]
    else:
        lines = ["SettingsMan"] + [f"\t{name} = {value}" for name, value in TEST_SETTINGS.items()]
    path.write_text("\n".join(lines) + "\n")


def generate_input_script(path, seed, scenario_name, clients, ticks):
    """Generates a bounded, deterministic InputScript covering every human slot."""
    state = (zlib.crc32(scenario_name.encode("utf-8")) ^ ((seed + 1) * 2654435761)) & 0xFFFFFFFF
    max_ticks = max(64, ticks + 32)
    slot_count = max(2, min(clients, 16))
    lines = [
        "# Net lockstep generated input script v1",
        f"# scenario {scenario_name} seed {seed} ticks {max_ticks} slots {slot_count}",
    ]
    previous = {}
    for tick in range(1, max_ticks + 1):
        for slot in range(slot_count):
            state = next_lcg(state)
            held = 0
            if slot == 0 or (tick + slot) % 3 == 0:
                phase = (tick + slot * 7) % 180
                if 12 <= phase < 72 and phase % 4 != 0:
                    held |= 1 << INPUT_L_RIGHT
                elif 96 <= phase < 132:
                    held |= 1 << INPUT_L_LEFT
                if phase % 60 >= 20 and phase % 60 < 26:
                    held |= 1 << INPUT_FIRE
                if phase % 45 >= 5 and phase % 45 < 8:
                    held |= 1 << INPUT_AIM
                if phase % 90 == 10:
                    held |= 1 << INPUT_JUMP
                if slot != 0 and (state & 0x3F) == 1:
                    held |= 1 << INPUT_L_UP
            # Periodic pie-menu pulses for every slot: analog (right mouse) and digital (K key) attempts.
            # In net sessions the Net Test actor's pie menu exposes only BuyMenu, which is removed, leaving the
            # menu empty; FullInventory and general non-modal pie-slice coverage is limited in this test.
            # These inputs still exercise the disabled modal paths and empty menu without changing shared sim state.
            pie_phase = (tick + slot * 13) % 120
            pie_active = 12 <= pie_phase < 24
            pie_click = 18 <= pie_phase < 20
            digital_phase = (tick + slot * 5) % 180
            digital_active = 70 <= digital_phase < 80
            if pie_active:
                held |= 1 << INPUT_PIEMENU_ANALOG
            if digital_active:
                held |= 1 << INPUT_PIEMENU_DIGITAL
            held &= MAX_ELEMENT_MASK
            prev = previous.get(slot, 0)
            pressed = held & ~prev
            released = prev & ~held
            previous[slot] = held

            left_now = (tick // 30 + slot) % 4 == 1 or pie_click
            left_before = ((tick - 1) // 30 + slot) % 4 == 1 or (tick > 1 and 18 <= ((tick - 1 + slot * 13) % 120) < 20)
            right_now = pie_active
            right_before = tick > 1 and 12 <= ((tick - 1 + slot * 13) % 120) < 24
            mouse_held = 0
            mouse_pressed = 0
            mouse_released = 0
            if left_now:
                mouse_held |= MOUSE_LEFT_BIT
                if not left_before:
                    mouse_pressed |= MOUSE_LEFT_BIT
            elif left_before:
                mouse_released |= MOUSE_LEFT_BIT
            if right_now:
                mouse_held |= MOUSE_RIGHT_BIT
                if not right_before:
                    mouse_pressed |= MOUSE_RIGHT_BIT
            elif right_before:
                mouse_released |= MOUSE_RIGHT_BIT

            move_x = 32767 if (held & (1 << INPUT_L_RIGHT)) else (-32767 if (held & (1 << INPUT_L_LEFT)) else 0)
            move_y = 32767 if (held & (1 << INPUT_L_UP)) else 0
            aim_x = int(state % 65535) - 32767
            aim_y = int((state >> 16) % 65535) - 32767
            cursor_state = next_lcg((state ^ ((tick * 0x9E3779B1) & 0xFFFFFFFF)) & 0xFFFFFFFF)
            cursor_x = int(cursor_state % 65535) - 32767
            cursor_y = int((cursor_state >> 16) % 65535) - 32767
            if pie_active:
                # Aim the analog pie cursor at each quadrant in turn (Up = BuyMenu, Left = FullInventory).
                pie_quadrant = ((tick + slot * 13) // 120) % 4
                if pie_quadrant == 0:
                    cursor_x, cursor_y = 0, -32767  # Up
                elif pie_quadrant == 1:
                    cursor_x, cursor_y = -32767, 0  # Left
                elif pie_quadrant == 2:
                    cursor_x, cursor_y = 0, 32767  # Down
                else:
                    cursor_x, cursor_y = 32767, 0  # Right
            delta_x = int((state >> 5) % 65) - 32
            delta_y = int((state >> 13) % 65) - 32
            abs_x = 480 + int((state >> 17) % 160) - 80
            abs_y = 270 + int((state >> 21) % 120) - 60
            mods = 16 if (tick // 90 + slot) % 5 == 0 else 0  # Shift
            wheel = int((state >> 25) % 5) - 2
            if pie_phase == 18:
                wheel = 1
            elif pie_phase == 19:
                wheel = -1

            lines.append(
                f"tick {tick} slot {slot}"
                f" held={held} pressed={pressed} released={released}"
                f" move={move_x},{move_y} aim={aim_x},{aim_y}"
                f" cursor={cursor_x},{cursor_y} mdelta={delta_x},{delta_y}"
                f" abs={abs_x},{abs_y}"
                f" buttons={mouse_held},{mouse_pressed},{mouse_released}"
                f" wheel={wheel} mods={mods} device=1 aimspeed=256"
            )
        if (tick % 120) == 0:
            state = next_lcg(state)
    path.write_text("\n".join(lines) + "\n")


def _try_shared_port(port):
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
        return port
    raise RuntimeError("could not find a free shared TCP/UDP port")


def tail(path, limit=2000):
    try:
        text = path.read_text(errors="replace")
    except OSError:
        return ""
    return text[-limit:]


def launch_process(exe, args, env, log_path):
    log_file = open(log_path, "wb")
    process = subprocess.Popen(
        [exe, *args],
        stdout=log_file,
        stderr=subprocess.STDOUT,
        env=env,
        cwd=os.getcwd(),
    )
    return process, log_file


def stop_process(process):
    if process.poll() is None:
        try:
            process.terminate()
        except OSError:
            pass
        try:
            process.wait(timeout=5)
        except subprocess.TimeoutExpired:
            try:
                process.kill()
            except OSError:
                pass
            try:
                process.wait(timeout=5)
            except subprocess.TimeoutExpired:
                pass


def main():
    parser = argparse.ArgumentParser(description="Phase 5 direct-IP loopback lockstep test.")
    parser.add_argument("--exe", default="Cortex Command.exe", help="path to the built game executable")
    parser.add_argument("--clients", type=int, default=2, help="total human peers including host (2..slots)")
    parser.add_argument("--slots", type=int, default=16, help="total logical slots (2..16; extra slots AI)")
    parser.add_argument("--ticks", type=int, default=600, help="simulation ticks (sim updates) to run")
    parser.add_argument("--seed", type=int, default=0, help="RNG seed offset shared by all peers (all peers MUST launch with the same -seed in Phase 5)")
    parser.add_argument("--port", type=int, default=0, help="shared TCP/UDP port override (0 = auto pick free loopback port)")
    parser.add_argument("--timeout", type=float, default=180.0, help="per-process completion timeout in seconds")
    parser.add_argument("--drop-client", action="store_true", help="kill a client mid-run and verify peers stall visibly (host alive, no exit 0, host trace stops growing)")
    parser.add_argument("--dedicated-host", action="store_true", help="launch the host with Phase 7 dedicated `-headless -host -autostart` lobby mode (clients still use -net-join)")
    parser.add_argument("--record-replay", type=Path, help="record host input log to this path, then run -headless -net-replay on it after the match and assert NET REPLAY OK")
    parser.add_argument("--secure", action="store_true", help="Phase 9 secure session smoke: host -require-encryption + password from env (CCCP_NET_PASSWORD); clients use the same env; asserts encrypted security logs and no password in logs")
    parser.add_argument("--trace-dir", type=Path, help="keep traces/scripts/logs in this directory instead of a temp dir")
    options = parser.parse_args()

    if not (2 <= options.slots <= 16):
        parser.error("--slots must be 2..16")
    if not (2 <= options.clients <= options.slots):
        parser.error("--clients must be 2..slots")
    if options.ticks < 1:
        parser.error("--ticks must be positive")

    exe_path = Path(options.exe)
    if not exe_path.exists():
        print(f"FAILED: executable not found: {options.exe}", file=sys.stderr)
        return 1

    temp_context = None
    if options.trace_dir:
        work_dir = options.trace_dir.resolve()
        work_dir.mkdir(parents=True, exist_ok=True)
    else:
        temp_context = tempfile.TemporaryDirectory(prefix="cccp-net-lockstep-")
        work_dir = Path(temp_context.name)

    processes = []
    log_files = []
    try:
        port = options.port if options.port > 0 else pick_shared_port()
        if not (1 <= port <= 65535):
            print(f"FAILED: invalid port {port}", file=sys.stderr)
            return 1

        effective_ticks = max(options.ticks, 5000) if options.drop_client else options.ticks

        script_path = work_dir / "net_lockstep.inputscript"
        generate_input_script(script_path, options.seed, "Net Test Arena", options.clients, effective_ticks)
        names = ["Host"] + [f"Client{i}" for i in range(1, options.clients)]
        traces = []
        settings_paths = []
        for index, name in enumerate(names):
            settings = work_dir / f"{name}.Settings.ini"
            write_test_settings(settings)
            settings_paths.append(settings)
            traces.append(work_dir / f"{name}.trace")

        env_base = os.environ.copy()

        def common_args(index):
            return [
                "-headless",
                "-net-port",
                str(port),
                "-net-slots",
                str(options.slots),
                "-net-humans",
                str(options.clients),
                "-net-name",
                names[index],
                "-seed",
                str(options.seed),
                "-input-script",
                str(script_path),
                "-sim-updates",
                str(effective_ticks),
                "-determinism-record",
                str(traces[index]),
            ]

        if options.dedicated_host:
            host_args = [*common_args(0), "-host", "-port", str(port), "-maxplayers", str(options.clients), "-autostart"]
        else:
            host_args = ["-net-host", str(port), *common_args(0)]
        secure_password = secrets.token_hex(16) if options.secure else ""
        if options.secure:
            host_args.extend(["-require-encryption"])
        if options.record_replay is not None:
            options.record_replay = options.record_replay.resolve()
            options.record_replay.parent.mkdir(parents=True, exist_ok=True)
            if options.record_replay.exists():
                options.record_replay.unlink()
            host_args.extend(["-net-record-input", str(options.record_replay)])
        env = {**env_base, "CCCP_SETTINGSPATH": str(settings_paths[0])}
        if options.secure:
            env["CCCP_NET_PASSWORD"] = secure_password
        host_log = work_dir / "Host.log"
        host_proc, host_log_file = launch_process(str(exe_path), host_args, env, host_log)
        processes.append(host_proc)
        log_files.append(host_log_file)

        for index in range(1, options.clients):
            client_args = ["-net-join", f"127.0.0.1:{port}", *common_args(index)]
            env = {**env_base, "CCCP_SETTINGSPATH": str(settings_paths[index])}
            if options.secure:
                env["CCCP_NET_PASSWORD"] = secure_password
            client_log = work_dir / f"{names[index]}.log"
            client_proc, client_log_file = launch_process(str(exe_path), client_args, env, client_log)
            processes.append(client_proc)
            log_files.append(client_log_file)

        if options.drop_client:
            # Wait until the match is actually running (trace file receives checkpoints), then kill one client.
            if len(processes) < 2:
                print("FAILED: --drop-client needs host + at least one client", file=sys.stderr)
                return 1
            match_started = False
            start_deadline = time.time() + min(60.0, options.timeout)
            while time.time() < start_deadline:
                if any(proc.poll() is not None for proc in processes):
                    break
                if traces[0].is_file() and traces[0].stat().st_size > 0:
                    match_started = True
                    break
                time.sleep(0.05)
            if not match_started:
                print("FAILED: match did not start before drop-client could kill a peer", file=sys.stderr)
                print("Host log tail:\n" + tail(work_dir / "Host.log"), file=sys.stderr)
                return 1
            if processes[1].poll() is None:
                processes[1].kill()
                try:
                    processes[1].wait(timeout=5)
                except subprocess.TimeoutExpired:
                    pass
            # Let already-buffered bundles drain, then snapshot the host trace size baseline.
            time.sleep(0.5)
            host_alive_after_kill = processes[0].poll() is None
            trace_size_after_kill = traces[0].stat().st_size if traces[0].is_file() else 0
            time.sleep(2.5)
            host_alive = processes[0].poll() is None
            any_zero_exit = any(proc.poll() == 0 for proc in processes)
            trace_size_after_wait = traces[0].stat().st_size if traces[0].is_file() else 0
            trace_stalled = trace_size_after_wait == trace_size_after_kill
            host_log_text = tail(work_dir / "Host.log")
            stalled = host_alive_after_kill and host_alive and (not any_zero_exit) and trace_stalled
            print(
                f"drop-client: host_alive_after_kill={host_alive_after_kill} host_alive={host_alive} "
                f"any_zero_exit={any_zero_exit} trace_bytes={trace_size_after_kill}->{trace_size_after_wait} port={port}"
            )
            if not stalled:
                print(f"Host log tail:\n{host_log_text}", file=sys.stderr)
                print("FAILED: expected visible stall (host remains gated, no peer exits 0, host trace stops growing)", file=sys.stderr)
                return 1
            print("drop-client: observed host gated after client loss (no advance, no exit 0, trace stalled)")
            return 0

        deadline = time.time() + options.timeout
        early_exit_grace = 1.5
        early_exit_deadline = None
        while time.time() < deadline:
            if all(proc.poll() is not None for proc in processes):
                break
            if any(proc.poll() is not None for proc in processes):
                if early_exit_deadline is None:
                    early_exit_deadline = time.time() + early_exit_grace
                elif time.time() >= early_exit_deadline:
                    break
            time.sleep(0.05)

        timed_out = [index for index, proc in enumerate(processes) if proc.poll() is None]
        if timed_out:
            early_exit = (
                len(timed_out) < len(processes)
                and early_exit_deadline is not None
                and time.time() >= early_exit_deadline
            )
            for index, proc in enumerate(processes):
                print(f"PROCESS {names[index]}: returncode={proc.returncode}", file=sys.stderr)
            if early_exit:
                print(
                    f"FAILED: peer exited early while others stayed running after {early_exit_grace:.1f}s grace",
                    file=sys.stderr,
                )
            else:
                for index in timed_out:
                    print(f"FAILED: {names[index]} timed out after {options.timeout}s", file=sys.stderr)
            for index in timed_out:
                proc = processes[index]
                try:
                    proc.kill()
                except OSError:
                    pass
                try:
                    proc.wait(timeout=5)
                except subprocess.TimeoutExpired:
                    pass
            for index, proc in enumerate(processes):
                note = " (killed)" if index in timed_out else ""
                print(
                    f"--- {names[index]} exit={proc.returncode}{note} log tail ---\n{tail(work_dir / f'{names[index]}.log')}",
                    file=sys.stderr,
                )
            return 1

        failed = False
        for index, proc in enumerate(processes):
            if proc.returncode != 0:
                failed = True
                print(f"FAILED: {names[index]} exited with code {proc.returncode}", file=sys.stderr)
                print(f"--- {names[index]} log tail ---\n{tail(work_dir / f'{names[index]}.log')}", file=sys.stderr)
        if failed:
            return 1

        trace_bytes = []
        for index, trace in enumerate(traces):
            if not trace.is_file() or trace.stat().st_size == 0:
                print(f"FAILED: {names[index]} trace missing/empty: {trace}", file=sys.stderr)
                return 1
            trace_bytes.append(trace.read_bytes())

        if any(data != trace_bytes[0] for data in trace_bytes[1:]):
            print("FAILED: per-process determinism traces differ between host and clients", file=sys.stderr)
            for index, data in enumerate(trace_bytes):
                digest = zlib.crc32(data) & 0xFFFFFFFF
                print(f"  {names[index]}: {len(data)} bytes crc32={digest:08x}", file=sys.stderr)
            return 1

        if options.secure:
            for index, name in enumerate(names):
                log_text = tail(work_dir / f"{name}.log", limit=10_000_000)
                if secure_password in log_text:
                    print(f"FAILED: password value leaked into {name} log", file=sys.stderr)
                    return 1
                security_lines = [line for line in log_text.splitlines() if "event=security" in line]
                if not security_lines or not any("encrypted=1" in line and "login=challenge" in line and "host_auth=password" in line for line in security_lines):
                    print(f"FAILED: {name} log missing encrypted password-challenge security event (login=challenge host_auth=password)", file=sys.stderr)
                    print(f"--- {name} log tail ---\n{log_text[-2000:]}", file=sys.stderr)
                    return 1
                if any("host_auth=<redacted>" in line for line in security_lines):
                    print(f"FAILED: {name} log redacted the non-secret host_auth status field", file=sys.stderr)
                    print(f"--- {name} log tail ---\n{log_text[-2000:]}", file=sys.stderr)
                    return 1
                if any("encrypted=0" in line or "login=none" in line for line in security_lines):
                    print(f"FAILED: {name} log shows plaintext/unauthenticated security fallback", file=sys.stderr)
                    print(f"--- {name} log tail ---\n{log_text[-2000:]}", file=sys.stderr)
                    return 1
            print("PASS net_secure: encrypted + password-authenticated security events (login=challenge host_auth=password), no plaintext fallback, password absent from logs")

        if options.record_replay is not None:
            if not options.record_replay.is_file() or options.record_replay.stat().st_size == 0:
                print(f"FAILED: recorded input log missing/empty: {options.record_replay}", file=sys.stderr)
                return 1
            replay_env = {**env_base, "CCCP_SETTINGSPATH": str(settings_paths[0])}
            try:
                replay = subprocess.run(
                    [str(exe_path), "-headless", "-net-replay", str(options.record_replay)],
                    cwd=os.getcwd(),
                    env=replay_env,
                    stdout=subprocess.PIPE,
                    stderr=subprocess.STDOUT,
                    text=True,
                    timeout=options.timeout,
                )
            except subprocess.TimeoutExpired as error:
                print(f"FAILED: replay timed out after {options.timeout}s: {error}", file=sys.stderr)
                return 1
            replay_output = replay.stdout or ""
            if replay.returncode != 0 or "NET REPLAY OK" not in replay_output or "NET REPLAY FAILED" in replay_output:
                print(f"FAILED: replay of recorded input log failed (exit {replay.returncode})", file=sys.stderr)
                print("--- replay log tail ---\n" + replay_output[-3000:], file=sys.stderr)
                return 1
            replay_lines = [line for line in replay_output.splitlines() if "NET REPLAY" in line]
            print("PASS net_replay: " + (replay_lines[-1] if replay_lines else replay_output.strip()))

        print(
            f"PASS net_lockstep: host + {options.clients - 1} client(s), {options.slots} slots, "
            f"{options.ticks} ticks, seed {options.seed}, port {port}, "
            f"{len(trace_bytes[0])} identical trace bytes"
        )
        return 0
    finally:
        for process in processes:
            stop_process(process)
        for log_file in log_files:
            try:
                log_file.close()
            except OSError:
                pass
        if temp_context is not None:
            temp_context.cleanup()


if __name__ == "__main__":
    sys.exit(main())
