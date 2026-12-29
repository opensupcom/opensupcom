#!/usr/bin/env python3
"""Pictures with a glow (bloom) have none of the coloured rectangles that appear when a pass
reads what another has not finished.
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
MAP = "/maps/SCMP_009/SCMP_009_scenario.lua"
FRAMES = (40, 46, 60)
# Without bloom the composite is the first to sample the scene, in every frame.
DEFAULT_PATH_FRAMES = (36, 40, 43, 46, 50, 54, 60, 66, 73, 80)
STATIC_MAP = "/maps/SCMP_020/SCMP_020_scenario.lua"
STATIC_FRAME = 60

# Such a rectangle is large, bright green and in one piece, 2,000 pixels and more. The largest
# piece that belongs there is a health bar of 640, and effects reach 839.
MAX_NEON_COMPONENT = 1000
GREEN_MIN = 158
GREEN_LEAD = 69

# A quiet picture of water has no such colours at all, and with the fault tens of thousands.
# Some are allowed, for other graphics cards.
MAX_STATIC_SATURATED_CHROMA = 256
SATURATED_MIN = 220
SATURATED_SPREAD = 100


def require_environment(game: str) -> tuple[pathlib.Path, pathlib.Path]:
    fa_path = pathlib.Path(os.environ.get("OSC_FA_PATH", ""))
    init = pathlib.Path(os.environ.get("OSC_FAF_INIT" if game == "faf" else "OSC_VANILLA_INIT", ""))
    if not fa_path.is_dir() or not init.is_file():
        print(
            "bloom-sync capture: game install unavailable; "
            "source ./.opensupcom.env — SKIPPED, not passed"
        )
        raise SystemExit(SKIP)
    if not os.environ.get("VK_ICD_FILENAMES"):
        print(
            "bloom-sync capture: VK_ICD_FILENAMES is unset — "
            "SKIPPED, not passed"
        )
        raise SystemExit(SKIP)
    return fa_path, init


def largest_neon_component(png: pathlib.Path) -> tuple[int, int]:
    width, height, pixels = read_rgba8_png(png)
    pixel_count = width * height
    mask = bytearray(pixel_count)
    neon_count = 0
    for index in range(pixel_count):
        offset = index * 4
        red = pixels[offset]
        green = pixels[offset + 1]
        blue = pixels[offset + 2]
        if (
            green >= GREEN_MIN
            and green - red >= GREEN_LEAD
            and green - blue >= GREEN_LEAD
        ):
            mask[index] = 1
            neon_count += 1

    largest = 0
    for start in range(pixel_count):
        if not mask[start]:
            continue
        stack = [start]
        mask[start] = 0
        size = 0
        while stack:
            index = stack.pop()
            size += 1
            x = index % width
            neighbours = []
            if index >= width:
                neighbours.append(index - width)
            if index + width < pixel_count:
                neighbours.append(index + width)
            if x:
                neighbours.append(index - 1)
            if x + 1 < width:
                neighbours.append(index + 1)
            for neighbour in neighbours:
                if mask[neighbour]:
                    mask[neighbour] = 0
                    stack.append(neighbour)
        largest = max(largest, size)
    return neon_count, largest


def saturated_chroma_count(png: pathlib.Path) -> int:
    width, height, pixels = read_rgba8_png(png)
    count = 0
    for index in range(width * height):
        offset = index * 4
        red = pixels[offset]
        green = pixels[offset + 1]
        blue = pixels[offset + 2]
        if (
            max(red, green, blue) >= SATURATED_MIN
            and max(red, green, blue) - min(red, green, blue)
            >= SATURATED_SPREAD
        ):
            count += 1
    return count


def run_engine(engine: pathlib.Path, run_dir: pathlib.Path, fa_path: pathlib.Path,
               init: pathlib.Path, bloom: bool, arguments: list[str]) -> str:
    """One run of the program; its log."""
    command = [str(engine), "--init", str(init), "--fa-path", str(fa_path), *arguments,
               # Without fog, so that only the glow counts.
               "--no-fow", "--capture-dir", str(run_dir)]
    environment = os.environ.copy()
    environment["OSC_MUTE_AUDIO"] = "1"
    if bloom:  # both games leave the option off
        environment["OSC_STAGE_UI_LUA"] = "ConExecute('ren_bloom 1')"
        environment["OSC_STAGE_UI_FRAME"] = "5"
    result = subprocess.run(command, capture_output=True, text=True, env=environment,
                            timeout=300)
    log = result.stdout + result.stderr
    log_path = run_dir / "run.log"
    log_path.write_text(log, encoding="utf-8")
    if (
        "windowing_extensions_not_present" in log
        or "Failed to create Vulkan instance" in log
    ):
        print(
            "bloom-sync capture: no window/Vulkan surface; run on a "
            "desktop session — SKIPPED, not passed"
        )
        raise SystemExit(SKIP)
    if result.returncode:
        tail = "\n".join(log.splitlines()[-30:])
        raise RuntimeError(
            f"engine run exited {result.returncode}; inspect {log_path}\n{tail}"
        )
    wanted = f"bloom drawn={'true' if bloom else 'false'} "
    if wanted not in log:
        raise RuntimeError(f"not the path to be measured: no '{wanted}' in {log_path}")
    return log


def capture(engine, output, fa_path, init, bloom, frames) -> pathlib.Path:
    run_dir = capture_dirs.new_dir("run-", output)
    run_engine(engine, run_dir, fa_path, init, bloom, [
        "--map", MAP,
        "--capture-beam-duel",
        "--camera-dist", "55",
        # In radians.
        "--camera-pitch", "0.87",
        "--capture-frames", ",".join(str(frame) for frame in frames),
    ])
    return run_dir


def capture_static_control(engine, output, fa_path, init,
                           bloom) -> tuple[pathlib.Path, str]:
    run_dir = capture_dirs.new_dir("static-", output)
    log = run_engine(engine, run_dir, fa_path, init, bloom, [
        "--map", STATIC_MAP,
        "--camera-x", "300",
        "--camera-z", "300",
        # So near that no icon of a deposit is drawn, because those are bright, too.
        "--camera-dist", "35",
        "--camera-yaw", "0",
        "--camera-pitch", "0.75",
        "--width", "800",
        "--height", "450",
        "--log-level", "debug",  # the census of the icons, read below
        "--capture-frames", str(STATIC_FRAME),
    ])
    return run_dir, log


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--engine", required=True, type=pathlib.Path)
    parser.add_argument("--output", required=True, type=pathlib.Path)
    parser.add_argument("--bloom", choices=("on", "off"), default="on",
                        help="off is what both games begin with")
    parser.add_argument("--game", choices=("faf", "vanilla"), default="faf")
    args = parser.parse_args()
    bloom = args.bloom == "on"
    frames = FRAMES if bloom else DEFAULT_PATH_FRAMES
    if not args.engine.is_file():
        raise RuntimeError(f"engine does not exist: {args.engine}")
    fa_path, init = require_environment(args.game)
    args.output.mkdir(parents=True, exist_ok=True)
    run_dir = capture(args.engine, args.output, fa_path, init, bloom, frames)
    static_dir, static_log = capture_static_control(
        args.engine, args.output, fa_path, init, bloom)

    observations = []
    for frame in frames:
        png = run_dir / f"frame_{frame}.png"
        if not png.is_file():
            raise RuntimeError(f"capture retained no frame: {png}")
        neon_count, largest = largest_neon_component(png)
        observations.append((frame, neon_count, largest, png))
        if largest > MAX_NEON_COMPONENT:
            raise RuntimeError(
                "connected neon corruption exceeds the fixed-fixture ceiling: "
                f"frame={frame} neon={neon_count} largest={largest} "
                f"maximum={MAX_NEON_COMPONENT}; inspect {png}"
            )

    summary = ", ".join(
        f"f{frame}: neon={count} largest={largest}"
        for frame, count, largest, _ in observations
    )
    static_png = static_dir / f"frame_{STATIC_FRAME}.png"
    if not static_png.is_file():
        raise RuntimeError(f"static capture retained no frame: {static_png}")
    zero_particle_line = (
        "particle_emitters=0 active=0 particles=0 lights=0"
    )
    if zero_particle_line not in static_log:
        raise RuntimeError(
            "static control is not particle-free; the scene -> bloom edge "
            f"is no longer isolated — inspect {static_dir / 'run.log'}"
        )
    if "mass=0 hydro=0)" not in static_log:
        raise RuntimeError(
            "static control contains authored resource-marker chroma; the "
            "bloom-corruption predicate is no longer isolated — inspect "
            f"{static_dir / 'run.log'}"
        )
    static_saturated = saturated_chroma_count(static_png)
    if static_saturated > MAX_STATIC_SATURATED_CHROMA:
        raise RuntimeError(
            "zero-particle static control contains saturated chromatic "
            "corruption: "
            f"pixels={static_saturated} "
            f"maximum={MAX_STATIC_SATURATED_CHROMA}; inspect {static_png}"
        )

    print(
        f"bloom-sync capture ({args.game}, bloom {args.bloom}): PASS {summary}; "
        f"static_saturated={static_saturated}"
    )
    print(
        "bloom-sync artifacts: "
        + " ".join(str(png) for _, _, _, png in observations)
        + f" {static_png}"
    )
    return 0


if __name__ == "__main__":
    try:
        raise SystemExit(capture_dirs.run(main))
    except (OSError, RuntimeError, subprocess.TimeoutExpired) as error:
        print(f"bloom-sync capture: FAIL: {error}", file=sys.stderr)
        raise SystemExit(1)
