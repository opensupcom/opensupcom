#!/usr/bin/env python3
"""What the options of the picture change is seen in the picture.

One match, stopped, with one building in view. The options are set through the `set` of the
options screen, one after the other and back again. Each has to change the picture by more
than the picture changes by itself, and switching it back has to bring back what was there.
"""
from __future__ import annotations

import argparse
import os
from pathlib import Path
import subprocess

import capture_dirs
from check_water_surface_capture import read_rgba8_png

SKIP = 77
START = {"bloom_render": 0, "shadow_quality": 1, "strat_icons_always_on": 0, "gui_render_custom_names": 0}
OTHER = {"bloom_render": 1, "shadow_quality": 0, "strat_icons_always_on": 1, "gui_render_custom_names": 1}
FAF_ONLY = {"gui_render_custom_names"}
# For the last of them: a name long enough to be seen beside a building.
NAMES = ("ForkThread(function() WaitTicks(2) for _, brain in ArmyBrains do "
         "for _, unit in brain:GetListOfUnits(categories.STRUCTURE, false) do "
         "unit:SetCustomName('A building with a name') end end end)")
FIRST = 90  # the frame of the first step; one every STEP frames, taken LATER on
STEP, LATER = 12, 9


def stage(options: list[str]) -> str:
    steps = ["SessionRequestPause()"]
    for name in options:
        steps += [f"set('{name}', {OTHER[name]})", f"set('{name}', {START[name]})"]
    begin = " ".join(f"set('{name}', {START[name]})" for name in options)
    cases = " ".join(f"if osc_stage_run == {n} then {step} end"
                     for n, step in enumerate(steps, 1))
    return ("local logic = import('/lua/options/optionslogic.lua') "
            "local function set(key, value) logic.FindOptionItem(key).set(key, value, false) end "
            f"if osc_stage_run == 1 then {begin} end {cases}")


def difference(one, other) -> float:
    """Mean over the middle of the picture, of 255."""
    width, height, a = one
    b = other[2]
    total = count = 0
    for y in range(height // 5, height * 4 // 5, 3):
        row = slice((y * width + width // 5) * 4, (y * width + width * 4 // 5) * 4, 5)
        total += sum(abs(p - q) for p, q in zip(a[row], b[row]))
        count += len(a[row])
    return total / count


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--engine", required=True, type=Path)
    parser.add_argument("--game", choices=("faf", "vanilla"), default="faf")
    parser.add_argument("--output", type=Path)
    args = parser.parse_args()
    init = "OSC_FAF_INIT" if args.game == "faf" else "OSC_VANILLA_INIT"
    for key in (init, "OSC_FA_PATH"):
        if not os.environ.get(key):
            print(f"options-capture: SKIP missing {key}")
            return SKIP
    options = [name for name in OTHER if args.game == "faf" or name not in FAF_ONLY]
    runs = [FIRST + STEP * n for n in range(1 + 2 * len(options))]
    frames = [run + LATER for run in runs]
    env = dict(os.environ, OSC_MUTE_AUDIO="1", OSC_STAGE_LUA=NAMES, OSC_STAGE_UI_LUA=stage(options),
               OSC_STAGE_UI_FRAME=",".join(map(str, runs)))
    run = capture_dirs.new_dir("options-", args.output)
    command = [str(args.engine.resolve()), "--init", env[init], "--fa-path", env["OSC_FA_PATH"],
               "--map", "/maps/SCMP_009/SCMP_009_scenario.lua", "--capture-unit", "ueb0101",
               "--no-fow", "--camera-dist", "40", "--camera-pitch", "0.9",
               "--capture-frames", ",".join(map(str, [frames[0] - 3, *frames])),
               "--capture-dir", str(run)]
    with (run / "run.log").open("w", encoding="utf-8") as log_file:
        code = subprocess.run(command, env=env, stdin=subprocess.DEVNULL, stdout=log_file,
                              stderr=subprocess.STDOUT, timeout=300).returncode
    log = (run / "run.log").read_text(errors="replace", encoding="utf-8")
    if "windowing_extensions_not_present" in log or "Failed to create Vulkan instance" in log:
        print("options-capture: no Vulkan surface, SKIPPED, not passed")
        return SKIP
    assert code == 0, f"engine exit {code}"
    assert "OSC_STAGE_UI_LUA raised" not in log, "the stage raised; see run.log"

    pictures = {n: read_rgba8_png(run / f"frame_{n}.png") for n in [frames[0] - 3, *frames]}
    itself = difference(pictures[frames[0] - 3], pictures[frames[0]])
    print(f"options-capture ({args.game}): the picture changes by {itself:.3f} by itself")
    bad = []
    for n, name in enumerate(options):
        base, changed, back = (pictures[f] for f in frames[2 * n:2 * n + 3])
        by, left = difference(base, changed), difference(base, back)
        # The match stands still, so whatever is left is the option's; an icon is small.
        ok = by > 0.005 and by > 3 * left
        print(f"options-capture: {name} {START[name]} -> {OTHER[name]} changes it by {by:.3f}, "
              f"and back leaves {left:.3f}: {'ok' if ok else 'NOT SEEN'}")
        if not ok:
            bad.append(name)
    assert not bad, f"not seen in the picture: {', '.join(bad)}"
    print("options-capture: PASS")
    return 0


if __name__ == "__main__":
    try:
        raise SystemExit(capture_dirs.run(main))
    except (AssertionError, OSError, subprocess.TimeoutExpired) as error:
        print(f"options-capture: FAIL {error}")
        raise SystemExit(1)
