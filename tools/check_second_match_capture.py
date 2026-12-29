#!/usr/bin/env python3
"""The second match in one run has its own ground. Which texture lies where comes from the
map's file, and must not be kept from the match before.
Two runs that end with a match on the same map:
  subject  begins with map A and goes on to map B, as the lobby does it
  control  begins with map B and goes on to map B
The two last matches have to look alike.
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
FIRST, SECOND = "SCMP_009", "SCMP_016"
FRAME = 480          # past the loading screen's fade, both times
LAUNCH_FRAME = "5"
# Of the frame: within the map, and beside the panels.
REGION = (0.32, 0.20, 0.68, 0.80)
# The mean difference of a channel, of 255: 0.2 when it is right, and 16.5 with the other map's.
LIMIT = 3.0
# How much the picture varies in itself, because an empty one would always be alike.
MIN_DETAIL = 5.0

LAUNCH = """
local s = '/maps/{0}/{0}_scenario.lua'
LaunchSinglePlayerSession({{
    ScenarioFile = s, GameOptions = {{ ScenarioFile = s }},
    PlayerOptions = {{
        [1] = {{ Human = true, PlayerName = 'One', Faction = 1, Team = 1,
                StartSpot = 1 }},
        [2] = {{ Human = true, PlayerName = 'Two', Faction = 1, Team = 2,
                StartSpot = 2 }},
    }},
}})
"""


def second_match(engine: pathlib.Path, first: str, output: pathlib.Path,
                 fa_path: str, init: str) -> pathlib.Path:
    env = os.environ.copy()
    env["OSC_MUTE_AUDIO"] = "1"
    env["OSC_STAGE_UI_FRAME"] = LAUNCH_FRAME
    env["OSC_STAGE_UI_LUA"] = LAUNCH.format(SECOND)
    result = subprocess.run(
        [str(engine), "--init", init, "--fa-path", fa_path,
         "--map", f"/maps/{first}/{first}_scenario.lua", "--no-fow",
         "--camera-dist", "99999",  # and no zoom to the commander at the start
         "--capture-frames", str(FRAME), "--capture-dir", str(output)],
        env=env, text=True, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
        timeout=300)
    log = output / "run.log"
    log.write_text(result.stdout, encoding="utf-8")
    if ("windowing_extensions_not_present" in result.stdout or
            "Failed to create Vulkan instance" in result.stdout):
        print("second-match capture: no Vulkan surface — SKIPPED, not passed")
        raise SystemExit(SKIP)
    if result.returncode:
        raise RuntimeError(f"engine exited {result.returncode}; see {log}")
    # First: there were two matches.
    if result.stdout.count("Terrain blend maps:") != 2 or \
            result.stdout.count("=== The match has started ===") != 2:
        raise RuntimeError(f"the second match did not start; see {log}")
    return output / f"frame_{FRAME}.png"


def region(path: pathlib.Path) -> list[int]:
    width, height, pixels = read_rgba8_png(path)
    x0, y0, x1, y1 = REGION
    out: list[int] = []
    for y in range(int(height * y0), int(height * y1), 4):
        for x in range(int(width * x0), int(width * x1), 4):
            at = (y * width + x) * 4
            out.extend(pixels[at:at + 3])
    return out


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--engine", required=True, type=pathlib.Path)
    parser.add_argument("--output", required=True, type=pathlib.Path)
    args = parser.parse_args()
    fa_path = os.environ.get("OSC_FA_PATH", "")
    init = os.environ.get("OSC_FAF_INIT", "") or os.environ.get("OSC_INIT", "")
    if not pathlib.Path(fa_path or "/nonexistent").is_dir() or \
            not pathlib.Path(init or "/nonexistent").is_file():
        print("second-match capture: game install unavailable; source "
              ".opensupcom.env — SKIPPED, not passed")
        return SKIP

    subject = region(second_match(
        args.engine, FIRST, capture_dirs.new_dir("subject-", args.output),
        fa_path, init))
    control = region(second_match(
        args.engine, SECOND, capture_dirs.new_dir("control-", args.output),
        fa_path, init))
    if len(subject) != len(control):
        raise RuntimeError("the two captures differ in size")
    mean = sum(control) / len(control)
    detail = sum(abs(v - mean) for v in control) / len(control)
    if detail < MIN_DETAIL:
        raise RuntimeError(f"control shows no terrain (detail {detail:.1f}); "
                           f"inspect {args.output}")
    difference = sum(abs(a - b) for a, b in zip(subject, control)) / len(control)
    print(f"{SECOND} after {FIRST} against {SECOND} after {SECOND}: "
          f"difference {difference:.2f} (limit {LIMIT}), detail {detail:.1f}")
    if difference > LIMIT:
        print("FAIL: the second match is not painted like the same map "
              "started fresh")
        return 1
    print("second-match capture: OK")
    return 0


if __name__ == "__main__":
    try:
        sys.exit(capture_dirs.run(main))
    except (RuntimeError, subprocess.TimeoutExpired) as error:
        print(f"FAIL: {error}")
        sys.exit(1)
