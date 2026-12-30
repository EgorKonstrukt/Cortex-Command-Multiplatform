#!/usr/bin/env python3
"""Checks that the simulation is deterministic, by running scenarios several times and comparing the runs.

Each scenario is first run to record a trace of determinism checkpoints, then run again to verify against that trace.
The runs are headless unless asked otherwise. A run that doesn't match reports the first checkpoint it diverged at, as the sim update it was made in,
the hash of the checked state, and a label that says what was checked and where in the update.
The runs use a copy of the game's settings with what they need set in it, so the game's own settings are left alone.
A scenario can be run with several seeds, each of which has it play out differently, to cover more of what can happen in it.
A scenario whose Activity ends without a player, such as the AI Battle, can be run until it does.
Several scenarios can be run at the same time, to get through many of them sooner.

Run this from the game's working directory. For example:
    python Tools/determinism_test.py
    python Tools/determinism_test.py --activity GAScripted "Wave Defense" "Grasslands" --updates 3000 --verify-windowed
    python Tools/determinism_test.py --seeds 0 1 2 3
    python Tools/determinism_test.py --activity GAScripted "AI Battle" "Ketanot Hills" --until-over
    python Tools/determinism_test.py --seeds 0 1 2 3 4 5 6 7 --jobs 4
    python Tools/determinism_test.py --seeds 0 1 2 --updates 1500 --verify-windowed --jobs 2 --scripted-inputs
"""

import argparse
import os
import subprocess
import sys
import tempfile
import zlib
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

# What gets run when no scenarios are asked for. Each is the type name and preset name of an Activity, and the preset name of a Scene.
# These are missions where things happen on their own. Most other Activities start out waiting for the player to place their brain.
DEFAULT_ACTIVITIES = [
    ("GAScripted", "Dummy Assault", "Dummy Assault"),
    ("GAScripted", "Decision Day", "Decision Day"),
]

# The settings that the runs need, whatever the game's own settings say.
TEST_SETTINGS = {
    # Pathing requests otherwise complete after however many sim updates the pathfinding threads happen to take.
    "ForceImmediatePathingRequestCompletion": "1",
    # A windowed run that crashes otherwise waits for someone to click its crash dialog away.
    "DisableCrashDialogs": "1",
}


def write_test_settings(path):
    """Writes a copy of the game's settings to the path, with the settings that the runs need."""
    lines = Path("Userdata/Settings.ini").read_text().splitlines()
    lines = [line for line in lines if line.split("=")[0].strip() not in TEST_SETTINGS]
    # The first line is the class name, which the settings have to come after.
    lines[1:1] = [f"\t{name} = {value}" for name, value in TEST_SETTINGS.items()]
    path.write_text("\n".join(lines) + "\n")


# Input element bit positions from InputElements in Source/System/Constants.h.
INPUT_L_LEFT = 2
INPUT_L_RIGHT = 3
INPUT_L_UP = 0
INPUT_FIRE = 10
INPUT_AIM = 11
INPUT_JUMP = 14
MAX_ELEMENT_MASK = (1 << 34) - 1


def next_lcg(state):
    """Deterministic 32-bit linear congruential generator used for script generation."""
    state = (1664525 * state + 1013904223) & 0xFFFFFFFF
    return state


def generate_input_script(path, seed, scenario_name, updates):
    """Generates a bounded, deterministic InputScript file for one scenario and seed."""
    state = (zlib.crc32(scenario_name.encode("utf-8")) ^ ((seed + 1) * 2654435761)) & 0xFFFFFFFF
    max_ticks = max(1, min(updates if updates is not None else 2000, 4000))
    lines = [
        "# Determinism test generated input script v1",
        f"# scenario {scenario_name} seed {seed} ticks {max_ticks}",
    ]
    previous = {}
    for tick in range(1, max_ticks + 1):
        for slot in (0, 1):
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
                if slot == 1 and (state & 0x3F) == 1:
                    held |= 1 << INPUT_L_UP
            held &= MAX_ELEMENT_MASK
            prev = previous.get(slot, 0)
            pressed = held & ~prev
            released = prev & ~held
            previous[slot] = held

            mouse_held = 0
            mouse_pressed = 0
            mouse_released = 0
            previous_mouse = (tick // 30 + slot) % 4 == 1
            if previous_mouse:
                mouse_held = 1 << 1  # MOUSE_LEFT
                if not ((tick - 1) // 30 + slot) % 4 == 1:
                    mouse_pressed = mouse_held
            elif ((tick - 1) // 30 + slot) % 4 == 1:
                mouse_released = 1 << 1

            move_x = 32767 if (held & (1 << INPUT_L_RIGHT)) else (-32767 if (held & (1 << INPUT_L_LEFT)) else 0)
            move_y = 32767 if (held & (1 << INPUT_L_UP)) else 0
            # Exercise the full int16 quantized analog range so sharp-aim thresholds are covered, not just a narrow band.
            aim_x = int(state % 65535) - 32767
            aim_y = int((state >> 16) % 65535) - 32767
            cursor_state = next_lcg((state ^ ((tick * 0x9E3779B1) & 0xFFFFFFFF)) & 0xFFFFFFFF)
            cursor_x = int(cursor_state % 65535) - 32767
            cursor_y = int((cursor_state >> 16) % 65535) - 32767
            delta_x = int((state >> 5) % 65) - 32
            delta_y = int((state >> 13) % 65) - 32
            abs_x = 480 + int((state >> 17) % 160) - 80
            abs_y = 270 + int((state >> 21) % 120) - 60
            mods = 16 if (tick // 90 + slot) % 5 == 0 else 0  # Shift

            lines.append(
                f"tick {tick} slot {slot}"
                f" held={held} pressed={pressed} released={released}"
                f" move={move_x},{move_y} aim={aim_x},{aim_y}"
                f" cursor={cursor_x},{cursor_y} mdelta={delta_x},{delta_y}"
                f" abs={abs_x},{abs_y}"
                f" buttons={mouse_held},{mouse_pressed},{mouse_released}"
                f" wheel={int((state >> 25) % 5) - 2} mods={mods} device=1 aimspeed=256"
            )
        if (tick % 120) == 0:
            state = next_lcg(state)
    path.write_text("\n".join(lines) + "\n")


def run_game(exe, scenario_args, checker_args, headless, settings, timeout):
    """Runs the game through one scenario. Returns whether it finished properly, and what it reported if not."""
    args = [exe, *scenario_args, *checker_args]
    if headless:
        args.append("-headless")
    # This is where the game looks for its settings file, when set.
    environment = {**os.environ, "CCCP_SETTINGSPATH": str(settings)}
    try:
        # The game reports a determinism break on stderr.
        result = subprocess.run(args, timeout=timeout, stderr=subprocess.PIPE, text=True, env=environment)
    except subprocess.TimeoutExpired:
        return False, f"It was still going after {timeout} seconds."
    return result.returncode == 0, result.stderr.strip() or f"It exited with code {result.returncode}."


def test_scenario(name, scenario_args, options, trace_dir):
    """Records a trace of the scenario and verifies further runs against it. Returns whether all the runs matched."""
    file_name = name.replace(" ", "_").replace("/", "_")
    trace = trace_dir / (file_name + ".trace")
    # The game can write to its settings file, so each scenario gets one of its own in case several are running at the same time.
    settings = trace_dir / (file_name + ".Settings.ini")
    write_test_settings(settings)

    script_path = None
    if options.input_script:
        script_path = Path(options.input_script).resolve()
        if not script_path.is_file():
            print(f"{name}: FAILED, the input script '{script_path}' does not exist")
            return False
    elif options.scripted_inputs:
        script_path = trace_dir / (file_name + ".inputscript")
        seed = 0
        if "-seed" in scenario_args:
            seed_index = scenario_args.index("-seed")
            if seed_index + 1 < len(scenario_args):
                seed = int(scenario_args[seed_index + 1])
        generate_input_script(script_path, seed, name, options.updates)
        print(f"{name}: using generated input script {script_path.name}", flush=True)

    run_args = list(scenario_args)
    if script_path is not None:
        run_args += ["-input-script", str(script_path)]

    mode = "windowed" if options.windowed else "headless"

    print(f"{name}: recording, {mode}...", flush=True)
    finished, report = run_game(options.exe, run_args, ["-determinism-record", str(trace)], mode == "headless", settings, options.timeout)
    if not finished:
        print(f"{name}: FAILED, the recording run didn't finish properly\n{report}")
        return False
    # A scenario that fails to launch still exits normally, it just doesn't make any checkpoints.
    if trace.stat().st_size == 0:
        print(f"{name}: FAILED, the scenario didn't start")
        return False

    # A windowed run runs in real time and so takes the longest to fail, which is why the extra one goes last.
    verify_runs = [mode] * options.runs + (["windowed"] if options.verify_windowed else [])
    for run, mode in enumerate(verify_runs, start=1):
        print(f"{name}: verifying, {mode} run {run} of {len(verify_runs)}...", flush=True)
        finished, report = run_game(options.exe, run_args, ["-determinism-verify", str(trace)], mode == "headless", settings, options.timeout)
        if not finished:
            print(f"{name}: FAILED\n{report}")
            return False

    print(f"{name}: passed")
    return True


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--exe", default="Cortex Command.exe", help="the game executable to test (default: %(default)s)")
    parser.add_argument("--updates", type=int, help="how many sim updates to run each scenario for (default: 1000, or as many as it takes with --until-over)")
    parser.add_argument("--until-over", action="store_true", help="stop running a scenario once its Activity is over, for Activities that get there without a player")
    parser.add_argument("--seeds", type=int, nargs="+", default=[0], metavar="SEED", help="the seeds to run each scenario with, each giving the sim different random numbers (default: 0, which gives it its usual ones)")
    parser.add_argument("--runs", type=int, default=2, help="how many runs to verify against the recorded one (default: %(default)s)")
    parser.add_argument("--jobs", type=int, default=1, help="how many scenarios to run at the same time (default: %(default)s)")
    parser.add_argument("--windowed", action="store_true", help="do the runs with the game window, audio and real time pacing, instead of headless")
    parser.add_argument("--verify-windowed", action="store_true", help="also verify a windowed run against the recorded one, to check that the sim doesn't depend on drawing, audio or frame pacing")
    parser.add_argument("--save", action="append", default=[], metavar="NAME", help="a saved game to run, can be given several times")
    parser.add_argument("--activity", action="append", default=[], nargs=3, metavar=("TYPE", "ACTIVITY", "SCENE"), help="an Activity and Scene to run, can be given several times")
    parser.add_argument("--trace-dir", type=Path, help="where to keep the recorded traces, instead of a temporary directory")
    parser.add_argument("--timeout", type=int, default=1800, help="how many seconds a single run can take before it is given up on (default: %(default)s)")
    parser.add_argument("--scripted-inputs", action="store_true", help="generate a deterministic -input-script per scenario/seed in the trace directory")
    parser.add_argument("--input-script", type=Path, help="use this InputScript file for every scenario/seed instead of generating one with --scripted-inputs")
    options = parser.parse_args()
    options.exe = str(Path(options.exe).resolve())

    scenarios =[(f"Save {save}", ["-save", save]) for save in options.save]
    scenarios += [(f"{activity} on {scene}", ["-activity", activity_type, activity, scene]) for activity_type, activity, scene in options.activity or ([] if options.save else DEFAULT_ACTIVITIES)]

    scenarios = [(f"{name}, seed {seed}", [*scenario_args, "-seed", str(seed)]) for name, scenario_args in scenarios for seed in options.seeds]

    if options.updates is None and not options.until_over:
        options.updates = 1000
    length_args = (["-sim-updates", str(options.updates)] if options.updates is not None else []) + (["-quit-when-over"] if options.until_over else [])
    scenarios = [(name, [*scenario_args, *length_args]) for name, scenario_args in scenarios]

    with tempfile.TemporaryDirectory() as temp_dir:
        trace_dir = (options.trace_dir or Path(temp_dir)).resolve()
        trace_dir.mkdir(parents=True, exist_ok=True)
        with ThreadPoolExecutor(options.jobs) as pool:
            results = list(pool.map(lambda scenario: test_scenario(*scenario, options, trace_dir), scenarios))
        failed = [name for (name, scenario_args), passed in zip(scenarios, results) if not passed]

    print(f"\n{len(scenarios) - len(failed)} of {len(scenarios)} scenarios are deterministic.")
    for name in failed:
        print(f"  FAILED: {name}")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
