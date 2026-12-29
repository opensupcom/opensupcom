#!/usr/bin/env python3
"""An enemy's tarmac must not show through the fog of war.

Three runs, alike but for who owns two tarmac decals laid in the fog: nobody laid them, the
enemy did, or they belong to no army. A scripted eye then looks at the first for two seconds
and goes.

  while neither has been seen, the enemy's look like the run without any;
  afterwards the one looked at looks like nobody's, though it lies in the fog
  again, and the other still like the run without any.
"""
from __future__ import annotations

import argparse
import os
import pathlib
import subprocess
import sys

import capture_dirs
from check_water_surface_capture import read_rgba8_png

SKIP = 77
BEFORE, AFTER = 60, 480
X, Z, APART = 372, 590, 12        # two decals, APART either side of the camera
# Share of the frame's width and height around each decal's middle.
HALF_W, HALF_H = 0.035, 0.06
# The mean difference of a channel, of 255: 0.0 between pictures that must agree, and 8 and more
# between others.
SAME, DIFFERENT = 0.5, 4.0

STAGE = """
SetAlliance(1, 2, 'Enemy')
local owner = %s
local function lay(x, z)
    if owner then
        CreateDecal({x, GetTerrainHeight(x, z), z}, 0, 'Tarmacs/Tar8x_01_albedo',
                    '', 'Albedo', 10, 10, 300, 0, owner, 0)
    end
end
lay(%d, %d) lay(%d, %d)
ForkThread(function()
    WaitTicks(30)
    local eye = import('/lua/sim/Entity.lua').Entity()
    Warp(eye, {%d, GetTerrainHeight(%d, %d), %d})
    eye:InitIntel(1, 'Vision', 6)
    eye:EnableIntel('Vision')
    WaitTicks(20)
    eye:Destroy()
    LOG('DECAL_FOG looked')
end)
LOG('DECAL_FOG laid')
"""


def capture(engine: pathlib.Path, output: pathlib.Path, name: str,
            owner: str) -> dict[int, tuple[int, int, bytes]]:
    fa_path = os.environ.get("OSC_FA_PATH", "")
    init = os.environ.get("OSC_FAF_INIT", "")
    if not pathlib.Path(fa_path).is_dir() or not pathlib.Path(init).is_file():
        print("decal-fog capture: game install unavailable — SKIPPED, not passed")
        raise SystemExit(SKIP)
    folder = capture_dirs.new_dir(f"{name}-", output)
    env = os.environ.copy()
    env["OSC_MUTE_AUDIO"] = "1"
    seen, other = X - APART, X + APART
    env["OSC_STAGE_LUA"] = STAGE % (owner, seen, Z, other, Z, seen, seen, Z, Z)
    result = subprocess.run(
        [str(engine), "--init", init, "--fa-path", fa_path,
         "--map", "/maps/SCMP_009/SCMP_009_scenario.lua",
         "--camera-x", str(X), "--camera-z", str(Z), "--camera-dist", "45",
         "--camera-yaw", "0", "--camera-pitch", "1.5", "--camera-fov", "0.785",
         "--capture-frames", f"{BEFORE},{AFTER}", "--capture-dir", str(folder)],
        env=env, text=True, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
        timeout=300)
    log = folder / "run.log"
    log.write_text(result.stdout, encoding="utf-8")
    if ("windowing_extensions_not_present" in result.stdout or
            "Failed to create Vulkan instance" in result.stdout):
        print("decal-fog capture: no Vulkan surface — SKIPPED, not passed")
        raise SystemExit(SKIP)
    if result.returncode or "DECAL_FOG looked" not in result.stdout:
        raise RuntimeError(
            f"{name}: engine exited {result.returncode}, or the stage did not "
            f"finish; see {log}")
    return {f: read_rgba8_png(folder / f"frame_{f}.png")
            for f in (BEFORE, AFTER)}


def difference(a: tuple[int, int, bytes], b: tuple[int, int, bytes],
               side: int) -> float:
    width, height, first = a
    if (width, height) != b[:2]:
        raise RuntimeError("the runs differ in size")
    second = b[2]
    # The camera looks down, so an ogrid is as wide here as anywhere: the view is 2 * 45 *
    # tan(0.785 / 2) ogrids high.
    ogrid = height / 37.25
    cx, cy = width / 2 + side * APART * ogrid, height / 2
    total = count = 0
    for y in range(round(cy - HALF_H * height), round(cy + HALF_H * height)):
        for x in range(round(cx - HALF_W * width), round(cx + HALF_W * width)):
            at = (y * width + x) * 4
            total += sum(abs(first[at + c] - second[at + c]) for c in range(3))
            count += 3
    return total / count


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--engine", type=pathlib.Path, required=True)
    parser.add_argument("--output", type=pathlib.Path, required=True)
    args = parser.parse_args()
    args.output.mkdir(parents=True, exist_ok=True)
    try:
        none = capture(args.engine, args.output, "none", "nil")
        enemy = capture(args.engine, args.output, "enemys", "2")
        nobodys = capture(args.engine, args.output, "nobodys", "-1")
        wrong = []
        for frame, side, like, unlike, what in (
                (BEFORE, -1, none, nobodys, "not yet seen"),
                (BEFORE, 1, none, nobodys, "not yet seen"),
                (AFTER, -1, nobodys, none, "seen, in the fog again"),
                (AFTER, 1, none, nobodys, "never seen")):
            same = difference(enemy[frame], like[frame], side)
            other = difference(enemy[frame], unlike[frame], side)
            print(f"frame {frame} {'left' if side < 0 else 'right'} "
                  f"({what}): {same:.2f} from what it should look like, "
                  f"{other:.2f} from what it should not")
            if same > SAME or other < DIFFERENT:
                wrong.append(what)
        if wrong:
            raise RuntimeError(f"the enemy's tarmac is wrong: {wrong}")
        print("decal-fog capture: PASS")
        return 0
    except (OSError, RuntimeError, subprocess.TimeoutExpired) as error:
        print(f"decal-fog capture: FAIL: {error}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    raise SystemExit(capture_dirs.run(main))
