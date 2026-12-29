#!/usr/bin/env python3
"""There is fog without asking for it, as in retail. Two pictures of the same scene, one
friendly unit and two enemy tanks, of which only one is in sight:
  default  the tank out of sight is not drawn, the other one is
  optout   with --no-fow both are drawn
And the two pictures differ, because the fog makes the ground darker.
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
# The units are put there after the first black frames. An army finds a new unit when its turn
# to look comes, one army a tick, so on this map up to ten ticks or 60 frames later. Both frames
# are past that.
ARM_FRAME = 120
FRAME = 180
# Both are checked.
FRAMES = (ARM_FRAME, FRAME)
MAP = "/maps/SCMP_009/SCMP_009_scenario.lua"
CENSUS = re.compile(
    r"\[FOW-CENSUS\] bp=(?P<bp>\S+) total=(?P<total>\d+) "
    r"own_allied=(?P<own>\d+) enemies=(?P<enemies>\d+) "
    r"enemy_intel=(?P<intel>\d+) submitted=(?P<submitted>\d+) "
    r"culled_fow=(?P<fow>\d+) culled_other=(?P<other>\d+)"
)
# The numbers belong to the picture named in the line above them.
CAPTURED = re.compile(r"\[capture\] frame (?P<frame>\d+) \d+x\d+ ")

# The fog darkens most of the picture. A tank more or less is far below one percent.
MIN_CHANGED_FRACTION = 0.20
MAX_CHANGED_FRACTION = 0.97
MIN_MEAN_CHANNEL_DELTA = 8.0

# With fog one of two is drawn, without it both.
EXPECT_DEFAULT = {"bp": "uel0101", "total": 2, "own": 0, "enemies": 2,
                  "intel": 1, "submitted": 1, "fow": 1, "other": 0}
EXPECT_OPTOUT = {"bp": "uel0101", "total": 2, "own": 0, "enemies": 2,
                 "intel": 0, "submitted": 2, "fow": 0, "other": 0}


def require_environment() -> tuple[pathlib.Path, pathlib.Path]:
    fa = pathlib.Path(os.environ.get("OSC_FA_PATH", ""))
    init = pathlib.Path(os.environ.get("OSC_FAF_INIT", ""))
    if not fa.is_dir() or not init.is_file():
        print("fow-vision capture: game install unavailable; source the "
              "repository .opensupcom.env — SKIPPED, not passed")
        raise SystemExit(SKIP)
    if not os.environ.get("VK_ICD_FILENAMES"):
        print("fow-vision capture: VK_ICD_FILENAMES is unset — SKIPPED, not passed")
        raise SystemExit(SKIP)
    return fa, init


def run(engine: pathlib.Path, root: pathlib.Path, stage: str,
        fa: pathlib.Path, init: pathlib.Path, label: str,
        extra: list[str]) -> tuple[pathlib.Path, str]:
    out = capture_dirs.new_dir(f"{label}-", root)
    command = [
        str(engine), "--init", str(init), "--fa-path", str(fa),
        "--map", MAP,
        "--camera-x", "754", "--camera-z", "240",
        "--camera-dist", "105", "--camera-yaw", "0",
        "--camera-pitch", "0.9", "--camera-fov", "0.785",
        "--capture-frames", ",".join(str(f) for f in FRAMES),
        "--capture-dir", str(out),
        *extra,
    ]
    env = os.environ.copy()
    env["OSC_MUTE_AUDIO"] = "1"
    env["OSC_STAGE_LUA"] = stage
    env["OSC_FOW_CENSUS_BP"] = "uel0101"
    # The units themselves and not their icons.
    env["OSC_STAGE_UI_FRAME"] = "1"
    env["OSC_STAGE_UI_LUA"] = "ConExecute('ui_NisRenderIcons false')"
    result = subprocess.run(command, capture_output=True, text=True,
                            env=env, timeout=300)
    log = result.stdout + result.stderr
    (out / "run.log").write_text(log, encoding="utf-8")
    if ("windowing_extensions_not_present" in log or
            "Failed to create Vulkan instance" in log):
        print("fow-vision capture: no window/Vulkan surface — SKIPPED, not passed")
        raise SystemExit(SKIP)
    if result.returncode:
        tail = "\n".join(log.splitlines()[-30:])
        raise RuntimeError(f"{label} exited {result.returncode}; inspect "
                           f"{out / 'run.log'}\n{tail}")
    if "[stage-ui] OSC_STAGE_UI_LUA ran at frame 1 " not in log:
        raise RuntimeError(f"mesh-mode fixture did not run: {out}")
    png = out / f"frame_{FRAME}.png"
    if not png.is_file():
        raise RuntimeError(f"{label} retained no frame: {png}")
    return png, log


def parse_censuses(log: str) -> dict[int, dict[str, int | str]]:
    """The numbers of every picture, by its frame, so that one from another moment cannot pass
    for the right one.
    """
    frame: int | None = None
    censuses: dict[int, dict[str, int | str]] = {}
    for line in log.splitlines():
        captured = CAPTURED.search(line)
        if captured:
            frame = int(captured.group("frame"))
            continue
        row = CENSUS.search(line)
        if not row:
            continue
        if frame is None:
            raise RuntimeError(
                "a FOW submission census was emitted before any frame was "
                "retained; the census can no longer be attributed to a frame")
        values: dict[str, int | str] = {"bp": row.group("bp")}
        for key in ("total", "own", "enemies", "intel", "submitted",
                    "fow", "other"):
            values[key] = int(row.group(key))
        censuses[frame] = values
    if not censuses:
        raise RuntimeError("run emitted no FOW submission census")
    return censuses


def require_census(label: str, log: str, expected: dict[str, int | str],
                   artifacts: pathlib.Path, message: str) -> str:
    """Every picture must have the expected numbers. It says how many pictures there were."""
    censuses = parse_censuses(log)
    if set(censuses) != set(FRAMES):
        raise RuntimeError(
            f"{label}: expected a census at each of {sorted(FRAMES)}; got "
            f"{sorted(censuses)}; inspect {artifacts / 'run.log'}")
    for frame in sorted(censuses):
        if censuses[frame] != expected:
            raise RuntimeError(
                f"{message} at frame {frame} of {sorted(FRAMES)}; "
                f"census={censuses[frame]}, expected={expected}; the other "
                f"frames read "
                f"{ {f: c for f, c in censuses.items() if f != frame} }; "
                f"inspect {artifacts / 'run.log'}")
    return (f"{len(censuses)} of {len(FRAMES)} captured frames agree "
            f"(total={expected['total']} submitted={expected['submitted']} "
            f"culled_fow={expected['fow']})")


def compare(off: pathlib.Path, on: pathlib.Path) -> str:
    width, height, a = read_rgba8_png(off)
    fw, fh, b = read_rgba8_png(on)
    if (width, height) != (fw, fh):
        raise RuntimeError(f"capture dimensions differ: {width}x{height} vs {fw}x{fh}")
    changed = 0
    delta = 0
    pixels = width * height
    for offset in range(0, len(a), 4):
        d = sum(abs(a[offset + c] - b[offset + c]) for c in range(3))
        if d:
            changed += 1
            delta += d
    fraction = changed / pixels
    mean = delta / (pixels * 3)
    if (fraction < MIN_CHANGED_FRACTION or
            fraction > MAX_CHANGED_FRACTION or
            mean < MIN_MEAN_CHANNEL_DELTA):
        raise RuntimeError(
            "frame.fx::Vision overlay is absent, too weak, or covers the "
            "entire frame (default-on must visibly differ from --no-fow): "
            f"changed={changed}/{pixels} ({fraction:.6f}, minimum "
            f"{MIN_CHANGED_FRACTION:.6f}, maximum {MAX_CHANGED_FRACTION:.6f}), "
            f"mean-channel-delta={mean:.6f}/255 (minimum "
            f"{MIN_MEAN_CHANNEL_DELTA:.6f}); inspect {off} and {on}"
        )
    return (f"changed={changed}/{pixels} ({fraction:.6f}) "
            f"mean-channel-delta={mean:.6f}/255")


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--engine", required=True, type=pathlib.Path)
    parser.add_argument("--stage", required=True, type=pathlib.Path)
    parser.add_argument("--output", required=True, type=pathlib.Path)
    args = parser.parse_args()
    if not args.engine.is_file() or not args.stage.is_file():
        raise RuntimeError("engine or stage fixture is missing")
    fa, init = require_environment()
    args.output.mkdir(parents=True, exist_ok=True)
    stage = args.stage.read_text(encoding="utf-8")

    # With fog.
    default_png, default_log = run(args.engine, args.output, stage, fa, init,
                                   "default", [])
    default_stability = require_census(
        "default", default_log, EXPECT_DEFAULT, default_png.parent,
        "default (no flag) did not engage fog — expected the retail default "
        "to cull the out-of-vision enemy")

    # Without.
    optout_png, optout_log = run(args.engine, args.output, stage, fa, init,
                                 "optout", ["--no-fow"])
    optout_stability = require_census(
        "optout", optout_log, EXPECT_OPTOUT, optout_png.parent,
        "--no-fow did not disable fog")

    # And that is seen.
    visual = compare(optout_png, default_png)
    print("fow-vision capture: PASS default(ON) enemy submitted=1/2 hidden=1/2; "
          "--no-fow submitted=2/2 hidden=0/2; " + visual)
    print(f"fow-vision population: default {default_stability}; "
          f"optout {optout_stability}")
    print(f"fow-vision artifacts: {default_png} {optout_png}")
    return 0


if __name__ == "__main__":
    try:
        raise SystemExit(capture_dirs.run(main))
    except (OSError, RuntimeError, subprocess.TimeoutExpired) as error:
        print(f"fow-vision capture: FAIL: {error}", file=sys.stderr)
        raise SystemExit(1)
