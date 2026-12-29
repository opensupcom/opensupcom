#!/usr/bin/env python3
"""The shadows do not tremble when the camera comes closer, at four places of the map. It goes
from a distance of 80 to 8, and the part of the ground that is lit for shadows has to shrink
with it. At frames 50 and 51 it stands still, and there both the numbers and the picture
have to be the same.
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
EMITTER_FADE = 3  # of 255, per channel
FRAMES = (10, 20, 30, 50, 51)
PLACEMENTS = (
    {"name": "centre", "x": 512.0, "z": 512.0, "yaw": 0.0},
    {"name": "edge", "x": 96.0, "z": 512.0, "yaw": 1.5707963},
    {"name": "upper-right", "x": 864.0, "z": 160.0, "yaw": 0.7853982},
    {"name": "middle-right", "x": 864.0, "z": 512.0,
     "yaw": -0.7853982},
)


def capture(engine: pathlib.Path, output: pathlib.Path,
            placement: dict[str, float | str]) -> pathlib.Path:
    fa_path = os.environ.get("OSC_FA_PATH", "")
    faf_init = os.environ.get("OSC_FAF_INIT", "")
    if not fa_path or not pathlib.Path(fa_path).is_dir():
        print("shadow-zoom capture: OSC_FA_PATH invalid — SKIPPED, not passed")
        raise SystemExit(SKIP)
    if not faf_init or not pathlib.Path(faf_init).is_file():
        print("shadow-zoom capture: OSC_FAF_INIT invalid — SKIPPED, not passed")
        raise SystemExit(SKIP)

    output.mkdir(parents=True, exist_ok=True)
    run = capture_dirs.new_dir(f"{placement['name']}-", output)
    command = [
        str(engine), "--init", faf_init, "--fa-path", fa_path,
        "--map", "/maps/SCMP_009/SCMP_009_scenario.lua",
        "--capture-unit", "ueb0101",
        "--camera-x", str(placement["x"]),
        "--camera-z", str(placement["z"]),
        "--camera-dist", "80", "--camera-target-dist", "8",
        "--camera-yaw", str(placement["yaw"]), "--no-fow",
        "--capture-frames", ",".join(map(str, FRAMES)),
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
        print("shadow-zoom capture: no Vulkan surface — SKIPPED, not passed")
        raise SystemExit(SKIP)
    if result.returncode:
        raise RuntimeError(
            f"engine exited {result.returncode}; retained {run / 'run.log'}\n" +
            "\n".join(log.splitlines()[-30:]))
    for frame in FRAMES:
        if not (run / f"frame_{frame}.png").is_file():
            raise RuntimeError(f"capture wrote no frame {frame}: {run}")
    return run


def parse_fits(log: str) -> dict[int, dict[str, float]]:
    pattern = re.compile(
        r"\[capture\] shadow-fit frame=(\d+) zoom=([-\d.]+) "
        r"world=\(([-\d.]+),([-\d.]+),([-\d.]+)\)\.\."
        r"\(([-\d.]+),([-\d.]+),([-\d.]+)\) "
        r"light=\(([-\d.]+),([-\d.]+),([-\d.]+)\)\.\."
        r"\(([-\d.]+),([-\d.]+),([-\d.]+)\) cells=(\d+)")
    fits: dict[int, dict[str, float]] = {}
    for match in pattern.finditer(log):
        values = list(map(float, match.groups()[1:-1]))
        frame = int(match.group(1))
        fits[frame] = {
            "zoom": values[0],
            "world_x": values[4] - values[1],
            "world_z": values[6] - values[3],
            "light_x": values[10] - values[7],
            "light_y": values[11] - values[8],
            "cells": float(match.group(15)),
        }
        fits[frame]["light_area"] = fits[frame]["light_x"] * fits[frame]["light_y"]
    missing = set(FRAMES) - set(fits)
    if missing:
        raise RuntimeError(f"missing shadow-fit telemetry for frames {sorted(missing)}")
    return fits


def check_zoom_arm(fits: dict[int, dict[str, float]], name: str) -> None:
    samples = [fits[frame] for frame in FRAMES[:3]]
    zooms = [sample["zoom"] for sample in samples]
    areas = [sample["light_area"] for sample in samples]
    if not (zooms[0] > zooms[1] > zooms[2] and zooms[0] > zooms[2] * 2.0):
        raise RuntimeError(
            f"{name}: zoom arm did not span a real inward zoom: {zooms}")
    if any(sample["cells"] < 100 for sample in samples):
        raise RuntimeError(
            f"{name}: camera/heightfield intersection denominator is vacuous: " +
            str([sample["cells"] for sample in samples]))
    if not (areas[0] > areas[1] > areas[2]):
        raise RuntimeError(
            f"{name}: shadow fit expands while the view zooms inward: "
            f"zooms={zooms} light-areas={areas}")
    if areas[2] / areas[0] >= 0.50:
        raise RuntimeError(
            f"{name}: shadow fit barely responds to a >2x inward zoom: "
            f"light-area ratio={areas[2] / areas[0]:.6f}")


def check_control(fits: dict[int, dict[str, float]], run: pathlib.Path,
                  check_pixels: bool) -> int:
    a, b = fits[50], fits[51]
    keys = ("zoom", "world_x", "world_z", "light_x", "light_y", "light_area",
            "cells")
    changed_stats = {key: (a[key], b[key]) for key in keys
                     if abs(a[key] - b[key]) > 1.0e-5}
    if changed_stats:
        raise RuntimeError(f"fixed-zoom fit changed: {changed_stats}")
    if not check_pixels:
        # At the other three places there is water in the picture, which moves, so only the
        # numbers count.
        return -1

    width, height, first = read_rgba8_png(run / "frame_50.png")
    width2, height2, second = read_rgba8_png(run / "frame_51.png")
    if (width, height) != (width2, height2) or width < 1000 or height < 600:
        raise RuntimeError(
            f"control capture dimensions are invalid: {width}x{height}, "
            f"{width2}x{height2}")
    # Without the water at the top.
    x0, x1 = round(width * 0.10), round(width * 0.90)
    y0, y1 = round(height * 0.12), round(height * 0.94)
    changed = 0
    for y in range(y0, y1):
        start = (y * width + x0) * 4
        end = (y * width + x1) * 4
        row_a = first[start:end]
        row_b = second[start:end]
        if row_a == row_b:
            continue
        # The factory's light fades by one or two of 255 a tick. A shadow that moves changes a
        # pixel by tens.
        changed += sum(1 for offset in range(0, len(row_a), 4)
                       if max(abs(row_a[offset + c] - row_b[offset + c])
                              for c in range(3)) > EMITTER_FADE)
    total = (x1 - x0) * (y1 - y0)
    if changed > 10:
        raise RuntimeError(
            f"fixed-zoom caster/shadow crop changed in {changed}/{total} pixels")
    return changed


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--engine", type=pathlib.Path, required=True)
    parser.add_argument("--output", type=pathlib.Path, required=True)
    args = parser.parse_args()
    try:
        results: list[str] = []
        runs: list[pathlib.Path] = []
        for placement in PLACEMENTS:
            run = capture(args.engine, args.output, placement)
            runs.append(run)
            log = (run / "run.log").read_text(encoding="utf-8")
            fits = parse_fits(log)
            check_zoom_arm(fits, str(placement["name"]))
            changed = check_control(
                fits, run, placement["name"] == "centre")
            areas = [fits[frame]["light_area"] for frame in FRAMES[:3]]
            cells = [int(fits[frame]["cells"]) for frame in FRAMES[:3]]
            results.append(
                f"{placement['name']}:areas="
                f"{[round(area, 3) for area in areas]},cells={cells},"
                f"fixed={changed}")
        print("shadow-zoom capture: PASS " + " ".join(results))
        print("shadow-zoom capture artifacts: " +
              ", ".join(map(str, runs)))
    except (OSError, RuntimeError, subprocess.TimeoutExpired) as error:
        print(f"shadow-zoom capture: FAIL: {error}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(capture_dirs.run(main))
