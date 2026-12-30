#!/usr/bin/env python3
"""From far away the icons of units are still seen, with the whole interface in front of them.
Eight kinds of units at three heights. The log only says where they are; that each has its
sign and the colour of its team is seen in the picture.
"""
from __future__ import annotations

import argparse
import json
import os
from pathlib import Path
import re
import subprocess

import capture_dirs
from check_water_surface_capture import read_rgba8_png

STAGE = """
local ids={'uel0001','uel0201','uel0105','ueb0101',
           'ueb1103','ueb3101','ueb0102','ues0103'}
for i,id in ipairs(ids) do
    local x=650+math.mod(i-1,4)*34
    local z=560+math.floor((i-1)/4)*34
    local u=CreateUnit(id,1,x,GetSurfaceHeight(x,z),z,0,0,0)
    u:SetImmobile(true)
    LOG('[722-fixture] '..id..' id='..u:GetEntityId())
end
LOG('[722-fixture] staged='..table.getn(ids))
"""


def capture(engine, root, zoom):
    out = capture_dirs.new_dir(f'z{zoom}-', root)
    env = os.environ.copy()
    env.update(OSC_MUTE_AUDIO='1', OSC_ICON_RECT_PROBE='1', OSC_STAGE_LUA=STAGE,
               OSC_STAGE_UI_FRAME='650')
    env['OSC_STAGE_UI_LUA'] = (
        "local c=GetCamera('WorldCamera'); "
        f"c:MoveToRegion({{x0={701 - zoom / 2},y0={577 - zoom / 2},x1={701 + zoom / 2},y1={577 + zoom / 2}}},0); "
        "LOG('[722-camera] zoom='..c:GetZoom())")
    argv = [str(engine), '--init', env['OSC_FAF_INIT'],
            '--fa-path', env['OSC_FA_PATH'], '--faf-data', env['OSC_FAF_PATH'],
            '--capture-lobby-launch', '--no-fow', '--camera-x', '701',
            '--camera-z', '577', '--camera-dist', str(zoom), '--camera-yaw', '0',
            '--width', '1600', '--height', '900', '--capture-frames', '700',
            '--capture-dir', str(out)]
    run = subprocess.run(argv, env=env, capture_output=True, text=True, timeout=240)
    log = run.stdout + run.stderr
    (out / 'run.log').write_text(log, encoding="utf-8")
    if run.returncode or 'Shader compile error' in log:
        raise RuntimeError(f'capture failed: {out}')
    for marker in ('GameState: loading -> game', '[722-fixture] staged=8',
                   '[stage-ui] OSC_STAGE_UI_LUA ran'):
        if marker not in log:
            raise RuntimeError(f'population missing {marker}: {out}')
    census = re.search(r'corpus units=(\d+).*resolved=(\d+) missing=(\d+)', log)
    if not census or int(census[2]) == 0 or int(census[3]) != 0:
        raise RuntimeError(f'icon texture census invalid: {out}')
    camera = re.search(r'\[722-camera\] zoom=([\d.]+)', log)
    limits = re.search(r'zoom-curve zoom=[\d.]+ max_zoom=([\d.]+)', log)
    if not camera or not limits:
        raise RuntimeError(f'camera denominator missing: {out}')
    actual, maximum = float(camera[1]), float(limits[1])
    if abs(actual-min(float(zoom), maximum)) > .01:
        raise RuntimeError(f'camera did not reach requested zoom: {actual}/{maximum}')
    lines = re.findall(r'icon-rects n=(\d+) scale=([\d.]+) ([^\r\n]*)', log)
    if not lines or int(lines[-1][0]) < 8:
        raise RuntimeError(f'icons disappeared at zoom {actual}: '
                           f'{lines[-1][0] if lines else 0} submitted, expected at least 8')
    rects = [list(map(float, cell.split(',')))
             for cell in lines[-1][2].split(';') if cell]
    if len(rects) != int(lines[-1][0]):
        raise RuntimeError('rectangle probe truncated the population')
    w, h, rgba = read_rgba8_png(out / 'frame_700.png')
    rows = []
    for j,(x,y,rw,rh) in enumerate(rects):
        for bx,by,bw,bh in rects[:j]:
            if x < bx+bw and bx < x+rw and y < by+bh and by < y+rh:
                raise RuntimeError(f'overlapping icons cannot vouch for each other: {out}')
        dark = white = colour = 0
        for py in range(max(0,int(y)), min(h,int(y+rh))):
            for px in range(max(0,int(x)), min(w,int(x+rw))):
                k = (py*w+px)*4
                r,g,b = rgba[k:k+3]
                dark += max(r,g,b) < 50
                white += min(r,g,b) > 200
                colour += max(r,g,b)-min(r,g,b) > 100 and max(r,g,b) > 150
        rows.append(dict(rect=[x,y,rw,rh], dark=dark, white=white, colour=colour))
        # One at rest has no white pin, and one that is selected has white instead of black.
        if dark + white < 2 or colour < 2:
            raise RuntimeError(f'icon {j} submitted but not visible at zoom {actual}: '
                               f'{rows[-1]} in {out}')
    return dict(output=str(out), zoom=actual, maximum=maximum,
                corpus_units=int(census[1]), resolved=int(census[2]),
                submitted=len(rects), pixel_confirmed=len(rows), icons=rows)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--engine', required=True, type=Path)
    parser.add_argument('--output', required=True, type=Path)
    args = parser.parse_args()
    for key in ('OSC_FAF_INIT', 'OSC_FA_PATH', 'OSC_FAF_PATH', 'VK_ICD_FILENAMES'):
        if not os.environ.get(key) or not Path(os.environ[key]).exists():
            print(f'icon-far-zoom: {key} unavailable — SKIPPED, not passed')
            return 77
    args.output.mkdir(parents=True, exist_ok=True)
    rows = [capture(args.engine, args.output, zoom) for zoom in (300,700,99999)]
    (args.output/'measurement.json').write_text(json.dumps(rows,indent=2)+'\n', encoding="utf-8")
    for row in rows:
        print(f"icon-far-zoom: zoom={row['zoom']} max={row['maximum']} "
              f"pixels={row['pixel_confirmed']}/{row['submitted']} "
              f"resolved={row['resolved']} corpus-units={row['corpus_units']}")
    print('icon-far-zoom: PASS — full UI retains authored icons at maximum zoom')
    return 0


if __name__ == '__main__':
    try:
        raise SystemExit(capture_dirs.run(main))
    except (RuntimeError, subprocess.TimeoutExpired) as error:
        raise SystemExit(f'icon-far-zoom: FAIL: {error}')
