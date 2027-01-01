#!/usr/bin/env python3
"""Reproducible Endless War stress benchmark for Cortex Command MP (standard library only).

Runs the official `endlesswar.rte` GAScripted Activity ("Endless War" on "Ketanot Hills", or another official
GAScripted preset/scene via --activity/--scene) headless for a configurable number of simulation updates,
seeds and repeats. Every run gets an isolated copy of `Userdata/Settings.ini` via `CCCP_SETTINGSPATH` so the
user's own settings are left alone, plus a fixed `DisableCrashDialogs = 1` override so a crash cannot block
on a dialog. No match end is requested: `-quit-when-over` is never passed (Endless War does not end) and
`-sim-updates N` bounds every run.

Per run the tool measures wall time, process CPU time (best-effort, standard library only), exit code and
parses the built-in profiler output (`-profile-report` text report and `-profile-csv` CSV):
`path,calls,total_ns,self_ns,min_ns,max_ns`. It reports key simulation regions, top regions by total and
self time, raycast totals, and `Simulation Update` milliseconds per call. Multiple `--updates` values are
compared to derive an approximate marginal wall cost per simulation update; startup/module load is a fixed
cost that cancels in the delta and is also visible separately in the profile's startup regions.

Fail-closed checks: before each run the tool snapshots the full contents of `LogConsole.txt` and
`LogLoading.txt` in the game directory, then scans the content produced by the run in those files (the
appended tail when the log only grew, otherwise the whole rewritten file, since the game rewrites its logs
each run) plus captured stdout/stderr for Lua, script and engine error markers (`ERROR:`, `attempt to
index`, `stack traceback`, `error loading module`, `was NOT started`,
`Abort`, `RTEAssert`, etc.). Any match fails the run with the matched lines reported and makes the tool exit
nonzero. When profiling is enabled (default), the run is also failed unless the profiler proves the activity
actually simulated: report `frames >= updates` and `Simulation Update` calls `>= updates`. With `--no-profile`
only the exit code and the output/log error scan are checked (no frame/call evidence).

Examples:
    python Tools/endlesswar_stress.py --updates 1,3000 --seeds 0 --repeats 3 --json-out endlesswar.json
    python Tools/endlesswar_stress.py --activity "Endless War (Basic)" --updates 3000 --seeds 0,1
    python Tools/endlesswar_stress.py --dry-run --updates 1,3000
"""

import argparse
import csv
import ctypes
import json
import os
import platform
import re
import shutil
import signal
import statistics
import subprocess
import sys
import tempfile
import time
from datetime import datetime, timezone
from pathlib import Path

TOOL_VERSION = "1.1"
ACTIVITY_TYPE = "GAScripted"
DEFAULT_ACTIVITY = "Endless War"
DEFAULT_SCENE = "Ketanot Hills"
DEFAULT_UPDATES = "3000"
DEFAULT_SEEDS = "0"

# Fixed settings applied to the isolated Settings.ini copy for every run. Only crash dialogs are disabled so a
# failed run cannot hang waiting for a click; gameplay/SimConfig keys from the source file are kept as-is and
# stay consistent across all runs of a benchmark invocation.
BENCHMARK_SETTINGS = {
    "DisableCrashDialogs": "1",
}

CSV_COLUMNS = ["path", "calls", "total_ns", "self_ns", "min_ns", "max_ns"]

# Profiler scope names from Source/ (PROFILE_SCOPE). Reported in this order when present in the CSV.
KEY_REGIONS = [
    "Game Loop",
    "Load Data Modules",
    "Simulation Update",
    "MovableMan Update",
    "Actors Update",
    "Items Update",
    "Particles Update",
    "Post Update",
    "ActivityMan Update",
    "LuaMan Update",
    "Lua pcall",
    "Late Update Global Scripts",
    "Update Controllers",
    "Controller Update",
    "Threaded AI (master)",
    "Threaded AI (workers)",
    "UpdateAI",
    "Actor Update",
    "MOPixel Update",
    "MovableObject Update",
    "MOSprite Update",
    "MOSRotating Update",
    "MO Transfer and Deletion",
    "Scene Update",
    "AudioMan Update",
    "Audio 3D Effects",
    "Audio Engine Update",
    "MusicMan Update",
    "UInputMan Update",
    "FrameMan Update",
    "Draw Frame",
    "Write Profile Reports",
]
RAYCAST_PREFIX = "SceneMan Cast"
RAYCAST_KEY = "raycast_total"

REPORT_HEADER_RE = re.compile(
    r"^Regions:\s*(\d+),\s*frames:\s*(\d+),\s*percentage base:\s*(.*?)\s*\(([0-9.]+)\s*ms\)",
    re.MULTILINE,
)
FRAME_TIME_RE = re.compile(
    r"^Frame time:\s*avg\s*([0-9.]+)\s*ms,\s*p50\s*([0-9.]+)\s*ms,\s*p95\s*([0-9.]+)\s*ms,"
    r"\s*p99\s*([0-9.]+)\s*ms,\s*max\s*([0-9.]+)\s*ms",
    re.MULTILINE,
)

FATAL_PATTERNS = [
    re.compile(r"NET REPLAY FAILED"),
    re.compile(r"(?i)\bassertion failed\b"),
    re.compile(r"(?i)\bRTEAssert\b"),
    re.compile(r"(?i)\bsegmentation fault\b"),
    re.compile(r"(?i)\baccess violation\b"),
    re.compile(r"(?i)\bfatal error\b"),
    re.compile(r"(?i)\babort(?:ed|ing)?\b"),
]

# Game-written log files in the game working directory that are checked for new content after every run.
LOG_FILE_NAMES = ("LogConsole.txt", "LogLoading.txt")

# Error markers that mean the run cannot be trusted as a successful simulation, even if the process exited 0
# and produced a profile (for example an Activity that failed to start after Lua/module errors).
LOG_ERROR_PATTERNS = [
    re.compile(r"ERROR:"),
    re.compile(r"attempt to index"),
    re.compile(r"attempt to call"),
    re.compile(r"attempt to compare"),
    re.compile(r"attempt to perform"),
    re.compile(r"stack traceback"),
    re.compile(r"error loading module"),
    re.compile(r"loop or previous error loading module"),
    re.compile(r"was NOT started due to errors"),
    re.compile(r"was NOT started"),
    re.compile(r"(?i)\bAbort(?:ed|ing)?\b"),
    re.compile(r"(?i)assertion failed"),
    re.compile(r"(?i)RTEAssert"),
    re.compile(r"(?i)segmentation"),
    re.compile(r"(?i)access violation"),
    re.compile(r"(?i)unhandled exception"),
]


def process_cpu_seconds(process):
    """Best-effort per-process user+kernel CPU seconds using only the standard library.

    Copied from Tools/net_load_test.py. Call after `process.wait()` while the Popen handle is still open.
    """
    try:
        if os.name == "nt":
            handle = ctypes.c_void_p(int(process._handle))
            creation = ctypes.c_uint64()
            exit_time = ctypes.c_uint64()
            kernel = ctypes.c_uint64()
            user = ctypes.c_uint64()
            kernel32 = ctypes.windll.kernel32
            kernel32.GetProcessTimes.argtypes = [
                ctypes.c_void_p,
                ctypes.POINTER(ctypes.c_uint64),
                ctypes.POINTER(ctypes.c_uint64),
                ctypes.POINTER(ctypes.c_uint64),
                ctypes.POINTER(ctypes.c_uint64),
            ]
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


def kill_process_tree(process):
    """Terminates a process and its children, best-effort, using only the standard library."""
    if process.poll() is not None:
        return
    if os.name == "nt":
        try:
            subprocess.run(
                ["taskkill", "/PID", str(process.pid), "/T", "/F"],
                stdout=subprocess.DEVNULL,
                stderr=subprocess.DEVNULL,
                timeout=15,
                check=False,
            )
        except (OSError, subprocess.SubprocessError):
            pass
    else:
        try:
            os.killpg(os.getpgid(process.pid), signal.SIGKILL)
        except OSError:
            pass
    if process.poll() is None:
        try:
            process.kill()
        except OSError:
            pass

def write_benchmark_settings(source_path, dest_path):
    """Writes an isolated copy of Settings.ini with the benchmark overrides applied."""
    lines = []
    if source_path.is_file():
        lines = source_path.read_text(encoding="utf-8", errors="replace").splitlines()
    if not lines:
        lines = ["SettingsMan"]
    overrides = set(BENCHMARK_SETTINGS)
    lines = [line for line in lines if line.split("=")[0].strip() not in overrides]
    # The first line is the class name, which the settings have to come after.
    lines[1:1] = [f"\t{name} = {value}" for name, value in BENCHMARK_SETTINGS.items()]
    dest_path.write_text("\n".join(lines) + "\n", encoding="utf-8")


def snapshot_log_state(path):
    """Reads the full bytes of a game log file before a run, or None when it does not exist."""
    try:
        return path.read_bytes()
    except OSError:
        return None


def read_text_safe(path):
    """Reads a text file, returning an empty string when it is missing or unreadable."""
    try:
        return path.read_text(encoding="utf-8", errors="replace")
    except OSError:
        return ""


def read_new_log(path, before):
    """Returns only the text produced in `path` by the run that started at the `before` snapshot.

    The snapshot holds the previous file bytes (or None when the file did not exist). A missing or empty
    file yields an empty string. The game rewrites its logs each run, so the file only grew when the new
    content starts with the previous bytes: then the appended tail is returned. In every other case
    (shorter, longer rewrite, same-size change, missing or empty old file) the whole new content is read.
    """
    try:
        current = path.read_bytes()
    except OSError:
        return ""
    if not current:
        return ""
    if before and current.startswith(before):
        current = current[len(before):]
    return current.decode("utf-8", errors="replace")


def find_log_errors(text, limit=10):
    """Returns up to `limit` lines from combined output/logs that match an error marker."""
    matches = []
    seen = set()
    for raw_line in text.splitlines():
        line = " ".join(raw_line.split())
        if not line:
            continue
        if not any(pattern.search(line) for pattern in LOG_ERROR_PATTERNS):
            continue
        clipped = line if len(line) <= 300 else line[:300] + "..."
        if clipped in seen:
            continue
        seen.add(clipped)
        matches.append(clipped)
        if len(matches) >= limit:
            break
    return matches


def build_command(exe_path, seed, updates, activity, scene, windowed, profile_enabled, report_path, csv_path):
    """Builds the game command line for one benchmark run."""
    command = [str(exe_path)]
    if not windowed:
        command.append("-headless")
    command += [
        "-seed", str(seed),
        "-activity", ACTIVITY_TYPE, activity, scene,
        "-sim-updates", str(updates),
    ]
    if profile_enabled:
        command += ["-profile", "-profile-report", str(report_path), "-profile-csv", str(csv_path)]
    return command


def parse_profile_csv(path):
    """Parses the profiler CSV export into rows of typed values."""
    with path.open("r", encoding="utf-8", errors="replace", newline="") as handle:
        reader = csv.DictReader(handle)
        fieldnames = [name.strip() for name in reader.fieldnames] if reader.fieldnames else None
        if fieldnames != CSV_COLUMNS:
            raise ValueError(f"unexpected profile CSV header {reader.fieldnames!r}, expected {CSV_COLUMNS!r}")
        rows = []
        for line_number, raw in enumerate(reader, start=2):
            if not raw or not raw.get("path"):
                continue
            try:
                rows.append({
                    "path": raw["path"],
                    "calls": int(raw["calls"]),
                    "total_ns": int(raw["total_ns"]),
                    "self_ns": int(raw["self_ns"]),
                    "min_ns": int(raw["min_ns"]),
                    "max_ns": int(raw["max_ns"]),
                })
            except (TypeError, ValueError) as error:
                raise ValueError(f"malformed profile CSV row {line_number}: {error}") from error
    return rows


def parse_profile_report(path):
    """Parses the summary header and frame-time line from the profiler text report."""
    text = path.read_text(encoding="utf-8", errors="replace")
    header = REPORT_HEADER_RE.search(text)
    if header is None:
        raise ValueError("profile report is missing the 'Regions: ... frames: ...' header")
    info = {
        "regions": int(header.group(1)),
        "frames": int(header.group(2)),
        "percentage_base": header.group(3).strip(),
        "root_total_ms": float(header.group(4)),
        "frame_time_ms": None,
    }
    frame = FRAME_TIME_RE.search(text)
    if frame is not None:
        info["frame_time_ms"] = {
            "avg": float(frame.group(1)),
            "p50": float(frame.group(2)),
            "p95": float(frame.group(3)),
            "p99": float(frame.group(4)),
            "max": float(frame.group(5)),
        }
    return info


def region_name(path):
    """Returns the terminal region name of a profiler call path ('A > B > C' -> 'C')."""
    return path.rsplit(" > ", 1)[-1].strip()


def metric_from_rows(rows):
    """Aggregates one or more profiler nodes into a compact metric dictionary."""
    calls = sum(row["calls"] for row in rows)
    total_ns = sum(row["total_ns"] for row in rows)
    self_ns = sum(row["self_ns"] for row in rows)
    return {
        "calls": calls,
        "total_ns": total_ns,
        "self_ns": self_ns,
        "total_ms": round(total_ns / 1_000_000.0, 3),
        "self_ms": round(self_ns / 1_000_000.0, 3),
        "avg_us": round(self_ns / calls / 1000.0, 1) if calls else 0.0,
    }


def top_regions(rows, top_n, sort_key):
    """Returns the highest ranked profiler rows by total_ns or self_ns."""
    ordered = sorted(rows, key=lambda row: row[sort_key], reverse=True)[:top_n]
    return [
        {
            "path": row["path"],
            "calls": row["calls"],
            "total_ms": round(row["total_ns"] / 1_000_000.0, 3),
            "self_ms": round(row["self_ns"] / 1_000_000.0, 3),
        }
        for row in ordered
    ]


def summarize_profile(rows, report_info, top_n):
    """Builds the key metrics and top-region tables for one profiler capture."""
    by_name = {}
    for row in rows:
        by_name.setdefault(region_name(row["path"]), []).append(row)

    key_metrics = {}
    for name in KEY_REGIONS:
        if name in by_name:
            key_metrics[name] = metric_from_rows(by_name[name])

    raycast_rows = [row for name, matching in by_name.items() if name.startswith(RAYCAST_PREFIX) for row in matching]
    if raycast_rows:
        key_metrics[RAYCAST_KEY] = metric_from_rows(raycast_rows)

    sim_metric = key_metrics.get("Simulation Update")
    simulation_update_ms_per_call = None
    if sim_metric and sim_metric["calls"]:
        simulation_update_ms_per_call = round(sim_metric["total_ms"] / sim_metric["calls"], 4)

    summary = dict(report_info)
    summary.update({
        "key_metrics": key_metrics,
        "simulation_update_ms_per_call": simulation_update_ms_per_call,
        "top_regions_by_total": top_regions(rows, top_n, "total_ns"),
        "top_regions_by_self": top_regions(rows, top_n, "self_ns"),
    })
    return summary

def tail_text(path, limit=4000):
    """Returns the last `limit` characters of a text file, or an empty string when unreadable."""
    try:
        text = path.read_text(encoding="utf-8", errors="replace")
    except OSError:
        return ""
    return text[-limit:]


def find_fatal_markers(text):
    """Finds fatal error markers in combined game output; returns short excerpts."""
    markers = []
    for pattern in FATAL_PATTERNS:
        for match in pattern.finditer(text):
            start = max(0, match.start() - 40)
            end = min(len(text), match.end() + 80)
            excerpt = " ".join(text[start:end].split())
            if excerpt not in markers:
                markers.append(excerpt)
            if len(markers) >= 5:
                return markers
    return markers


def run_single(seed, updates, repeat, run_dir, exe_path, game_dir, settings_source, timeout, profile_enabled, windowed, top_n, activity, scene):
    """Runs one benchmark process, measures it and parses its profiler artifacts."""
    run_dir.mkdir(parents=True, exist_ok=True)
    settings_path = run_dir / "settings.ini"
    report_path = run_dir / "profile.txt"
    csv_path = run_dir / "profile.csv"
    log_path = run_dir / "output.log"

    result = {
        "seed": seed,
        "updates": updates,
        "repeat": repeat,
        "status": "failed",
        "exit_code": None,
        "timeout": False,
        "wall_seconds": 0.0,
        "cpu_seconds": None,
        "command": [],
        "profile": None,
        "profile_csv_found": False,
        "profile_report_found": False,
        "profile_files": {},
        "fatal_markers": [],
        "log_errors": [],
        "frames": None,
        "sim_calls": None,
        "failure_reasons": [],
        "error": None,
        "output_tail": "",
    }
    errors = []
    command = build_command(exe_path, seed, updates, activity, scene, windowed, profile_enabled, report_path, csv_path)
    result["command"] = command

    try:
        write_benchmark_settings(settings_source, settings_path)
    except OSError as error:
        result["error"] = f"could not write isolated settings: {error}"
        return result

    environment = {**os.environ, "CCCP_SETTINGSPATH": str(settings_path)}
    log_snapshots = {name: snapshot_log_state(game_dir / name) for name in LOG_FILE_NAMES}
    process = None
    timed_out = False
    start_time = time.perf_counter()
    try:
        with log_path.open("wb") as log_file:
            popen_kwargs = {
                "stdout": log_file,
                "stderr": subprocess.STDOUT,
                "env": environment,
                "cwd": str(game_dir),
            }
            if os.name != "nt":
                popen_kwargs["start_new_session"] = True
            process = subprocess.Popen(command, **popen_kwargs)
            try:
                process.wait(timeout=timeout)
            except subprocess.TimeoutExpired:
                timed_out = True
                kill_process_tree(process)
                try:
                    process.wait(timeout=10)
                except subprocess.TimeoutExpired:
                    pass
    except OSError as error:
        errors.append(f"failed to start process: {error}")
    wall_seconds = time.perf_counter() - start_time
    result["wall_seconds"] = round(wall_seconds, 4)

    if process is not None:
        result["exit_code"] = process.poll() if process.returncode is None else process.returncode
        cpu_seconds = process_cpu_seconds(process)
        if cpu_seconds is not None:
            result["cpu_seconds"] = round(cpu_seconds, 4)
        if timed_out:
            result["timeout"] = True
            errors.append(f"timed out after {timeout:g} s")
        elif result["exit_code"] not in (0, None):
            errors.append(f"exit code {result['exit_code']}")
        elif result["exit_code"] is None:
            errors.append("process did not report an exit code")

    new_log_text = "\n".join(
        content
        for name in LOG_FILE_NAMES
        for content in [read_new_log(game_dir / name, log_snapshots.get(name))]
        if content
    )
    scan_text = read_text_safe(log_path) + "\n" + new_log_text
    fatal_markers = find_fatal_markers(scan_text)
    result["fatal_markers"] = fatal_markers
    if fatal_markers:
        errors.append("fatal markers in output/logs")
    log_errors = find_log_errors(scan_text)
    result["log_errors"] = log_errors
    if log_errors:
        errors.append(f"log/script errors detected ({len(log_errors)} matched line(s))")

    if profile_enabled and process is not None:
        result["profile_csv_found"] = csv_path.is_file()
        result["profile_report_found"] = report_path.is_file()
        result["profile_files"] = {
            path.name: path.stat().st_size
            for path in sorted(run_dir.glob("profile*"))
            if path.is_file()
        }
        if not csv_path.is_file():
            errors.append(f"missing profile CSV {csv_path.name}")
        if not report_path.is_file():
            errors.append(f"missing profile report {report_path.name}")
        if csv_path.is_file() and report_path.is_file():
            try:
                rows = parse_profile_csv(csv_path)
                report_info = parse_profile_report(report_path)
                profile = summarize_profile(rows, report_info, top_n)
                result["profile"] = profile
                result["frames"] = profile["frames"]
                sim_metric = profile["key_metrics"].get("Simulation Update")
                result["sim_calls"] = sim_metric["calls"] if sim_metric else 0
                if result["frames"] < updates:
                    errors.append(
                        f"insufficient simulation evidence: profiler frames={result['frames']} < updates={updates}"
                    )
                if result["sim_calls"] < updates:
                    errors.append(
                        f"insufficient simulation evidence: Simulation Update calls={result['sim_calls']} < updates={updates}"
                    )
            except (OSError, ValueError, csv.Error) as error:
                errors.append(f"profile parse error: {error}")

    result["failure_reasons"] = list(errors)
    if errors:
        result["status"] = "timeout" if timed_out else "failed"
        result["error"] = "; ".join(errors)
        result["output_tail"] = tail_text(log_path, 2000)
    else:
        result["status"] = "ok"
    return result

def parse_int_list(parser, text, name):
    """Parses a comma- or whitespace-separated integer list, preserving order and removing duplicates."""
    values = []
    for token in re.split(r"[,\s]+", text.strip()):
        if not token:
            continue
        try:
            value = int(token)
        except ValueError:
            parser.error(f"{name} must be comma-separated integers (got {text!r})")
        if value not in values:
            values.append(value)
    if not values:
        parser.error(f"{name} must contain at least one integer")
    return values


def round_or_none(value, digits=4):
    return None if value is None else round(value, digits)


def stats_summary(values):
    """Returns median/min/max/count for a list of numbers, or Nones when empty."""
    if not values:
        return {"count": 0, "median": None, "min": None, "max": None}
    return {
        "count": len(values),
        "median": round_or_none(statistics.median(values), 4),
        "min": round_or_none(min(values), 4),
        "max": round_or_none(max(values), 4),
    }


def aggregate_key_metrics(ok_runs):
    """Takes per-region medians across successful runs of one (seed, updates) group."""
    names = list(KEY_REGIONS) + [RAYCAST_KEY]
    for run in ok_runs:
        profile = run.get("profile")
        if profile:
            for name in profile["key_metrics"]:
                if name not in names:
                    names.append(name)
    aggregates = {}
    for name in names:
        metrics = [run["profile"]["key_metrics"][name] for run in ok_runs if run.get("profile") and name in run["profile"]["key_metrics"]]
        if not metrics:
            continue
        aggregates[name] = {
            "runs": len(metrics),
            "calls_median": round_or_none(statistics.median([m["calls"] for m in metrics]), 2),
            "total_ms_median": round_or_none(statistics.median([m["total_ms"] for m in metrics]), 3),
            "self_ms_median": round_or_none(statistics.median([m["self_ms"] for m in metrics]), 3),
            "avg_us_median": round_or_none(statistics.median([m["avg_us"] for m in metrics]), 1),
        }
    return aggregates


def aggregate_top_regions(ok_runs, top_n, list_key, sort_key):
    """Aggregates each run's top-region list by path (median over runs where present)."""
    collected = {}
    for run in ok_runs:
        profile = run.get("profile")
        if not profile:
            continue
        for item in profile.get(list_key, []):
            entry = collected.setdefault(item["path"], {"total_ms": [], "self_ms": [], "calls": []})
            entry["total_ms"].append(item["total_ms"])
            entry["self_ms"].append(item["self_ms"])
            entry["calls"].append(item["calls"])
    ordered = sorted(collected.items(), key=lambda pair: statistics.median(pair[1][sort_key]), reverse=True)[:top_n]
    return [
        {
            "path": path,
            "runs": len(entry["calls"]),
            "calls_median": round_or_none(statistics.median(entry["calls"]), 2),
            "total_ms_median": round_or_none(statistics.median(entry["total_ms"]), 3),
            "self_ms_median": round_or_none(statistics.median(entry["self_ms"]), 3),
        }
        for path, entry in ordered
    ]


def aggregate_results(results, top_n):
    """Groups run results by (seed, updates) and computes medians/min/max."""
    grouped = {}
    order = []
    for result in results:
        key = (result["seed"], result["updates"])
        if key not in grouped:
            grouped[key] = []
            order.append(key)
        grouped[key].append(result)

    aggregates = []
    for seed, updates in order:
        runs = grouped[(seed, updates)]
        ok_runs = [run for run in runs if run["status"] == "ok"]
        sim_ms = [
            run["profile"]["simulation_update_ms_per_call"]
            for run in ok_runs
            if run.get("profile") and run["profile"].get("simulation_update_ms_per_call") is not None
        ]
        aggregates.append({
            "seed": seed,
            "updates": updates,
            "runs": len(runs),
            "ok": len(ok_runs),
            "failed": len(runs) - len(ok_runs),
            "wall_seconds": stats_summary([run["wall_seconds"] for run in ok_runs]),
            "cpu_seconds": stats_summary([run["cpu_seconds"] for run in ok_runs if run.get("cpu_seconds") is not None]),
            "simulation_update_ms_per_call": round_or_none(statistics.median(sim_ms), 4) if sim_ms else None,
            "key_metrics": aggregate_key_metrics(ok_runs),
            "top_regions_by_total": aggregate_top_regions(ok_runs, top_n, "top_regions_by_total", "total_ms"),
            "top_regions_by_self": aggregate_top_regions(ok_runs, top_n, "top_regions_by_self", "self_ms"),
        })
    return aggregates


def compute_incremental(aggregates):
    """Derives approximate marginal wall cost per simulation update from update-count deltas per seed."""
    by_seed = {}
    for aggregate in aggregates:
        if aggregate["ok"] > 0:
            by_seed.setdefault(aggregate["seed"], []).append(aggregate)
    rows = []
    for seed, seed_aggregates in by_seed.items():
        ordered = sorted(seed_aggregates, key=lambda aggregate: aggregate["updates"])
        if len(ordered) < 2:
            continue
        base = ordered[0]
        base_wall = base["wall_seconds"]["median"]
        if base_wall is None:
            continue
        for aggregate in ordered[1:]:
            wall = aggregate["wall_seconds"]["median"]
            if wall is None or aggregate["updates"] <= base["updates"]:
                continue
            per_update = (wall - base_wall) / (aggregate["updates"] - base["updates"])
            rows.append({
                "seed": seed,
                "base_updates": base["updates"],
                "updates": aggregate["updates"],
                "wall_seconds_per_update": round(per_update, 6),
                "simulation_update_ms_per_call": aggregate["simulation_update_ms_per_call"],
                "note": "approximate marginal wall cost from update-count delta; process startup/module load cancels but noise remains",
            })
    return rows

def fmt(value, digits=2):
    if value is None:
        return "-"
    if isinstance(value, int):
        return str(value)
    return f"{value:.{digits}f}"


def print_run_line(result):
    """Prints a single run result line (plus failure excerpt when relevant)."""
    label = f"[seed {result['seed']} | updates {result['updates']} | run {result['repeat']}]"
    if result["status"] == "ok":
        extra = ""
        profile = result.get("profile")
        if profile:
            extra = f" frames={profile['frames']} sim_update={fmt(profile['simulation_update_ms_per_call'], 4)}ms/update"
        print(f"{label} OK wall={result['wall_seconds']:.2f}s cpu={fmt(result['cpu_seconds'])}s exit={result['exit_code']}{extra}", flush=True)
        return
    print(
        f"{label} {result['status'].upper()} wall={result['wall_seconds']:.2f}s cpu={fmt(result['cpu_seconds'])}s "
        f"exit={result['exit_code']} error={result['error']}",
        flush=True,
    )
    if result.get("output_tail"):
        excerpt = result["output_tail"].strip()
        print("  --- output tail ---")
        for line in excerpt.splitlines()[-12:]:
            print(f"  | {line}")
        print("  --- end output tail ---")
    if result.get("log_errors"):
        print("  --- matched error lines ---")
        for line in result["log_errors"]:
            print(f"  | {line}")
        print("  --- end matched error lines ---")


def print_report(results, aggregates, incremental, top_n, overall_ok):
    """Prints the human-readable summary tables."""
    failed = [result for result in results if result["status"] != "ok"]
    print(f"\nRuns: {len(results) - len(failed)} of {len(results)} ok")

    print("\nSummary per (seed, updates):")
    print(f"  {'seed':>5} {'updates':>8} {'ok/total':>9} {'wall_med_s':>10} {'wall_min_s':>10} {'wall_max_s':>10} {'cpu_med_s':>10} {'sim_ms_per_update':>18}")
    for aggregate in aggregates:
        wall = aggregate["wall_seconds"]
        cpu = aggregate["cpu_seconds"]
        print(
            f"  {aggregate['seed']:>5} {aggregate['updates']:>8} "
            f"{str(aggregate['ok']) + '/' + str(aggregate['runs']):>9} "
            f"{fmt(wall['median'], 3):>10} {fmt(wall['min'], 3):>10} {fmt(wall['max'], 3):>10} "
            f"{fmt(cpu['median'], 3):>10} {fmt(aggregate['simulation_update_ms_per_call'], 4):>18}"
        )

    for aggregate in aggregates:
        print(f"\n=== seed {aggregate['seed']} | updates {aggregate['updates']} (ok {aggregate['ok']}/{aggregate['runs']}) ===")
        if aggregate["key_metrics"]:
            print("Key regions (median across ok runs):")
            for name, metric in aggregate["key_metrics"].items():
                print(
                    f"  {name}: calls={fmt(metric['calls_median'])} "
                    f"total_ms={fmt(metric['total_ms_median'], 3)} "
                    f"self_ms={fmt(metric['self_ms_median'], 3)} "
                    f"avg_us={fmt(metric['avg_us_median'], 1)}"
                )
        else:
            print("Key regions: not available")
        if aggregate["top_regions_by_total"]:
            print(f"Top {top_n} regions by total time (median across ok runs):")
            for rank, item in enumerate(aggregate["top_regions_by_total"], start=1):
                print(
                    f"  {rank:>2}. total_ms={fmt(item['total_ms_median'], 3):>10} "
                    f"self_ms={fmt(item['self_ms_median'], 3):>10} calls={fmt(item['calls_median']):>10} "
                    f"runs={item['runs']} {item['path']}"
                )
            print(f"Top {top_n} regions by self time (median across ok runs):")
            for rank, item in enumerate(aggregate["top_regions_by_self"], start=1):
                print(
                    f"  {rank:>2}. self_ms={fmt(item['self_ms_median'], 3):>10} "
                    f"total_ms={fmt(item['total_ms_median'], 3):>10} calls={fmt(item['calls_median']):>10} "
                    f"runs={item['runs']} {item['path']}"
                )

    if incremental:
        print("\nApproximate incremental cost (wall delta between update counts, excludes startup/module load):")
        for row in incremental:
            print(
                f"  seed {row['seed']}: {row['base_updates']} -> {row['updates']} updates: "
                f"{row['wall_seconds_per_update']:.6f} s/update "
                f"(profile Simulation Update {fmt(row['simulation_update_ms_per_call'], 4)} ms/call)"
            )
        print("  Note: the profile Simulation Update ms/call is the steadier per-update estimate; wall deltas include noise.")
    else:
        print("\nIncremental cost: pass at least two --updates values (e.g. --updates 1,3000) to compare.")

    if failed:
        print("\nFailed runs:")
        for result in failed:
            print(f"  seed {result['seed']} updates {result['updates']} run {result['repeat']}: {result['status']} ({result['error']})")
    print(f"\nRESULT: {'PASS' if overall_ok else 'FAIL'}")

def main(argv=None):
    parser = argparse.ArgumentParser(
        description=__doc__,
        formatter_class=argparse.RawDescriptionHelpFormatter,
    )
    parser.add_argument("--exe", default="Cortex Command.exe", help="game executable, relative to --game-dir unless absolute (default: %(default)s)")
    parser.add_argument("--game-dir", default=".", help="game working directory containing Data/, Userdata/ and the exe (default: current directory)")
    parser.add_argument("--updates", default=DEFAULT_UPDATES, help="simulation updates per run; single int or comma-separated list for incremental comparison (default: %(default)s)")
    parser.add_argument("--seeds", default=DEFAULT_SEEDS, help="comma- or space-separated RNG seeds (default: %(default)s)")
    parser.add_argument("--repeats", type=int, default=1, help="repeats per (seed, updates) (default: %(default)s)")
    parser.add_argument("--activity", default=DEFAULT_ACTIVITY, help="GAScripted Activity preset name (default: %(default)s)")
    parser.add_argument("--scene", default=DEFAULT_SCENE, help="Scene preset name (default: %(default)s)")
    parser.add_argument("--timeout", type=float, default=600.0, help="per-run timeout in seconds; process tree is killed on timeout (default: %(default)s)")
    profile_group = parser.add_mutually_exclusive_group()
    profile_group.add_argument("--profile", dest="profile", action="store_true", default=True, help="enable profiler report/CSV capture (default)")
    profile_group.add_argument("--no-profile", dest="profile", action="store_false", help="disable profiler capture; then only the exit code and output/log error scan are checked (no frames/Simulation Update evidence)")
    parser.add_argument("--windowed", action="store_true", help="run windowed (omit -headless); real-time pacing affects wall time, headless is the default")
    parser.add_argument("--settings", type=Path, help="source Settings.ini to copy for every run (default: <game-dir>/Userdata/Settings.ini, or a minimal SettingsMan header if missing)")
    parser.add_argument("--top", type=int, default=15, help="number of top profiler regions to report by total and self time (default: %(default)s)")
    parser.add_argument("--json-out", type=Path, help="write structured results JSON to this path")
    parser.add_argument("--keep-temp", action="store_true", help="keep per-run temp dirs (settings, profile outputs, logs) and print the path")
    parser.add_argument("--dry-run", action="store_true", help="print planned commands/settings paths without launching the game")
    options = parser.parse_args(argv)

    updates_list = parse_int_list(parser, options.updates, "--updates")
    if any(updates <= 0 for updates in updates_list):
        parser.error("--updates values must be positive integers")
    seeds = parse_int_list(parser, options.seeds, "--seeds")
    if options.repeats < 1:
        parser.error("--repeats must be >= 1")
    if options.timeout <= 0:
        parser.error("--timeout must be > 0")
    if options.top < 1:
        parser.error("--top must be >= 1")
    if not options.activity or not options.scene:
        parser.error("--activity and --scene must be non-empty")

    game_dir = Path(options.game_dir).resolve()
    if not game_dir.is_dir():
        print(f"FAILED: game directory not found: {game_dir}", file=sys.stderr)
        return 1

    exe_path = Path(options.exe)
    if not exe_path.is_absolute():
        exe_path = game_dir / exe_path
    exe_path = exe_path.resolve()

    if options.settings is not None:
        settings_source = options.settings.resolve()
        if not settings_source.is_file():
            print(f"FAILED: --settings file not found: {settings_source}", file=sys.stderr)
            return 1
    else:
        settings_source = game_dir / "Userdata" / "Settings.ini"

    if not exe_path.is_file():
        message = f"executable not found: {exe_path}"
        if options.dry_run:
            print(f"Warning (dry run): {message}", file=sys.stderr)
        else:
            print(f"FAILED: {message}", file=sys.stderr)
            return 1

    mode = "windowed" if options.windowed else "headless"
    print(
        f"Endless War stress benchmark: activity={options.activity!r} scene={options.scene!r} type={ACTIVITY_TYPE} "
        f"mode={mode} profile={'on' if options.profile else 'off'}",
        flush=True,
    )
    print(f"Executable: {exe_path}")
    print(f"Game dir: {game_dir}")
    print(f"Updates: {updates_list} | Seeds: {seeds} | Repeats: {options.repeats} | Timeout: {options.timeout:g}s")
    print(f"Settings source: {settings_source} ({'found' if settings_source.is_file() else 'missing; minimal SettingsMan header will be used'})")
    print(f"Settings overrides: {BENCHMARK_SETTINGS}")

    if options.dry_run:
        print("\nDry run: no processes will be launched.")
        planned = 0
        for seed in seeds:
            for updates in updates_list:
                for repeat in range(1, options.repeats + 1):
                    run_label = f"<temp>/seed{seed}-updates{updates}-run{repeat}"
                    command = build_command(
                        exe_path, seed, updates, options.activity, options.scene, options.windowed, options.profile,
                        f"{run_label}/profile.txt", f"{run_label}/profile.csv",
                    )
                    print(f"[seed {seed} | updates {updates} | run {repeat}] cwd={game_dir}")
                    print(f"  CCCP_SETTINGSPATH={run_label}/settings.ini")
                    print(f"  {subprocess.list2cmdline(command)}")
                    planned += 1
        print(f"\nDry run planned {planned} run(s); no game process launched.")
        return 0

    temp_root = Path(tempfile.mkdtemp(prefix="cccp-endlesswar-"))
    results = []
    try:
        for seed in seeds:
            for updates in updates_list:
                for repeat in range(1, options.repeats + 1):
                    run_dir = temp_root / f"seed{seed}-updates{updates}-run{repeat}"
                    result = run_single(
                        seed, updates, repeat, run_dir, exe_path, game_dir, settings_source,
                        options.timeout, options.profile, options.windowed, options.top, options.activity, options.scene,
                    )
                    results.append(result)
                    print_run_line(result)
    finally:
        if options.keep_temp:
            print(f"Kept temp artifacts in: {temp_root}")
        else:
            shutil.rmtree(temp_root, ignore_errors=True)

    aggregates = aggregate_results(results, options.top)
    incremental = compute_incremental(aggregates)
    overall_ok = all(result["status"] == "ok" for result in results)
    print_report(results, aggregates, incremental, options.top, overall_ok)

    if options.json_out:
        summary = {
            "tool": "Tools/endlesswar_stress.py",
            "version": TOOL_VERSION,
            "generated_utc": datetime.now(timezone.utc).isoformat(timespec="seconds"),
            "platform": platform.platform(),
            "python": sys.version.split()[0],
            "cpu_count": os.cpu_count(),
            "parameters": {
                "exe": str(exe_path),
                "game_dir": str(game_dir),
                "activity_type": ACTIVITY_TYPE,
                "activity": options.activity,
                "scene": options.scene,
                "updates": updates_list,
                "seeds": seeds,
                "repeats": options.repeats,
                "timeout_seconds": options.timeout,
                "profile": options.profile,
                "windowed": options.windowed,
                "top": options.top,
                "settings_source": str(settings_source),
                "settings_source_exists": settings_source.is_file(),
                "benchmark_settings": dict(BENCHMARK_SETTINGS),
                "note": "headless runs use fixed 60 Hz sim steps without frame pacing; windowed runs are real-time paced",
            },
            "runs": results,
            "aggregates": aggregates,
            "incremental": incremental,
            "ok": overall_ok,
        }
        try:
            options.json_out.parent.mkdir(parents=True, exist_ok=True)
            options.json_out.write_text(json.dumps(summary, indent=2) + "\n", encoding="utf-8")
            print(f"\nJSON written to: {options.json_out}")
        except OSError as error:
            print(f"FAILED: could not write JSON output {options.json_out}: {error}", file=sys.stderr)
            return 1

    return 0 if overall_ok else 1


if __name__ == "__main__":
    sys.exit(main())
