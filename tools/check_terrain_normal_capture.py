#!/usr/bin/env python3
"""The ground is lit by its normals: its shape and the maps of its strata.
A lit pixel is albedo * (ambient + sun * dot(N, L)). Two pictures of the same ground, from
the same place, with the sun in opposite directions therefore give one component of N,
whatever the art, the exposure and the glow are: (a - b) / (a + b). Four pictures from
straight above, lit from +x, -x, +z and -z, show both, and they are held against what they
must be:
  * the slope of the heightfield, which the sim answers for the same places. A wrong sign turns the correlation round, exchanged channels lose it;
  * a bump is one bump: the slope along x changes with z as the slope along z changes with x, and more so than each with its own axis. That is asked of the finest there is, which only the normal maps of the strata have.
No brightness and no texture is known here, so new art and new lighting pass.
"""
from __future__ import annotations

import argparse
import math
import os
import pathlib
import re
import subprocess
import sys

import capture_dirs
from check_water_surface_capture import read_rgba8_png

SKIP = 77
MAP = "/maps/SCMP_009/SCMP_009_scenario.lua"
# The slope of a hill without trees, rocks or decals: decals read the same normals by
# themselves and would answer for the ground. Close by, or its maps are too fine to see.
X, Z, DISTANCE, FOV = 887, 139, 25, 0.785
MIDDLE = (100, 60, 1180, 660)                 # of 1280 x 720
SUNS = {"east": "0.6,0.8,0", "west": "-0.6,0.8,0", "south": "0,0.8,0.6", "north": "0,0.8,-0.6"}
HEIGHTS = ("for dz=-40,40 do for dx=-70,70 do LOG('[ground] '..(%d+dx)..' '..(%d+dz)..' '.."
           "GetTerrainHeight(%d+dx,%d+dz)) end end" % (X, Z, X, Z))


def capture(engine: pathlib.Path, output: pathlib.Path, name: str) -> pathlib.Path:
    folder = capture_dirs.new_dir(f"{name}-", output)
    env = os.environ | {
        "OSC_MUTE_AUDIO": "1", "OSC_SUN_DIRECTION": SUNS[name], "OSC_STAGE_LUA": HEIGHTS,
        "OSC_STAGE_UI_FRAME": "20",
        "OSC_STAGE_UI_LUA": "ConExecute('ren_Shadows false'); ConExecute('ren_Ui false')"}
    result = subprocess.run(
        [str(engine), "--init", env["OSC_FAF_INIT"], "--fa-path", env["OSC_FA_PATH"], "--map", MAP,
         "--no-fow", "--width", "640", "--height", "360", "--camera-x", str(X), "--camera-z", str(Z),
         "--camera-dist", str(DISTANCE), "--camera-yaw", "0", "--camera-pitch", "1.5707",
         "--camera-fov", str(FOV), "--capture-frames", "60", "--capture-dir", str(folder)],
        capture_output=True, text=True, env=env, timeout=300)
    log = result.stdout + result.stderr
    (folder / "run.log").write_text(log, encoding="utf-8")
    if "windowing_extensions_not_present" in log or "Failed to create Vulkan instance" in log:
        print("terrain-normal capture: no Vulkan surface here — SKIPPED, not passed")
        raise SystemExit(SKIP)
    if result.returncode != 0:
        raise RuntimeError(f"engine exited {result.returncode}: {folder / 'run.log'}")
    return folder


def correlation(pairs: list[tuple[float, float]]) -> float:
    if len(pairs) < 100:
        raise RuntimeError(f"only {len(pairs)} places to compare")
    ma, mb = (sum(p[i] for p in pairs) / len(pairs) for i in (0, 1))
    top = sum((a - ma) * (b - mb) for a, b in pairs)
    bottom = math.sqrt(sum((a - ma) ** 2 for a, _ in pairs) * sum((b - mb) ** 2 for _, b in pairs))
    return top / bottom if bottom > 0 else 0.0


class Light:
    """(a - b) / (a + b) of two pictures: one component of the normal, times a constant."""

    def __init__(self, a: pathlib.Path, b: pathlib.Path):
        (self.width, self.height, self.a), size_b = read_rgba8_png(a / "frame_60.png"), read_rgba8_png(b / "frame_60.png")
        self.b = size_b[2]
        if (self.width, self.height) != size_b[:2]:
            raise RuntimeError("the pictures differ in size")

    def at(self, x: int, y: int) -> float | None:
        if not (0 <= x < self.width and 0 <= y < self.height):
            return None
        at = (y * self.width + x) * 4
        p, q = self.a[at:at + 3], self.b[at:at + 3]
        if max(*p, *q) == 255 or sum(p) + sum(q) < 60:   # clipped, or too dark to divide by
            return None
        return (sum(p) - sum(q)) / (sum(p) + sum(q))


def blurred(rows: list[list[float]], reach: int) -> list[list[float]]:
    height, width = len(rows), len(rows[0])
    total = [[0.0] * (width + 1)]
    for row in rows:
        line, run = [0.0], 0.0
        for x, value in enumerate(row):
            run += value
            line.append(total[-1][x + 1] + run)
        total.append(line)
    result = []
    for y in range(height):
        top, bottom = total[max(0, y - reach)], total[min(height, y + reach + 1)]
        rows_in = min(height, y + reach + 1) - max(0, y - reach)
        line = []
        for x in range(width):
            left, right = max(0, x - reach), min(width, x + reach + 1)
            line.append((bottom[right] - top[right] - bottom[left] + top[left]) / (rows_in * (right - left)))
        result.append(line)
    return result


def finest(light: Light) -> list[list[float]]:
    x0, y0, x1, y1 = (v * light.width // 1280 for v in MIDDLE)
    rows = [[light.at(x, y) or 0.0 for x in range(x0, x1)] for y in range(y0, y1)]
    return [[p - q for p, q in zip(u, v)] for u, v in zip(rows, blurred(rows, 2))]


def measure(east: pathlib.Path, west: pathlib.Path, south: pathlib.Path, north: pathlib.Path) -> dict[str, float]:
    ground = {(int(float(m[1])), int(float(m[2]))): float(m[3]) for m in re.finditer(
        r"\[ground\] (\S+) (\S+) (\S+)", (east / "run.log").read_text(encoding="utf-8", errors="replace"))}
    if len(ground) != 81 * 141:
        raise RuntimeError(f"{len(ground)} heights in the log, not {81 * 141}")
    x_light, z_light = Light(east, west), Light(south, north)
    eye = ground[X, Z] + DISTANCE
    focal = x_light.height / 2 / math.tan(FOV / 2)

    def pixel(x: float, z: float):
        scale = focal / (eye - ground[round(x), round(z)])
        return int(x_light.width / 2 + (x - X) * scale), int(x_light.height / 2 + (z - Z) * scale)

    # By cells of two ogrids, eight looks each way into every one.
    shape: list[tuple[float, float, float, float]] = []
    for z in range(Z - 10, Z + 10, 2):
        for x in range(X - 18, X + 18, 2):
            slope_x = (ground[x + 2, z + 1] - ground[x, z + 1]) / 2
            slope_z = (ground[x + 1, z + 2] - ground[x + 1, z]) / 2
            seen = [(x_light.at(*p), z_light.at(*p)) for p in
                    (pixel(x + (i + 0.5) / 4, z + (j + 0.5) / 4) for i in range(8) for j in range(8))]
            if any(None in s for s in seen):
                continue
            up = math.sqrt(1 + slope_x ** 2 + slope_z ** 2)
            shape.append((sum(s[0] for s in seen) / 64, sum(s[1] for s in seen) / 64, -slope_x / up, -slope_z / up))
    bumps_x, bumps_z = finest(x_light), finest(z_light)
    turns = [(bumps_x[y + 1][x] - bumps_x[y - 1][x], bumps_z[y][x + 1] - bumps_z[y][x - 1],
              bumps_x[y][x + 1] - bumps_x[y][x - 1], bumps_z[y + 1][x] - bumps_z[y - 1][x])
             for y in range(1, len(bumps_x) - 1, 2) for x in range(1, len(bumps_x[0]) - 1, 2)]
    return {"places": len(shape),
            "along x": correlation([(s[0], s[2]) for s in shape]),
            "along z": correlation([(s[1], s[3]) for s in shape]),
            "exchanged": max(correlation([(s[0], s[3]) for s in shape]), correlation([(s[1], s[2]) for s in shape])),
            "one bump": correlation([t[:2] for t in turns]),
            "own axis": correlation([t[2:] for t in turns])}


def check(m: dict[str, float]) -> list[str]:
    faults = []
    if m["along x"] < 0.9 or m["along z"] < 0.9:
        faults.append("the light does not follow the slope of the ground")
    if m["exchanged"] > 0.5:
        faults.append("it follows the slope along the other axis")
    if m["one bump"] < 0.3:
        faults.append("the finest bumps, those of the normal maps, are missing or lit from two sides at once")
    elif m["one bump"] < m["own axis"]:
        faults.append("the normal maps have their channels exchanged")
    return faults


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--engine", type=pathlib.Path)
    parser.add_argument("--output", type=pathlib.Path)
    parser.add_argument("--folders", type=pathlib.Path, nargs=4, metavar=tuple(SUNS),
                        help="measure captures that are there already")
    args = parser.parse_args()
    folders = args.folders
    if not folders:
        if not args.engine or not args.output:
            parser.error("--engine and --output are required without --folders")
        for name in ("OSC_FA_PATH", "OSC_FAF_INIT"):
            if not pathlib.Path(os.environ.get(name) or "/nowhere").exists():
                print(f"terrain-normal capture: {name} is absent; source ./.opensupcom.env — SKIPPED, not passed")
                return SKIP
        args.output.mkdir(parents=True, exist_ok=True)
        folders = [capture(args.engine, args.output, name) for name in SUNS]
    try:
        measured = measure(*folders)
        # What the maps' normal decals add goes through the same target.
        log = (folders[0] / "run.log").read_text(encoding="utf-8", errors="replace")
        decals = re.search(r"type2=(\d+) .*?normalRendered=(\d+) .*?normalRecords=(\d+)/(\d+) normalMissing=(\d+)", log)
        faults = check(measured)
        if not decals:
            faults.append("no count of the normal decals in the log")
        else:
            type2, drawn, resolved, records, missing = map(int, decals.groups())
            if not (0 < type2 <= records == resolved == drawn and missing == 0):
                faults.append(f"normal decals: {records} on the map, {resolved} found, {drawn} drawn, {missing} missing")
    except (OSError, ValueError, RuntimeError) as error:
        print(f"terrain-normal capture: FAIL: {error}", file=sys.stderr)
        return 1
    print("terrain-normal capture: " + " ".join(f"{k.replace(' ', '-')}={v:.3f}" for k, v in measured.items()))
    for fault in faults:
        print(f"terrain-normal capture: FAIL: {fault}; see {folders[0].parent}", file=sys.stderr)
    return 1 if faults else 0


if __name__ == "__main__":
    raise SystemExit(capture_dirs.run(main))
