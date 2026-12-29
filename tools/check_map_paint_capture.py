#!/usr/bin/env python3
"""What is painted on the map (rings, lines) lies at the right place, near and far. Compared
with the same picture without it.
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
FRAME = 60
DISTANCES = (70, 210)


def capture(engine: pathlib.Path, root: pathlib.Path, distance: int,
            painted: bool) -> tuple[dict, str]:
    fa_path = os.environ.get("OSC_FA_PATH", "")
    faf_init = os.environ.get("OSC_FAF_INIT", "")
    if not pathlib.Path(fa_path).is_dir() or not pathlib.Path(faf_init).is_file():
        print("map-paint capture: current FAF environment is absent; source "
              "./.opensupcom.env — SKIPPED, not passed")
        raise SystemExit(SKIP)
    run_dir = capture_dirs.new_dir(f"{'paint' if painted else 'control'}-d{distance}-", root)
    command = [
        str(engine), "--init", faf_init, "--fa-path", fa_path,
        "--map", "/maps/SCMP_009/SCMP_009_scenario.lua",
        "--camera-x", "512", "--camera-z", "512",
        "--camera-dist", str(distance), "--camera-yaw", "0",
        "--camera-pitch", "0.9", "--camera-fov", "0.785",
        "--no-fow", "--capture-frames", str(FRAME),
        "--capture-dir", str(run_dir),
    ]
    if painted:
        command.append("--capture-map-paint")
    environment = os.environ.copy()
    environment["OSC_MUTE_AUDIO"] = "1"
    result = subprocess.run(command, capture_output=True, text=True,
                            env=environment, timeout=300)
    log = result.stdout + result.stderr
    (run_dir / "run.log").write_text(log, encoding="utf-8")
    if ("windowing_extensions_not_present" in log or
            "Failed to create Vulkan instance" in log):
        print("map-paint capture: no Vulkan surface — SKIPPED, not passed")
        raise SystemExit(SKIP)
    if result.returncode != 0:
        raise RuntimeError(
            f"engine exited {result.returncode}; inspect {run_dir / 'run.log'}\n" +
            "\n".join(log.splitlines()[-30:]))
    return read_manifest(run_dir / "manifest.tsv", FRAME), log


def changed_bounds(paint: dict, control: dict) -> tuple[
        int, float, float, float, int, float, int]:
    pw, ph, pp = read_rgba8_png(paint["png"])
    cw, ch, cp = read_rgba8_png(control["png"])
    if (pw, ph) != (cw, ch):
        raise RuntimeError("paint/control capture dimensions differ")
    xs: list[int] = []
    ys: list[int] = []
    paint_xs: list[int] = []
    paint_ys: list[int] = []
    control_color_pixels = 0
    delta_sum = 0
    for y in range(ph):
        for x in range(pw):
            offset = (y * pw + x) * 4
            delta = sum(abs(pp[offset + c] - cp[offset + c]) for c in range(3))
            if delta >= 36:
                xs.append(x)
                ys.append(y)
                delta_sum += delta
            pr, pg, pb = pp[offset:offset + 3]
            cr, cg, cb = cp[offset:offset + 3]
            # In strong colours that the map does not have. Icons of deposits can be such a
            # yellow too, at the same pixels in both pictures, so only what the other one lacks
            # counts.
            if delta >= 36 and (
                    (pr > 200 and pb > 200 and pg < 80) or
                    (pr > 200 and pg > 200 and pb < 80) or
                    (pg > 180 and pb > 180 and pr < 80)):
                paint_xs.append(x)
                paint_ys.append(y)
            if ((cr > 200 and cb > 200 and cg < 80) or
                    (cr > 200 and cg > 200 and cb < 80) or
                    (cg > 180 and cb > 180 and cr < 80)):
                control_color_pixels += 1
    if not xs:
        return 0, 0.0, 0.0, 0.0, 0, 0.0, control_color_pixels
    paint_extent = (float(max(max(paint_xs) - min(paint_xs) + 1,
                              max(paint_ys) - min(paint_ys) + 1))
                    if paint_xs else 0.0)
    return (len(xs), float(max(xs) - min(xs) + 1),
            float(max(ys) - min(ys) + 1), delta_sum / (len(xs) * 3),
            len(paint_xs), paint_extent, control_color_pixels)


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--engine", type=pathlib.Path, required=True)
    parser.add_argument("--output", type=pathlib.Path, required=True)
    args = parser.parse_args()
    try:
        if not args.engine.is_file():
            raise RuntimeError(f"engine does not exist: {args.engine}")
        args.output.mkdir(parents=True, exist_ok=True)
        measurements = []
        for distance in DISTANCES:
            paint, log = capture(args.engine, args.output, distance, True)
            control, _ = capture(args.engine, args.output, distance, False)
            rows = re.findall(r"map_paint primitives=(\d+) segments=(\d+)", log)
            if not rows or rows[-1] != ("3", "53"):
                raise RuntimeError(
                    f"distance {distance}: expected 3 primitives / 53 segments, "
                    f"got {rows[-1] if rows else 'no census'}")
            (count, width, height, mean, color_count, color_extent,
             control_colors) = changed_bounds(paint, control)
            if count < 100 or mean < 12.0:
                raise RuntimeError(
                    f"distance {distance}: matched control sees only {count} "
                    f"changed pixels at mean RGB delta {mean:.3f}")
            if color_count < 100:
                raise RuntimeError(
                    f"distance {distance}: authored-color mask has "
                    f"{color_count} painted pixels but {control_colors} in "
                    "the matched control")
            measurements.append((count, width, height, mean, color_count,
                                 color_extent, paint["png"], control["png"]))

        near, far = measurements
        near_extent = near[5]
        far_extent = far[5]
        if near_extent < far_extent * 2.0:
            raise RuntimeError(
                f"world-space zoom property failed: near extent {near_extent:.1f}px, "
                f"far extent {far_extent:.1f}px")
        print("map-paint capture: PASS "
              f"near={near[0]}diff/{near[4]}paint/{near_extent:.1f}px/"
              f"mean{near[3]:.2f} "
              f"far={far[0]}diff/{far[4]}paint/{far_extent:.1f}px/"
              f"mean{far[3]:.2f} "
              "census=3 primitives/53 segments")
        print("map-paint artifacts:")
        for measurement in measurements:
            print(f"  paint={measurement[6]} control={measurement[7]}")
        return 0
    except (OSError, RuntimeError, subprocess.TimeoutExpired) as error:
        print(f"map-paint capture: FAIL: {error}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    raise SystemExit(capture_dirs.run(main))
