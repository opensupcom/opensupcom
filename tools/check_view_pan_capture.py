#!/usr/bin/env python3
"""A picture drawn while the view moves is of one view: ground, units, bars, lines, icons.

The match is stopped. An arrow key is held, or a side of the screen is pushed, for some
frames and let go. The last picture of the moving view has to be the first one at rest,
because both are drawn from the same place in a world that stands still. Whatever is
drawn with the view of the frame before is somewhere else in it, by a whole step. And
whatever comes into view for the first time is drawn with its texture at once, not white.

Close by: units with their bars, brackets and lines of orders, a label that a script
keeps at a place in the world, and a kind of building that nobody has seen yet. Far out:
the icons, and over the wood trees that nobody has seen yet.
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
# From the lobby, for only such a match has its interface; it is all there by then.
BEGIN, SET_UP, DOWN, LET_GO = 5, 700, 720, 725
BEFORE, MOVING, AT_REST, LATER = DOWN, LET_GO, LET_GO + 1, LET_GO + 7
LEFT_SHIFT, LEFT_ARROW = "340", "263"

UNITS = """
for i = 0, 11 do
    local x, z = 584 + i * 8, 362 + math.mod(i, 3) * 5
    local u = CreateUnitHPR('uel0201', 'ARMY_1', x, GetTerrainHeight(x, z), z, 0, 0, 0)
    u:SetHealth(u, u:GetMaxHealth() / 2)
    u:SetStunned(1000)
    IssueMove({u}, {x + 5, GetTerrainHeight(x + 5, z + 3), z + 3})
end
CreateUnitHPR('uab1101', 'ARMY_1', 607, GetTerrainHeight(607, 366), 366, 0, 0, 0)
for i, kind in {'uel0101', 'uel0103', 'url0107', 'url0103', 'ual0201', 'ual0103'} do
    CreateUnitHPR(kind, 'ARMY_1', 634 + i * 4, GetTerrainHeight(634 + i * 4, 356), 356, 0, 0, 0)
end
"""
STAGE = """
if osc_stage_run == 1 then
    if BEGIN then
        local s = '/maps/SCMP_009/SCMP_009_scenario.lua'
        LaunchSinglePlayerSession({ScenarioFile = s, GameOptions = {ScenarioFile = s}, PlayerOptions = {
            [1] = {Human = true, PlayerName = 'One', Faction = 1, Team = 1, StartSpot = 1},
            [2] = {Human = false, AIPersonality = 'adaptive', PlayerName = 'Two', Faction = 2, Team = 2,
                   StartSpot = 2}}})
    end
    return
end
if osc_stage_run == 3 then
    rawset(_G, 'view_pan_jump', JUMP) -- from a script's frame, as a key or a click would
    return
end
UISelectionByCategory('uel0201', false, false, false, false)
local view = import('/lua/ui/game/worldview.lua').viewLeft
local mark = import('/lua/maui/bitmap.lua').Bitmap(view)
mark:SetSolidColor('ffff00ff')
mark.Width:Set(30) mark.Height:Set(30)
mark.Depth:Set(function() return view.Depth() + 5 end)
mark.OnFrame = function(self)
    if rawget(_G, 'view_pan_jump') then
        rawset(_G, 'view_pan_jump', false)
        GetCamera('WorldCamera'):MoveToRegion({x0 = 1000, y0 = 1000, x1 = 1060, y1 = 1060}, 0)
    end
    local at = view:Project({630, 20, 366})
    self.Left:Set(view.Left() + (at[1] or at.x))
    self.Top:Set(view.Top() + (at[2] or at.y))
end
mark:SetNeedsFrameUpdate(true)
local at = view:Project({630, 20, 366})
LOG('[view-pan] ' .. table.getn(GetSelectedUnits() or {}) .. ' selected, label at ' .. (at[1] or at.x))
SessionRequestPause()
"""
# With the arrow the last step brings a tank into view, which the frustum of the frame before
# would leave out, and the building.
SCENES = {
    "key": dict(zoom=45, x=642, by={"OSC_STAGE_MOVE_KEY": LEFT_ARROW}),
    "side": dict(zoom=330, x=690, by={"OSC_STAGE_MOVE_SIDE": "-1,0"}),
    "wood": dict(zoom=330, x=600, by={"OSC_STAGE_MOVE_SIDE": "1,0"}),
    # At once to a corner of the map, nearer than the camera may stand.
    "jump": dict(zoom=60, x=640, by={}),
}


def unlike(one, other) -> tuple[float, tuple[int, int, int, int]]:
    """How much of the picture is not the same, and the box around it."""
    width, height, a = one
    b = other[2]
    count, box = 0, (width, height, 0, 0)
    for y in range(0, height, 2):
        row = slice(y * width * 4, (y + 1) * width * 4)
        p, q = a[row], b[row]
        if p == q:
            continue
        for x in range(0, width, 2):
            i = x * 4
            if max(abs(p[i + c] - q[i + c]) for c in range(3)) > 12:
                count += 1
                box = (min(box[0], x), min(box[1], y), max(box[2], x), max(box[3], y))
    return count / ((width // 2) * (height // 2)), box


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--engine", required=True, type=Path)
    parser.add_argument("--game", choices=("faf", "vanilla"), default="faf")
    parser.add_argument("--scene", choices=tuple(SCENES), action="append")
    parser.add_argument("--output", type=Path)
    args = parser.parse_args()
    init = "OSC_FAF_INIT" if args.game == "faf" else "OSC_VANILLA_INIT"
    for key in (init, "OSC_FA_PATH", *(["OSC_FAF_PATH"] if args.game == "faf" else [])):
        if not os.environ.get(key):
            print(f"view-pan-capture: SKIP missing {key}")
            return SKIP
    root = capture_dirs.new_dir("view-pan-", args.output)
    bad = []
    for name in args.scene or SCENES:
        scene = SCENES[name]
        run = root / name
        run.mkdir()
        faf = args.game == "faf" # its lobby is there to click in; vanilla's scripts start a match
        env = dict(os.environ, OSC_MUTE_AUDIO="1", OSC_STAGE_READ_AHEAD="1", OSC_STAGE_LUA=UNITS,
                   OSC_STAGE_UI_LUA=STAGE.replace("BEGIN", "false" if faf else "true").replace(
                       "JUMP", "true" if name == "jump" else "false"),
                   OSC_STAGE_UI_FRAME=f"{BEGIN},{SET_UP},{LET_GO - 1}", OSC_STAGE_HOLD_KEY=LEFT_SHIFT,
                   OSC_STAGE_MOVE_FRAMES=f"{DOWN},{LET_GO}", **scene["by"])
        command = [str(args.engine.resolve()), "--init", env[init], "--fa-path", env["OSC_FA_PATH"],
                   *(["--faf-data", env["OSC_FAF_PATH"], "--capture-lobby-launch"] if faf else []),
                   "--no-fow",
                   "--camera-x", str(scene["x"]), "--camera-z", "366",
                   "--camera-dist", str(scene["zoom"]), "--camera-yaw", "0",
                   "--capture-frames", ",".join(map(str, (BEFORE, MOVING, AT_REST, LATER))),
                   "--capture-dir", str(run)]
        with (run / "run.log").open("w", encoding="utf-8") as log_file:
            code = subprocess.run(command, env=env, stdin=subprocess.DEVNULL, stdout=log_file,
                                  stderr=subprocess.STDOUT, timeout=300).returncode
        log = (run / "run.log").read_text(errors="replace", encoding="utf-8")
        if "windowing_extensions_not_present" in log or "Failed to create Vulkan instance" in log:
            print("view-pan-capture: no Vulkan surface, SKIPPED, not passed")
            return SKIP
        assert code == 0, f"engine exit {code}: {run}"
        assert "Lost VkDevice" not in log, f"the graphics device was lost: {run}"
        assert "[stage-ui] OSC_STAGE_UI_LUA ran" in log and "[stage] OSC_STAGE_LUA ran" in log \
            and "[view-pan] 12 selected, label at" in log, f"the stage raised: {run}"

        places = [float(x) for x in re.findall(r"\[capture\] camera x=([-\d.e+]+)", log)]
        assert len(places) == 4, f"{len(places)} places of the camera logged: {run}"
        before, moving, at_rest, _ = places
        assert abs(moving - before) > scene["zoom"] / 10 and moving == at_rest, \
            f"{name}: the view went from {before} to {moving}, and stands at {at_rest}: {run}"

        # Textures that were still being read when they were to be drawn, over the whole run:
        # none is drawn as its white stand-in, and no unit and no tree of the map is left out.
        # Kinds that come into view together are waited for together.
        waits = re.findall(r"\[capture\] mesh_textures (stand_ins=(\d+) units_missing=(\d+) "
                           r"props_missing=(\d+) held_back=\d+ waited=(\d+) waits=(\d+).*)", log)
        assert waits, f"no line about textures: {run}"
        kinds, times = map(int, waits[-1][4:])
        ok = not any(map(int, waits[-1][1:4])) and (name != "key" or times < kinds)
        print(f"view-pan-capture ({args.game}, {name}): {waits[-1][0]}{'' if ok else ': NOT READ IN TIME, OR ONE BY ONE'}")
        if not ok:
            bad.append(f"{name} (textures)")

        pictures = {n: read_rgba8_png(run / f"frame_{n}.png")
                    for n in (BEFORE, MOVING, AT_REST, LATER)}
        went, _ = unlike(pictures[BEFORE], pictures[MOVING])
        itself, _ = unlike(pictures[AT_REST], pictures[LATER])
        off, box = unlike(pictures[MOVING], pictures[AT_REST])
        ok = went > 0.05 and off <= 2 * itself + 0.0002
        print(f"view-pan-capture ({args.game}, {name}): x {before:.1f} -> {moving:.1f}; {went:.4f} of the "
              f"picture changed with it, {itself:.5f} changes by itself, and of the moving picture "
              f"{off:.5f} is not where it is at rest{'' if ok else f', in {box}: NOT THE SAME'}")
        if not ok:
            bad.append(name)
    assert not bad, f"not what is there at rest: {', '.join(bad)}: {root}"
    print("view-pan-capture: PASS")
    return 0


if __name__ == "__main__":
    try:
        raise SystemExit(capture_dirs.run(main))
    except (AssertionError, OSError, subprocess.TimeoutExpired) as error:
        print(f"view-pan-capture: FAIL {error}")
        raise SystemExit(1)
