#!/usr/bin/env python3
"""Runs head-to-head AI duels between Framabot and the native AI and compares them.

During each run, only one team uses Framabot (selected through CCCP_FRAMABOT_TEAMS), the other
team uses the native AI. Every seed is played twice with the sides swapped, so map and tech bias
cancel out in the aggregate.

The game directory must contain the executable and a Data folder with the AI Duel activity (two
identical teams, both running AIBattle) and the Framabot mod installed in Mods/.
"""

import argparse
import os
import re
import statistics
import subprocess
import sys
import time
from collections import defaultdict
from pathlib import Path

RESULT_PATTERN = re.compile(
    r"AIBATTLE_RESULT winner=(-?\d+) teamsLeft=(\d+) updates=(\d+) deaths=([\d:,-]+) alive=([\d:,-]+)"
)


def parse_counts(text: str) -> dict[int, int]:
    counts = {}
    for entry in text.split(","):
        team, value = entry.split(":")
        counts[int(team)] = int(value)
    return counts


def run_duel(game_dir: Path, exe: Path, seed: int, framabot_team: int, activity: str, scene: str, timeout: int) -> dict | None:
    log_path = game_dir / "LogConsole.txt"
    log_path.unlink(missing_ok=True)

    env = os.environ.copy()
    env["CCCP_AI_BATTLE_REPORT"] = "1"
    env["CCCP_FRAMABOT_TEAMS"] = str(framabot_team)

    command = [
        str(exe),
        "-headless",
        "-seed", str(seed),
        "-activity", "GAScripted", activity, scene,
        "-sim-updates", "200000",
        "-quit-when-over",
    ]
    started = time.time()
    subprocess.run(command, cwd=game_dir, env=env, timeout=timeout, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    if not log_path.exists():
        return None

    match = None
    for line in log_path.read_text(errors="replace").splitlines():
        found = RESULT_PATTERN.search(line)
        if found:
            match = found
    if not match:
        return None

    native_team = 1 - framabot_team
    return {
        "seed": seed,
        "framabot_team": framabot_team,
        "native_team": native_team,
        "winner": int(match.group(1)),
        "teams_left": int(match.group(2)),
        "updates": int(match.group(3)),
        "deaths": parse_counts(match.group(4)),
        "alive": parse_counts(match.group(5)),
        "wall_seconds": time.time() - started,
    }


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--game-dir", required=True, type=Path)
    parser.add_argument("--seeds", default="1-12", help="Seed list, for example 1-12 or 1,3,5")
    parser.add_argument("--team-a", type=int, default=0, help="First team used for the duel")
    parser.add_argument("--team-b", type=int, default=1, help="Second team used for the duel")
    parser.add_argument("--activity", default="AI Duel")
    parser.add_argument("--scene", default="Grasslands")
    parser.add_argument("--timeout", type=int, default=600)
    args = parser.parse_args()

    game_dir = args.game_dir.resolve()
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

    results = []
    for seed in seeds:
        for framabot_team in (args.team_a, args.team_b):
            print(f"seed={seed} framabot team={framabot_team}...")
            result = run_duel(game_dir, exe, seed, framabot_team, args.activity, args.scene, args.timeout)
            if result:
                results.append(result)
                side = "win" if result["winner"] == framabot_team else "loss"
                print(f"  {side}: winner={result['winner']} updates={result['updates']} "
                      f"framabot alive={result['alive'][framabot_team]} deaths={result['deaths'][framabot_team]} | "
                      f"native alive={result['alive'][result['native_team']]} deaths={result['deaths'][result['native_team']]}")
            else:
                print("  no result")

    if not results:
        return 1

    framabot_wins = sum(1 for r in results if r["winner"] == r["framabot_team"])
    native_wins = sum(1 for r in results if r["winner"] == r["native_team"])
    draws = len(results) - framabot_wins - native_wins
    framabot_alive = [r["alive"][r["framabot_team"]] for r in results]
    native_alive = [r["alive"][r["native_team"]] for r in results]
    framabot_deaths = [max(0, r["deaths"][r["framabot_team"]]) for r in results]
    native_deaths = [max(0, r["deaths"][r["native_team"]]) for r in results]
    updates = [r["updates"] for r in results]

    print()
    print(f"duels={len(results)} framabot wins={framabot_wins} native wins={native_wins} draws={draws}")
    print(f"win rate: framabot {100.0 * framabot_wins / len(results):.0f}%  native {100.0 * native_wins / len(results):.0f}%")
    print(f"survivors at end: framabot mean={statistics.mean(framabot_alive):.1f} median={statistics.median(framabot_alive):.1f} | native mean={statistics.mean(native_alive):.1f} median={statistics.median(native_alive):.1f}")
    print(f"losses (clamped death counter): framabot mean={statistics.mean(framabot_deaths):.1f} | native mean={statistics.mean(native_deaths):.1f}")
    print(f"battle length: mean={statistics.mean(updates):.0f} median={statistics.median(updates):.0f} updates")
    print("note: the death counter is decremented when a craft leaves orbit, so it is a rough loss metric; survivors and wins are exact.")

    return 0


if __name__ == "__main__":
    raise SystemExit(main())
