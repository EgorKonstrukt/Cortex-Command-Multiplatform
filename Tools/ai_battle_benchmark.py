#!/usr/bin/env python3
"""Runs the AI Battle activity repeatedly for two AI variants and compares the results.

The game directory must contain the executable and a Data folder. Each variant is a
directory tree that mirrors Data-relative paths, for example:

    variants/classic/Data/Base.rte/AI/NativeHumanAI.lua
    variants/modified/Data/Base.rte/AI/NativeHumanAI.lua

The script swaps those files in before each run, launches a headless AI Battle and parses the
AIBATTLE_RESULT line that the patched AIBattle activity prints at the end of a battle, plus any
AIBATTLE_STATS key=value lines.

Safety and determinism:
- The original game files that any variant would overwrite are snapshotted just before the
  first variant is applied, restored before every variant switch, and restored again in a
  finally block (on success, error, timeout or KeyboardInterrupt), so game Data is never left
  modified by the benchmark.
- Every run gets an isolated Settings.ini copy via CCCP_SETTINGSPATH with
  ForceImmediatePathingRequestCompletion=1 and DisableCrashDialogs=1, matching the
  determinism-test settings so pathing completion is deterministic and crash dialogs cannot
  hang a run. The game's own Userdata/Settings.ini is never modified.
- Each run captures stdout/stderr and the content produced by the run in LogConsole.txt/LogLoading.txt
  into a per-run directory (the appended tail when the log only grew, otherwise the whole rewritten file,
  since the game rewrites its logs each run), scans them for Lua/script error markers (ERROR:, attempt to index,
  stack traceback, error loading module, was NOT started, ...), marks the run failed on any
  match, and kills the process tree and records a failure on timeout.
- Failures are reported per variant/seed and make the script exit nonzero. Per-run settings and
  logs live in a temp directory that is removed at the end unless --keep-temp is passed.
"""

import argparse
import os
import re
import shutil
import signal
import statistics
import subprocess
import sys
import tempfile
import time
from collections import Counter, defaultdict
from pathlib import Path

RESULT_PATTERN = re.compile(
    r"AIBATTLE_RESULT winner=(-?\d+) teamsLeft=(\d+) updates=(\d+) deaths=([\d:,-]+)"
)
STATS_PATTERN = re.compile(r"AIBATTLE_STATS\s+(.*)")

# Settings forced into each run's isolated Settings.ini copy (same rationale as Tools/determinism_test.py).
SETTINGS_OVERRIDES = {
    "ForceImmediatePathingRequestCompletion": "1",
    "DisableCrashDialogs": "1",
}

# Game-written log files in the game working directory that are checked for new content after every run.
LOG_FILE_NAMES = ("LogConsole.txt", "LogLoading.txt")

# Error markers that mean the run cannot be trusted as a successful battle, even if the process exited 0.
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


def parse_seeds(text: str) -> list[int]:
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


def collect_variant_files(variant_dir: Path) -> list[Path]:
    files = [path for path in variant_dir.rglob("*") if path.is_file()]
    if not files:
        raise SystemExit(f"No files found in variant directory {variant_dir}")
    return files


def collect_backup_paths(variant_dirs) -> list[Path]:
    """Returns every Data-relative path written by any variant, sorted and de-duplicated."""
    paths = set()
    for variant_dir in variant_dirs:
        for source in collect_variant_files(variant_dir):
            paths.add(source.relative_to(variant_dir))
    return sorted(paths)


def snapshot_data_files(game_dir: Path, relative_paths: list[Path], backup_dir: Path) -> list[tuple[Path, bool]]:
    """Backs up the game's current files for every path a variant may overwrite.

    Returns one (relative_path, existed) entry per path so restore puts back exactly what was there.
    """
    entries = []
    for relative in relative_paths:
        target = game_dir / relative
        if target.is_file():
            backup_path = backup_dir / relative
            backup_path.parent.mkdir(parents=True, exist_ok=True)
            shutil.copy2(target, backup_path)
            entries.append((relative, True))
        else:
            entries.append((relative, False))
    return entries


def restore_data_files(game_dir: Path, backup_dir: Path, entries: list[tuple[Path, bool]]) -> list[str]:
    """Restores the snapshotted game files; returns any restore error messages."""
    errors = []
    for relative, existed in entries:
        target = game_dir / relative
        try:
            if existed:
                backup_path = backup_dir / relative
                target.parent.mkdir(parents=True, exist_ok=True)
                shutil.copy2(backup_path, target)
            elif target.is_file() or target.is_symlink():
                target.unlink()
        except OSError as error:
            errors.append(f"could not restore {target}: {error}")
    return errors


def apply_variant(game_dir: Path, variant_dir: Path) -> None:
    for source in collect_variant_files(variant_dir):
        relative = source.relative_to(variant_dir)
        target = game_dir / relative
        target.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(source, target)


def write_run_settings(source_path: Path, dest_path: Path) -> None:
    """Writes an isolated copy of Settings.ini with the benchmark overrides applied."""
    lines = []
    if source_path.is_file():
        try:
            lines = source_path.read_text(encoding="utf-8", errors="replace").splitlines()
        except OSError:
            lines = []
    if not lines or not lines[0].strip():
        lines = ["SettingsMan"]
    overrides = set(SETTINGS_OVERRIDES)
    lines = [line for line in lines if line.split("=")[0].strip() not in overrides]
    # The first line is the class name, which the settings have to come after.
    lines[1:1] = [f"\t{name} = {value}" for name, value in SETTINGS_OVERRIDES.items()]
    dest_path.write_text("\n".join(lines) + "\n", encoding="utf-8")


def snapshot_log_state(path: Path):
    """Reads the full bytes of a game log file before a run, or None when it does not exist."""
    try:
        return path.read_bytes()
    except OSError:
        return None


def read_text_safe(path: Path) -> str:
    """Reads a text file, returning an empty string when it is missing or unreadable."""
    try:
        return path.read_text(encoding="utf-8", errors="replace")
    except OSError:
        return ""


def read_new_log(path: Path, before) -> str:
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


def scan_log_errors(text: str, limit: int = 10) -> list[str]:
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


def parse_stats(text: str) -> dict:
    """Parses AIBATTLE_STATS key=value pairs from log/output text (last value wins per key)."""
    stats = {}
    for line in text.splitlines():
        found = STATS_PATTERN.search(line)
        if not found:
            continue
        for token in found.group(1).split():
            if "=" not in token:
                continue
            key, _, value_text = token.partition("=")
            key = key.strip()
            if not key:
                continue
            value = value_text.strip()
            try:
                stats[key] = int(value)
            except ValueError:
                try:
                    stats[key] = float(value)
                except ValueError:
                    stats[key] = value
    return stats


def kill_process_tree(process) -> None:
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


def format_stats(stats: dict) -> str:
    if not stats:
        return ""
    return " stats=" + ", ".join(f"{key}={value}" for key, value in sorted(stats.items()))


def print_failure_log_errors(outcome: dict) -> None:
    for line in outcome.get("log_errors", [])[:8]:
        print(f"    | {line}")


def run_battle(game_dir: Path, exe: Path, seed: int, activity: str, scene: str, scale: float, timeout: int, run_dir: Path, settings_source: Path) -> dict:
    """Runs one headless AI Battle, saving per-run settings/logs and scanning for errors and timeouts."""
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
        "stats": {},
        "run_dir": str(run_dir),
    }
    errors = outcome["errors"]
    try:
        write_run_settings(settings_source, settings_path)
    except OSError as error:
        errors.append(f"could not write isolated settings: {error}")
        return outcome

    environment = os.environ.copy()
    environment["CCCP_AI_BATTLE_REPORT"] = "1"
    environment["CCCP_SETTINGSPATH"] = str(settings_path)
    if scale != 1.0:
        environment["CCCP_AI_BATTLE_SCALE"] = str(scale)

    command = [
        str(exe),
        "-headless",
        "-seed", str(seed),
        "-activity", "GAScripted", activity, scene,
        "-sim-updates", "200000",
        "-quit-when-over",
    ]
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

    stats = parse_stats(combined_text)
    outcome["stats"] = stats

    match = None
    for line in combined_text.splitlines():
        found = RESULT_PATTERN.search(line)
        if found:
            match = found
    if not match:
        errors.append("no AIBATTLE_RESULT line found")
        return outcome

    try:
        deaths = {}
        for entry in match.group(4).split(","):
            team, count = entry.split(":")
            deaths[int(team)] = int(count)
    except ValueError as error:
        errors.append(f"malformed AIBATTLE_RESULT deaths field: {error}")
        return outcome

    result = {
        "seed": seed,
        "winner": int(match.group(1)),
        "teams_left": int(match.group(2)),
        "updates": int(match.group(3)),
        "deaths": deaths,
        "total_deaths": sum(deaths.values()),
        "wall_seconds": elapsed,
        "stats": stats,
    }
    outcome["result"] = result
    outcome["ok"] = not errors
    return outcome


def summarize(name: str, results: list[dict], failures: list[dict]) -> None:
    if not results:
        print(f"{name}: no results")
    else:
        winners = Counter(result["winner"] for result in results)
        draws = sum(1 for result in results if result["teams_left"] == 0)
        updates = [result["updates"] for result in results]
        total_deaths = [result["total_deaths"] for result in results]
        deaths_by_team = defaultdict(list)
        for result in results:
            for team, count in result["deaths"].items():
                deaths_by_team[team].append(count)

        print(f"{name}: runs={len(results)} draws={draws}")
        print(f"  winners: {dict(sorted(winners.items()))}")
        print(f"  updates: mean={statistics.mean(updates):.0f} median={statistics.median(updates):.0f}")
        print(f"  total deaths: mean={statistics.mean(total_deaths):.1f}")
        team_text = ", ".join(f"{team}:{statistics.mean(values):.1f}" for team, values in sorted(deaths_by_team.items()))
        print(f"  deaths per team: {team_text}")

        stat_keys = sorted({key for result in results for key in result.get("stats", {})})
        for key in stat_keys:
            entries = [(result.get("seed"), result["stats"][key]) for result in results if key in result.get("stats", {})]
            numeric = [value for _, value in entries if isinstance(value, (int, float))]
            per_seed = ", ".join(f"{seed}:{value}" for seed, value in entries)
            if numeric:
                print(
                    f"  stats {key}: total={sum(numeric)} mean={statistics.mean(numeric):.1f} "
                    f"min={min(numeric)} max={max(numeric)} per_seed={{{per_seed}}}"
                )
            else:
                print(f"  stats {key}: per_seed={{{per_seed}}}")
    if failures:
        print(f"{name}: failures={len(failures)}")


def main() -> int:
    parser = argparse.ArgumentParser(
        description=__doc__,
        formatter_class=argparse.RawDescriptionHelpFormatter,
    )
    parser.add_argument("--game-dir", required=True, type=Path, help="Directory with the executable and Data")
    parser.add_argument("--variants-dir", required=True, type=Path, help="Directory containing one subdirectory per variant")
    parser.add_argument("--variants", default="classic,modified", help="Comma separated variant names, in run order")
    parser.add_argument("--seeds", default="1-10", help="Seed list, for example 1-10 or 1,3,5")
    parser.add_argument("--activity", default="AI Battle")
    parser.add_argument("--scene", default="Grasslands")
    parser.add_argument("--scale", type=float, default=1.0, help="CCCP_AI_BATTLE_SCALE value")
    parser.add_argument("--timeout", type=int, default=600, help="Per-run timeout in seconds")
    parser.add_argument("--warmup", action="store_true", help="Do one discarded run per variant before the measured seeds")
    parser.add_argument("--keep-temp", action="store_true", help="Keep per-run settings, logs and the Data backup directory, and print its path")
    args = parser.parse_args()

    if args.timeout <= 0:
        parser.error("--timeout must be > 0")

    game_dir = args.game_dir.resolve()
    variants_dir = args.variants_dir.resolve()
    if not game_dir.is_dir():
        raise SystemExit(f"Game directory not found: {game_dir}")
    exe = game_dir / "Cortex Command.exe"
    if not exe.exists():
        raise SystemExit(f"Executable not found: {exe}")

    seeds = parse_seeds(args.seeds)
    variants = [name.strip() for name in args.variants.split(",") if name.strip()]
    if not variants:
        raise SystemExit("No variants given")
    for name in variants:
        if not (variants_dir / name).is_dir():
            raise SystemExit(f"Variant directory not found: {variants_dir / name}")

    variant_dirs = {name: variants_dir / name for name in variants}
    backup_paths = collect_backup_paths(variant_dirs.values())
    settings_source = game_dir / "Userdata" / "Settings.ini"

    results = {name: [] for name in variants}
    failures = {name: [] for name in variants}
    temp_root = Path(tempfile.mkdtemp(prefix="cccp-aibattle-"))
    backup_dir = temp_root / "data-backup"
    entries = None
    restore_errors = []
    interrupted = False
    aborted_error = None

    def restore_and_apply(name):
        errors = restore_data_files(game_dir, backup_dir, entries)
        if errors:
            restore_errors.extend(errors)
            raise RuntimeError("; ".join(errors))
        apply_variant(game_dir, variant_dirs[name])

    try:
        entries = snapshot_data_files(game_dir, backup_paths, backup_dir)
        if args.warmup:
            for name in variants:
                print(f"Warmup {name}...")
                restore_and_apply(name)
                run_dir = temp_root / f"warmup-{name}-seed{seeds[0]}"
                outcome = run_battle(game_dir, exe, seeds[0], args.activity, args.scene, args.scale, args.timeout, run_dir, settings_source)
                if outcome["ok"]:
                    print(f"  ok ({outcome['wall_seconds']:.1f}s)")
                else:
                    failures[name].append({"seed": seeds[0], "warmup": True, "errors": outcome["errors"], "log_errors": outcome["log_errors"]})
                    print(f"  FAILED: {'; '.join(outcome['errors'])}")
                    print_failure_log_errors(outcome)

        for seed in seeds:
            for name in variants:
                restore_and_apply(name)
                print(f"Run seed={seed} variant={name}...")
                run_dir = temp_root / f"seed{seed}-{name}"
                outcome = run_battle(game_dir, exe, seed, args.activity, args.scene, args.scale, args.timeout, run_dir, settings_source)
                if outcome["ok"]:
                    result = outcome["result"]
                    results[name].append(result)
                    print(
                        f"  winner={result['winner']} teamsLeft={result['teams_left']} "
                        f"updates={result['updates']} deaths={result['total_deaths']} "
                        f"({result['wall_seconds']:.1f}s){format_stats(result.get('stats', {}))}"
                    )
                else:
                    failures[name].append({"seed": seed, "warmup": False, "errors": outcome["errors"], "log_errors": outcome["log_errors"]})
                    print(f"  FAILED: {'; '.join(outcome['errors'])}")
                    print_failure_log_errors(outcome)
    except KeyboardInterrupt:
        interrupted = True
        print("\nInterrupted; restoring Data files...", file=sys.stderr)
    except Exception as error:
        aborted_error = f"{type(error).__name__}: {error}"
        print(f"\nERROR: benchmark aborted: {aborted_error}", file=sys.stderr)
    finally:
        if entries is not None:
            final_restore_errors = restore_data_files(game_dir, backup_dir, entries)
            if final_restore_errors:
                restore_errors.extend(final_restore_errors)
                for message in final_restore_errors:
                    print(f"WARNING: {message}", file=sys.stderr)
        if args.keep_temp:
            print(f"Kept temp artifacts in: {temp_root}")
        else:
            shutil.rmtree(temp_root, ignore_errors=True)

    print()
    for name in variants:
        summarize(name, results[name], failures[name])

    failed_runs = [(name, failure) for name in variants for failure in failures[name]]
    if failed_runs:
        print("\nFailed runs:")
        for name, failure in failed_runs:
            label = "warmup" if failure.get("warmup") else f"seed {failure['seed']}"
            print(f"  {name} {label}: {'; '.join(failure['errors'])}")
            for line in failure.get("log_errors", [])[:5]:
                print(f"    | {line}")

    if len(variants) == 2 and results[variants[0]] and results[variants[1]]:
        first, second = variants
        updates_delta = statistics.mean(r["updates"] for r in results[second]) - statistics.mean(r["updates"] for r in results[first])
        deaths_delta = statistics.mean(r["total_deaths"] for r in results[second]) - statistics.mean(r["total_deaths"] for r in results[first])
        print()
        print(f"{second} vs {first}: mean updates delta={updates_delta:+.0f}, mean total deaths delta={deaths_delta:+.1f}")

    if restore_errors:
        print(f"\nData restore errors: {len(restore_errors)}", file=sys.stderr)
        for message in restore_errors:
            print(f"  {message}", file=sys.stderr)
        return 1
    if interrupted:
        return 130
    if aborted_error:
        return 1
    if failed_runs:
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
