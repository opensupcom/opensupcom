#!/usr/bin/env python3
"""The icons of units have their sign, and are no plain spots. As in retail (primbatcher.fx,
StrategicIconPS) what is near a middle grey takes the colour of the team, and black and
white stay.
  1. of all icons together there are texels of all three kinds: grey, black and white
  2. in a picture every icon has black, white and the colour of its team (OSC_ICON_RECT_PROBE says where the icons are)
First it checks that enough icons were found, that the units were made, and that icons are
drawn.
"""
from __future__ import annotations

import argparse
import os
import pathlib
import re
import struct
import subprocess
import sys
import zlib

import capture_dirs

SKIP = 77

# Far below what the game has: 25,700, 21,715 and 1,735.
MIN_RESOLVED_ICONS = 80
MIN_ATLAS_KEYED = 5000
MIN_ATLAS_DARK = 5000
MIN_ATLAS_LIGHT = 200

# The weakest has 141 black and 12 white pixels, of 48x48.
MIN_ICONS_DRAWN = 6
MIN_BLACK_PER_ICON = 40
MIN_WHITE_PER_ICON = 4
MIN_PLATE_PER_ICON = 100
MIN_ICONS_WITH_GLYPH = 6


def read_rgba8_png(path: pathlib.Path) -> tuple[int, int, int, bytes]:
    """(width, height, channels, pixels) of an 8-bit PNG."""
    data = path.read_bytes()
    if data[:8] != b"\x89PNG\r\n\x1a\n":
        raise RuntimeError(f"not a PNG: {path}")
    offset = 8
    width = height = None
    colour_type = bit_depth = None
    compressed = bytearray()
    while offset < len(data):
        length, kind = struct.unpack_from(">I4s", data, offset)
        body = data[offset + 8: offset + 8 + length]
        if kind == b"IHDR":
            width, height, bit_depth, colour_type = struct.unpack_from(">IIBB", body, 0)
        elif kind == b"IDAT":
            compressed += body
        elif kind == b"IEND":
            break
        offset += 12 + length
    if width is None or not compressed:
        raise RuntimeError(f"PNG is missing IHDR or IDAT: {path}")
    if bit_depth != 8 or colour_type not in (2, 6):
        raise RuntimeError(
            f"unsupported PNG (bit_depth={bit_depth} colour_type={colour_type}): {path}")
    channels = 3 if colour_type == 2 else 4
    raw = zlib.decompress(bytes(compressed))
    stride = width * channels
    out = bytearray(height * stride)
    previous = bytearray(stride)
    pos = 0
    for y in range(height):
        filter_type = raw[pos]
        pos += 1
        line = bytearray(raw[pos: pos + stride])
        pos += stride
        if filter_type == 1:
            for i in range(channels, stride):
                line[i] = (line[i] + line[i - channels]) & 0xFF
        elif filter_type == 2:
            for i in range(stride):
                line[i] = (line[i] + previous[i]) & 0xFF
        elif filter_type == 3:
            for i in range(stride):
                left = line[i - channels] if i >= channels else 0
                line[i] = (line[i] + ((left + previous[i]) >> 1)) & 0xFF
        elif filter_type == 4:
            for i in range(stride):
                a = line[i - channels] if i >= channels else 0
                b = previous[i]
                c = previous[i - channels] if i >= channels else 0
                pa, pb, pc = abs(b - c), abs(a - c), abs(a + b - 2 * c)
                pred = a if (pa <= pb and pa <= pc) else (b if pb <= pc else c)
                line[i] = (line[i] + pred) & 0xFF
        elif filter_type != 0:
            raise RuntimeError(f"unknown PNG filter {filter_type} on row {y}: {path}")
        out[y * stride:(y + 1) * stride] = line
        previous = line
    return width, height, channels, bytes(out)


def classify_rect(pixels, width, height, channels, rect, plate_rgb):
    """How many pixels of each kind an icon has."""
    x0 = max(0, int(rect[0]))
    y0 = max(0, int(rect[1]))
    x1 = min(width, int(rect[0] + rect[2]) + 1)
    y1 = min(height, int(rect[1] + rect[3]) + 1)
    black = white = plate = 0
    for y in range(y0, y1):
        row = y * width * channels
        for x in range(x0, x1):
            i = row + x * channels
            r, g, b = pixels[i], pixels[i + 1], pixels[i + 2]
            if r < 50 and g < 50 and b < 50:
                black += 1
            elif r > 200 and g > 200 and b > 200:
                white += 1
            elif (abs(r - plate_rgb[0]) < 40 and abs(g - plate_rgb[1]) < 40
                  and abs(b - plate_rgb[2]) < 40):
                plate += 1
    return black, white, plate


def dominant_plate_colour(pixels, width, height, channels, rects):
    """The most common colour that is neither black nor white: the team's. From the picture, so
    that another army does not matter.
    """
    counts: dict[tuple[int, int, int], int] = {}
    for rect in rects:
        x0, y0 = max(0, int(rect[0])), max(0, int(rect[1]))
        x1 = min(width, int(rect[0] + rect[2]) + 1)
        y1 = min(height, int(rect[1] + rect[3]) + 1)
        for y in range(y0, y1):
            row = y * width * channels
            for x in range(x0, x1):
                i = row + x * channels
                r, g, b = pixels[i], pixels[i + 1], pixels[i + 2]
                if r < 50 and g < 50 and b < 50:
                    continue
                if r > 200 and g > 200 and b > 200:
                    continue
                key = (r, g, b)
                counts[key] = counts.get(key, 0) + 1
    if not counts:
        raise RuntimeError("icon rects contain no colour at all")
    return max(counts.items(), key=lambda kv: kv[1])[0]


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--engine", required=True, type=pathlib.Path)
    parser.add_argument("--stage", required=True, type=pathlib.Path)
    parser.add_argument("--output", required=True, type=pathlib.Path)
    args = parser.parse_args()

    fa_path = os.environ.get("OSC_FA_PATH", "")
    init = os.environ.get("OSC_VANILLA_INIT", "") or os.environ.get("OSC_INIT", "")
    if (not fa_path or not pathlib.Path(fa_path).is_dir()
            or not init or not pathlib.Path(init).is_file()):
        print("strategic-icon capture: game install unavailable; source .opensupcom.env")
        return SKIP
    if not os.environ.get("VK_ICD_FILENAMES"):
        print("strategic-icon capture: VK_ICD_FILENAMES is unset")
        return SKIP

    folder = capture_dirs.new_dir("run-", args.output)
    env = os.environ.copy()
    env["OSC_STAGE_LUA"] = args.stage.read_text(encoding="utf-8")
    env["OSC_ICON_RECT_PROBE"] = "1"
    frame = 30
    command = [
        str(args.engine), "--init", init, "--fa-path", fa_path,
        "--map", "/maps/SCMP_009/SCMP_009_scenario.lua",
        # Without fog, because they are enemies.
        "--no-fow",
        "--camera-x", "251", "--camera-z", "217", "--camera-dist", "260",
        "--camera-yaw", "0",
        "--capture-frames", str(frame), "--capture-dir", str(folder),
    ]
    result = subprocess.run(command, env=env, text=True, stdout=subprocess.PIPE,
                            stderr=subprocess.STDOUT, timeout=300)
    log_path = folder / "run.log"
    log_path.write_text(result.stdout, encoding="utf-8")
    if result.returncode:
        raise RuntimeError(f"engine exited {result.returncode}; inspect {log_path}")
    if "Shader compile error" in result.stdout or "shaders failed to compile" in result.stdout:
        raise RuntimeError(f"shader compilation failed; inspect {log_path}")

    # -- First: the icons were found --
    corpus = re.search(
        r"\[StrategicIcon\] corpus units=(\d+) declared=(\d+) no-name=(\d+) "
        r"distinct names=(\d+) paths=(\d+) resolved=(\d+) missing=(\d+)",
        result.stdout)
    if not corpus:
        raise RuntimeError(f"no corpus census in the log; inspect {log_path}")
    resolved, missing = int(corpus.group(6)), int(corpus.group(7))
    if resolved < MIN_RESOLVED_ICONS or missing != 0:
        raise RuntimeError(
            f"icon corpus is not a valid denominator: resolved={resolved} "
            f"(floor {MIN_RESOLVED_ICONS}) missing={missing} (must be 0)")

    # -- the units were made --
    staged = re.search(r"\[osc314\] staged (\d+) units", result.stdout)
    if not staged or int(staged.group(1)) < 8:
        raise RuntimeError(
            f"stage fixture did not create its units; inspect {log_path}")

    # -- 1. All icons together --
    atlas = re.search(
        r"\[StrategicIcon\] atlas texels keyed=(\d+) outline-dark=(\d+) "
        r"pin-light=(\d+)", result.stdout)
    if not atlas:
        raise RuntimeError(f"no atlas texel census in the log; inspect {log_path}")
    keyed, dark, light = (int(atlas.group(i)) for i in (1, 2, 3))
    problems = []
    if keyed < MIN_ATLAS_KEYED:
        problems.append(f"team-keyed texels {keyed} < {MIN_ATLAS_KEYED}")
    if dark < MIN_ATLAS_DARK:
        problems.append(
            f"outline/glyph texels {dark} < {MIN_ATLAS_DARK} — the atlas has no "
            "glyph")
    if light < MIN_ATLAS_LIGHT:
        problems.append(f"ground-pin texels {light} < {MIN_ATLAS_LIGHT}")
    if problems:
        raise RuntimeError("; ".join(problems))

    # -- icons are drawn --
    rect_lines = re.findall(
        r"\[StrategicIcon\] icon-rects n=(\d+) scale=([\d.]+) ([^\n\r]*)",
        result.stdout)
    if not rect_lines:
        raise RuntimeError(
            f"OSC_ICON_RECT_PROBE produced no rects; inspect {log_path}")
    count, _scale, payload = rect_lines[-1]
    if int(count) < MIN_ICONS_DRAWN:
        raise RuntimeError(
            f"only {count} icons drawn (floor {MIN_ICONS_DRAWN}); a capture with "
            "no icons on screen cannot answer this question")
    rects = []
    for cell in payload.split(";"):
        if not cell:
            continue
        rects.append([float(v) for v in cell.split(",")])

    png = folder / f"frame_{frame}.png"
    if not png.is_file():
        raise RuntimeError(f"capture retained no frame: {png}")
    width, height, channels, pixels = read_rgba8_png(png)
    plate_rgb = dominant_plate_colour(pixels, width, height, channels, rects)

    # -- 2. Each of them --
    with_glyph = 0
    report = []
    for index, rect in enumerate(rects):
        black, white, plate = classify_rect(pixels, width, height, channels,
                                            rect, plate_rgb)
        report.append(f"#{index}: black={black} white={white} plate={plate}")
        if (black >= MIN_BLACK_PER_ICON and white >= MIN_WHITE_PER_ICON
                and plate >= MIN_PLATE_PER_ICON):
            with_glyph += 1
    if with_glyph < MIN_ICONS_WITH_GLYPH:
        raise RuntimeError(
            f"only {with_glyph} of {len(rects)} drawn icons carry a glyph, a pin "
            f"and a plate (floor {MIN_ICONS_WITH_GLYPH}); plate colour "
            f"{plate_rgb}; per-icon: " + ", ".join(report))

    print(f"strategic-icon capture: PASS resolved={resolved} missing={missing} "
          f"atlas(keyed={keyed} outline-dark={dark} pin-light={light}) "
          f"icons_drawn={count} icons_with_glyph={with_glyph}/{len(rects)} "
          f"plate={plate_rgb}")
    print("strategic-icon capture per-icon: " + ", ".join(report))
    print(f"strategic-icon capture artifact: {png}")
    return 0


if __name__ == "__main__":
    try:
        raise SystemExit(capture_dirs.run(main))
    except (RuntimeError, subprocess.TimeoutExpired) as error:
        print(f"strategic-icon capture: FAIL: {error}", file=sys.stderr)
        raise SystemExit(1)
