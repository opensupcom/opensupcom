#!/usr/bin/env python3
"""What stands on the map is still there when the match is over, and the fog is gone.

At the end, and after a defeat, the player becomes an observer, army -1, for whom nothing
is hidden.

A match that its own victory script ends: won, seen from nearby (meshes, bars and brackets),
and lost, seen from afar (icons). Each is played twice, with the fog and with `--no-fow`,
and the two are compared:

  * while it lasts the fog hides the others: the pictures differ;
  * when it is over there is no fog: the units are the same picture, as many of them.

Only the part of the picture with the units in it is compared: who has lost burns. The
commanders are taken away and not killed. Smoke that rises in the fog is not there when the
fog lifts, for the match stands still then, and the smoke of their explosions reaches far.
"""
from __future__ import annotations

import argparse
import os
import pathlib
import re
import subprocess
import sys

import capture_dirs
from check_water_surface_capture import read_rgba8_png

SKIP = 77
MAP = "/maps/SCMP_009/SCMP_009_scenario.lua"
X, Z = 588.5, 100.5  # even ground, far from every start
# Of the frame: where the units stand, from near and from far.
REGION = {"victory": (0.22, 0.30, 0.80, 0.64), "defeat": (0.44, 0.32, 0.62, 0.56)}
SELECT, DURING, AFTER = 200, 240, 2300
TILE = 40  # pixels; a tank seen from nearby fills several
# Mean absolute difference of a tile, out of 255. Two runs of one scene: below 1.
SAME = 4.0

STAGE = """
local x, z = {x}, {z}
for _, id in GetReclaimablesInRect(Rect(x - 30, z - 24, x + 30, z + 24)) or {{}} do
    if not id.GetUnitId then id:Destroy() end
end
local function put(bp, army, dx, dz, part)
    local u = CreateUnit(bp, army, x + dx, GetSurfaceHeight(x + dx, z + dz), z + dz, 0, 0, 0)
    u:SetHealth(u, u:GetMaxHealth() * part)
end
local civilian
for i, brain in ArmyBrains do if ArmyIsCivilian(i) then civilian = i end end
SetAlliance(1, civilian, 'Enemy') -- FAF makes them friends
ForkThread(function()
    WaitSeconds(2) -- when FAF has shown everybody the civilians of the map
    -- Those who are still there in the end, and out of each other's sight and reach.
    if {winner} == 1 then put('uel0201', 1, -18, 0, 0.5)
    else put('uel0201', 2, 10, 4, 0.5) put('ueb1101', 2, 16, 4, 0.8) end
    put('uel0201', civilian, 16, -6, 0.5) put('uel0201', civilian, 10, -6, 0.5)
    WaitSeconds(4)
    for i, brain in ArmyBrains do
        if i ~= {winner} and not ArmyIsCivilian(i) then
            for _, u in brain:GetListOfUnits(categories.COMMAND, false) do u:Destroy() end
        end
    end
end)
"""

CAPTURED = re.compile(r"\[capture\] frame (\d+) \d+x\d+ ")
CENSUS = re.compile(r"\[FOW-CENSUS\] bp=uel0201 total=(\d+) .* submitted=(\d+) ")
ICONS = re.compile(r"icon-rects n=(\d+) ")
OVER = re.compile(r"Session ended by the shipped victory condition \((\w+)\)")


class Run:
    def __init__(self, engine: pathlib.Path, root: pathlib.Path, game: str, init: str,
                 fa: str, result: str, fog: bool):
        self.out = capture_dirs.new_dir(f"{game}-{result}-{'fog' if fog else 'none'}-", root)
        self.region = REGION[result]
        won = result == "victory"
        env = os.environ | {
            "OSC_MUTE_AUDIO": "1", "OSC_ICON_RECT_PROBE": "1", "OSC_FOW_CENSUS_BP": "uel0201",
            "OSC_STAGE_LUA": STAGE.format(x=X, z=Z, winner=1 if won else 2),
            "OSC_STAGE_UI_FRAME": str(SELECT),
            "OSC_STAGE_UI_LUA": "UISelectionByCategory('TANK', false, false, false, false)"
                                + (" ConExecute('ui_NisRenderIcons false')" if won else "")}
        done = subprocess.run(
            [str(engine), "--init", init, "--fa-path", fa, "--map", MAP,
             "--camera-x", str(X), "--camera-z", str(Z), "--camera-yaw", "0",
             "--camera-pitch", "0.9", "--camera-fov", "0.785",
             "--camera-dist", "50" if won else "240",
             "--capture-frames", f"{DURING},{AFTER}", "--capture-dir", str(self.out),
             *([] if fog else ["--no-fow"])],
            env=env, text=True, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=300)
        (self.out / "run.log").write_text(done.stdout, encoding="utf-8")
        if ("windowing_extensions_not_present" in done.stdout or
                "Failed to create Vulkan instance" in done.stdout):
            print("match-end capture: no Vulkan surface: SKIPPED, not passed")
            raise SystemExit(SKIP)
        if done.returncode:
            raise RuntimeError(f"the engine exited {done.returncode}: {self.out}/run.log")
        ended = OVER.search(done.stdout)
        frames = {int(m.group(1)): m.start() for m in CAPTURED.finditer(done.stdout)}
        if not ended or ended.group(1) != result or \
                not frames.get(DURING, 0) < ended.start() < frames.get(AFTER, 0):
            raise RuntimeError(f"its scripts did not end the match in {result}: {self.out}/run.log")
        self.units, self.icons = {}, {}
        for frame, at in frames.items():
            census = CENSUS.search(done.stdout, at)
            self.units[frame] = int(census.group(2))
            self.icons[frame] = int(ICONS.findall(done.stdout[:at])[-1])

    def tiles(self, frame: int) -> dict[tuple[int, int], list[int]]:
        width, height, rgba = read_rgba8_png(self.out / f"frame_{frame}.png")
        left, top, right, bottom = (int(part * size) for part, size in
                                    zip(self.region, (width, height, width, height)))
        across = range(left, right - TILE + 1, TILE)
        tiles = {}
        for y in range(top, bottom - TILE + 1, TILE):
            for x in across:
                tile = []
                for line in range(y, y + TILE, 4):
                    at = (line * width + x) * 4
                    tile.extend(rgba[at:at + TILE * 4:4])
                    tile.extend(rgba[at + 2:at + TILE * 4:4])
                tiles[x, y] = tile
        return tiles


def different(a: Run, b: Run, frame: int) -> list[tuple[int, int]]:
    one, other = a.tiles(frame), b.tiles(frame)
    return [at for at, tile in one.items()
            if sum(abs(u - v) for u, v in zip(tile, other[at])) / len(tile) > SAME]


def check(fog: Run, clear: Run, result: str) -> list[str]:
    wrong = []
    kind = "units" if result == "victory" else "icons"
    seen, all_of = getattr(fog, kind), getattr(clear, kind)
    if not seen[DURING] < all_of[DURING]:
        wrong.append(f"the fog should hide some {kind} during the match: {seen[DURING]} of "
                     f"{all_of[DURING]} are drawn")
    if seen[AFTER] != all_of[AFTER] or not seen[AFTER]:
        wrong.append(f"afterwards {seen[AFTER]} {kind} are drawn, without fog {all_of[AFTER]}")
    if not different(fog, clear, DURING):
        wrong.append("the fog is not to be seen during the match")
    if left := different(fog, clear, AFTER):
        wrong.append(f"afterwards {len(left)} tiles differ from the match without fog, "
                     f"the first at {left[:5]}")
    print(f"  {kind}: {seen[DURING]} of {all_of[DURING]} during, {seen[AFTER]} of "
          f"{all_of[AFTER]} afterwards")
    return wrong


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--engine", required=True, type=pathlib.Path)
    parser.add_argument("--game", required=True, choices=("faf", "vanilla"))
    parser.add_argument("--output", required=True, type=pathlib.Path)
    args = parser.parse_args()
    fa = os.environ.get("OSC_FA_PATH", "")
    init = os.environ.get("OSC_FAF_INIT" if args.game == "faf" else "OSC_VANILLA_INIT", "")
    if not os.path.isdir(fa) or not os.path.isfile(init) or not os.environ.get("VK_ICD_FILENAMES"):
        print("match-end capture: no game install or Vulkan driver; source .opensupcom.env: "
              "SKIPPED, not passed")
        return SKIP
    failures = 0
    for result in ("victory", "defeat"):
        print(f"{args.game}, {result}:")
        fog, clear = (Run(args.engine, args.output, args.game, init, fa, result, on)
                      for on in (True, False))
        for line in check(fog, clear, result):
            print(f"  FAIL: {line}; see {fog.out} and {clear.out}")
            failures += 1
    return 1 if failures else 0


if __name__ == "__main__":
    try:
        sys.exit(capture_dirs.run(main))
    except (RuntimeError, subprocess.TimeoutExpired) as error:
        print(f"FAIL: {error}")
        sys.exit(1)
