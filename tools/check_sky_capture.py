#!/usr/bin/env python3
"""The sky has the colours that the map's file gives it, goes away with its option, and is not drawn for who looks down.

One match, stopped, seen nearly level from the edge of the map outwards, without the frame around the map. The engine writes
into its log what the file says of the sky. In the picture there has to be the zenith's colour far up and the horizon's where
the sky begins, over the dark beyond the map. The clouds, brighter than both, lie over it, so the darkest pixel is the sky
itself. Render Sky is switched off and on again, through the game's options, and at the end the camera of a match just begun
looks at the ground.
"""
from __future__ import annotations

import argparse
import os
from pathlib import Path
import re
import subprocess

import capture_dirs
from check_water_surface_capture import read_rgba8_png

SKIP = 77
MAP = "/maps/SCMP_009/SCMP_009_scenario.lua"
STAGE = """
local option = import('/lua/options/optionslogic.lua').FindOptionItem('render_skydome')
if osc_stage_run == 1 then SessionRequestPause() MapBorderClear() option.set('render_skydome', option.default, false) end
if osc_stage_run == 2 then option.set('render_skydome', 0, false) end
if osc_stage_run == 3 then option.set('render_skydome', 1, false) end
"""
STEPS, FRAMES = "80,100,120", (95, 115, 135)


def engine(args, folder: Path, frames, *more: str, stage: str = "") -> str:
    init = os.environ["OSC_FAF_INIT" if args.game == "faf" else "OSC_VANILLA_INIT"]
    env = dict(os.environ, OSC_MUTE_AUDIO="1", OSC_STAGE_UI_LUA=stage or "return", OSC_STAGE_UI_FRAME=STEPS)
    folder.mkdir()
    with (folder / "run.log").open("w") as log:
        code = subprocess.run([str(args.engine.resolve()), "--init", init, "--fa-path", os.environ["OSC_FA_PATH"], "--map", MAP,
                               "--no-fow", "--width", "640", "--height", "360", "--log-level", "debug", *more,
                               "--capture-frames", ",".join(map(str, frames)), "--capture-dir", str(folder)],
                              env=env, stdin=subprocess.DEVNULL, stdout=log, stderr=subprocess.STDOUT, timeout=300).returncode
    text = (folder / "run.log").read_text(errors="replace")
    if "windowing_extensions_not_present" in text or "Failed to create Vulkan instance" in text:
        print("sky-capture: no Vulkan surface, SKIPPED, not passed")
        raise SystemExit(SKIP)
    assert code == 0, f"engine exit {code}"
    assert "OSC_STAGE_UI_LUA raised" not in text, "the stage raised; see run.log"
    return text


def darkest(picture, places) -> tuple[int, ...]:
    """Of each colour the least at these places."""
    width, _, pixels = picture
    assert places, "no such place in the picture"
    return tuple(min(pixels[(y * width + x) * 4 + c] for x, y in places) for c in range(3))


def near(a, b, by: int) -> bool:
    return all(abs(p - q) <= by for p, q in zip(a, b))


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--engine", required=True, type=Path)
    parser.add_argument("--game", choices=("faf", "vanilla"), default="faf")
    parser.add_argument("--output", type=Path)
    args = parser.parse_args()
    for key in ("OSC_FAF_INIT" if args.game == "faf" else "OSC_VANILLA_INIT", "OSC_FA_PATH"):
        if not os.environ.get(key):
            print(f"sky-capture: SKIP missing {key}")
            return SKIP
    folder = capture_dirs.new_dir("sky-", args.output)
    log = engine(args, folder / "level", FRAMES, "--camera-x", "24", "--camera-z", "512", "--camera-dist", "60", "--camera-yaw",
                 "1.5708", "--camera-pitch", "0.1", "--camera-fov", "2.0", stage=STAGE)
    says = re.search(r"\[Sky\] horizon \(([\d. ]+)\) at \S+, zenith \(([\d. ]+)\)", log)
    assert says, "the map has no sky"
    horizon, zenith = (tuple(round(min(float(f), 1) * 255) for f in says[n].split()) for n in (1, 2))
    on, off, again = (read_rgba8_png(folder / "level" / f"frame_{n}.png") for n in FRAMES)

    width, height, _ = on
    black = lambda picture, x, y: not any(picture[2][(y * width + x) * 4:(y * width + x) * 4 + 3])
    # The sky is what is black without it. It begins above what is black in both.
    sky = {(x, y) for y in range(height) for x in range(0, width, 4) if black(off, x, y) and not black(on, x, y)}
    up = darkest(on, [(x, y) for x, y in sky if y < 4])
    rim = [(x, y) for x, y in sky if y + 1 < height and black(on, x, y + 1) and black(off, x, y + 1)]
    begins = darkest(on, rim)
    print(f"sky-capture ({args.game}): zenith {zenith}, up there {up}; horizon {horizon}, where the sky begins {begins}, "
          f"in {len(rim)} places; {len(sky) * 4 / (width * height):.0%} of the picture is sky")
    assert near(up, zenith, 3), "far up is not the colour of the zenith"
    assert near(begins, horizon, 4), "the sky does not begin with the colour of the horizon"
    assert not near(horizon, zenith, 20), "this map cannot tell the two apart"
    assert on[2] == again[2], "Render Sky off and on again gives another picture"

    log = engine(args, folder / "down", (60,))
    drawn = re.findall(r"\[Sky\] drawn from here on: (.*)", log)
    print(f"sky-capture: with the camera as a match begins, drawn: {drawn or 'nothing'}")
    assert "[Sky] horizon" in log and not drawn, "the sky costs draw calls although nobody sees it"
    print("sky-capture: PASS")
    return 0


if __name__ == "__main__":
    try:
        raise SystemExit(capture_dirs.run(main))
    except (AssertionError, OSError, ValueError, subprocess.TimeoutExpired) as error:
        print(f"sky-capture: FAIL {error}")
        raise SystemExit(1)
