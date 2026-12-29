#!/usr/bin/env python3
"""Ships are mirrored in the water."""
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
MAP = "/maps/SCMP_020/SCMP_020_scenario.lua"
SUBJECT = "ues0302"

# The end of a battleship's reflection, where the ship itself is not. As parts of the picture.
REGION = {
    "x": 1500 / 3200,
    "y": 950 / 1800,
    "width": 200 / 3200,
    "height": 120 / 1800,
}

# With the ship 20.7% of these pixels change, by 2.13 of 255 on average. With the wrong alpha it
# would be 13.0% and 1.48.
MIN_CHANGED_FRACTION = 0.17
MIN_MEAN_CHANNEL_DELTA = 1.8


def require_environment() -> tuple[pathlib.Path, pathlib.Path]:
    fa_path = pathlib.Path(os.environ.get("OSC_FA_PATH", ""))
    init = pathlib.Path(os.environ.get("OSC_FAF_INIT", ""))
    if not fa_path.is_dir() or not init.is_file():
        print(
            "unit-reflection capture: game install unavailable; "
            "source ./.opensupcom.env — SKIPPED, not passed"
        )
        raise SystemExit(SKIP)
    if not os.environ.get("VK_ICD_FILENAMES"):
        print(
            "unit-reflection capture: VK_ICD_FILENAMES is unset — "
            "SKIPPED, not passed"
        )
        raise SystemExit(SKIP)
    return fa_path, init


def parse_single_count(log: str, name: str) -> int:
    matches = re.findall(rf"\[capture\] {re.escape(name)}=(\d+)", log)
    if len(matches) != 1:
        raise RuntimeError(
            f"expected one {name} census, found {len(matches)}"
        )
    return int(matches[0])


def parse_materials(log: str) -> dict[str, int]:
    matches = re.findall(r"\[capture\] mesh_materials=([^\n\r]*)", log)
    if len(matches) != 1:
        raise RuntimeError(
            f"expected one mesh_materials census, found {len(matches)}"
        )
    counts: dict[str, int] = {}
    for cell in matches[0].split(","):
        if not cell:
            continue
        name, value = cell.rsplit(":", 1)
        counts[name] = int(value)
    return counts


def capture(
    engine: pathlib.Path,
    root: pathlib.Path,
    fa_path: pathlib.Path,
    init: pathlib.Path,
    subject: str | None,
) -> tuple[int, pathlib.Path, dict[str, int]]:
    label = "ship" if subject else "empty"
    run_dir = capture_dirs.new_dir(f"{label}-", root)
    command = [
        str(engine),
        "--init", str(init),
        "--fa-path", str(fa_path),
        "--map", MAP,
        "--camera-x", "300",
        "--camera-z", "300",
        "--camera-dist", "65",
        "--camera-yaw", "0",
        "--camera-pitch", "0.35",
        # With a lens of its own, because the place in the picture is fixed.
        "--camera-fov", "0.785",
        # Without fog.
        "--no-fow",
        "--capture-frames", str(FRAME),
        "--capture-dir", str(run_dir),
    ]
    if subject:
        command[command.index("--camera-x"):command.index("--camera-x")] = [
            "--capture-unit", subject
        ]
    environment = os.environ.copy()
    environment["OSC_MUTE_AUDIO"] = "1"
    # The ship itself and not its icon.
    environment["OSC_STAGE_UI_FRAME"] = "1"
    # With the glow, because the limits were measured so.
    environment["OSC_STAGE_UI_LUA"] = "ConExecute('ui_NisRenderIcons false') ConExecute('ren_bloom 1')"
    result = subprocess.run(
        command,
        capture_output=True,
        text=True,
        env=environment,
        timeout=300,
    )
    log = result.stdout + result.stderr
    log_path = run_dir / "run.log"
    log_path.write_text(log, encoding="utf-8")
    if (
        "windowing_extensions_not_present" in log
        or "Failed to create Vulkan instance" in log
    ):
        print(
            "unit-reflection capture: no window/Vulkan surface; run on a "
            "desktop session — SKIPPED, not passed"
        )
        raise SystemExit(SKIP)
    if result.returncode:
        tail = "\n".join(log.splitlines()[-30:])
        raise RuntimeError(
            f"{label} engine run exited {result.returncode}; inspect {log_path}\n"
            f"{tail}"
        )
    if "Shader compile error" in log or "shaders failed to compile" in log:
        raise RuntimeError(f"mesh shader compilation failed; inspect {log_path}")
    if "[stage-ui] OSC_STAGE_UI_LUA ran at frame 1 " not in log:
        raise RuntimeError(f"mesh-mode fixture did not run; inspect {log_path}")
    if "[capture] mesh_unresolved=0" not in log:
        raise RuntimeError(
            f"{label} run did not prove mesh_unresolved=0; inspect {log_path}"
        )
    png = run_dir / f"frame_{FRAME}.png"
    if not png.is_file():
        raise RuntimeError(f"{label} run retained no frame: {png}")
    return parse_single_count(log, "reflection_draws"), png, parse_materials(log)


def compare_region(empty_png: pathlib.Path, ship_png: pathlib.Path) -> str:
    width, height, empty = read_rgba8_png(empty_png)
    ship_width, ship_height, ship = read_rgba8_png(ship_png)
    if (width, height) != (ship_width, ship_height):
        raise RuntimeError(
            f"capture dimensions differ: {width}x{height} vs "
            f"{ship_width}x{ship_height}"
        )

    x0 = round(width * REGION["x"])
    y0 = round(height * REGION["y"])
    x1 = min(width, x0 + round(width * REGION["width"]))
    y1 = min(height, y0 + round(height * REGION["height"]))
    if x1 <= x0 or y1 <= y0:
        raise RuntimeError("reflection comparison region is empty")

    changed = 0
    channel_delta = 0
    for y in range(y0, y1):
        for x in range(x0, x1):
            offset = (y * width + x) * 4
            delta = sum(
                abs(empty[offset + channel] - ship[offset + channel])
                for channel in range(3)
            )
            if delta:
                changed += 1
                channel_delta += delta

    total = (x1 - x0) * (y1 - y0)
    changed_fraction = changed / total
    mean_channel_delta = channel_delta / (total * 3)
    if (
        changed_fraction < MIN_CHANGED_FRACTION
        or mean_channel_delta < MIN_MEAN_CHANNEL_DELTA
    ):
        raise RuntimeError(
            "unit reflection is absent or too weak in the reflection-only "
            f"crop: changed={changed}/{total} ({changed_fraction:.6f}, "
            f"minimum {MIN_CHANGED_FRACTION:.6f}), "
            f"mean-channel-delta={mean_channel_delta:.6f}/255 "
            f"(minimum {MIN_MEAN_CHANNEL_DELTA:.6f}); inspect {empty_png} "
            f"and {ship_png}"
        )
    return (
        f"region={x0},{y0} {x1 - x0}x{y1 - y0} "
        f"changed={changed}/{total} ({changed_fraction:.6f}) "
        f"mean-channel-delta={mean_channel_delta:.6f}/255"
    )


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--engine", required=True, type=pathlib.Path)
    parser.add_argument("--output", required=True, type=pathlib.Path)
    args = parser.parse_args()
    if not args.engine.is_file():
        raise RuntimeError(f"engine does not exist: {args.engine}")
    fa_path, init = require_environment()
    args.output.mkdir(parents=True, exist_ok=True)

    empty_draws, empty_png, _ = capture(
        args.engine, args.output, fa_path, init, None
    )
    ship_draws, ship_png, ship_materials = capture(
        args.engine, args.output, fa_path, init, SUBJECT
    )
    if ship_draws <= empty_draws:
        raise RuntimeError(
            "parking the battleship did not increase reflection submissions: "
            f"empty={empty_draws}, ship={ship_draws}"
        )
    # Any of the kinds that ships have: FAF has given them one for each faction, and vanilla has
    # "Unit".
    UNIT_FAMILY = {
        "Unit", "UEFNavy",
        "Insect", "CybranNavy",
        "Aeon", "AeonNavy",
        "Seraphim", "SeraphimNavy",
    }
    submitted_unit = {k: v for k, v in ship_materials.items()
                      if k in UNIT_FAMILY}
    if not submitted_unit:
        raise RuntimeError(
            "the submitted population contains no unit-family material "
            f"(looked for any of {sorted(UNIT_FAMILY)}): {ship_materials}"
        )
    visual = compare_region(empty_png, ship_png)
    print(
        "unit-reflection capture: PASS "
        f"reflection_draws empty={empty_draws} ship={ship_draws}; "
        f"unit-family submitted={submitted_unit}; {visual}"
    )
    print(f"unit-reflection artifacts: {empty_png} {ship_png}")
    return 0


if __name__ == "__main__":
    try:
        raise SystemExit(capture_dirs.run(main))
    except (OSError, RuntimeError, subprocess.TimeoutExpired) as error:
        print(f"unit-reflection capture: FAIL: {error}", file=sys.stderr)
        raise SystemExit(1)
