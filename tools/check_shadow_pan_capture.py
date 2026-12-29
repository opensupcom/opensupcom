#!/usr/bin/env python3
"""The shadows stay in their place on the ground when the camera moves. Two pictures, one right
after the other, are laid over each other by how far the view has moved, and then the dark
parts have to be the same. A run without a movement shows how much they differ anyway.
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
FRAMES = (60, 61)


def capture(engine: pathlib.Path, output: pathlib.Path, pan: float) -> pathlib.Path:
    fa_path = os.environ.get("OSC_FA_PATH", "")
    faf_init = os.environ.get("OSC_FAF_INIT", "")
    if not fa_path or not pathlib.Path(fa_path).is_dir():
        print("shadow-pan capture: OSC_FA_PATH invalid — SKIPPED, not passed")
        raise SystemExit(SKIP)
    if not faf_init or not pathlib.Path(faf_init).is_file():
        print("shadow-pan capture: OSC_FAF_INIT invalid — SKIPPED, not passed")
        raise SystemExit(SKIP)
    run = capture_dirs.new_dir("pan-" if pan else "control-", output)
    command = [
        str(engine), "--init", faf_init, "--fa-path", fa_path,
        "--map", "/maps/SCMP_009/SCMP_009_scenario.lua",
        "--capture-unit", "ueb0101",
        "--camera-x", "512", "--camera-z", "512",
        "--camera-dist", "55", "--camera-yaw", "0",
        "--camera-pitch", "0.9", "--camera-fov", "0.785",
        "--capture-frames", ",".join(map(str, FRAMES)),
        "--capture-dir", str(run),
    ]
    if pan:
        # It stands still until frame 60 and moves once. If it moved all the time a shadow that
        # is one picture late would hardly be seen.
        command += [
            "--camera-pan-x", str(pan), "--camera-pan-z", "0",
            "--camera-pan-frame", str(FRAMES[1]),
        ]
    env = os.environ.copy()
    env["OSC_MUTE_AUDIO"] = "1"
    result = subprocess.run(command, capture_output=True, text=True,
                            env=env, timeout=360)
    log = result.stdout + result.stderr
    (run / "run.log").write_text(log, encoding="utf-8")
    if ("windowing_extensions_not_present" in log or
            "Failed to create Vulkan instance" in log):
        print("shadow-pan capture: no Vulkan surface — SKIPPED, not passed")
        raise SystemExit(SKIP)
    if result.returncode:
        raise RuntimeError(
            f"engine exited {result.returncode}; retained {run / 'run.log'}\n" +
            "\n".join(log.splitlines()[-30:]))
    for frame in FRAMES:
        if not (run / f"frame_{frame}.png").is_file():
            raise RuntimeError(f"missing frame {frame} in {run}")
    return run


def luminance(rgba: bytes, width: int, x: int, y: int) -> int:
    offset = (y * width + x) * 4
    return (rgba[offset] * 3 + rgba[offset + 1] * 6 +
            rgba[offset + 2]) // 10


def analyse(run: pathlib.Path) -> dict[str, float]:
    width, height, first = read_rgba8_png(run / f"frame_{FRAMES[0]}.png")
    width2, height2, second = read_rgba8_png(run / f"frame_{FRAMES[1]}.png")
    if (width, height) != (width2, height2) or width < 1000 or height < 600:
        raise RuntimeError(f"invalid capture dimensions {width}x{height}")

    x0, x1 = int(width * 0.16), int(width * 0.84)
    y0, y1 = int(height * 0.14), int(height * 0.86)
    best: tuple[float, int, int] | None = None
    # How far the picture has moved, measured on the ground.
    for dy in range(-8, 9):
        for dx in range(-110, 111):
            total = samples = 0
            for y in range(y0, y1, 24):
                yy = y + dy
                for x in range(x0, x1, 24):
                    xx = x + dx
                    total += abs(luminance(first, width, x, y) -
                                 luminance(second, width, xx, yy))
                    samples += 1
            score = total / samples
            if best is None or score < best[0]:
                best = (score, dx, dy)
    assert best is not None
    _, dx, dy = best

    total_delta = dark_delta = 0
    samples = dark_samples = dark_changed = 0
    shadow_mask_union = shadow_mask_disagreement = 0
    for y in range(y0, y1, 4):
        yy = y + dy
        for x in range(x0, x1, 4):
            xx = x + dx
            a = luminance(first, width, x, y)
            b = luminance(second, width, xx, yy)
            delta = abs(a - b)
            total_delta += delta
            samples += 1
            # The dark pixels are trees, the building and their shadows.
            if min(a, b) < 75:
                dark_delta += delta
                dark_samples += 1
                dark_changed += delta > 12
            # Darker than any ground there. What only one of the two pictures has, as a part of
            # what either has.
            shadow_a = a < 55
            shadow_b = b < 55
            shadow_mask_union += shadow_a or shadow_b
            shadow_mask_disagreement += shadow_a != shadow_b
    if dark_samples < 10000:
        raise RuntimeError(f"dark/shadow denominator is vacuous: {dark_samples}")
    if shadow_mask_union < 10000:
        raise RuntimeError(
            f"shadow-mask denominator is vacuous: {shadow_mask_union}")
    return {
        "dx": float(dx), "dy": float(dy),
        "mean": total_delta / samples,
        "dark_mean": dark_delta / dark_samples,
        "dark_changed_fraction": dark_changed / dark_samples,
        "dark_samples": float(dark_samples),
        "shadow_mask_disagreement": (
            shadow_mask_disagreement / shadow_mask_union),
        "shadow_mask_union": float(shadow_mask_union),
    }


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--engine", type=pathlib.Path, required=True)
    parser.add_argument("--output", type=pathlib.Path, required=True)
    args = parser.parse_args()
    try:
        args.output.mkdir(parents=True, exist_ok=True)
        control_run = capture(args.engine, args.output, 0.0)
        pan_run = capture(args.engine, args.output, 2.0)
        control = analyse(control_run)
        pan = analyse(pan_run)

        if (abs(control["dx"]) > 0 or abs(control["dy"]) > 0 or
                control["mean"] > 0.20 or
                control["dark_changed_fraction"] > 0.01):
            raise RuntimeError(f"no-pan control moved: {control}")
        if not (60 <= abs(pan["dx"]) <= 100) or abs(pan["dy"]) > 3:
            raise RuntimeError(f"pan translation is implausible: {pan}")
        if (pan["mean"] > 15.0 or pan["dark_mean"] > 19.0 or
                pan["dark_changed_fraction"] > 0.56 or
                pan["shadow_mask_disagreement"] > 0.52):
            raise RuntimeError(
                "translated casters and shadows are incoherent: " + str(pan))
        print(
            "shadow-pan capture: PASS "
            f"control-mean={control['mean']:.3f} "
            f"pan-shift=({pan['dx']:.0f},{pan['dy']:.0f}) "
            f"aligned-mean={pan['mean']:.3f} "
            f"dark-mean={pan['dark_mean']:.3f} "
            f"dark-changed={pan['dark_changed_fraction']:.3f} "
            f"dark-samples={pan['dark_samples']:.0f} "
            f"shadow-mask-disagreement="
            f"{pan['shadow_mask_disagreement']:.3f} "
            f"shadow-mask-union={pan['shadow_mask_union']:.0f}"
        )
        print(f"shadow-pan control artifacts: {control_run}")
        print(f"shadow-pan moving artifacts: {pan_run}")
    except (OSError, RuntimeError, subprocess.TimeoutExpired) as error:
        print(f"shadow-pan capture: FAIL: {error}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(capture_dirs.run(main))
