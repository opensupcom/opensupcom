#!/usr/bin/env python3
"""The shadows are right from every distance: pictures with and without them, at the same places
of the ground, before and after the camera has moved. What the ground itself looks like is
taken out first.
"""
from __future__ import annotations

import argparse
import json
import math
import os
from pathlib import Path
import re
import subprocess

import capture_dirs
from check_water_surface_capture import read_rgba8_png


FRAMES = (700, 701, 702)
PITCH = 1.2
FOV = 0.785398
PAN = 0.25
X, Z = 700.0, 400.0


def capture(engine: Path, output: Path, distance: float, shadows: bool) -> Path:
    for key in ("OSC_FA_PATH", "OSC_FAF_PATH", "OSC_FAF_INIT"):
        value = os.environ.get(key, "")
        if not value or not Path(value).exists():
            print(f"shadow-system: {key} missing/invalid — SKIPPED, not passed")
            raise SystemExit(77)
    run = capture_dirs.new_dir(f"z{distance:g}-{'on' if shadows else 'off'}-", output)
    env = os.environ.copy()
    env["OSC_MUTE_AUDIO"] = "1"
    env["OSC_STAGE_LUA"] = f"""
local x,z=700,400
local y=GetTerrainHeight(x,z)
CreateUnit('ueb1103',1,x,y,z)
LOG('[shadow-fixture] ueb1103 y='..y)
for _,pan in ipairs({{0,{PAN}}}) do
    LOG('[shadow-camera] '..pan..' '..GetTerrainHeight(x+pan,z)..' '..
        GetTerrainHeight(x+pan,z+{distance}*math.cos({PITCH})))
end
for iz=-40,40 do
    for ix=-40,40 do
        local gx,gz=x+ix*0.1,z+iz*0.1
        LOG('[shadow-ground] '..gx..' '..GetTerrainHeight(gx,gz)..' '..gz)
    end
end
"""
    env["OSC_STAGE_UI_FRAME"] = "650"
    env["OSC_STAGE_UI_LUA"] = (
        "local c=GetCamera('WorldCamera'); c:RestoreSettings({Focus={700,0,400},"
        f"Zoom={distance},Pitch={PITCH},Heading=math.pi}}); c:HoldRotation(); "
        f"ConExecute('ren_Shadows {'true' if shadows else 'false'}'); "
        "ConExecute('ren_Ui false')")
    command = [str(engine), "--init", env["OSC_FAF_INIT"],
               "--fa-path", env["OSC_FA_PATH"], "--faf-data", env["OSC_FAF_PATH"],
               "--capture-lobby-launch", "--camera-x", str(X), "--camera-z", str(Z),
               "--camera-dist", str(distance), "--camera-yaw", "0",
               "--camera-pitch", str(PITCH), "--camera-fov", str(FOV), "--no-fow",
               "--camera-pan-x", str(PAN), "--camera-pan-z", "0",
               "--camera-pan-frame", "701", "--capture-frames",
               ",".join(map(str, FRAMES)), "--capture-dir", str(run)]
    result = subprocess.run(command, env=env, capture_output=True, text=True,
                            timeout=360)
    log = result.stdout + result.stderr
    (run / "run.log").write_text(log, encoding="utf-8")
    if result.returncode:
        raise RuntimeError(f"capture exit={result.returncode}: {run}")
    for marker in ("Session started", "GameState: loading -> game",
                   "[shadow-fixture] ueb1103", "[stage-ui] OSC_STAGE_UI_LUA ran"):
        if marker not in log:
            raise RuntimeError(f"population missing {marker!r}: {run}")
    # Without shadows no work is done for them either.
    if log.count(f"[capture] shadow_maps drawn={str(shadows).lower()} ") != len(FRAMES):
        raise RuntimeError(f"the shadow maps are {'not ' if shadows else ''}drawn: {run}")
    for frame in FRAMES:
        if not (run / f"frame_{frame}.png").is_file():
            raise RuntimeError(f"missing frame {frame}: {run}")
    return run


def pixel(image, x, y):
    width, height, rgba = image
    if not (1 <= x < width-2 and 1 <= y < height-2):
        return None
    ix, iy = int(x), int(y)
    fx, fy = x-ix, y-iy
    value = 0.0
    for dx, dy, weight in ((0,0,(1-fx)*(1-fy)), (1,0,fx*(1-fy)),
                           (0,1,(1-fx)*fy), (1,1,fx*fy)):
        offset = ((iy+dy)*width+ix+dx)*4
        value += weight * sum(rgba[offset:offset+3])/3.0
    return value


def screen(point, distance, ground, width, height, pan, under_eye=0):
    x, y, z = point
    # The same camera, worked out again here.
    dx = x-(X+pan)
    eye_height = max(ground+distance*math.sin(PITCH), under_eye+2)
    actual_pitch = math.atan2(eye_height-ground,distance*math.cos(PITCH))
    dy = y-eye_height
    dz = z-(Z+distance*math.cos(PITCH))
    depth = -dy*math.sin(actual_pitch)-dz*math.cos(actual_pitch)
    if depth <= 0:
        return (-1,-1)
    scale = height/(2*math.tan(FOV/2)*depth)
    return (width/2+dx*scale,
            height/2-(dy*math.cos(actual_pitch)-dz*math.sin(actual_pitch))*scale)


def measure(on: Path, off: Path, distance: float) -> dict:
    log = (on / "run.log").read_text(encoding="utf-8")
    points = [tuple(map(float, m)) for m in re.findall(
        r"\[shadow-ground\] ([-\d.]+) ([-\d.]+) ([-\d.]+)", log)]
    if len(points) != 6561:
        raise RuntimeError(f"heightfield denominator={len(points)}, expected 6561")
    camera_heights = [tuple(map(float, m)) for m in re.findall(
        r"\[shadow-camera\] ([-\d.]+) ([-\d.]+) ([-\d.]+)", log)]
    if len(camera_heights) != 2:
        raise RuntimeError("missing pre/post-pan camera ground and clearance heights")
    fits = re.findall(r"\[capture\] shadow-fit frame=.*", log)
    if len(fits) != 3 or any(abs(float(re.search(r"zoom=([\d.]+)", line)[1])
                                 - distance) > 0.0001 for line in fits):
        raise RuntimeError(f"wrong camera population: {fits}")
    images = [(read_rgba8_png(on/f"frame_{f}.png"),
               read_rgba8_png(off/f"frame_{f}.png")) for f in FRAMES]
    width, height = images[0][0][:2]
    if any(a[:2] != (width,height) or b[:2] != (width,height) for a,b in images):
        raise RuntimeError("capture dimensions changed")
    samples = []
    unique_pixels = set()
    for point in points:
        # Not on the generator itself, only on the ground.
        if math.hypot(point[0]-X, point[2]-Z) < 1.0:
            continue
        contribution = []
        coords = []
        for index, (a,b) in enumerate(images):
            pan, focus_y, under_eye = camera_heights[0 if index==0 else 1]
            sx,sy = screen(point,distance,focus_y,width,height,pan,under_eye)
            av,bv = pixel(a,sx,sy),pixel(b,sx,sy)
            if av is None or bv is None:
                break
            contribution.append(max(0.0,bv-av))
            coords.append((round(sx),round(sy)))
        if len(contribution) == 3:
            samples.append((point, contribution))
            unique_pixels.add(coords[0])
    shadow = [(p,v) for p,v in samples if max(v) > 5.0]
    if len(shadow) < 20 or len(unique_pixels) < 100:
        raise RuntimeError(f"vacuous shadow population: {len(shadow)}/{len(samples)} "
                           f"samples, {len(unique_pixels)} unique first-frame pixels")
    # The middle of the shadow says roughly where it points. The exact direction is tested in
    # test_shadow_projection.cpp.
    weight = sum(v[0] for _,v in shadow)
    dx = sum((p[0]-X)*v[0] for p,v in shadow)/max(weight,1e-9)
    dz = sum((p[2]-Z)*v[0] for p,v in shadow)/max(weight,1e-9)
    sun = tuple(map(float,re.search(r"sunDir=\(([-\d.]+),([-\d.]+),([-\d.]+)\)",log).groups()))
    observed = math.degrees(math.atan2(dz,dx))
    expected = math.degrees(math.atan2(-sun[2],-sun[0]))
    azimuth_error = abs((observed-expected+180)%360-180)
    pan_delta = sum(abs(v[1]-v[0]) for _,v in shadow)/len(shadow)
    control_delta = sum(abs(v[2]-v[1]) for _,v in shadow)/len(shadow)
    changed = sum(abs(v[1]-v[0]) > 5 for _,v in shadow)
    changed_mean = sum(abs(v[1]-v[0]) for _,v in shadow
                       if abs(v[1]-v[0]) > 5)/max(changed,1)
    result = dict(distance=distance, on=str(on), off=str(off),
                  shadow_samples=len(shadow), ground_samples=len(samples),
                  unique_first_frame_pixels=len(unique_pixels),
                  centroid_azimuth_error_degrees=azimuth_error,
                  centroid_distance_world=math.hypot(dx,dz),
                  pan_mean_shadow_delta=pan_delta, control_mean_shadow_delta=control_delta,
                  changed_shadow_samples=changed,
                  changed_shadow_fraction=changed/len(shadow),
                  mean_delta_over_changed_shadow_samples=changed_mean,
                  fit_telemetry=fits)
    return result


def check(row: dict) -> None:
    # Pictures with and without shadow, at the same places before and after the camera has
    # moved. At the edges a little may change: 8 of 255 while it moves, and 3 while it stands.
    # With a shadow that is late it is about 26.
    for key, limit in (("pan_mean_shadow_delta",8.0),
                       ("control_mean_shadow_delta",3.0)):
        if row[key] > limit:
            raise RuntimeError(f"shadow-system z={row['distance']:g}: {key}="
                               f"{row[key]:.6f} > {limit:.6f}")
    # It has to point away from the sun, by half a circle at least.
    if row["centroid_azimuth_error_degrees"] >= 90:
        raise RuntimeError("shadow centroid is on the sunward side of its caster")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--engine", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--distances", default="8,16,35,80")
    args = parser.parse_args()
    args.output.mkdir(parents=True,exist_ok=True)
    results=[]
    for distance in map(float,args.distances.split(",")):
        on=capture(args.engine.resolve(),args.output,distance,True)
        off=capture(args.engine.resolve(),args.output,distance,False)
        row=measure(on,off,distance)
        results.append(row)
        print(json.dumps(row),flush=True)
        (args.output/"metrics.json").write_text(json.dumps(results,indent=2)+"\n", encoding="utf-8")
        check(row)
    print(f"shadow-system: PASS {len(results)} distances; artifacts {args.output}")


if __name__ == "__main__":
    raise SystemExit(capture_dirs.run(main))
