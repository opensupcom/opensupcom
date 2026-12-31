#!/usr/bin/env python3
"""The world of a match from the lobby, compared with one without an interface on the same
map. In the middle of the picture, where no panel is, it has to be about as bright.
"""
import argparse
import os
from pathlib import Path
import subprocess

from check_water_surface_capture import read_rgba8_png

CAMERA = ['--camera-x', '650', '--camera-z', '380', '--camera-dist', '260',
          '--camera-yaw', '0', '--camera-pitch', '1.3', '--camera-fov', '0.785398']


def score(subject, control):
    w, h, rgba = read_rgba8_png(subject)
    cw, ch, crgba = read_rgba8_png(control)
    assert (w, h) == (cw, ch), 'paired capture dimensions differ'
    total = lit_control = retained = 0
    for y in range(h//4, h*7//10):
        for x in range(w//4, w*3//4):
            i = (y*w+x)*4
            total += 1
            if max(crgba[i:i+3]) > 8:
                lit_control += 1
                retained += max(rgba[i:i+3]) > 8
    print(f'lobby-world-pair: crop={total}, lit control={lit_control}, '
          f'lobby retains={retained}/{lit_control}', flush=True)
    assert lit_control*2 > total, 'control contains no predominantly visible world'
    assert retained*2 > lit_control, 'lobby world occluded relative to direct-map control'


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--engine', required=True, type=Path)
    p.add_argument('--work', required=True, type=Path)
    p.add_argument('--init', required=True)
    p.add_argument('--fa-path', required=True)
    args = p.parse_args()
    log = (args.work/'run.log').read_text(errors='replace', encoding="utf-8")
    game = log.rfind('GameState: loading -> game')
    capture = log.rfind('[capture] frame 900 ')
    assert 0 <= game < capture, 'subject capture is not after loading -> game'
    control = args.work/'control'
    control.mkdir(exist_ok=True)
    cmd = [str(args.engine.resolve()), '--init', args.init, '--fa-path', args.fa_path,
           '--map', '/maps/SCMP_009/SCMP_009_scenario.lua',
           '--capture-frames', '900', '--capture-dir', str(control), *CAMERA]
    if os.environ.get('OSC_FAF_PATH'):
        cmd += ['--faf-data', os.environ['OSC_FAF_PATH']]
    env = dict(os.environ)
    env['OSC_MUTE_AUDIO'] = '1'
    with (control/'run.log').open('w', encoding="utf-8") as output:
        result = subprocess.run(cmd, env=env, stdin=subprocess.DEVNULL,
                                stdout=output, stderr=subprocess.STDOUT, timeout=300)
    assert result.returncode == 0, f'control exited {result.returncode}'
    clog = (control/'run.log').read_text(errors='replace', encoding="utf-8")
    assert 'Session started.' in clog and '[capture] frame 900 ' in clog, 'control population absent'
    score(args.work/'out/frame_900.png', control/'frame_900.png')
    print('lobby-world-pair: PASS')


if __name__ == '__main__':
    try:
        main()
    except (AssertionError, OSError, ValueError, RuntimeError,
            subprocess.TimeoutExpired) as error:
        raise SystemExit(f'lobby-world-pair: FAIL — {error}')
