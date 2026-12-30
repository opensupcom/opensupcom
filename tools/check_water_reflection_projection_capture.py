#!/usr/bin/env python3
"""A ship's reflection moves with the ship when the camera moves. Two runs, with and without
the ship, and two pictures of each: what differs is the ship and its reflection, and how far
each has moved is measured. With another lens than 45 degrees on purpose, because a
reflection that is drawn with a fixed one would only fit there.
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

FRAMES = (60, 62)


def capture(engine, root, ship):
    out = capture_dirs.new_dir('ship-' if ship else 'empty-', root)
    args = [str(engine), '--init', os.environ['OSC_FAF_INIT'],
            '--fa-path', os.environ['OSC_FA_PATH'],
            '--map', '/maps/SCMP_020/SCMP_020_scenario.lua',
            '--camera-x', '300', '--camera-z', '300', '--camera-dist', '65',
            '--camera-yaw', '0', '--camera-pitch', '.35',
            '--camera-fov', '1.093183', '--no-fow',
            '--camera-pan-x', '10', '--camera-pan-frame', '61',
            '--width', '1600', '--height', '900',
            '--capture-frames', ','.join(map(str, FRAMES)),
            '--capture-dir', str(out)]
    if ship:
        args += ['--capture-unit', 'ues0302']
    env = os.environ.copy()
    env['OSC_MUTE_AUDIO'] = '1'
    # The ship itself and not its icon.
    env['OSC_STAGE_UI_FRAME'] = '1'
    env['OSC_STAGE_UI_LUA'] = "ConExecute('ui_NisRenderIcons false')"
    run = subprocess.run(args, env=env, capture_output=True, text=True, timeout=240)
    log = run.stdout + run.stderr
    (out / 'run.log').write_text(log, encoding="utf-8")
    if run.returncode or ('Shader compile error' in log):
        raise RuntimeError(f'capture failed: {out}')
    if '[stage-ui] OSC_STAGE_UI_LUA ran at frame 1 ' not in log:
        raise RuntimeError(f'mesh-mode fixture did not run: {out}')
    if ship and "spawned subject 'ues0302'" not in log:
        raise RuntimeError('subject population missing')
    counts = [int(n) for n in re.findall(r'\[capture\] reflection_draws=(\d+)', log)]
    if len(counts) != len(FRAMES):
        raise RuntimeError(f'expected {len(FRAMES)} reflection censuses: {out}')
    return out, counts


def measure(ship, empty, lo, hi):
    w, h, rgba = ship
    ew, eh, control = empty
    if (w, h) != (ew, eh):
        raise RuntimeError('matched capture dimensions differ')
    changed = total = sx = sy = 0
    x0, x1 = int(w * .2), int(w * .65)
    y0, y1 = int(h * lo), int(h * hi)
    for y in range(y0, y1):
        for x in range(x0, x1):
            i = (y*w+x)*4
            delta = sum(abs(rgba[i+k]-control[i+k]) for k in range(3))/3
            # A difference of 2 of 255 or less is none.
            if delta > 2:
                changed += 1
                total += delta
                sx += x*delta
                sy += y*delta
    if changed < 20 or total <= 0:
        raise RuntimeError(f'no measurable subject in y={lo}..{hi}: {changed} pixels')
    return dict(changed=changed, area=(x1-x0)*(y1-y0),
                fraction=changed/((x1-x0)*(y1-y0)),
                mean_changed=total/changed, x=sx/total, y=sy/total)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--engine', required=True, type=Path)
    parser.add_argument('--output', required=True, type=Path)
    args = parser.parse_args()
    for key in ('OSC_FAF_INIT', 'OSC_FA_PATH', 'VK_ICD_FILENAMES'):
        if not os.environ.get(key) or not Path(os.environ[key]).exists():
            print(f'reflection-projection: {key} unavailable — SKIPPED, not passed')
            return 77
    args.output.mkdir(parents=True, exist_ok=True)
    ship, ship_counts = capture(args.engine, args.output, True)
    empty, empty_counts = capture(args.engine, args.output, False)
    if not all(a > b for a, b in zip(ship_counts, empty_counts)):
        raise RuntimeError(f'reflected-subject population missing: {ship_counts}/{empty_counts}')
    rows = []
    for frame in FRAMES:
        a = read_rgba8_png(ship / f'frame_{frame}.png')
        b = read_rgba8_png(empty / f'frame_{frame}.png')
        rows.append(dict(frame=frame, ship=measure(a, b, .3, .5),
                         reflection=measure(a, b, .53, .7)))
    dx = rows[1]['ship']['x']-rows[0]['ship']['x']
    rx = rows[1]['reflection']['x']-rows[0]['reflection']['x']
    if abs(dx) < 20:
        raise RuntimeError(f'camera pan not observable: ship dx={dx}')
    ratio = rx/dx
    result = dict(ship=str(ship), empty=str(empty), frames=rows,
                  ship_dx=dx, reflection_dx=rx, motion_ratio=ratio)
    (args.output / 'measurement.json').write_text(json.dumps(result, indent=2)+'\n', encoding="utf-8")
    print(json.dumps(result, indent=2))
    # They need not move exactly alike, because of the distance and of the waves: 0.7 to 1.2.
    # With the wrong lens it is about 1.46, and below 0 if it goes the other way.
    if not .7 <= ratio <= 1.2:
        raise RuntimeError(f'reflection slips under pan: ship={dx:.3f}px '
                           f'reflection={rx:.3f}px ratio={ratio:.4f} (expected .7..1.2)')
    print('reflection-projection: PASS — source and reflected pixels track the pan')
    return 0


if __name__ == '__main__':
    try:
        raise SystemExit(capture_dirs.run(main))
    except (RuntimeError, subprocess.TimeoutExpired) as error:
        raise SystemExit(f'reflection-projection: FAIL: {error}')
