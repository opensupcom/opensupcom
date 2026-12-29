#!/usr/bin/env python3
"""The line where water meets land is drawn. In the picture are deep water, dry land and a long
shore. The program says how many cells the shore crosses and how many corners it has drawn,
and the picture shows that there are water and land.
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
FRAME = 60


def capture(engine: pathlib.Path, output: pathlib.Path) -> pathlib.Path:
    fa_path = os.environ.get("OSC_FA_PATH", "")
    faf_init = os.environ.get("OSC_FAF_INIT", "")
    if not fa_path or not pathlib.Path(fa_path).is_dir():
        print("shoreline capture: OSC_FA_PATH invalid — SKIPPED, not passed")
        raise SystemExit(SKIP)
    if not faf_init or not pathlib.Path(faf_init).is_file():
        print("shoreline capture: OSC_FAF_INIT invalid — SKIPPED, not passed")
        raise SystemExit(SKIP)

    output.mkdir(parents=True, exist_ok=True)
    run = capture_dirs.new_dir("run-", output)
    command = [
        str(engine), "--init", faf_init, "--fa-path", fa_path,
        "--map", "/maps/SCMP_009/SCMP_009_scenario.lua",
        "--camera-x", "650", "--camera-z", "300",
        "--camera-dist", "95", "--camera-yaw", "0",
        "--camera-pitch", "1.20", "--camera-fov", "0.785",
        "--no-fow", "--capture-frames", str(FRAME),
        "--capture-dir", str(run),
    ]
    env = os.environ.copy()
    env["OSC_MUTE_AUDIO"] = "1"
    result = subprocess.run(command, capture_output=True, text=True,
                            env=env, timeout=360)
    log = result.stdout + result.stderr
    (run / "run.log").write_text(log, encoding="utf-8")
    if ("windowing_extensions_not_present" in log or
            "Failed to create Vulkan instance" in log):
        print("shoreline capture: no Vulkan surface — SKIPPED, not passed")
        raise SystemExit(SKIP)
    if result.returncode:
        raise RuntimeError(
            f"engine exited {result.returncode}; retained {run / 'run.log'}\n" +
            "\n".join(log.splitlines()[-30:]))
    if not (run / f"frame_{FRAME}.png").is_file():
        raise RuntimeError(f"capture wrote no frame {FRAME}: {run}")
    return run


def parse_census(log: str) -> tuple[int, int, int, int, int, int, int]:
    match = re.search(
        r"Retail shoreline: (\d+) 2x2 cells \(submerged=(\d+), "
        r"mixed=(\d+), dry=(\d+), ambiguous=(\d+)\), "
        r"(\d+) triangles / (\d+) vertices", log)
    if not match:
        raise RuntimeError("run log has no retail shoreline census")
    values = tuple(map(int, match.groups()))
    cells, submerged, mixed, dry, ambiguous, triangles, vertices = values
    if cells != submerged + mixed + dry:
        raise RuntimeError(f"shoreline census does not partition cells: {values}")
    if cells < 100_000 or submerged < 10_000 or dry < 10_000:
        raise RuntimeError(f"water/dry denominator is vacuous: {values}")
    if mixed < 1_000 or triangles < mixed or vertices != triangles * 3:
        raise RuntimeError(f"shoreline population is implausible: {values}")
    if ambiguous > mixed:
        raise RuntimeError(f"ambiguous population exceeds mixed cells: {values}")
    return values


def parse_submitted_vertices(log: str) -> int:
    matches = re.findall(r"\[capture\] shoreline_draw_vertices=(\d+)", log)
    if len(matches) != 1:
        raise RuntimeError(
            f"expected one shoreline submission sample, found {len(matches)}")
    return int(matches[0])


def population(rgba: bytes, width: int, height: int,
               region: tuple[float, float, float, float],
               predicate) -> tuple[int, int]:
    xa, xb, ya, yb = region
    x0, x1 = round(width * xa), round(width * xb)
    y0, y1 = round(height * ya), round(height * yb)
    matching = 0
    total = (x1 - x0) * (y1 - y0)
    for y in range(y0, y1):
        for x in range(x0, x1):
            offset = (y * width + x) * 4
            if predicate(*rgba[offset:offset + 3]):
                matching += 1
    return matching, total


def check_pixels(png: pathlib.Path) -> tuple[int, int, int, int]:
    width, height, rgba = read_rgba8_png(png)
    if width < 1000 or height < 600:
        raise RuntimeError(f"capture dimensions are implausible: {width}x{height}")
    # Water on the left, land on the right.
    water, water_total = population(
        rgba, width, height, (0.03, 0.22, 0.15, 0.85),
        lambda r, g, b: b > r + 8 and b > g + 3)
    land, land_total = population(
        rgba, width, height, (0.65, 0.90, 0.15, 0.85),
        lambda r, g, b: g > b + 5 and g > r - 5)
    if water / water_total < 0.80:
        raise RuntimeError(
            f"below-plane water arm is absent: {water}/{water_total} blue pixels")
    if land / land_total < 0.50:
        raise RuntimeError(
            f"above-plane dry arm is absent: {land}/{land_total} land pixels")
    return water, water_total, land, land_total


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--engine", type=pathlib.Path, required=True)
    parser.add_argument("--output", type=pathlib.Path, required=True)
    args = parser.parse_args()
    try:
        run = capture(args.engine, args.output)
        log = (run / "run.log").read_text(encoding="utf-8")
        census = parse_census(log)
        submitted = parse_submitted_vertices(log)
        if submitted != census[6]:
            raise RuntimeError(
                f"TShoreline submitted {submitted} vertices, generated {census[6]}")
        water, water_total, land, land_total = check_pixels(
            run / f"frame_{FRAME}.png")
        print(
            "shoreline capture: PASS "
            f"cells={census[0]} submerged={census[1]} mixed={census[2]} "
            f"dry={census[3]} ambiguous={census[4]} triangles={census[5]} "
            f"submitted={submitted} water={water}/{water_total} "
            f"land={land}/{land_total}")
        print(f"shoreline capture artifacts: {run}")
    except (OSError, RuntimeError, subprocess.TimeoutExpired) as error:
        print(f"shoreline capture: FAIL: {error}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(capture_dirs.run(main))
