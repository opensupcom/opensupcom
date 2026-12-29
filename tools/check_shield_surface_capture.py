#!/usr/bin/env python3
"""The dome of a UEF shield. Two runs with the same generator, in one of which its shield is
switched off by the game's own function. The dome has to add blue, must not darken what lies
behind it, and has to move.
"""
from __future__ import annotations

import argparse
import json
import os
import pathlib
import subprocess
import sys

import capture_dirs
from check_water_surface_capture import read_manifest, read_rgba8_png


SKIP = 77


def run_capture(engine: pathlib.Path, output: pathlib.Path, contract: dict,
                with_shield: bool) -> tuple[pathlib.Path, str]:
    fa_path = os.environ.get("OSC_FA_PATH", "")
    faf_init = os.environ.get("OSC_FAF_INIT", "")
    if not fa_path or not pathlib.Path(fa_path).is_dir():
        print("shield-surface capture: OSC_FA_PATH is absent or invalid; "
              "source ./.opensupcom.env — SKIPPED, not passed")
        raise SystemExit(SKIP)
    if not faf_init or not pathlib.Path(faf_init).is_file():
        print("shield-surface capture: OSC_FAF_INIT is absent or invalid; "
              "source ./.opensupcom.env — SKIPPED, not passed")
        raise SystemExit(SKIP)
    if not engine.is_file():
        raise RuntimeError(f"engine does not exist: {engine}")

    output.mkdir(parents=True, exist_ok=True)
    run_dir = capture_dirs.new_dir("shield-" if with_shield else "control-", output)
    camera = contract["camera"]
    frames = [int(value) for value in contract["frames"]]
    command = [
        str(engine), "--init", faf_init, "--fa-path", fa_path,
        "--map", contract["map"],
        "--camera-x", str(camera["x"]),
        "--camera-z", str(camera["z"]),
        "--camera-dist", str(camera["distance"]),
        "--camera-yaw", str(camera["yaw"]),
        "--camera-pitch", str(camera["pitch"]),
        "--camera-fov", str(camera["fov"]),
        "--no-fow", "--capture-frames", ",".join(map(str, frames)),
        "--capture-dir", str(run_dir),
        "--capture-unit", contract["unit"],
    ]
    if not with_shield:
        command.append("--capture-unit-disable-shield")
    environment = os.environ.copy()
    environment["OSC_MUTE_AUDIO"] = "1"
    result = subprocess.run(command, capture_output=True, text=True,
                            env=environment, timeout=300)
    log = result.stdout + result.stderr
    (run_dir / "run.log").write_text(log, encoding="utf-8")
    if ("windowing_extensions_not_present" in log or
            "Failed to create Vulkan instance" in log):
        print("shield-surface capture: no window/Vulkan surface; run on a "
              "desktop session — SKIPPED, not passed")
        raise SystemExit(SKIP)
    if result.returncode != 0:
        tail = "\n".join(log.splitlines()[-30:])
        raise RuntimeError(
            f"engine exited {result.returncode}; retained log "
            f"{run_dir / 'run.log'}\n{tail}")
    return run_dir / "manifest.tsv", log


def sampled_dome(contract: dict, width: int, height: int):
    region = contract["dome_region"]
    cx = width * float(region["center_x_fraction"])
    cy = height * float(region["center_y_fraction"])
    rx = width * float(region["radius_x_fraction"])
    ry = height * float(region["radius_y_fraction"])
    exclusion_x = width * float(region["center_exclusion_x_fraction"])
    exclusion_y = height * float(region["center_exclusion_y_fraction"])
    step = int(region.get("sample_step", 4))
    for y in range(max(0, round(cy - ry)), min(height, round(cy + ry)) + 1,
                   step):
        for x in range(max(0, round(cx - rx)), min(width, round(cx + rx)) + 1,
                       step):
            ellipse = ((x - cx) / rx) ** 2 + ((y - cy) / ry) ** 2
            center = ((x - cx) / exclusion_x) ** 2 + \
                     ((y - cy) / exclusion_y) ** 2
            if ellipse <= 1.0 and center >= 1.0:
                yield x, y


def pixel_metrics(contract: dict, shield_rows: list[dict],
                  control_rows: list[dict]) -> None:
    decoded = []
    for shield, control in zip(shield_rows, control_rows):
        sw, sh, shield_pixels = read_rgba8_png(shield["png"])
        cw, ch, control_pixels = read_rgba8_png(control["png"])
        if (sw, sh) != (cw, ch):
            raise RuntimeError("shield and control capture sizes differ")
        if (sw, sh) != (shield["width"], shield["height"]):
            raise RuntimeError("PNG dimensions disagree with manifest")
        decoded.append((sw, sh, shield_pixels, control_pixels))

    width, height = decoded[0][:2]
    if any(item[:2] != (width, height) for item in decoded):
        raise RuntimeError("temporal capture sizes differ")
    points = list(sampled_dome(contract, width, height))
    if len(points) < 1000:
        raise RuntimeError(f"dome sample has only {len(points)} pixels")

    # In the last picture, when its pattern has moved.
    _, _, shield_late, control_late = decoded[-1]
    absolute_delta = 0
    dark = 0
    blue = 0
    blue_minus_red = 0
    for x, y in points:
        offset = (y * width + x) * 4
        sd = shield_late[offset:offset + 3]
        cd = control_late[offset:offset + 3]
        absolute_delta += sum(abs(sd[channel] - cd[channel])
                              for channel in range(3))
        dark += sum(sd) < sum(cd) - int(contract["dark_sum_margin"])
        blue += sd[2] > cd[2] + int(contract["blue_channel_margin"])
        blue_minus_red += (sd[2] - cd[2]) - (sd[0] - cd[0])

    count = len(points)
    mean_delta = absolute_delta / (count * 3)
    dark_fraction = dark / count
    blue_fraction = blue / count
    mean_blue_minus_red = blue_minus_red / count
    if mean_delta < float(contract["min_mean_delta"]):
        raise RuntimeError(
            f"shield disappeared: mean RGB delta {mean_delta:.6f} < "
            f"{float(contract['min_mean_delta']):.6f}")
    if dark_fraction > float(contract["max_dark_fraction"]):
        raise RuntimeError(
            f"shield darkens the scene: {dark}/{count} pixels "
            f"({dark_fraction:.6f}) > {float(contract['max_dark_fraction']):.6f}")
    if (blue_fraction < float(contract["min_blue_fraction"]) or
            mean_blue_minus_red < float(contract["min_mean_blue_minus_red"])):
        raise RuntimeError(
            f"authored blue shield contribution is absent: blue={blue}/{count} "
            f"({blue_fraction:.6f}), mean(B-R)={mean_blue_minus_red:.6f}")

    # What changes between two pictures, without what changes in the other run as well. Between
    # all neighbours, so that no single pair decides.
    large_margin = int(contract["temporal_large_sum_margin"])
    temporal_series = []
    for earlier, later in zip(decoded, decoded[1:]):
        _, _, shield_first, control_first = earlier
        _, _, shield_next, control_next = later
        temporal_delta = 0
        temporal_large = 0
        for x, y in points:
            offset = (y * width + x) * 4
            delta = sum(abs(
                (shield_first[offset + channel] -
                 control_first[offset + channel]) -
                (shield_next[offset + channel] -
                 control_next[offset + channel]))
                        for channel in range(3))
            temporal_delta += delta
            temporal_large += delta >= large_margin
        temporal_series.append((temporal_delta / (count * 3),
                                temporal_large / count,
                                temporal_large))

    weakest_mean = min(item[0] for item in temporal_series)
    weakest_large = min(item[1] for item in temporal_series)
    if (weakest_mean < float(contract["temporal_min_mean_delta"]) or
            weakest_large < float(contract["temporal_min_large_fraction"])):
        raise RuntimeError(
            "shield is temporally static after matched subtraction: " +
            ", ".join(
                f"{contract['frames'][index]}->{contract['frames'][index + 1]} "
                f"mean={mean:.6f} large={large}/{count} ({fraction:.6f})"
                for index, (mean, fraction, large) in
                enumerate(temporal_series)))

    print(
        f"shield-surface capture: PASS sample={count} "
        f"visible-mean-delta={mean_delta:.6f} "
        f"dark={dark}/{count} ({dark_fraction:.6f}) "
        f"blue={blue}/{count} ({blue_fraction:.6f}) "
        f"mean-blue-minus-red={mean_blue_minus_red:.6f} "
        "temporal-series=[" + ", ".join(
            f"{contract['frames'][index]}->{contract['frames'][index + 1]}:"
            f"mean={mean:.6f},large={large}/{count}({fraction:.6f})"
            for index, (mean, fraction, large) in enumerate(temporal_series)) +
        "]")


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--engine", type=pathlib.Path, required=True)
    parser.add_argument("--contract", type=pathlib.Path, required=True)
    parser.add_argument("--output", type=pathlib.Path, required=True)
    args = parser.parse_args()
    try:
        contract = json.loads(args.contract.read_text(encoding="utf-8"))
        frames = [int(value) for value in contract["frames"]]
        if len(frames) < 3 or any(b <= a for a, b in zip(frames, frames[1:])):
            raise ValueError("frames must contain at least three increasing values")
        shield_manifest, shield_log = run_capture(
            args.engine, args.output, contract, True)
        control_manifest, control_log = run_capture(
            args.engine, args.output, contract, False)
        expected_logs = contract["expected_material_logs"]
        if not any(expected in shield_log for expected in expected_logs):
            raise RuntimeError(
                f"shield fixture did not admit the exact material population: "
                f"expected one of {expected_logs!r}")
        expected_controls = contract["expected_control_material_logs"]
        if not any(expected in control_log for expected in expected_controls) or \
                "[capture] disabled subject shield" not in control_log:
            raise RuntimeError(
                "matched control did not retain the generator and remove only "
                f"its shield: expected one of {expected_controls!r}")
        if "[capture] mesh_unresolved=0" not in shield_log or \
                "[capture] mesh_unimplemented_instances=0" not in shield_log:
            raise RuntimeError("shield fixture has unresolved/unimplemented meshes")
        shield_rows = [read_manifest(shield_manifest, frame)
                       for frame in frames]
        control_rows = [read_manifest(control_manifest, frame)
                        for frame in frames]
        pixel_metrics(contract, shield_rows, control_rows)
        print(f"shield-surface artifacts: {shield_manifest.parent} "
              f"{control_manifest.parent}")
    except (OSError, KeyError, ValueError, RuntimeError,
            subprocess.TimeoutExpired) as error:
        print(f"shield-surface capture: FAIL: {error}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(capture_dirs.run(main))
