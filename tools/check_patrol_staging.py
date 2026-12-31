#!/usr/bin/env python3
"""Aircraft on patrol fly to a platform by themselves when their fuel is low, and go on
afterwards. SetFuelRatio only makes it low. Nothing but IssuePatrol is ordered.
"""
import argparse
import os
from pathlib import Path
import subprocess

import capture_dirs

STAGE = r'''
ForkThread(function()
    local x,z=660,380
    local y=GetSurfaceHeight(x,z)
    local site=CreateUnitHPR('ueb5202','ARMY_1',x,y,z,0,0,0)
    local plane=CreateUnitHPR('uea0102','ARMY_1',x+15,y+18,z+25,0,0,0)
    plane:SetFuelRatio(.15)
    IssuePatrol({plane},{x+40,y,z+40})
    local docked=false
    for i=1,500 do
        WaitTicks(1)
        if plane:GetParent()==site then docked=true; break end
    end
    assert(docked,'automatic patrol never docked')
    local before=plane:GetFuelRatio()
    local bp=plane:GetBlueprint()
    local rate=bp.Physics.FuelRechargeRate/bp.Physics.FuelUseTime*.1*
        (site:GetBlueprint().AI.RefuelingMultiplier or 1)
    local tick=GetGameTick()
    WaitTicks(1)
    local expected=math.min(1,before+rate*(GetGameTick()-tick))
    assert(math.abs(plane:GetFuelRatio()-expected)<.000002,'authored refuel rate mismatch')
    local departed=false
    for i=1,500 do
        WaitTicks(1)
        if plane:GetParent()~=site then departed=true; break end
    end
    assert(departed and plane:GetFuelRatio()>.98,'failed full-fuel departure')
    WaitTicks(10)
    assert(plane:IsUnitState('Patrolling'),'parent patrol did not resume')
    LOG('[patrol-staging-742] PASS automatic approach dock rate depart patrol')
end)
'''


def main():
    ap=argparse.ArgumentParser(description=__doc__)
    ap.add_argument('--engine',required=True,type=Path)
    args=ap.parse_args()
    env=dict(os.environ)
    if not all(env.get(k) for k in ('OSC_FAF_INIT','OSC_FA_PATH','OSC_FAF_PATH')):
        print('patrol-staging-742: SKIP mounted FAF/FA required')
        return 77
    out=capture_dirs.new_dir('osc742-patrol-')
    env.update(OSC_STAGE_LUA=STAGE,OSC_MUTE_AUDIO='1')
    cmd=[str(args.engine.resolve()),'--init',env['OSC_FAF_INIT'],'--fa-path',env['OSC_FA_PATH'],
         '--faf-data',env['OSC_FAF_PATH'],'--map','/maps/SCMP_009/SCMP_009_scenario.lua',
         '--capture-frames','600,1800,3600,6600','--capture-dir',str(out),
         '--camera-x','660','--camera-z','380','--camera-dist','100']
    print(f'patrol-staging-742: artifacts {out}',flush=True)
    with (out/'run.log').open('w', encoding="utf-8") as log:
        result=subprocess.run(cmd,env=env,stdout=log,stderr=subprocess.STDOUT,timeout=600)
    text=(out/'run.log').read_text(errors='replace', encoding="utf-8")
    assert result.returncode==0,f'engine exit {result.returncode}'
    assert '[patrol-staging-742] PASS' in text,f'lifecycle failed; see {out}/run.log'
    for phase in ('approach','docked','depart','resume'):
        assert f'phase={phase}' in text,f'missing native phase {phase}'
    print('patrol-staging-742: PASS 1/1 winged fixed-pad low-fuel lifecycle')
    return 0


if __name__=='__main__':
    try:
        raise SystemExit(capture_dirs.run(main))
    except (AssertionError,OSError,subprocess.TimeoutExpired) as exc:
        print(f'patrol-staging-742: FAIL {exc}')
        raise SystemExit(1)
