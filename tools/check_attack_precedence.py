#!/usr/bin/env python3
"""A weapon fires at what it was ordered to, and not at something nearer that it had before."""
import argparse
import os
from pathlib import Path
import subprocess
import capture_dirs
from check_water_surface_capture import read_rgba8_png

STAGE = r'''
ForkThread(function()
    local function spawn(bp, army, x, z)
        return CreateUnitHPR(bp, army, x,GetTerrainHeight(x,z),z,0,0,0)
    end
    local gun=spawn('ueb2101','ARMY_1',650,380)
    local near=spawn('uel0001','ARMY_2',650,391)
    local ordered=spawn('uel0001','ARMY_2',668,380)
    near:SetFireState(1); ordered:SetFireState(1)
    -- Health loss, not net loss hidden by the ACUs' authored regeneration.
    near:SetRegenRate(0); ordered:SetRegenRate(0)
    assert(gun and near and ordered, 'missing three-unit population')
    WaitTicks(60)
    assert(near:GetHealth()<near:GetMaxHealth(), 'automatic target never took damage')
    IssueAttack({gun},ordered)
    -- Drain rounds already in flight; measure the subsequent firing window.
    WaitTicks(30)
    local n0=near:GetHealth(); local o0=ordered:GetHealth()
    assert(n0>0 and o0>0, 'targets died before measurement')
    WaitTicks(40)
    local n1=near:GetHealth(); local o1=ordered:GetHealth()
    LOG(string.format('[attack-303] damage near=%.3f ordered=%.3f',n0-n1,o0-o1))
    assert(o1<o0, 'ordered target took no damage')
    assert(n1==n0, 'old nearer automatic target still takes damage')
    LOG('[attack-303] PASS population=3')
end)
'''

def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--engine',type=Path,required=True)
    args=parser.parse_args()
    env=dict(os.environ)
    if not all(env.get(k) for k in ('OSC_FAF_INIT','OSC_FA_PATH','OSC_FAF_PATH')):
        print('attack-303: SKIP — mounted FAF/FA required'); return 77
    out=capture_dirs.new_dir('osc303-attack-')
    env.update(OSC_STAGE_LUA=STAGE,OSC_MUTE_AUDIO='1')
    cmd=[str(args.engine.resolve()),'--init',env['OSC_FAF_INIT'],
         '--fa-path',env['OSC_FA_PATH'],'--faf-data',env['OSC_FAF_PATH'],
         '--map','/maps/SCMP_009/SCMP_009_scenario.lua',
         '--capture-frames','1200','--capture-dir',str(out),
         '--camera-x','655','--camera-z','385','--camera-dist','70',
         '--camera-fov','0.785398']
    print(f'attack-303: artifacts {out}',flush=True)
    with (out/'run.log').open('w', encoding="utf-8") as log:
        result=subprocess.run(cmd,env=env,stdout=log,stderr=subprocess.STDOUT,timeout=300)
    assert result.returncode==0, f'engine exit {result.returncode}'
    w,h,p=read_rgba8_png(out/'frame_1200.png')
    lit=sum(max(p[i:i+3])>8 for i in range(0,len(p),4))
    assert lit>w*h//2, f'world image mostly black: {lit}/{w*h}'
    log=(out/'run.log').read_text(errors='replace', encoding="utf-8")
    for line in log.splitlines():
        if '[attack-303]' in line: print(line)
    assert '[attack-303] PASS population=3' in log, f'no passing engagement: {out}'
    print(f'attack-303: PASS; lit world pixels={lit}/{w*h}')
    return 0

if __name__=='__main__':
    raise SystemExit(capture_dirs.run(main))
