#!/usr/bin/env python3
"""A match that is started from the lobby shows the world, and nothing black lies in front of
it. If more than half of the picture is quite black it fails.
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
# gamemain.lua ends the start of a match with UIZoomTo(avatars, 1), which shows a commander with
# 20 ogrids to each side (exe 0x0086ce20).
LOOK = """
local at = GetArmyAvatars()[1]:GetPosition()
local s = GetCamera('WorldCamera'):SaveSettings()
LOG('[start-camera] zoom='..s.Zoom..' off='..
    math.max(math.abs(s.Focus[1] - at[1]), math.abs(s.Focus[3] - at[3])))
-- What an attack on the ground opens in FAF, so that it can be dragged wider. It asks
-- for the view under the mouse, beginning with `depth > nil`.
local view = import('/lua/ui/game/worldview.lua').GetTopmostWorldViewAt(
    GetFrame(0).Width() / 2, GetFrame(0).Height() / 2)
LOG('[area-attack] ' .. tostring(pcall(function()
    import('/lua/ui/controls/draggers/radial.lua').RadialDragger(view, function() end, 'LBUTTON', 4)
end)))
"""


# Vanilla's gamemain.lua selects the commander whether its panels are there or not (FAF's waits
# for them). In a capture the clock does not count the load, so here the engine has to tell the
# scripts again: the tab of what it builds, not of itself.
VANILLA = """
ForkThread(function()
    WaitSeconds(12)
    local orders, builds = 0, 0
    for _, row in import('/lua/ui/game/orders.lua').controls.orderButtonGrid._items do
        for _, c in row do if c and c._order and not c:IsDisabled() then orders = orders + 1 end end
    end
    local shown = import('/lua/ui/game/construction.lua').controls.choices
    for _, c in shown.Items or {} do builds = builds + 1 end
    LOG('[start-panel] selected='..table.getn(GetSelectedUnits() or {})..' orders='..orders..' builds='..builds)
end)
local s = '/maps/SCMP_009/SCMP_009_scenario.lua'
LaunchSinglePlayerSession({ScenarioFile = s, GameOptions = {ScenarioFile = s}, PlayerOptions = {
    [1] = {Human = true, PlayerName = 'One', Faction = 1, Team = 1, StartSpot = 1},
    [2] = {Human = false, AIPersonality = 'adaptive', PlayerName = 'Two', Faction = 2, Team = 2, StartSpot = 2}}})
"""


def panel_filled(log: str) -> bool:
    seen = re.search(r"\[start-panel\] selected=1 orders=([1-9]\d*) builds=([2-9]|\d\d)", log)
    line = re.search(r"\[start-panel\].*", log)
    print(f"lobby-world: {'PASS' if seen else 'FAIL'} vanilla: the commander's panel is "
          f"filled at the start: {line[0] if line else 'nothing logged'}")
    return seen is not None


def at_commander(log: str) -> bool:
    seen = re.search(r"\[start-camera\] zoom=([\d.]+) off=([\d.e-]+)", log)
    passed = seen is not None and abs(float(seen[1]) - 40) < 1 and float(seen[2]) < 1
    print(f"lobby-world: {'PASS' if passed else 'FAIL'} the match starts at the "
          f"commander, 40 ogrids wide: {seen[0] if seen else 'nothing logged'}")
    return passed


def area_attack(log: str) -> bool:
    seen = re.search(r"\[area-attack\].*", log)
    passed = seen is not None and seen[0].startswith("[area-attack] true")
    print(f"lobby-world: {'PASS' if passed else 'FAIL'} an attack on the ground can be dragged "
          f"wider: {seen[0] if seen else 'nothing logged'}")
    return passed


def score(log: str, png: Path) -> int:
    # First: it is a match and not a menu.
    started = log.rfind("Session started.")
    game = log.rfind("GameState: loading -> game")
    if started < 0 or game < started:
        print("lobby-world: SKIP — no completed session (both markers required)")
        return SKIP

    # Not an earlier picture of the menu.
    captures = list(re.finditer(
        r"\[capture\] frame (\d+) (\d+)x(\d+) black=[^\n]+? -> ([^\r\n]+)", log))
    matching = [m for m in captures if Path(m[4]).resolve() == png.resolve()]
    if len(matching) != 1 or matching[0].start() < game:
        print("lobby-world: FAIL — image must be a logged post-launch capture")
        return 1

    width, height, rgba = read_rgba8_png(png)
    capture = matching[0]
    if (width, height) != (int(capture[2]), int(capture[3])):
        print("lobby-world: FAIL — image dimensions do not match capture log")
        return 1
    pixels = width * height
    black = sum(rgba[i] == rgba[i + 1] == rgba[i + 2] == 0
                for i in range(0, len(rgba), 4))
    passed = black / pixels < 0.5
    print(f"lobby-world: {'PASS' if passed else 'FAIL'} frame={capture[1]} "
          f"exact-black={black}/{pixels} ({100 * black / pixels:.3f}%) "
          f"population=full-frame-post-launch bound=<50%")
    print(f"lobby-world: image={png}")
    return 0 if passed else 1


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--engine", type=Path, help="run the hidden lobby fixture")
    parser.add_argument("--log", type=Path, help="score an existing log + PNG")
    parser.add_argument("--png", type=Path)
    args = parser.parse_args()
    if args.engine:
        if args.log or args.png:
            parser.error("use --engine OR --log with --png")
        init, fa = os.getenv("OSC_FAF_INIT"), os.getenv("OSC_FA_PATH")
        if not init or not fa or not Path(init).is_file() or not Path(fa).is_dir():
            print("lobby-world: SKIP — FAF init and FA installation required")
            return SKIP
        work = capture_dirs.new_dir("osc685-lobby-world-")
        log_path = work / "run.log"
        command = [str(args.engine.resolve()), "--init", init, "--fa-path", fa,
                   "--capture-lobby-launch", "--capture-frames", "900",
                   "--capture-dir", str(work)]
        # Both belong together.
        faf = os.getenv("OSC_FAF_PATH")
        if faf:
            command += ["--faf-data", faf]
        print(f"lobby-world: init={init} faf={faf} log={log_path}", flush=True)
        with log_path.open("w", encoding="utf-8") as output:
            result = subprocess.run(command, stdin=subprocess.DEVNULL,
                                    stdout=output, stderr=subprocess.STDOUT,
                                    env=dict(os.environ, OSC_STAGE_UI_FRAME="890",
                                             OSC_STAGE_UI_LUA=LOOK),
                                    timeout=240)
        log = log_path.read_text(errors="replace", encoding="utf-8")
        verdict = score(log, work / "frame_900.png")
        if verdict == 0 and (result.returncode != 0 or "[error]" in log):
            print("lobby-world: FAIL — engine returned an error; inspect run.log")
            return 1
        if verdict == 0 and not all([at_commander(log), area_attack(log)]):
            verdict = 1
        vanilla = os.getenv("OSC_VANILLA_INIT")
        if verdict != SKIP and vanilla and Path(vanilla).is_file():
            run = subprocess.run(
                [str(args.engine.resolve()), "--init", vanilla, "--fa-path", fa,
                 "--capture-frames", "900", "--capture-dir", str(work / "vanilla")],
                stdin=subprocess.DEVNULL, capture_output=True, text=True, errors="replace",
                env=dict(os.environ, OSC_STAGE_UI_FRAME="5", OSC_STAGE_UI_LUA=VANILLA), timeout=240)
            (work / "vanilla.log").write_text(run.stdout + run.stderr, encoding="utf-8")
            if not panel_filled(run.stdout + run.stderr):
                return 1
        return verdict
    if not args.log or not args.png:
        parser.error("supply --engine OR --log with --png")
    return score(args.log.read_text(errors="replace", encoding="utf-8"), args.png)


if __name__ == "__main__":
    try:
        raise SystemExit(capture_dirs.run(main))
    except (OSError, RuntimeError, ValueError, subprocess.TimeoutExpired) as error:
        print(f"lobby-world: FAIL — {error}")
        raise SystemExit(1)
