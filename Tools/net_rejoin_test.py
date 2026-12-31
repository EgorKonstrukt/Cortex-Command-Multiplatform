#!/usr/bin/env python3
"""Phase 10 rejoin/spectator fallback end-to-end test (restart-only rejoin).

Phase 10's risk gate selected the card-allowed fallback: **restart-only rejoin** (see
`.context/RESYNC-DECISION.md`). No snapshot/resync/spectator protocol exists in v1:
mid-match rejoin and spectators are disabled with a visible typed reason, a dropped
human slot becomes deterministic AI after the Phase 7 10 s grace timeout, and the
host restarts a fresh lobby/match with the same activity/scenario/seed/SimConfig.
Recorded input logs remain auditable offline via `-headless -net-replay`.

`--fallback` (primary) runs the fallback flow on loopback:
  1. headless host + client A with a deterministic input script; match starts and runs.
  2. client B attempts a mid-match join while the match is running: it must fail fast
     with a visible rejoin-disabled reason (`ShuttingDown`), the host stays alive and
     no peer/slot is added.
  3. client A is killed; after the 10 s grace the host logs deterministic AI takeover
     (`event=grace_timeout`, `event=slot_control ... mode=AI`) and keeps advancing
     simulation ticks (checksum-boundary `state=Running` markers beyond takeover).
  4. restart-only flow: the first host is stopped; a fresh host + client B start the
     same activity/scenario/seed and complete `--ticks` with exit 0 and identical
     determinism traces.
  5. `--record-replay` (optional): the fresh host records `-net-record-input`; after
     the match finishes `-headless -net-replay <log>` must print `NET REPLAY OK`.

`--resync` is accepted as an alias: it prints the recorded fallback decision note and
runs the same fallback flow (full snapshot+replay resync is deferred, not shipped).

`--timeout` is a single overall deadline for the whole flow (default 300 s): every phase wait
uses the remaining budget capped by an internal per-phase cap, and the run fails fast once the
deadline is exceeded.

Examples:
    python Tools/net_rejoin_test.py --exe "./Cortex Command.exe" --fallback
    python Tools/net_rejoin_test.py --exe "./Cortex Command.exe" --resync --ticks 600 --record-replay
    python Tools/net_rejoin_test.py --exe "./Cortex Command.exe" --fallback --timeout 300
"""

import argparse
import os
import random
import re
import socket
import subprocess
import sys
import tempfile
import time
import zlib
from pathlib import Path

from net_lockstep_test import generate_input_script, launch_process, stop_process, write_test_settings

SCENARIO_NAME = "Net Test Arena"
SLOTS = 2
HUMANS = 2
TAKEOVER_MARKER = "event=slot_control"
RUNNING_STATE_PATTERN = re.compile(r"event=state side=host state=Running tick=(\d+)")


def try_shared_port(port):
    """Returns whether both UDP and TCP can bind the wildcard port."""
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


def pick_shared_port(excluded=None):
    """Picks a wildcard port available for both TCP and UDP binds, excluding the given set."""
    excluded = excluded or set()
    candidates = [47600, 47700, 47800, 47900, 48000, 48100, 48200, 48300, 48600, 49000, 50000, 51234]
    for port in candidates:
        if port not in excluded and try_shared_port(port):
            return port
    rng = random.SystemRandom()
    for _ in range(256):
        port = rng.randrange(20000, 60001)
        if port not in excluded and try_shared_port(port):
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
        if port not in excluded:
            return port
    raise RuntimeError("could not find a free shared TCP/UDP port")


def read_log(path, limit=None):
    """Reads a process log file that may still be open for writing; returns '' on error."""
    try:
        text = path.read_text(errors="replace")
    except OSError:
        return ""
    if limit is not None and len(text) > limit:
        return text[-limit:]
    return text


def remaining_budget(deadline, cap=None):
    """Returns seconds left before the overall --timeout deadline (optionally capped); None when expired."""
    remaining = deadline - time.time()
    if remaining <= 0:
        return None
    return remaining if cap is None else min(remaining, cap)


def wait_for(predicate, timeout, poll=0.1):
    deadline = time.time() + timeout
    while time.time() < deadline:
        value = predicate()
        if value:
            return value
        time.sleep(poll)
    return None


def wait_for_exit(process, timeout):
    deadline = time.time() + timeout
    while time.time() < deadline:
        code = process.poll()
        if code is not None:
            return code
        time.sleep(0.1)
    return None


def fail(message, logs=None):
    print(f"FAILED: {message}", file=sys.stderr)
    if logs:
        for name, path in logs:
            print(f"--- {name} log tail ---\n{read_log(path, 4000)}", file=sys.stderr)
    return 1


def base_env(settings_path):
    return {**os.environ.copy(), "CCCP_SETTINGSPATH": str(settings_path)}


def common_args(port, name, script_path, seed, ticks=None, trace_path=None):
    args = [
        "-headless",
        "-net-port",
        str(port),
        "-net-slots",
        str(SLOTS),
        "-net-humans",
        str(HUMANS),
        "-net-name",
        name,
        "-net-join-timeout-ms",
        "60000",
        "-seed",
        str(seed),
        "-input-script",
        str(script_path),
    ]
    if ticks is not None:
        args.extend(["-sim-updates", str(ticks)])
    if trace_path is not None:
        args.extend(["-determinism-record", str(trace_path)])
    return args


def run_fallback_flow(exe_path, work_dir, options):
    deadline = time.time() + options.timeout
    processes = []
    log_files = []
    try:
        port1 = options.port if options.port > 0 else pick_shared_port()
        if not (1 <= port1 <= 65535):
            print(f"FAILED: invalid port {port1}", file=sys.stderr)
            return 1

        script_ticks = max(options.ticks, 1200)
        script_path = work_dir / "net_rejoin.inputscript"
        generate_input_script(script_path, options.seed, SCENARIO_NAME, HUMANS, script_ticks)

        env_host = base_env(work_dir / "Host.Settings.ini")
        write_test_settings(work_dir / "Host.Settings.ini")
        env_client_a = base_env(work_dir / "ClientA.Settings.ini")
        write_test_settings(work_dir / "ClientA.Settings.ini")
        env_client_b = base_env(work_dir / "ClientB.Settings.ini")
        write_test_settings(work_dir / "ClientB.Settings.ini")
        env_restart_host = base_env(work_dir / "RestartHost.Settings.ini")
        write_test_settings(work_dir / "RestartHost.Settings.ini")

        host_log = work_dir / "Host.log"
        client_a_log = work_dir / "ClientA.log"
        late_client_log = work_dir / "ClientB-midmatch.log"
        restart_host_log = work_dir / "RestartHost.log"
        restart_client_log = work_dir / "RestartClientB.log"

        # Phase 1: indefinite lockstep match (no -sim-updates) so the host stays mid-match while
        # the late client cold-loads; both peers run the same deterministic input script.
        host_args = ["-net-host", str(port1), *common_args(port1, "Host", script_path, options.seed)]
        client_a_args = ["-net-join", f"127.0.0.1:{port1}", *common_args(port1, "ClientA", script_path, options.seed)]
        host_proc, host_file = launch_process(str(exe_path), host_args, env_host, host_log)
        processes.append(host_proc)
        log_files.append(host_file)
        client_a_proc, client_a_file = launch_process(str(exe_path), client_a_args, env_client_a, client_a_log)
        processes.append(client_a_proc)
        log_files.append(client_a_file)

        def match_started():
            if host_proc.poll() is not None or client_a_proc.poll() is not None:
                return "exited"
            return "beginSimTick" in read_log(host_log, 200000) and "beginSimTick" in read_log(client_a_log, 200000)

        start_budget = remaining_budget(deadline, 120.0)
        if start_budget is None:
            return fail(f"overall --timeout ({options.timeout:.0f}s) exceeded before phase 1 match start", [("Host", host_log), ("ClientA", client_a_log)])
        started = wait_for(match_started, start_budget, poll=0.2)
        if started != True:
            return fail(f"phase 1 match did not start (host={host_proc.poll()} clientA={client_a_proc.poll()})", [("Host", host_log), ("ClientA", client_a_log)])
        host_established_before = read_log(host_log).count("host handshake established slot")

        # Phase 2: late/mid-match join must be rejected with a visible typed reason while host+A run.
        late_args = ["-net-join", f"127.0.0.1:{port1}", *common_args(port1, "ClientB", script_path, options.seed, ticks=options.ticks)]
        late_proc, late_file = launch_process(str(exe_path), late_args, env_client_b, late_client_log)
        processes.append(late_proc)
        log_files.append(late_file)
        late_budget = remaining_budget(deadline, 120.0)
        if late_budget is None:
            stop_process(late_proc)
            return fail(f"overall --timeout ({options.timeout:.0f}s) exceeded before phase 2 late-join check", [("Host", host_log), ("ClientB-midmatch", late_client_log)])
        late_exit = wait_for_exit(late_proc, late_budget)
        if late_exit is None:
            stop_process(late_proc)
            return fail("mid-match join attempt did not exit (expected fast typed reject)", [("Host", host_log), ("ClientB-midmatch", late_client_log)])
        late_text = read_log(late_client_log)
        rejected = late_exit != 0 and "ShuttingDown" in late_text and "rejoin disabled" in late_text and "restart-only" in late_text and "state=Started" not in late_text
        host_alive = host_proc.poll() is None
        host_text = read_log(host_log)
        host_rejected = "event=handshake_reject" in host_text and "reason=ShuttingDown" in host_text
        host_established_after = host_text.count("host handshake established slot")
        if not (host_alive and rejected and host_rejected):
            return fail(
                f"mid-match join fallback rejection check failed (late_exit={late_exit}, host_alive={host_alive}, rejected={rejected}, host_rejected={host_rejected})",
                [("Host", host_log), ("ClientB-midmatch", late_client_log)],
            )
        if host_established_after != host_established_before:
            return fail(
                f"mid-match join rejection mutated host peers/roster (established {host_established_before} -> {host_established_after})",
                [("Host", host_log)],
            )
        print(
            "PASS net_rejoin: mid-match join rejected with visible reason (ShuttingDown rejoin disabled: restart-only fallback); "
            "host alive, no slot/roster mutation"
        )

        # Phase 3: kill client A -> 10 s grace -> deterministic AI takeover -> host keeps advancing.
        stop_process(client_a_proc)

        def takeover_state():
            if host_proc.poll() is not None:
                return ("exited", None)
            text = read_log(host_log)
            grace_index = text.find("event=grace_timeout")
            if grace_index < 0:
                return None
            tail = text[grace_index:]
            if TAKEOVER_MARKER not in tail:
                return None
            match = re.search(r"tick=(\d+) event=slot_control [^\n]*mode=AI", tail)
            if not match:
                return None
            return int(match.group(1))

        takeover_budget = remaining_budget(deadline, 90.0)
        if takeover_budget is None:
            return fail(f"overall --timeout ({options.timeout:.0f}s) exceeded before phase 3 AI takeover check", [("Host", host_log)])
        takeover_tick = wait_for(takeover_state, takeover_budget, poll=0.2)
        if takeover_tick == "exited" or takeover_tick is None or not isinstance(takeover_tick, int):
            return fail(f"host did not log deterministic AI takeover after client drop (exit={host_proc.poll()})", [("Host", host_log)])

        def advanced_tick():
            if host_proc.poll() is not None:
                return None
            text = read_log(host_log)
            ticks = [int(value) for value in RUNNING_STATE_PATTERN.findall(text)]
            if ticks and max(ticks) > takeover_tick:
                return max(ticks)
            return None

        advance_budget = remaining_budget(deadline, 90.0)
        if advance_budget is None:
            return fail(f"overall --timeout ({options.timeout:.0f}s) exceeded before phase 3 host-advance check", [("Host", host_log)])
        advanced = wait_for(advanced_tick, advance_budget, poll=0.2)
        if advanced is None:
            return fail(f"host did not keep advancing after AI takeover at tick {takeover_tick} (exit={host_proc.poll()})", [("Host", host_log)])
        if host_proc.poll() is not None:
            return fail(f"host exited unexpectedly after AI takeover (exit={host_proc.poll()})", [("Host", host_log)])
        print(
            f"PASS net_rejoin: dropped slot taken over by deterministic AI at tick {takeover_tick} "
            f"(10 s grace); host advanced to checksum boundary tick {advanced}"
        )

        # Phase 4: restart-only flow - stop the old host, start a fresh host + client B with the same
        # activity/scenario/seed and complete the requested ticks with matching traces.
        stop_process(host_proc)
        port2 = pick_shared_port({port1})
        restart_host_trace = work_dir / "RestartHost.trace"
        restart_client_trace = work_dir / "RestartClientB.trace"
        restart_host_args = [
            "-net-host",
            str(port2),
            *common_args(port2, "Host", script_path, options.seed, ticks=options.ticks, trace_path=restart_host_trace),
        ]
        input_log_path = work_dir / "net_rejoin.inputlog"
        if options.record_replay:
            restart_host_args.extend(["-net-record-input", str(input_log_path)])
        restart_client_args = [
            "-net-join",
            f"127.0.0.1:{port2}",
            *common_args(port2, "ClientB", script_path, options.seed, ticks=options.ticks, trace_path=restart_client_trace),
        ]
        restart_host_proc, restart_host_file = launch_process(str(exe_path), restart_host_args, env_restart_host, restart_host_log)
        processes.append(restart_host_proc)
        log_files.append(restart_host_file)
        restart_client_proc, restart_client_file = launch_process(str(exe_path), restart_client_args, env_client_b, restart_client_log)
        processes.append(restart_client_proc)
        log_files.append(restart_client_file)

        restart_budget = remaining_budget(deadline)
        if restart_budget is None:
            stop_process(restart_host_proc)
            stop_process(restart_client_proc)
            return fail(f"overall --timeout ({options.timeout:.0f}s) exceeded before the restarted match finished", [("RestartHost", restart_host_log), ("RestartClientB", restart_client_log)])
        host_exit = wait_for_exit(restart_host_proc, restart_budget)
        client_budget = remaining_budget(deadline)
        if client_budget is None:
            stop_process(restart_host_proc)
            stop_process(restart_client_proc)
            return fail(f"overall --timeout ({options.timeout:.0f}s) exceeded before the restarted match finished", [("RestartHost", restart_host_log), ("RestartClientB", restart_client_log)])
        client_exit = wait_for_exit(restart_client_proc, client_budget)
        if host_exit is None or client_exit is None:
            stop_process(restart_host_proc)
            stop_process(restart_client_proc)
            return fail(
                f"restarted match did not finish (host={host_exit}, clientB={client_exit})",
                [("RestartHost", restart_host_log), ("RestartClientB", restart_client_log)],
            )
        if host_exit != 0 or client_exit != 0:
            return fail(
                f"restarted match exited non-zero (host={host_exit}, clientB={client_exit})",
                [("RestartHost", restart_host_log), ("RestartClientB", restart_client_log)],
            )
        if not restart_host_trace.is_file() or restart_host_trace.stat().st_size == 0 or not restart_client_trace.is_file() or restart_client_trace.stat().st_size == 0:
            return fail("restarted match determinism traces are missing/empty", [("RestartHost", restart_host_log), ("RestartClientB", restart_client_log)])
        host_trace_bytes = restart_host_trace.read_bytes()
        client_trace_bytes = restart_client_trace.read_bytes()
        if host_trace_bytes != client_trace_bytes:
            return fail(
                f"restarted match traces differ (host={len(host_trace_bytes)} bytes crc32={zlib.crc32(host_trace_bytes) & 0xFFFFFFFF:08x}, "
                f"clientB={len(client_trace_bytes)} bytes crc32={zlib.crc32(client_trace_bytes) & 0xFFFFFFFF:08x})",
                [("RestartHost", restart_host_log), ("RestartClientB", restart_client_log)],
            )
        print(
            f"PASS net_rejoin: restart-only flow - fresh host + client B completed {options.ticks} ticks "
            f"(exit 0, {len(host_trace_bytes)} identical trace bytes, port {port2})"
        )

        # Phase 5 (optional): recorded input log of the clean restarted match replays offline and verifies its final hash.
        if options.record_replay:
            if not input_log_path.is_file() or input_log_path.stat().st_size == 0:
                return fail("recorded input log missing/empty", [("RestartHost", restart_host_log)])
            replay_env = base_env(work_dir / "Host.Settings.ini")
            replay_budget = remaining_budget(deadline, 180.0)
            if replay_budget is None:
                return fail(f"overall --timeout ({options.timeout:.0f}s) exceeded before offline replay", [("RestartHost", restart_host_log)])
            try:
                replay = subprocess.run(
                    [str(exe_path), "-headless", "-net-replay", str(input_log_path)],
                    cwd=os.getcwd(),
                    env=replay_env,
                    stdout=subprocess.PIPE,
                    stderr=subprocess.STDOUT,
                    text=True,
                    timeout=replay_budget,
                )
            except subprocess.TimeoutExpired:
                return fail("offline replay timed out")
            replay_output = replay.stdout or ""
            if replay.returncode != 0 or "NET REPLAY OK" not in replay_output or "NET REPLAY FAILED" in replay_output:
                return fail(f"offline replay of recorded input log failed (exit {replay.returncode})\n{replay_output[-3000:]}", [("RestartHost", restart_host_log)])
            replay_lines = [line for line in replay_output.splitlines() if "NET REPLAY" in line]
            print("PASS net_rejoin_replay: " + (replay_lines[-1] if replay_lines else replay_output.strip()))

        print(
            f"PASS net_rejoin_fallback: restart-only rejoin verified (mid-match join rejected, dropped slot AI, "
            f"host kept advancing, fresh restart match {options.ticks} ticks, traces identical, port {port1}->{port2})"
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


def main():
    parser = argparse.ArgumentParser(description="Phase 10 restart-only rejoin fallback end-to-end test.")
    parser.add_argument("--exe", default="Cortex Command.exe", help="path to the built game executable")
    parser.add_argument("--fallback", action="store_true", help="run the restart-only rejoin fallback e2e flow (primary)")
    parser.add_argument("--resync", action="store_true", help="alias for --fallback; prints the recorded Phase 10 fallback decision note")
    parser.add_argument("--ticks", type=int, default=600, help="simulation ticks for the restarted match and late client")
    parser.add_argument("--seed", type=int, default=0, help="RNG seed offset shared by all peers (must be identical on every peer)")
    parser.add_argument("--port", type=int, default=0, help="shared TCP/UDP port for the first match (0 = auto pick)")
    parser.add_argument("--timeout", type=float, default=300.0, help="overall deadline in seconds for the whole fallback flow (phases share it; normal run ~90-150 s)")
    parser.add_argument("--record-replay", action="store_true", help="record the restarted match input log and verify -headless -net-replay prints NET REPLAY OK")
    parser.add_argument("--trace-dir", type=Path, help="keep scripts/settings/logs/traces in this directory instead of a temp dir")
    options = parser.parse_args()

    if not options.fallback and not options.resync:
        parser.error("Phase 10 ships the restart-only rejoin fallback; pass --fallback (or the --resync alias). Full snapshot+replay resync was deferred (see .context/RESYNC-DECISION.md).")
    if options.ticks < 1:
        parser.error("--ticks must be positive")
    if options.timeout <= 0:
        parser.error("--timeout must be positive")

    exe_path = Path(options.exe)
    if not exe_path.exists():
        print(f"FAILED: executable not found: {options.exe}", file=sys.stderr)
        return 1

    if options.resync:
        print(
            "NOTE net_rejoin: Phase 10 risk-gate decision is fallback - restart-only rejoin "
            "(mid-match rejoin/spectator disabled with visible reason); running the fallback flow "
            "(see .context/RESYNC-DECISION.md)."
        )

    temp_context = None
    if options.trace_dir:
        work_dir = options.trace_dir.resolve()
        work_dir.mkdir(parents=True, exist_ok=True)
    else:
        temp_context = tempfile.TemporaryDirectory(prefix="cccp-net-rejoin-")
        work_dir = Path(temp_context.name)

    try:
        return run_fallback_flow(exe_path, work_dir, options)
    finally:
        if temp_context is not None:
            temp_context.cleanup()


if __name__ == "__main__":
    sys.exit(main())
