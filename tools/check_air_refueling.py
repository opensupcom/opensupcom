#!/usr/bin/env python3
"""Aircraft use fuel, land on a platform and are filled up again, as fast as their
blueprints say. Nothing sets the fuel, and no blueprint is changed. The picture of the
end is looked at as well.
"""
import argparse
import os
from pathlib import Path
import subprocess

import capture_dirs
from check_water_surface_capture import read_rgba8_png

STAGE = r'''
local function checkSite(siteBp, x, z)
    local y = GetSurfaceHeight(x,z)
    local site = CreateUnitHPR(siteBp, 'ARMY_1', x,y,z,0,0,0)
    local p = CreateUnitHPR('uea0102', 'ARMY_1', x+5,y+10,z,0,0,0)
    local bp = p:GetBlueprint()
    local rate = bp.Physics.FuelRechargeRate / bp.Physics.FuelUseTime * 0.1 *
                 (site:GetBlueprint().AI.RefuelingMultiplier or 1)
    assert(rate > 0 and p:GetFuelRatio() == 1, 'empty/invalid fuel population')
    local start = p:GetFuelRatio()
    -- Two points: a patrol of one ends there (exe 0x0059fae1), and the aircraft lands and
    -- fills up by itself.
    IssuePatrol({p}, {x+30,y,z+30})
    IssuePatrol({p}, {x+5,y,z})
    -- Leave room for several unsaturated refuel ticks. A near-full tank
    -- would clamp to one and conceal a wrongly loaded multiplier.
    WaitTicks(math.ceil(4 * rate * bp.Physics.FuelUseTime * 10))
    assert(p:GetFuelRatio() < start and p:GetFuelRatio() > 0, 'no flight consumption')
    IssueClearCommands({p})
    IssueTransportLoad({p}, site)
    local docked = false
    for i=1,100 do
        WaitTicks(1)
        if p:GetParent() == site then docked=true; break end
    end
    assert(docked, 'never reached staging attachment')
    local before = p:GetFuelRatio()
    assert(before + rate < 1, 'rate discriminator saturated before measurement')
    local tick = GetGameTick()
    WaitTicks(1)
    local elapsed = GetGameTick()-tick
    local expected = math.min(1, before + rate * elapsed)
    local after = p:GetFuelRatio()
    assert(after > before, 'attached aircraft did not refuel')
    assert(math.abs(after-expected) < 0.000002, 'wrong blueprint refuel rate')
    LOG(string.format('[refuel-723] PASS site=%s before=%.9f after=%.9f expected=%.9f ticks=%d',
        siteBp, before, after, expected, elapsed))
end
ForkThread(function() checkSite('ueb5202',660,380) end)
ForkThread(function() checkSite('urs0303',350,380) end)
'''


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--engine', required=True, type=Path)
    args = parser.parse_args()
    env = dict(os.environ)
    if not all(env.get(k) for k in ('OSC_FAF_INIT','OSC_FA_PATH','OSC_FAF_PATH')):
        print('refuel-723: SKIP — mounted FAF/FA required')
        return 77
    out = capture_dirs.new_dir('osc723-refuel-')
    env.update(OSC_STAGE_LUA=STAGE, OSC_MUTE_AUDIO='1')
    cmd = [str(args.engine.resolve()), '--init',env['OSC_FAF_INIT'],
           '--fa-path',env['OSC_FA_PATH'], '--faf-data',env['OSC_FAF_PATH'],
           '--map','/maps/SCMP_009/SCMP_009_scenario.lua',
           '--capture-frames','7200','--capture-dir',str(out),
           '--camera-x','660','--camera-z','380','--camera-dist','120',
           '--camera-fov','0.785398']
    print(f'refuel-723: artifacts {out}', flush=True)
    with (out/'run.log').open('w', encoding="utf-8") as log:
        result = subprocess.run(cmd,env=env,stdout=log,stderr=subprocess.STDOUT,timeout=600)
    if result.returncode:
        raise RuntimeError(f'engine exit {result.returncode}')
    w,h,p = read_rgba8_png(out/'frame_7200.png')
    lit = sum(max(p[i:i+3])>8 for i in range(0,len(p),4))
    assert lit>w*h//2, f'world image mostly black: {lit}/{w*h}'
    log = (out/'run.log').read_text(errors='replace', encoding="utf-8")
    passed = [line for line in log.splitlines() if '[refuel-723] PASS' in line]
    for line in passed:
        print(line)
    assert len(passed)==2 and all(any(f'site={site} ' in line for line in passed)
                                 for site in ('ueb5202','urs0303')), \
        f'{len(passed)}/2 refuel sites passed; see {out}/run.log'
    print(f'refuel-723: PASS 2/2 sites; world pixels lit={lit}/{w*h}')
    return 0


if __name__ == '__main__':
    try:
        raise SystemExit(capture_dirs.run(main))
    except (AssertionError, OSError, RuntimeError, ValueError, subprocess.TimeoutExpired) as e:
        print(f'refuel-723: FAIL — {e}')
        raise SystemExit(1)
