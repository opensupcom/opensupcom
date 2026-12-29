#!/usr/bin/env python3
"""Does the camera look straight down when it is all the way out, and does it get there as in
retail? From one run in which it goes from the nearest to the furthest
(--camera-target-dist):
  1. at every picture the angle and the field of view are what retail's formula gives, worked out here
  2. they change evenly over most of the way
  3. in the last picture the map is as wide at the top as at the bottom, so there is no perspective left
The formula (Moho 0x10370670, 0x10372710, 0x10372bb6, 0x1037277c):
  maxZoom = max(mapW + 5, (mapD + 5) * width / height) * cam_MaxZoomMult
  t       = (clamp(ln z, ln 5, ln maxZoom) - ln 5) / (ln maxZoom - ln 5)
  pitch   = lerp(cam_NearPitch, cam_FarPitch, t)      40 to 89.9
  fov     = lerp(cam_NearFOV, cam_FarFOV, t)          65 to 60
The field of view is across the wider side, and the zoom is how many ogrids wide the view is
at the point looked at.
"""
from __future__ import annotations

import argparse
import math
import os
import pathlib
import re
import subprocess
import sys

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
import capture_dirs  # noqa: E402

SKIP = 77

CAM_NEAR_ZOOM = 5.0
CAM_NEAR_FOV = 65.0
CAM_FAR_FOV = 60.0
CAM_NEAR_PITCH = 40.0
CAM_FAR_PITCH = 89.9

# Spread over the way, and the last one long after it has ended.
FRAMES = [1, 2, 3, 4, 5, 6, 8, 11, 15, 22, 60]
TOP_FRAME = 60

MIN_SAMPLES = 10
MAX_ANGLE_ERROR_DEG = 2.0e-3
REQUIRE_T_BELOW = 0.25        # the series must start low on the curve
REQUIRE_T_ABOVE = 0.999       # ...and reach the top
MIN_MONOTONE_STEPS = 9

# The width at the top divided by that at the bottom is what counts: 0.98 from straight above,
# and 0 at an angle of 50 degrees, where the far edge is out of the picture. How much of the
# picture the map covers only says that it is there at all.
MIN_TOP_COVERAGE = 0.28
MIN_EDGE_RATIO = 0.90
CLEAR_TOLERANCE = 18


def retail_t(zoom: float, max_zoom: float) -> float:
    lo = math.log(CAM_NEAR_ZOOM)
    hi = math.log(max_zoom)
    if not hi > lo:
        return 0.0
    here = min(max(math.log(max(zoom, 1e-4)), lo), hi)
    return (here - lo) / (hi - lo)


def retail_pitch_deg(t: float) -> float:
    return CAM_NEAR_PITCH + t * (CAM_FAR_PITCH - CAM_NEAR_PITCH)


def retail_fov_deg(t: float) -> float:
    return CAM_NEAR_FOV + t * (CAM_FAR_FOV - CAM_NEAR_FOV)


def seen_from_afar(engine: pathlib.Path, init: str, fa_path: str, folder: pathlib.Path) -> str:
    """The largest maps in a very wide window, all the way out: the eye stands further away
    than on any other, and the ground still has to be in front of the far plane.
    """
    from check_strategic_icon_capture import read_rgba8_png

    width, height, side = 1600, 500, 4096
    run = subprocess.run(
        [str(engine), "--init", init, "--fa-path", fa_path,
         "--map", "/maps/SCMP_029/SCMP_029_scenario.lua", "--width", str(width),
         "--height", str(height), "--camera-dist", "99999", "--camera-yaw", "0", "--no-fow",
         "--capture-frames", "60", "--capture-dir", str(folder)],
        text=True, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=300)
    (folder / "run.log").write_text(run.stdout, encoding="utf-8")
    clear = re.search(r"\[capture\] scene-clear-color=(\d+),(\d+),(\d+)", run.stdout)
    zoom = re.search(r"\[capture\] zoom-curve frame=60 zoom=([-\d.]+)", run.stdout)
    if run.returncode or not clear or not zoom:
        raise RuntimeError(f"no picture of the largest map; inspect {folder / 'run.log'}")
    w, h, channels, pixels = read_rgba8_png(folder / "frame_60.png")
    bg = [int(v) for v in clear.groups()]
    seen = [any(abs(pixels[(y * w + x) * channels + c] - bg[c]) > CLEAR_TOLERANCE for c in range(3))
            for y in range(0, h, 8) for x in range(0, w, 8)]
    covered = sum(seen) / len(seen)
    # The zoom is the width of the view, so this is what the map can fill of it.
    wide = float(zoom[1])
    can = min(side / wide, 1) * min(side / (wide * height / width), 1)
    if covered < 0.75 * can:
        raise RuntimeError(f"the largest map fills {covered:.3f} of a wide window, not {can:.3f}: "
                           "it is beyond the far plane")
    return f"the largest map fills {covered:.3f} of a wide window, of {can:.3f}"


def main() -> int:
    from check_strategic_icon_capture import read_rgba8_png

    parser = argparse.ArgumentParser()
    parser.add_argument("--engine", required=True, type=pathlib.Path)
    parser.add_argument("--output", required=True, type=pathlib.Path)
    args = parser.parse_args()

    fa_path = os.environ.get("OSC_FA_PATH", "")
    init = os.environ.get("OSC_VANILLA_INIT", "") or os.environ.get("OSC_INIT", "")
    if (not fa_path or not pathlib.Path(fa_path).is_dir()
            or not init or not pathlib.Path(init).is_file()):
        print("camera-zenith capture: game install unavailable; source .opensupcom.env")
        return SKIP
    if not os.environ.get("VK_ICD_FILENAMES"):
        print("camera-zenith capture: VK_ICD_FILENAMES is unset")
        return SKIP

    folder = capture_dirs.new_dir("run-", args.output)
    command = [
        str(args.engine), "--init", init, "--fa-path", fa_path,
        "--map", "/maps/SCMP_009/SCMP_009_scenario.lua",
        # From the nearest; 99999 becomes the furthest.
        "--camera-dist", "10", "--camera-target-dist", "99999",
        "--camera-yaw", "0",
        # Without fog, so that only the camera counts.
        "--no-fow",
        "--capture-frames", ",".join(str(f) for f in FRAMES),
        "--capture-dir", str(folder),
    ]
    result = subprocess.run(command, env=os.environ.copy(), text=True,
                            stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                            timeout=300)
    log_path = folder / "run.log"
    log_path.write_text(result.stdout, encoding="utf-8")
    if result.returncode:
        raise RuntimeError(f"engine exited {result.returncode}; inspect {log_path}")

    samples = [
        {
            "frame": int(m.group(1)), "zoom": float(m.group(2)),
            "max_zoom": float(m.group(3)), "t": float(m.group(4)),
            "pitch": float(m.group(5)), "fov": float(m.group(6)),
        }
        for m in re.finditer(
            r"\[capture\] zoom-curve frame=(\d+) zoom=([-\d.]+) "
            r"max_zoom=([-\d.]+) t=([-\d.]+) pitch_deg=([-\d.]+) "
            r"fov_deg=([-\d.]+)", result.stdout)
    ]

    # -- There are enough pictures --
    if len(samples) < MIN_SAMPLES:
        raise RuntimeError(
            f"only {len(samples)} zoom-curve samples (need {MIN_SAMPLES}); a "
            f"one-point series cannot show a transfer function; {log_path}")

    # -- 1. The formula --
    worst_pitch = worst_fov = 0.0
    for s in samples:
        t = retail_t(s["zoom"], s["max_zoom"])
        worst_pitch = max(worst_pitch, abs(s["pitch"] - retail_pitch_deg(t)))
        worst_fov = max(worst_fov, abs(s["fov"] - retail_fov_deg(t)))
    if worst_pitch > MAX_ANGLE_ERROR_DEG or worst_fov > MAX_ANGLE_ERROR_DEG:
        rows = ", ".join(
            "z=%.2f engine_pitch=%.4f retail_pitch=%.4f engine_fov=%.4f "
            "retail_fov=%.4f" % (
                s["zoom"], s["pitch"], retail_pitch_deg(retail_t(s["zoom"], s["max_zoom"])),
                s["fov"], retail_fov_deg(retail_t(s["zoom"], s["max_zoom"])))
            for s in samples)
        raise RuntimeError(
            f"the rendered camera does not follow retail's recovered curve: "
            f"worst pitch error {worst_pitch:.5f} deg, worst FOV error "
            f"{worst_fov:.5f} deg (tolerance {MAX_ANGLE_ERROR_DEG}); {rows}")

    # -- 2. Evenly --
    ts = [s["t"] for s in samples]
    monotone = sum(1 for a, b in zip(ts, ts[1:]) if b >= a - 1e-6)
    if monotone < MIN_MONOTONE_STEPS:
        raise RuntimeError(
            f"the zoom series is not monotone ({monotone} of {len(ts)-1} steps "
            f"non-decreasing): t={['%.4f' % v for v in ts]}")
    if min(ts) > REQUIRE_T_BELOW or max(ts) < REQUIRE_T_ABOVE:
        raise RuntimeError(
            f"the series does not span the curve: t in [{min(ts):.4f}, "
            f"{max(ts):.4f}], need to start <= {REQUIRE_T_BELOW} and reach "
            f">= {REQUIRE_T_ABOVE}")
    if len({round(v, 4) for v in ts}) < MIN_SAMPLES - 1:
        raise RuntimeError(
            "the samples are not distinct — the camera jumped rather than eased:"
            f" t={['%.4f' % v for v in ts]}")

    # -- 3a. The last one looks straight down --
    top = next((s for s in samples if s["frame"] == TOP_FRAME), None)
    if top is None:
        raise RuntimeError(f"no sample at the top frame {TOP_FRAME}")
    if abs(top["pitch"] - CAM_FAR_PITCH) > MAX_ANGLE_ERROR_DEG:
        raise RuntimeError(
            f"at maximum zoom the pitch is {top['pitch']:.4f} deg, not "
            f"cam_FarPitch {CAM_FAR_PITCH}")

    # -- 3b. The picture itself --
    clear = re.search(r"\[capture\] scene-clear-color=(\d+),(\d+),(\d+)",
                      result.stdout)
    if not clear:
        raise RuntimeError(f"no scene clear colour in the log; {log_path}")
    bg = tuple(int(clear.group(i)) for i in (1, 2, 3))

    png = folder / f"frame_{TOP_FRAME}.png"
    if not png.is_file():
        raise RuntimeError(f"capture retained no top-zoom frame: {png}")
    width, height, channels, pixels = read_rgba8_png(png)

    def is_map(x, y):
        i = (y * width + x) * channels
        return not all(abs(pixels[i + c] - bg[c]) <= CLEAR_TOLERANCE
                       for c in range(3))

    def row_map_pixels(y):
        return sum(1 for x in range(width) if is_map(x, y))

    sampled_rows = range(0, height, 4)
    covered = sum(row_map_pixels(y) for y in sampled_rows)
    coverage = covered / (len(list(sampled_rows)) * width)
    top_row = row_map_pixels(int(height * 0.12))
    bottom_row = row_map_pixels(int(height * 0.88))
    edge_ratio = top_row / bottom_row if bottom_row else 0.0

    problems = []
    if coverage < MIN_TOP_COVERAGE:
        problems.append(
            f"map covers {coverage:.4f} of the top-zoom frame, floor "
            f"{MIN_TOP_COVERAGE} — most of the screen is empty background")
    if edge_ratio < MIN_EDGE_RATIO:
        problems.append(
            f"the map's far edge is {edge_ratio:.4f} of its near edge "
            f"({top_row} vs {bottom_row} px), floor {MIN_EDGE_RATIO} — the "
            "camera is still looking at the map obliquely")
    if problems:
        raise RuntimeError("; ".join(problems))

    print("camera-zenith capture: PASS samples=%d t=[%.4f..%.4f] "
          "pitch=[%.3f..%.3f] fov=[%.3f..%.3f] worst_pitch_err=%.6f "
          "worst_fov_err=%.6f coverage=%.4f edge_ratio=%.4f"
          % (len(samples), min(ts), max(ts),
             min(s["pitch"] for s in samples), max(s["pitch"] for s in samples),
             min(s["fov"] for s in samples), max(s["fov"] for s in samples),
             worst_pitch, worst_fov, coverage, edge_ratio))
    print("camera-zenith capture series: " + ", ".join(
        "z=%.1f t=%.4f pitch=%.3f" % (s["zoom"], s["t"], s["pitch"])
        for s in samples))
    print(f"camera-zenith capture artifact: {png}")
    print("camera-zenith capture: PASS "
          + seen_from_afar(args.engine, init, fa_path, capture_dirs.new_dir("far-", args.output)))
    return 0


if __name__ == "__main__":
    try:
        raise SystemExit(capture_dirs.run(main))
    except (RuntimeError, subprocess.TimeoutExpired) as error:
        print(f"camera-zenith capture: FAIL: {error}", file=sys.stderr)
        raise SystemExit(1)
