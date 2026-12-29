#!/usr/bin/env python3
"""What is inside a shield is seen, and a shot without a model has none.

Seven places in a row, seen from straight above, in both games:
  0      an effect in the open
  1..4   the same effect inside a dome of each faction
  5      a shot whose blueprint names a registered mesh
  6      a shot whose blueprint names none, though its folder has a model
A second run has the domes alone. What differs between the two pictures is the effect or the shot:
the effect in a dome has to change at least half as much as the one in the open, place 5 has to
change and place 6 must not change at all.
"""
from __future__ import annotations

import argparse
import os
import pathlib
import re
import subprocess
import sys

import capture_dirs
from check_water_surface_capture import read_manifest, read_rgba8_png

SKIP = 77
FRAME = 150
PLACES = 7
STEP = 14  # ogrids between two places
X, Z = 470, 520
EFFECT = "/effects/emitters/seraphim_shield_generator_t3_02_emit.bp"
DOMES = ("Shield01/Shield01_mesh", "CybranShield01/CybranShield01_mesh",
         "AeonShield01/AeonShield01_mesh", "SeraphimShield01/SeraphimShield01_mesh")

STAGE = """
local Entity = import('/lua/sim/Entity.lua').Entity
-- All at one height, or those on a hill would stand nearer to the camera.
local height = 0
for at = 0, 6 do height = math.max(height, GetSurfaceHeight(%(x)d + at * %(step)d, %(z)d) + 3) end
local function place(at, mesh, scale)
    local e = Entity{}
    if mesh then
        e:SetMesh(mesh, true)
        e:SetDrawScale(scale)
        e:SetVizToAllies('Always') e:SetVizToEnemies('Always') e:SetVizToNeutrals('Always')
    end
    Warp(e, Vector(%(x)d + at * %(step)d, height, %(z)d))
    return e
end
for at, dome in {%(domes)s} do
    place(at, '/effects/entities/Shield01/Shield01z_mesh', 11)
    place(at, '/effects/entities/' .. dome, 11)
end
-- The first shot of each kind, by name, so that both runs find the same.
local with, without
for id, bp in pairs(__blueprints) do
    local mesh = type(id) == 'string' and string.find(id, '^/projectiles/.*_proj%%.bp$') and bp.Display and bp.Display.MeshBlueprint
    if mesh then
        local registered = __blueprints[string.lower(mesh)]
        if registered and registered.LODs and registered.LODs[1] then
            if not with or id < with then with = id end
        elseif DiskGetFileInfo((string.gsub(mesh, '_mesh$', '_lod0.scm'))) then
            if not without or id < without then without = id end
        end
    end
end
LOG('[dome-effects] with a model: ' .. tostring(with) .. ', without: ' .. tostring(without))
if %(full)s then
    for at = 0, 4 do CreateEmitterAtEntity(place(at), 1, '%(effect)s') end
    if with then place(5, with, 0.5) end
    if without then place(6, without, 0.5) end
end
"""


def capture(engine: str, init: str, output: pathlib.Path, full: bool) -> tuple[pathlib.Path, str]:
    folder = pathlib.Path(capture_dirs.new_dir("full-" if full else "domes-", output))
    middle = X + (PLACES - 1) * STEP // 2
    env = os.environ.copy()
    env["OSC_MUTE_AUDIO"] = "1"
    env["OSC_STAGE_LUA"] = STAGE % {
        "x": X, "z": Z, "step": STEP, "effect": EFFECT, "full": "true" if full else "false",
        "domes": ", ".join(f"'{d}'" for d in DOMES)}
    # As wide as the seven places: the angle is that of the height.
    distance = PLACES * STEP / (2 * 0.4142 * 16 / 9) + 8  # they stand higher than the ground
    result = subprocess.run(
        [engine, "--init", init, "--fa-path", os.environ["OSC_FA_PATH"],
         "--map", "/maps/SCMP_009/SCMP_009_scenario.lua", "--no-fow",
         "--camera-x", str(middle), "--camera-z", str(Z), "--camera-dist", str(distance),
         "--camera-yaw", "0", "--camera-pitch", "1.55", "--camera-fov", "0.785398",
         "--capture-frames", str(FRAME), "--capture-dir", str(folder)],
        capture_output=True, text=True, errors="replace", env=env, timeout=300)
    log = result.stdout + result.stderr
    (folder / "run.log").write_text(log, encoding="utf-8")
    if "windowing_extensions_not_present" in log or "Failed to create Vulkan instance" in log:
        print("dome-effects capture: no window or Vulkan here: SKIPPED, not passed")
        raise SystemExit(SKIP)
    if result.returncode != 0 or "[dome-effects]" not in log:
        raise RuntimeError(f"the engine ended with {result.returncode}, see {folder / 'run.log'}\n"
                           + "\n".join(log.splitlines()[-15:]))
    return folder, log


def changed(one: bytes, other: bytes, width: int, height: int) -> list[int]:
    """How many of the pixels looked at differ, by place."""
    counts = [0] * PLACES
    for y in range(height // 4, height * 3 // 4, 3):
        row = y * width * 4
        for x in range(0, width, 3):
            at = row + x * 4
            if sum(abs(one[at + c] - other[at + c]) for c in range(3)) > 24:
                counts[x * PLACES // width] += 1
    return counts


def check(name: str, engine: str, init: str, output: pathlib.Path) -> list[str]:
    pictures = []
    for full in (True, False):
        folder, log = capture(engine, init, output, full)
        row = read_manifest(folder / "manifest.tsv", FRAME)
        pictures.append(read_rgba8_png(row["png"]))
    (width, height, full), (width2, height2, domes) = pictures
    if (width, height) != (width2, height2):
        return [f"{name}: the two pictures differ in size"]
    counts = changed(full, domes, width, height)
    shots = re.search(r"\[dome-effects\] with a model: (\S+), without: (\S+)", log)
    print(f"{name}: pixels that change, by place: {counts}; shots {shots[1]} and {shots[2]}")
    wrong = []
    if counts[0] < 200:
        wrong.append(f"{name}: the effect in the open is not seen ({counts[0]} pixels)")
    for at, dome in enumerate(DOMES, 1):
        if counts[at] * 2 < counts[0]:
            wrong.append(f"{name}: the effect inside {dome.split('/')[0]} is hidden: {counts[at]} pixels, "
                         f"{counts[0]} in the open")
    if shots[1] == "nil" or not counts[5]:
        wrong.append(f"{name}: no shot with a model is seen, so place 6 proves nothing")
    if counts[6]:
        wrong.append(f"{name}: {shots[2]} has no registered mesh and is drawn ({counts[6]} pixels)")
    return wrong


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--engine", required=True)
    ap.add_argument("--game", choices=("faf", "vanilla"), required=True)
    ap.add_argument("--output", type=pathlib.Path, required=True)
    args = ap.parse_args()
    init = os.environ.get("OSC_FAF_INIT" if args.game == "faf" else "OSC_VANILLA_INIT", "")
    if not pathlib.Path(os.environ.get("OSC_FA_PATH", "-")).is_dir() or not pathlib.Path(init or "-").is_file():
        print("dome-effects capture: the game is not here, load .opensupcom.env: SKIPPED, not passed")
        return SKIP
    args.output.mkdir(parents=True, exist_ok=True)
    wrong = check(args.game, args.engine, init, args.output)
    for line in wrong:
        print("FAIL:", line)
    print("FAILED" if wrong else "PASS")
    return 1 if wrong else 0


if __name__ == "__main__":
    sys.exit(capture_dirs.run(main))
