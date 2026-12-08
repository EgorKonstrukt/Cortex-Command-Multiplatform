#!/usr/bin/env python3
"""Runs the AI Battle activity repeatedly for two AI variants and compares the results.

The game directory must contain the executable, fmod.dll and a Data folder. Each variant is a
directory tree that mirrors Data-relative paths, for example:

    variants/classic/Data/Base.rte/AI/NativeHumanAI.lua
    variants/modified/Data/Base.rte/AI/NativeHumanAI.lua

The script swaps those files in before each run, launches a headless AI Battle and parses the
AIBATTLE_RESULT line that the patched AIBattle activity prints at the end of a battle.
"""

import argparse
import os
import re
import shutil
import statistics
import subprocess
import sys
import time
from collections import Counter, defaultdict
from pathlib import Path

RESULT_PATTERN = re.compile(
    r"AIBATTLE_RESULT winner=(-?\d+) teamsLeft=(\d+) updates=(\d+) deaths=([\d:,-]+)"
)


def collect_variant_files(variant_dir: Path) -> list[Path]:
    files = [path for path in variant_dir.rglob("*") if path.is_file()]
    if not files:
        raise SystemExit(f"No files found in variant directory {variant_dir}")
    return files


def apply_variant(game_dir: Path, variant_dir: Path) -> None:
    for source in collect_variant_files(variant_dir):
        relative = source.relative_to(variant_dir)
        target = game_dir / relative
        target.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(source, target)


def run_battle(game_dir: Path, exe: Path, seed: int, activity: str, scene: str, scale: float, timeout: int) -> dict | None:
    log_path = game_dir / "LogConsole.txt"
    log_path.unlink(missing_ok=True)

    env = os.environ.copy()
    env["CCCP_AI_BATTLE_REPORT"] = "1"
    if scale != 1.0:
        env["CCCP_AI_BATTLE_SCALE"] = str(scale)

    command = [
        str(exe),
        "-headless",
        "-seed", str(seed),
        "-activity", "GAScripted", activity, scene,
        "-sim-updates", "200000",
        "-quit-when-over",
    ]
    started = time.time()
    result = subprocess.run(command, cwd=game_dir, env=env, timeout=timeout, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    elapsed = time.time() - started
    if result.returncode != 0:
        print(f"  seed {seed}: exit code {result.returncode}", file=sys.stderr)
    if not log_path.exists():
        return None

    match = None
    for line in log_path.read_text(errors="replace").splitlines():
        found = RESULT_PATTERN.search(line)
        if found:
            match = found
    if not match:
        return None

    deaths = {}
    for entry in match.group(4).split(","):
        team, count = entry.split(":")
        deaths[int(team)] = int(count)
    return {
        "winner": int(match.group(1)),
        "teams_left": int(match.group(2)),
        "updates": int(match.group(3)),
        "deaths": deaths,
        "total_deaths": sum(deaths.values()),
        "wall_seconds": elapsed,
    }


def summarize(name: str, results: list[dict]) -> None:
    if not results:
        print(f"{name}: no results")
        return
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


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--game-dir", required=True, type=Path, help="Directory with the executable and Data")
    parser.add_argument("--variants-dir", required=True, type=Path, help="Directory containing one subdirectory per variant")
    parser.add_argument("--variants", default="classic,modified", help="Comma separated variant names, in run order")
    parser.add_argument("--seeds", default="1-10", help="Seed list, for example 1-10 or 1,3,5")
    parser.add_argument("--activity", default="AI Battle")
    parser.add_argument("--scene", default="Grasslands")
    parser.add_argument("--scale", type=float, default=1.0, help="CCCP_AI_BATTLE_SCALE value")
    parser.add_argument("--timeout", type=int, default=600, help="Per-run timeout in seconds")
    parser.add_argument("--warmup", action="store_true", help="Do one discarded run per variant before the measured seeds")
    args = parser.parse_args()

    game_dir = args.game_dir.resolve()
    variants_dir = args.variants_dir.resolve()
    exe = game_dir / "Cortex Command.exe"
    if not exe.exists():
        raise SystemExit(f"Executable not found: {exe}")

    seeds = []
    for part in args.seeds.split(","):
        if "-" in part:
            first, last = part.split("-")
            seeds.extend(range(int(first), int(last) + 1))
        else:
            seeds.append(int(part))

    variants = [name.strip() for name in args.variants.split(",") if name.strip()]
    for name in variants:
        if not (variants_dir / name).is_dir():
            raise SystemExit(f"Variant directory not found: {variants_dir / name}")

    results = {name: [] for name in variants}

    if args.warmup:
        for name in variants:
            print(f"Warmup {name}...")
            apply_variant(game_dir, variants_dir / name)
            run_battle(game_dir, exe, seeds[0], args.activity, args.scene, args.scale, args.timeout)

    for seed in seeds:
        for name in variants:
            apply_variant(game_dir, variants_dir / name)
            print(f"Run seed={seed} variant={name}...")
            result = run_battle(game_dir, exe, seed, args.activity, args.scene, args.scale, args.timeout)
            if result:
                results[name].append(result)
                print(f"  winner={result['winner']} teamsLeft={result['teams_left']} updates={result['updates']} deaths={result['total_deaths']} ({result['wall_seconds']:.1f}s)")
            else:
                print("  no result")

    print()
    for name in variants:
        summarize(name, results[name])

    if len(variants) == 2 and results[variants[0]] and results[variants[1]]:
        first, second = variants
        updates_delta = statistics.mean(r["updates"] for r in results[second]) - statistics.mean(r["updates"] for r in results[first])
        deaths_delta = statistics.mean(r["total_deaths"] for r in results[second]) - statistics.mean(r["total_deaths"] for r in results[first])
        print()
        print(f"{second} vs {first}: mean updates delta={updates_delta:+.0f}, mean total deaths delta={deaths_delta:+.1f}")

    return 0


if __name__ == "__main__":
    raise SystemExit(main())
