#!/usr/bin/env python3
"""Phase 7 lockstep load/bandwidth measurement (loopback, stdlib only).

Launches a dedicated headless host (`-headless -host -autostart`) or direct host (`-net-host`) plus
`--clients - 1` headless scripted clients (total human peers including host must be 2..16 because the
protocol has 16 logical slots), records determinism traces, verifies identical traces, validates the
UDP payload/input size budgets (computed and observed), and reports host/client process CPU time,
aggregate wire bytes from the structured `net_metrics` log event, and per-client averages.

Notes:
- `host_cpu_seconds` is whole-process CPU (includes startup/data loading); `host_ms_per_tick` is an
  approximation (whole-process CPU / sim ticks), not a match-only measurement.
- `tx_bytes`/`rx_bytes` cover the host UDP input lane only (TCP control traffic is not counted).
- Logs/traces are kept on failure (printed path) or in `--trace-dir`.

Examples:
    python Tools/net_load_test.py --exe "Cortex Command.exe" --clients 3 --ticks 600
    python Tools/net_load_test.py --exe "Cortex Command.exe" --clients 16 --slots 16 --ticks 900 --seconds 30 --headless
"""

import argparse
import ctypes
import json
import os
import shutil
import sys
import tempfile
import time
import zlib
from pathlib import Path

from net_lockstep_test import (
    generate_input_script,
    launch_process,
    pick_shared_port,
    stop_process,
    tail,
    write_test_settings,
)

MAX_SLOTS = 16
MAX_UDP_PAYLOAD = 1200
MAX_UDP_PACKET = 1212
FRAME_BYTES = 48
BUNDLE_HEADER_BYTES = 8
CPU_SCOPE = "whole-process CPU / sim ticks (includes startup/data loading; approximation, not match-only)"
BYTES_SCOPE = "host UDP input lane bytes (TCP control traffic not counted)"


def process_cpu_seconds(process):
    """Best-effort per-process user+kernel CPU seconds using only the standard library."""
    try:
        if os.name == "nt":
            handle = ctypes.c_void_p(int(process._handle))
            creation = ctypes.c_uint64()
            exit_time = ctypes.c_uint64()
            kernel = ctypes.c_uint64()
            user = ctypes.c_uint64()
            kernel32 = ctypes.windll.kernel32
            kernel32.GetProcessTimes.argtypes = [ctypes.c_void_p, ctypes.POINTER(ctypes.c_uint64), ctypes.POINTER(ctypes.c_uint64), ctypes.POINTER(ctypes.c_uint64), ctypes.POINTER(ctypes.c_uint64)]
            kernel32.GetProcessTimes.restype = ctypes.c_int
            if kernel32.GetProcessTimes(handle, ctypes.byref(creation), ctypes.byref(exit_time), ctypes.byref(kernel), ctypes.byref(user)):
                return (kernel.value + user.value) / 10_000_000.0
            return None
        stat_path = Path(f"/proc/{process.pid}/stat")
        if stat_path.is_file():
            text = stat_path.read_text()
            # Field 2 is the executable comm in parentheses and may contain spaces; parse after the last ')'.
            after_comm = text.rsplit(")", 1)[1].split()
            # after_comm[0] is field 3 (state); utime/stime are fields 14/15 -> indexes 11/12.
            utime = int(after_comm[11])
            stime = int(after_comm[12])
            hz = os.sysconf(os.sysconf_names["SC_CLK_TCK"])
            return (utime + stime) / float(hz)
    except (OSError, ValueError, AttributeError, IndexError):
        return None
    return None


def parse_net_metrics(netlog_path):
    metrics = {}
    if not netlog_path.is_file():
        return metrics
    for line in netlog_path.read_text(errors="replace").splitlines():
        if "event=net_metrics" not in line:
            continue
        for token in line.split():
            if "=" in token:
                key, value = token.split("=", 1)
                try:
                    metrics[key] = int(value)
                except ValueError:
                    metrics[key] = value
    return metrics


def preserve_failure_artifacts(work_dir, label):
    """Copies the work dir (logs/traces) to a kept temp folder on failure. Prints the path."""
    try:
        kept = Path(tempfile.mkdtemp(prefix=f"cccp-{label}-failed-"))
        shutil.copytree(work_dir, kept / "run", dirs_exist_ok=True)
        print(f"Kept failure logs/traces in: {kept / 'run'}", file=sys.stderr)
        return kept
    except OSError as error:
        print(f"Warning: could not preserve failure logs: {error}", file=sys.stderr)
        return None


def main():
    parser = argparse.ArgumentParser(description="Phase 7 loopback lockstep load/bandwidth measurement.")
    parser.add_argument("--exe", default="Cortex Command.exe", help="path to the built game executable")
    parser.add_argument("--host-mode", choices=("dedicated", "direct"), default="dedicated", help="host CLI mode")
    parser.add_argument("--clients", type=int, default=3, help="total human peers including host (2..16; 16 means host + 15 clients)")
    parser.add_argument("--slots", type=int, default=0, help="total logical slots (2..16; default = --clients); extra slots run AI")
    parser.add_argument("--ticks", type=int, default=600, help="simulation ticks to run")
    parser.add_argument("--seed", type=int, default=0, help="shared RNG seed offset")
    parser.add_argument("--port", type=int, default=0, help="shared TCP/UDP port (0 = auto pick free loopback port)")
    parser.add_argument("--seconds", type=float, default=120.0, help="overall timeout/deadline in seconds")
    parser.add_argument("--timeout", type=float, default=0.0, help="alias for --seconds (if > 0)")
    parser.add_argument("--headless", action="store_true", help="accepted for compatibility (peers are always launched -headless)")
    parser.add_argument("--json-out", type=Path, help="write measured metrics JSON here")
    parser.add_argument("--markdown-out", type=Path, help="write a markdown metrics table here")
    parser.add_argument("--trace-dir", type=Path, help="keep traces/scripts/logs in this directory")
    options = parser.parse_args()

    if not (2 <= options.clients <= MAX_SLOTS):
        parser.error(f"--clients must be 2..{MAX_SLOTS} (total human peers including host; 16 compartments = host + 15 clients)")
    slots = options.clients if options.slots <= 0 else options.slots
    if not (2 <= slots <= MAX_SLOTS):
        parser.error(f"--slots must be 2..{MAX_SLOTS}")
    if options.clients > slots:
        parser.error("--clients (human peers) must be <= --slots (total logical slots)")
    if options.ticks < 1:
        parser.error("--ticks must be positive")
    if options.timeout > 0:
        options.seconds = options.timeout

    exe_path = Path(options.exe)
    if not exe_path.exists():
        print(f"FAILED: executable not found: {options.exe}", file=sys.stderr)
        return 1

    # Computed payload/input size validation (budgets from NET-PROTOCOL.md Section 8); observed sizes from
    # host net_metrics are validated separately below.
    max_frames = options.clients
    max_bundle_payload = BUNDLE_HEADER_BYTES + max_frames * FRAME_BYTES
    max_udp_packet = 12 + max_bundle_payload
    computed_payload_valid = max_bundle_payload <= MAX_UDP_PAYLOAD and max_udp_packet <= MAX_UDP_PACKET and FRAME_BYTES <= 48

    temp_context = None
    if options.trace_dir:
        work_dir = options.trace_dir.resolve()
        work_dir.mkdir(parents=True, exist_ok=True)
    else:
        temp_context = tempfile.TemporaryDirectory(prefix="cccp-net-load-", ignore_cleanup_errors=True)
        work_dir = Path(temp_context.name)

    processes = []
    log_files = []
    exit_code = 1
    try:
        port = options.port if options.port > 0 else pick_shared_port()
        script_path = work_dir / "net_load.inputscript"
        generate_input_script(script_path, options.seed, "Net Test Arena", options.clients, options.ticks)
        names = ["Host"] + [f"Client{i}" for i in range(1, options.clients)]
        traces = []
        settings_paths = []
        for name in names:
            settings = work_dir / f"{name}.Settings.ini"
            write_test_settings(settings)
            settings_paths.append(settings)
            traces.append(work_dir / f"{name}.trace")
        host_netlog = work_dir / "Host.netlog"
        env_base = os.environ.copy()

        def common_args(index):
            return [
                "-headless",
                "-net-port",
                str(port),
                "-net-slots",
                str(slots),
                "-net-humans",
                str(options.clients),
                "-net-name",
                names[index],
                "-seed",
                str(options.seed),
                "-input-script",
                str(script_path),
                "-sim-updates",
                str(options.ticks),
                "-determinism-record",
                str(traces[index]),
            ]

        if options.host_mode == "dedicated":
            host_args = [
                *common_args(0),
                "-host",
                "-port",
                str(port),
                "-maxplayers",
                str(options.clients),
                "-autostart",
                "-net-log",
                str(host_netlog),
            ]
        else:
            host_args = ["-net-host", str(port), *common_args(0), "-net-log", str(host_netlog)]

        start_time = time.time()
        env = {**env_base, "CCCP_SETTINGSPATH": str(settings_paths[0])}
        host_proc, host_log_file = launch_process(str(exe_path), host_args, env, work_dir / "Host.log")
        processes.append(host_proc)
        log_files.append(host_log_file)

        for index in range(1, options.clients):
            client_args = ["-net-join", f"127.0.0.1:{port}", *common_args(index)]
            env = {**env_base, "CCCP_SETTINGSPATH": str(settings_paths[index])}
            client_proc, client_log_file = launch_process(str(exe_path), client_args, env, work_dir / f"{names[index]}.log")
            processes.append(client_proc)
            log_files.append(client_log_file)

        deadline = start_time + options.seconds
        cpu_samples = [None] * len(processes)
        while time.time() < deadline:
            for index, proc in enumerate(processes):
                if proc.poll() is None:
                    sample = process_cpu_seconds(proc)
                    if sample is not None:
                        cpu_samples[index] = sample
            if all(proc.poll() is not None for proc in processes):
                break
            time.sleep(0.05)
        for index, proc in enumerate(processes):
            if proc.poll() is None:
                sample = process_cpu_seconds(proc)
                if sample is not None:
                    cpu_samples[index] = sample

        timed_out = [index for index, proc in enumerate(processes) if proc.poll() is None]
        if timed_out:
            for index in timed_out:
                stop_process(processes[index])
                print(f"FAILED: {names[index]} timed out after {options.seconds}s (exit={processes[index].returncode})", file=sys.stderr)
            for index, proc in enumerate(processes):
                print(f"--- {names[index]} exit={proc.returncode} log tail ---\n{tail(work_dir / f'{names[index]}.log')}", file=sys.stderr)
            if options.trace_dir is None:
                preserve_failure_artifacts(work_dir, "net-load")
            return 1

        elapsed = time.time() - start_time
        failed = False
        for index, proc in enumerate(processes):
            if proc.returncode != 0:
                failed = True
                print(f"FAILED: {names[index]} exited with code {proc.returncode} (0xC0000005=access violation, 0xE06D7363=C++ exception; 16 peers may exceed host memory/CPU resources)", file=sys.stderr)
                print(f"--- {names[index]} log tail ---\n{tail(work_dir / f'{names[index]}.log')}", file=sys.stderr)
        if failed:
            if options.trace_dir is None:
                preserve_failure_artifacts(work_dir, "net-load")
            return 1

        trace_bytes = []
        for index, trace in enumerate(traces):
            if not trace.is_file() or trace.stat().st_size == 0:
                print(f"FAILED: {names[index]} trace missing/empty: {trace}", file=sys.stderr)
                if options.trace_dir is None:
                    preserve_failure_artifacts(work_dir, "net-load")
                return 1
            trace_bytes.append(trace.read_bytes())
        if any(data != trace_bytes[0] for data in trace_bytes[1:]):
            print("FAILED: determinism traces differ across load-test peers", file=sys.stderr)
            for index, data in enumerate(trace_bytes):
                print(f"  {names[index]}: {len(data)} bytes crc32={zlib.crc32(data) & 0xFFFFFFFF:08x}", file=sys.stderr)
            if options.trace_dir is None:
                preserve_failure_artifacts(work_dir, "net-load")
            return 1

        metrics = parse_net_metrics(host_netlog)
        if not metrics or int(metrics.get("tx_bytes", 0)) <= 0 or int(metrics.get("rx_bytes", 0)) <= 0:
            print(f"FAILED: host net_metrics missing or zero tx/rx (metrics={metrics}); refusing a false PASS", file=sys.stderr)
            print(f"--- Host log tail ---\n{tail(work_dir / 'Host.log')}", file=sys.stderr)
            if options.trace_dir is None:
                preserve_failure_artifacts(work_dir, "net-load")
            return 1
        cpu_total = 0.0
        cpu_measured = True
        host_cpu = cpu_samples[0]
        for value in cpu_samples:
            if value is None:
                cpu_measured = False
                break
            cpu_total += value
        ticks_done = max(1, int(metrics.get("ticks", options.ticks)))
        tx_bytes = int(metrics.get("tx_bytes", 0))
        rx_bytes = int(metrics.get("rx_bytes", 0))
        observed_bundle_payload = int(metrics.get("max_bundle_payload_bytes", 0))
        observed_udp_packet = int(metrics.get("max_udp_sent_bytes", 0))
        aggregate = tx_bytes + rx_bytes
        client_count = options.clients - 1
        per_client_rx = (tx_bytes / client_count) if client_count > 0 else 0.0
        per_tick_rx = (tx_bytes / ticks_done) if ticks_done > 0 else 0.0
        ticks_per_second = ticks_done / elapsed if elapsed > 0 else 0.0
        host_tick_ms = (host_cpu * 1000.0 / ticks_done) if (cpu_measured and host_cpu is not None and ticks_done > 0) else None

        observed_valid = (
            observed_bundle_payload > 0
            and observed_udp_packet > 0
            and observed_bundle_payload <= MAX_UDP_PAYLOAD
            and observed_udp_packet <= MAX_UDP_PACKET
            and observed_bundle_payload <= max_bundle_payload
            and observed_udp_packet <= max_udp_packet
        )
        payload_valid = computed_payload_valid and observed_valid

        report = {
            "host_mode": options.host_mode,
            "clients_total_humans": options.clients,
            "clients_remote": client_count,
            "slots": slots,
            "ticks": ticks_done,
            "elapsed_seconds": round(elapsed, 3),
            "ticks_per_second": round(ticks_per_second, 2),
            "trace_bytes": len(trace_bytes[0]),
            "trace_crc32": f"{zlib.crc32(trace_bytes[0]) & 0xFFFFFFFF:08x}",
            "hash_agreement": True,
            "payload_validation": {
                "computed_max_bundle_payload_bytes": max_bundle_payload,
                "computed_max_udp_packet_bytes": max_udp_packet,
                "observed_max_bundle_payload_bytes": observed_bundle_payload,
                "observed_max_udp_packet_bytes": observed_udp_packet,
                "per_player_frame_bytes": FRAME_BYTES,
                "bundle_limit": MAX_UDP_PAYLOAD,
                "udp_packet_limit": MAX_UDP_PACKET,
                "computed_within_limits": computed_payload_valid,
                "observed_within_limits": observed_valid,
                "within_limits": payload_valid,
            },
            "host_cpu_seconds": round(host_cpu, 4) if host_cpu is not None else None,
            "host_cpu_scope": CPU_SCOPE,
            "total_cpu_seconds": round(cpu_total, 4) if cpu_measured else None,
            "host_ms_per_tick": round(host_tick_ms, 4) if host_tick_ms is not None else None,
            "host_ms_per_tick_scope": CPU_SCOPE,
            "bytes_scope": BYTES_SCOPE,
            "host_tx_bytes": tx_bytes,
            "host_rx_bytes": rx_bytes,
            "aggregate_bytes": aggregate,
            "per_client_rx_bytes": round(per_client_rx, 1),
            "host_tx_bytes_per_tick": round(per_tick_rx, 1),
            "net_metrics": metrics,
        }
        if not payload_valid:
            print(
                f"FAILED: payload/input size validation exceeded protocol budgets "
                f"(computed bundle={max_bundle_payload} packet={max_udp_packet}; observed bundle={observed_bundle_payload} packet={observed_udp_packet})",
                file=sys.stderr,
            )
            if options.trace_dir is None:
                preserve_failure_artifacts(work_dir, "net-load")
            return 1
        print("PASS net_load: " + json.dumps(report, sort_keys=True))
        if options.json_out:
            options.json_out.write_text(json.dumps(report, indent=2, sort_keys=True) + "\n")
        if options.markdown_out:
            lines = [
                f"| peers (host + remote) | {options.clients} ({1} + {client_count}) |",
                f"| slots (humans + AI) | {slots} |",
                f"| mode | {options.host_mode} |",
                f"| ticks | {ticks_done} |",
                f"| elapsed (s) | {elapsed:.3f} |",
                f"| ticks/s | {ticks_per_second:.2f} |",
                f"| trace bytes (identical) | {len(trace_bytes[0])} crc32={report['trace_crc32']} |",
                f"| computed max bundle payload | {max_bundle_payload} B (<= {MAX_UDP_PAYLOAD}) |",
                f"| observed max bundle payload | {observed_bundle_payload} B (<= {MAX_UDP_PAYLOAD}) |",
                f"| computed max UDP packet | {max_udp_packet} B (<= {MAX_UDP_PACKET}) |",
                f"| observed max UDP packet | {observed_udp_packet} B (<= {MAX_UDP_PACKET}) |",
                f"| per-player frame | {FRAME_BYTES} B |",
                f"| host CPU (s, whole process) | {report['host_cpu_seconds']} |",
                f"| host ms/tick (whole-process approximation) | {report['host_ms_per_tick']} |",
                f"| host UDP tx / rx bytes ({BYTES_SCOPE}) | {tx_bytes} / {rx_bytes} |",
                f"| per-client rx average (UDP tx) | {per_client_rx:.1f} B |",
                f"| host tx bytes/tick (UDP) | {per_tick_rx:.1f} B |",
            ]
            options.markdown_out.write_text("\n".join(lines) + "\n")
        exit_code = 0
        return 0
    except Exception as error:  # no traceback for bounded tooling failures (e.g. temp/file races under 16 peers)
        print(f"FAILED: net_load error: {type(error).__name__}: {error}", file=sys.stderr)
        if options.trace_dir is None:
            preserve_failure_artifacts(work_dir, "net-load")
        return 1
    finally:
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
