#!/usr/bin/env python3
"""Runs the headless Path Bench activity and reports actor route completion ticks.

The game directory must contain the executable and a Data folder with the new
Path Bench activity preset (GAScripted) and the Path Bench Arena scene. Each
run is launched with an isolated Settings.ini copy via CCCP_SETTINGSPATH and
CCCP_PATHBENCH_* environment variables, using -headless -cout -quit-when-over
and -sim-updates <max_ticks + 600>. The tool parses the PATHBENCH_RESULT line
printed by Data/Base.rte/Activities/PathBench.lua from captured stdout and from
the per-run tail of LogConsole.txt/LogLoading.txt.

Default benchmark behaviour:
- Two runs per (route, seed); ForceImmediatePathingRequestCompletion=1 and
  DisableCrashDialogs=1 are injected into each isolated settings copy.
- With ForceImmediatePathingRequestCompletion=1, runs for the same route/seed
  must report identical ticks by default (--require-identical); mismatch is a
  determinism failure.
- A run fails on timeout, nonzero exit, missing PATHBENCH_RESULT, any scanned
  Lua/script/engine error line, or a result status other than arrived.
- Optional --baseline compares per-route median ticks with a previously saved
  JSON report; lower ticks are improved.

The original Userdata/Settings.ini is never modified. Temp artifacts live in a
per-invocation temp directory and are removed unless --keep-temp is passed.
"""

import argparse
import json
import os
import re
import shutil
import signal
import statistics
import subprocess
import sys
import tempfile
import time
from collections import Counter
from pathlib import Path

ALL_ROUTES = ("long", "floors", "breach")

RESULT_PATTERN = re.compile(
    r"PATHBENCH_RESULT\s+route=(?P<route>\S+)\s+actor=(?P<actor>.+?)\s+"
    r"ticks=(?P<ticks>\d+)\s+sim_ms=(?P<sim_ms>\d+)\s+status=(?P<status>\S+)\s+"
    r"start=(?P<sx>-?[\d.]+),(?P<sy>-?[\d.]+)\s+"
    r"goal=(?P<gx>-?[\d.]+),(?P<gy>-?[\d.]+)\s+"
    r"end=(?P<ex>-?[\d.]+),(?P<ey>-?[\d.]+)\s+"
    r"dist=(?P<dist>-?[\d.]+)\s+path_nodes=(?P<path_nodes>-?\d+)\s+"
    r"wait_ticks=(?P<wait_ticks>\d+)"
)

# Settings forced into each run's isolated Settings.ini copy (same rationale as Tools/determinism_test.py).
SETTINGS_OVERRIDES = {
    "ForceImmediatePathingRequestCompletion": "1",
    "DisableCrashDialogs": "1",
}

# Game-written log files in the game working directory that are checked for new content after every run.
LOG_FILE_NAMES = ("LogConsole.txt", "LogLoading.txt")

# Error markers that mean the run cannot be trusted as a successful benchmark run.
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


def parse_seeds(text):
    """Parses a seed list like '1-10' or '1,3,5' into integers."""
    seeds = []
    for part in text.split(","):
        part = part.strip()
        if not part:
            continue
        if "-" in part:
            first_text, _, last_text = part.partition("-")
            try:
                first, last = int(first_text), int(last_text)
            except ValueError:
                raise SystemExit(f"Invalid seed range: {part!r}")
            if last < first:
                raise SystemExit(f"Invalid seed range: {part!r}")
            seeds.extend(range(first, last + 1))
        else:
            try:
                seeds.append(int(part))
            except ValueError:
                raise SystemExit(f"Invalid seed: {part!r}")
    if not seeds:
        raise SystemExit("No seeds given")
    return seeds


def parse_routes(text):
    routes = []
    for part in text.split(","):
        name = part.strip()
        if not name:
            continue
        if name not in ALL_ROUTES:
            raise SystemExit(f"Unknown route {name!r}; valid routes: {', '.join(ALL_ROUTES)}")
        if name not in routes:
            routes.append(name)
    if not routes:
        raise SystemExit("No routes given")
    return routes


def parse_setting_tokens(groups):
    settings = {}
    for group in groups or []:
        for token in group:
            if "=" not in token:
                raise SystemExit(f"Invalid --settings value (expected KEY=VALUE): {token!r}")
            key, value = token.split("=", 1)
            key = key.strip()
            if not key:
                raise SystemExit(f"Invalid --settings value (empty key): {token!r}")
            settings[key] = value.strip()
    return settings


def write_run_settings(source_path, dest_path, overrides):
    """Writes an isolated copy of Settings.ini with the benchmark overrides applied."""
    lines = []
    if source_path.is_file():
        try:
            lines = source_path.read_text(encoding="utf-8", errors="replace").splitlines()
        except OSError:
            lines = []
    if not lines or not lines[0].strip():
        lines = ["SettingsMan"]
    override_keys = set(overrides)
    lines = [line for line in lines if line.split("=", 1)[0].strip() not in override_keys]
    # The first line is the class name, which the settings have to come after.
    lines[1:1] = [f"\t{name} = {value}" for name, value in overrides.items()]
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
    """Returns only the text produced in `path` by the run that started at the `before` snapshot."""
    try:
        current = path.read_bytes()
    except OSError:
        return ""
    if not current:
        return ""
    if before and current.startswith(before):
        current = current[len(before):]
    return current.decode("utf-8", errors="replace")


def scan_log_errors(text, limit=10):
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


def parse_result(text):
    """Returns the last parsed PATHBENCH_RESULT dict in text, or None."""
    result = None
    for line in text.splitlines():
        match = RESULT_PATTERN.search(line)
        if not match:
            continue
        values = match.groupdict()
        result = {
            "route": values["route"],
            "actor": values["actor"].strip(),
            "ticks": int(values["ticks"]),
            "sim_ms": int(values["sim_ms"]),
            "status": values["status"],
            "start": [float(values["sx"]), float(values["sy"])],
            "goal": [float(values["gx"]), float(values["gy"])],
            "end": [float(values["ex"]), float(values["ey"])],
            "dist": float(values["dist"]),
            "path_nodes": int(values["path_nodes"]),
            "wait_ticks": int(values["wait_ticks"]),
        }
    return result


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


def run_pathbench(game_dir, exe, route, seed, max_ticks, timeout, run_dir, settings_source, overrides, verbose=False):
    """Runs one headless Path Bench instance and returns an outcome dict."""
    run_dir.mkdir(parents=True, exist_ok=True)
    settings_path = run_dir / "Settings.ini"
    output_path = run_dir / "output.log"
    outcome = {
        "ok": False,
        "result": None,
        "errors": [],
        "log_errors": [],
        "exit_code": None,
        "timed_out": False,
        "wall_seconds": 0.0,
        "run_dir": str(run_dir),
        "command": None,
    }
    errors = outcome["errors"]
    try:
        write_run_settings(settings_source, settings_path, overrides)
    except OSError as error:
        errors.append(f"could not write isolated settings: {error}")
        return outcome

    environment = os.environ.copy()
    environment["CCCP_SETTINGSPATH"] = str(settings_path)
    environment["CCCP_PATHBENCH_ROUTE"] = route
    environment["CCCP_PATHBENCH_MAX_TICKS"] = str(max_ticks)
    environment["CCCP_PATHBENCH_SEED"] = str(seed)
    environment["CCCP_PATHBENCH_REPORT"] = "1"

    command = [
        str(exe),
        "-headless",
        "-cout",
        "-seed", str(seed),
        "-activity", "GAScripted", "Path Bench", "Path Bench Arena",
        "-sim-updates", str(max_ticks + 600),
        "-quit-when-over",
    ]
    outcome["command"] = command
    if verbose:
        print(f"    command: {' '.join(command)}")
        print(f"    settings: {settings_path}")
        print(f"    env: CCCP_PATHBENCH_ROUTE={route} CCCP_PATHBENCH_MAX_TICKS={max_ticks} CCCP_PATHBENCH_SEED={seed}")

    log_snapshots = {name: snapshot_log_state(game_dir / name) for name in LOG_FILE_NAMES}
    process = None
    timed_out = False
    started = time.perf_counter()
    try:
        with output_path.open("wb") as output_file:
            popen_kwargs = {
                "stdout": output_file,
                "stderr": subprocess.STDOUT,
                "cwd": str(game_dir),
                "env": environment,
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
            except BaseException:
                kill_process_tree(process)
                raise
    except OSError as error:
        errors.append(f"failed to start process: {error}")
    elapsed = time.perf_counter() - started
    outcome["wall_seconds"] = elapsed

    if process is not None:
        outcome["exit_code"] = process.poll() if process.returncode is None else process.returncode
        if timed_out:
            outcome["timed_out"] = True
            errors.append(f"timed out after {timeout:g} s")
        elif outcome["exit_code"] not in (0, None):
            errors.append(f"exit code {outcome['exit_code']}")
        elif outcome["exit_code"] is None:
            errors.append("process did not report an exit code")

    output_text = read_text_safe(output_path)
    new_log_texts = []
    for name in LOG_FILE_NAMES:
        content = read_new_log(game_dir / name, log_snapshots.get(name))
        if content:
            new_log_texts.append(content)
            try:
                (run_dir / name).write_text(content, encoding="utf-8")
            except OSError:
                pass
    combined_text = "\n".join([output_text, *new_log_texts])

    log_errors = scan_log_errors(combined_text)
    outcome["log_errors"] = log_errors
    if log_errors:
        errors.append(f"{len(log_errors)} log/script error line(s) detected")

    result = parse_result(combined_text)
    if result is None:
        errors.append("no PATHBENCH_RESULT line found")
    else:
        outcome["result"] = result
        if result["route"] != route:
            errors.append(f"result route {result['route']!r} does not match requested route {route!r}")
        if result["status"] != "arrived":
            errors.append(f"result status {result['status']}")

    outcome["ok"] = not errors
    return outcome


def baseline_ticks_for_route(baseline, route):
    if not isinstance(baseline, dict):
        return None
    routes = baseline.get("routes")
    candidates = []
    if isinstance(routes, dict):
        candidates.append(routes.get(route))
    candidates.append(baseline.get(route))
    for entry in candidates:
        if isinstance(entry, (int, float)) and not isinstance(entry, bool):
            return float(entry)
        if isinstance(entry, dict):
            summary = entry.get("summary")
            if isinstance(summary, dict):
                value = summary.get("median_ticks")
                if isinstance(value, (int, float)) and not isinstance(value, bool):
                    return float(value)
            value = entry.get("median_ticks")
            if isinstance(value, (int, float)) and not isinstance(value, bool):
                return float(value)
    return None


def format_number(value):
    if isinstance(value, float):
        if value.is_integer():
            return str(int(value))
        return f"{value:.1f}"
    return str(value)


def print_failure_log_errors(outcome):
    for line in outcome.get("log_errors", [])[:8]:
        print(f"    | {line}")


def main():
    parser = argparse.ArgumentParser(
        description=__doc__,
        formatter_class=argparse.RawDescriptionHelpFormatter,
    )
    default_game_dir = Path(__file__).resolve().parent.parent
    parser.add_argument("--game-dir", type=Path, default=default_game_dir, help="Directory with the executable and Data (default: repository root)")
    parser.add_argument("--exe", default="Cortex Command.exe", help="Executable path (absolute, or relative to --game-dir)")
    parser.add_argument("--routes", default="long,floors,breach", help="Comma separated routes: long,floors,breach")
    parser.add_argument("--seeds", default="1", help="Seed list, for example 1 or 1,3,5 or 1-3")
    parser.add_argument("--runs", type=int, default=2, help="Runs per (route, seed), default 2")
    parser.add_argument("--max-ticks", type=int, default=7200, help="CCCP_PATHBENCH_MAX_TICKS value, default 7200")
    parser.add_argument("--timeout", type=int, default=180, help="Per-process timeout in seconds, default 180")
    parser.add_argument("--settings", action="append", nargs="+", metavar="KEY=VALUE", help="Settings.ini overrides for isolated run copies (repeatable; defaults: ForceImmediatePathingRequestCompletion=1 DisableCrashDialogs=1)")
    parser.add_argument("--baseline", type=Path, help="Baseline JSON report to compare per-route median ticks against")
    parser.add_argument("--save", type=Path, help="Write the JSON report to this path")
    identical_group = parser.add_mutually_exclusive_group()
    identical_group.add_argument("--require-identical", dest="require_identical", action="store_true", default=True, help="Require identical ticks across runs when ForceImmediatePathingRequestCompletion=1 (default)")
    identical_group.add_argument("--no-require-identical", dest="require_identical", action="store_false", help="Do not require identical ticks across runs")
    parser.add_argument("--warmup", action="store_true", help="Do one discarded warmup run per route before measured runs")
    parser.add_argument("--keep-temp", action="store_true", help="Keep per-run settings, logs and output files and print their path")
    parser.add_argument("--verbose", action="store_true", help="Print commands, environment and per-run details")
    parser.add_argument("--list", action="store_true", help="List routes and exit")
    parser.add_argument("--dry-run", action="store_true", help="Print planned run commands/settings and exit without launching the game")
    args = parser.parse_args()

    if args.list:
        print("Routes:")
        for name in ALL_ROUTES:
            print(f"  {name}")
        return 0

    if args.runs < 1:
        parser.error("--runs must be >= 1")
    if args.max_ticks < 1:
        parser.error("--max-ticks must be >= 1")
    if args.timeout <= 0:
        parser.error("--timeout must be > 0")

    routes = parse_routes(args.routes)
    seeds = parse_seeds(args.seeds)
    user_overrides = parse_setting_tokens(args.settings)
    overrides = dict(SETTINGS_OVERRIDES)
    overrides.update(user_overrides)

    game_dir = args.game_dir.resolve()
    exe = Path(args.exe)
    if not exe.is_absolute():
        exe = game_dir / exe
    exe = exe.resolve()

    baseline = None
    if args.baseline is not None:
        try:
            with args.baseline.open("r", encoding="utf-8") as baseline_file:
                baseline = json.load(baseline_file)
        except (OSError, json.JSONDecodeError) as error:
            raise SystemExit(f"Could not read baseline {args.baseline}: {error}")
        if not isinstance(baseline, dict):
            raise SystemExit(f"Baseline is not a JSON object: {args.baseline}")

    if args.dry_run:
        print("Dry run: no game process will be started")
        print(f"game_dir={game_dir}")
        print(f"exe={exe}")
        print("settings=" + ", ".join(f"{key}={value}" for key, value in overrides.items()))
        for seed in seeds:
            for route in routes:
                for run_index in range(1, args.runs + 1):
                    command = [
                        str(exe), "-headless", "-cout", "-seed", str(seed),
                        "-activity", "GAScripted", "Path Bench", "Path Bench Arena",
                        "-sim-updates", str(args.max_ticks + 600), "-quit-when-over",
                    ]
                    print(
                        f"route={route} seed={seed} run={run_index}: {' '.join(command)} "
                        f"[CCCP_PATHBENCH_ROUTE={route} CCCP_PATHBENCH_MAX_TICKS={args.max_ticks} CCCP_PATHBENCH_SEED={seed} CCCP_PATHBENCH_REPORT=1]"
                    )
        return 0

    if not game_dir.is_dir():
        raise SystemExit(f"Game directory not found: {game_dir}")
    if not exe.is_file():
        raise SystemExit(f"Executable not found: {exe}")

    settings_source = game_dir / "Userdata" / "Settings.ini"
    temp_root = Path(tempfile.mkdtemp(prefix="cccp-pathbench-"))
    route_entries = {route: [] for route in routes}
    failures = []
    interrupted = False
    exit_code_override = 0

    def record_failure(route, seed, run_index, outcome, warmup=False, determinism=False, errors=None, log_errors=None):
        failure = {
            "route": route,
            "seed": seed,
            "run": run_index,
            "warmup": warmup,
            "determinism": determinism,
            "errors": list(errors if errors is not None else outcome.get("errors", [])),
            "log_errors": list(log_errors if log_errors is not None else outcome.get("log_errors", [])),
        }
        failures.append(failure)
        return failure

    try:
        if args.warmup:
            warmup_seed = seeds[0]
            for route in routes:
                print(f"Warmup route={route} seed={warmup_seed}...")
                run_dir = temp_root / f"warmup-{route}-seed{warmup_seed}"
                outcome = run_pathbench(game_dir, exe, route, warmup_seed, args.max_ticks, args.timeout, run_dir, settings_source, overrides, args.verbose)
                if outcome["ok"]:
                    result = outcome["result"]
                    print(f"  ok ticks={result['ticks']} status={result['status']} ({outcome['wall_seconds']:.1f}s)")
                else:
                    print(f"  FAILED: {'; '.join(outcome['errors'])}")
                    print_failure_log_errors(outcome)
                    record_failure(route, warmup_seed, 0, outcome, warmup=True)

        for seed in seeds:
            for route in routes:
                for run_index in range(1, args.runs + 1):
                    print(f"Run route={route} seed={seed} run={run_index}/{args.runs}...")
                    run_dir = temp_root / f"{route}-seed{seed}-run{run_index}"
                    outcome = run_pathbench(game_dir, exe, route, seed, args.max_ticks, args.timeout, run_dir, settings_source, overrides, args.verbose)
                    entry = {
                        "route": route,
                        "seed": seed,
                        "run": run_index,
                        "ok": outcome["ok"],
                        "errors": list(outcome["errors"]),
                        "log_errors": list(outcome["log_errors"]),
                        "wall_seconds": outcome["wall_seconds"],
                        "result": outcome["result"],
                        "run_dir": outcome["run_dir"],
                    }
                    route_entries[route].append(entry)
                    result = outcome["result"]
                    if result is not None:
                        print(
                            f"  ticks={result['ticks']} sim_ms={result['sim_ms']} status={result['status']} "
                            f"path_nodes={result['path_nodes']} wait_ticks={result['wait_ticks']} "
                            f"dist={result['dist']:.1f} ({outcome['wall_seconds']:.1f}s)"
                        )
                    if outcome["ok"]:
                        print(
                            f"  result: {result['ticks']} ticks, {result['ticks'] / 60.0:.2f}s sim, "
                            f"start={result['start'][0]:.1f},{result['start'][1]:.1f} "
                            f"goal={result['goal'][0]:.1f},{result['goal'][1]:.1f} "
                            f"end={result['end'][0]:.1f},{result['end'][1]:.1f}"
                        )
                    else:
                        print(f"  FAILED: {'; '.join(outcome['errors'])}")
                        print_failure_log_errors(outcome)
                        record_failure(route, seed, run_index, outcome)
    except KeyboardInterrupt:
        interrupted = True
        print("\nInterrupted.", file=sys.stderr)
    finally:
        if args.keep_temp:
            print(f"Kept temp artifacts in: {temp_root}")
        else:
            shutil.rmtree(temp_root, ignore_errors=True)

    if interrupted:
        return 130

    effective_immediate = overrides.get("ForceImmediatePathingRequestCompletion", "1").strip() == "1"
    determinism_required = bool(args.require_identical and effective_immediate)
    if args.require_identical and not effective_immediate and not args.dry_run:
        print("Note: --require-identical skipped because ForceImmediatePathingRequestCompletion is not 1")
    mismatches = []
    if determinism_required:
        for route in routes:
            for seed in seeds:
                results = [
                    entry["result"]
                    for entry in route_entries[route]
                    if entry["seed"] == seed and entry["ok"] and entry["result"] is not None
                ]
                if len(results) < 2:
                    continue
                ticks = [result["ticks"] for result in results]
                statuses = [result["status"] for result in results]
                if len(set(ticks)) > 1 or len(set(statuses)) > 1:
                    mismatch = {"route": route, "seed": seed, "ticks": ticks, "statuses": statuses}
                    mismatches.append(mismatch)
                    failures.append({
                        "route": route,
                        "seed": seed,
                        "run": 0,
                        "warmup": False,
                        "determinism": True,
                        "errors": [f"determinism mismatch: ticks={ticks} statuses={statuses}"],
                        "log_errors": [],
                    })
                    print(f"WARNING: determinism mismatch route={route} seed={seed} ticks={ticks} statuses={statuses}")

    # Build per-route summary data and print it.
    route_summaries = {}
    print()
    for route in routes:
        entries = route_entries[route]
        parsed_results = [entry["result"] for entry in entries if entry["result"] is not None]
        passed = sum(1 for entry in entries if entry["ok"])
        print(f"{route}: runs={len(entries)} passed={passed} failed={len(entries) - passed}")
        for seed in seeds:
            seed_entries = [entry for entry in entries if entry["seed"] == seed]
            if not seed_entries:
                continue
            run_parts = []
            seed_results = []
            for entry in seed_entries:
                result = entry["result"]
                if result is not None:
                    run_parts.append(f"run{entry['run']} ticks={result['ticks']} status={result['status']}")
                    seed_results.append(result)
                else:
                    run_parts.append(f"run{entry['run']} FAILED")
            print(f"  seed={seed}: " + "; ".join(run_parts))
            if seed_results:
                ticks = [result["ticks"] for result in seed_results]
                median_ticks = statistics.median(ticks)
                statuses = ",".join(result["status"] for result in seed_results)
                path_nodes = ",".join(str(result["path_nodes"]) for result in seed_results)
                wait_ticks = ",".join(str(result["wait_ticks"]) for result in seed_results)
                print(
                    f"    ticks median={format_number(median_ticks)} min={min(ticks)} max={max(ticks)} "
                    f"sim_s={median_ticks / 60.0:.2f} status={statuses} "
                    f"path_nodes={path_nodes} wait_ticks={wait_ticks}"
                )

        route_summary = {
            "runs": len(entries),
            "passed": passed,
            "ticks": [result["ticks"] for result in parsed_results],
            "statuses": [result["status"] for result in parsed_results],
            "path_nodes": [result["path_nodes"] for result in parsed_results],
            "wait_ticks": [result["wait_ticks"] for result in parsed_results],
            "ok": bool(entries) and all(entry["ok"] for entry in entries),
        }
        if parsed_results:
            ticks = route_summary["ticks"]
            median_ticks = statistics.median(ticks)
            route_summary.update({
                "median_ticks": median_ticks,
                "min_ticks": min(ticks),
                "max_ticks": max(ticks),
                "mean_ticks": statistics.mean(ticks),
                "median_sim_seconds": median_ticks / 60.0,
            })
            status_counts = Counter(result["status"] for result in parsed_results)
            print(
                f"  summary: ticks median={format_number(median_ticks)} min={min(ticks)} max={max(ticks)} "
                f"mean={route_summary['mean_ticks']:.1f} sim_s={median_ticks / 60.0:.2f} "
                f"statuses={dict(status_counts)}"
            )
            print(
                f"    path_nodes={route_summary['path_nodes']} wait_ticks={route_summary['wait_ticks']}"
            )
            if baseline is not None:
                base_ticks = baseline_ticks_for_route(baseline, route)
                if base_ticks is not None:
                    delta = median_ticks - base_ticks
                    percent = (delta / base_ticks * 100.0) if base_ticks != 0 else 0.0
                    verdict = "improved" if delta < 0 else ("regressed" if delta > 0 else "same")
                    print(
                        f"    baseline: median={format_number(base_ticks)} delta={delta:+.1f} "
                        f"({percent:+.1f}%) {verdict}"
                    )
                    route_summary["baseline"] = {
                        "median_ticks": base_ticks,
                        "delta_ticks": delta,
                        "delta_percent": percent,
                        "verdict": verdict,
                    }
                else:
                    print("    baseline: no entry for route")
        else:
            print("  summary: no parsed results")
            if baseline is not None:
                print("    baseline: no entry for route")

        seeds_report = {}
        for seed in seeds:
            seed_entries = [entry for entry in entries if entry["seed"] == seed]
            seed_parsed = [entry["result"] for entry in seed_entries if entry["result"] is not None]
            seed_ticks = [result["ticks"] for result in seed_parsed]
            seed_report = {
                "runs": [
                    {
                        "run": entry["run"],
                        "ok": entry["ok"],
                        "errors": entry["errors"],
                        "log_errors": entry["log_errors"],
                        "wall_seconds": entry["wall_seconds"],
                        "result": entry["result"],
                    }
                    for entry in seed_entries
                ],
                "ticks": seed_ticks,
                "ok": bool(seed_entries) and all(entry["ok"] for entry in seed_entries),
            }
            if seed_ticks:
                seed_median = statistics.median(seed_ticks)
                seed_report.update({
                    "median_ticks": seed_median,
                    "min_ticks": min(seed_ticks),
                    "max_ticks": max(seed_ticks),
                    "median_sim_seconds": seed_median / 60.0,
                })
            seeds_report[str(seed)] = seed_report
        route_summaries[route] = {"seeds": seeds_report, "summary": route_summary}

    if args.save is not None:
        report = {
            "schema": "pathbench-v1",
            "generated_at": time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime()),
            "settings": overrides,
            "max_ticks": args.max_ticks,
            "seeds": seeds,
            "runs_per_seed": args.runs,
            "routes": route_summaries,
            "failures": failures,
            "determinism": {
                "require_identical": bool(args.require_identical),
                "effective": determinism_required,
                "ok": not mismatches,
                "mismatches": mismatches,
            },
        }
        try:
            args.save.parent.mkdir(parents=True, exist_ok=True)
            args.save.write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")
            print(f"Saved report: {args.save}")
        except OSError as error:
            print(f"ERROR: could not write report {args.save}: {error}", file=sys.stderr)
            exit_code_override = 1

    if failures:
        print("\nFailed runs:")
        for failure in failures:
            if failure.get("warmup"):
                label = "warmup"
            elif failure.get("determinism"):
                label = "determinism"
            else:
                label = f"seed {failure.get('seed')} run {failure.get('run')}"
            print(f"  {failure.get('route')} {label}: {'; '.join(failure.get('errors', []))}")
            for line in failure.get("log_errors", [])[:5]:
                print(f"    | {line}")

    if exit_code_override:
        print(f"FAIL: {len(failures)} failure(s); report write failed")
        return exit_code_override
    if failures:
        print(f"FAIL: {len(failures)} failure(s), {len(mismatches)} determinism mismatch(es)")
        return 1
    total_runs = sum(len(route_entries[route]) for route in routes)
    deterministic_note = " and identical ticks" if determinism_required else ""
    print(f"PASS: {total_runs} run(s) across {len(routes)} route(s) arrived with no errors{deterministic_note}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
