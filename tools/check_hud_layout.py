#!/usr/bin/env python3
"""The panels of a match, in FAF from its own lobby: the icons of the two resources are drawn
in front of all else, and the tab of the recall panel does not cover them. Compared within
one run, before and after the player's name is hidden and the recall panel is taken away.
"""
from __future__ import annotations

import argparse
import math
import os
from pathlib import Path
import re
import subprocess

import capture_dirs
from check_water_surface_capture import read_rgba8_png

STAGE = r"""
local frame = GetFrame(0)
local backing = import('/lua/maui/bitmap.lua').Bitmap(frame)
backing:SetSolidColor('ffff00ff')
backing.Left:Set(frame.Width() * .03)
backing.Right:Set(frame.Width() * .095)
backing.Top:Set(0)
backing.Bottom:Set(frame.Height() * .012)
backing.Depth:Set(1)
backing:DisableHitTest()
local elapsed = 0
backing.OnFrame = function(self)
elapsed = elapsed + 1
if elapsed ~= 720 then return end
self:SetNeedsFrameUpdate(false)
local gui = import('/lua/ui/game/economy.lua').GUI
local function bounds(name, control)
    LOG(string.format('[hud737] rect %s %.8f %.8f %.8f %.8f', name,
        control.Left()/frame.Width(), control.Top()/frame.Height(),
        control.Right()/frame.Width(), control.Bottom()/frame.Height()))
end
for _, name in {'mass', 'energy'} do
    local icon = gui[name].icon
    bounds(name, icon)
    icon.Depth:Set(10000)
end
local lines = import('/lua/ui/game/score.lua').controls.armyLines
local count = 0
for _, line in lines or {} do
    if line.armyID > 0 then
        count = count + 1
        if count == 1 then
            bounds('player', line.name)
            LOG('[hud737] player=' .. tostring(line.name:GetText()))
            line.name:Hide()
        end
    end
end
LOG('[hud737] player-lines=' .. count)
local recall = import('/lua/ui/game/recall.lua')
local found = false
for i=1,30 do
    local name, value = debug.getupvalue(recall.SetLayout, i)
    if not name then break end
    if name == 'panel' and value then
        value:Destroy()
        found = true
        break
    end
end
LOG('[hud737] recall-control=' .. tostring(found))
LOG('[hud737] staged')
end
backing:SetNeedsFrameUpdate(true)
"""


def indices(width, height, box):
    x0, y0, x1, y1 = box
    assert 0 <= x0 < x1 <= 1 and 0 <= y0 < y1 <= 1, box
    for y in range(math.ceil(y0*height), math.floor(y1*height)):
        for x in range(math.ceil(x0*width), math.floor(x1*width)):
            yield (y*width+x)*4


def green(p, i):
    return p[i+1] - max(p[i], p[i+2]) > 40


def yellow(p, i):
    return min(p[i], p[i+1]) - p[i+2] > 80


def orange(p, i):
    return p[i] > 140 and p[i] - p[i+1] > 30 and p[i+1] - p[i+2] > 30


def score(work):
    log = (work/'run.log').read_text(errors='replace', encoding="utf-8")
    assert 'Session started.' in log and 'GameState: loading -> game' in log, \
        'population: the lobby never launched a game'
    assert '[hud737] staged' in log, 'population: paired controls never ran'
    assert '[hud737] recall-control=true' in log, 'population: no recall control'
    lines = re.search(r'\[hud737\] player-lines=(\d+)', log)
    assert lines and int(lines[1]) > 0, 'score panel has no player lines'
    boxes = {m[1]: tuple(map(float, m.groups()[1:])) for m in re.finditer(
        r'\[hud737\] rect (\w+) ([\d.]+) ([\d.]+) ([\d.]+) ([\d.]+)', log)}
    rw, rh, reference = read_rgba8_png(work/'frame_1560.png')
    for frame in (900, 1500):
        w, h, before = read_rgba8_png(work/f'frame_{frame}.png')
        assert (w, h) == (rw, rh), 'capture dimensions differ'
        for name, predicate in (('mass', green), ('energy', yellow)):
            authored = [i for i in indices(w, h, boxes[name]) if predicate(reference, i)]
            assert len(authored) > 32, f'{name}: raised reference icon absent'
            matched = sum(predicate(before, i) for i in authored)
            print(f'hud737 frame={frame} {name}: authored pixels visible '
                  f'{matched}/{len(authored)} = {matched/len(authored):.4f}')
            assert matched >= .95*len(authored), f'{name}: icon overdrawn'
        crop = list(indices(w, h, boxes['player']))
        present = sum(orange(before, i) for i in crop)
        hidden = sum(orange(reference, i) for i in crop)
        print(f'hud737 frame={frame} player-name orange pixels: '
              f'{present} visible / {hidden} hidden; crop={len(crop)}')
        assert present > hidden + 32, 'player-name pixels absent from scoreboard'
    # The strip above the bars for mass and energy, where a tab of the recall panel once was. It
    # has to be the same without that panel.
    w, h, before = read_rgba8_png(work/'frame_1500.png')
    crop = list(indices(w, h, (.03, 0, .095, .012)))
    backdrop = sum(before[i] > 240 and before[i+1] < 10 and before[i+2] > 240
                   for i in crop)
    assert backdrop > len(crop)/4, 'recall-strip backdrop absent or overdrawn'
    changed = sum(max(abs(before[i+c]-reference[i+c]) for c in range(3)) > 8
                  for i in crop)
    print(f'hud737 recall strip changed={changed}/{len(crop)} after destruction')
    assert changed == 0, 'inactive recall panel draws over economy header'
    print('hud737: PASS — scoreboard, MASS, ENERGY control and inactive recall pixels')


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('--engine', type=Path)
    ap.add_argument('--score', type=Path, help='score an existing captured run')
    args = ap.parse_args()
    if args.score:
        score(args.score)
        return 0
    if not args.engine:
        ap.error('--engine or --score is required')
    init, fa, faf = (os.getenv(k) for k in ('OSC_FAF_INIT', 'OSC_FA_PATH', 'OSC_FAF_PATH'))
    if not init or not fa or not faf or not Path(init).is_file() or not Path(faf).is_dir():
        print('hud737: SKIP — FAF init and mounted FA/FAF corpora required')
        return 77
    work = capture_dirs.new_dir('osc737-hud-')
    env = dict(os.environ, OSC_STAGE_UI_FRAME='800', OSC_STAGE_UI_LUA=STAGE,
               OSC_MUTE_AUDIO='1')
    cmd = [str(args.engine.resolve()), '--init', init, '--fa-path', fa,
           '--faf-data', faf, '--capture-lobby-launch', '--capture-frames',
           '900,1500,1560', '--capture-dir', str(work)]
    print(f'hud737: captures and log in {work}', flush=True)
    with (work/'run.log').open('w', encoding="utf-8") as output:
        result = subprocess.run(cmd, env=env, stdin=subprocess.DEVNULL, stdout=output,
                                stderr=subprocess.STDOUT, timeout=300)
    assert result.returncode == 0, f'engine exit {result.returncode}; {work}/run.log'
    score(work)
    return 0


if __name__ == '__main__':
    try:
        raise SystemExit(capture_dirs.run(main))
    except (AssertionError, OSError, ValueError, subprocess.TimeoutExpired) as e:
        print(f'hud737: FAIL — {e}')
        raise SystemExit(1)
