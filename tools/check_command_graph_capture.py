#!/usr/bin/env python3
"""The lines of queued orders are drawn, for four units with orders of four kinds, and none of
them while Shift is not held (exe 0x008748e0). The engineers are stunned, so that nothing
moves, and the two pictures only differ in ui_WaypointLineScale.
"""
import argparse
import os
import re
from pathlib import Path
import subprocess
import capture_dirs
from check_water_surface_capture import read_rgba8_png

STAGE = r'''
local units = {}
for i=1,4 do
    local z=340+i*16
    local u=CreateUnitHPR('uel0309','ARMY_1',630,GetTerrainHeight(630,z),z,0,0,0)
    u:SetStunned(1000)
    u:SetFireState(1)
    units[i]=u
    local p={675,GetTerrainHeight(675,z),z}
    if i==1 then IssueMove({u},p)
    elseif i==2 then IssuePatrol({u},p)
    elseif i==3 then
        local target=CreateUnitHPR('ueb1101','ARMY_1',675,p[2],z,0,0,0)
        IssueReclaim({u},target)
    else IssueBuildMobile({u},p,'ueb1106',{}) end
    LOG('[command739] queued lane='..i..' id='..u:GetEntityId())
end
'''

# More orders than a fixed buffer of any size we had would hold.
MANY = r'''
for i=1,40 do
    local x=600+i*2
    local u=CreateUnitHPR('uel0309','ARMY_1',x,GetTerrainHeight(x,340),340,0,0,0)
    u:SetStunned(1000)
    for k=1,50 do IssueMove({u},{x,GetTerrainHeight(x,345+k),345+k}) end
end
'''

def many(engine, root):
    out=root/'many'
    out.mkdir()
    env=dict(os.environ,OSC_MUTE_AUDIO='1',OSC_STAGE_LUA=MANY,OSC_COMMAND_GRAPH_TRACE='1',
             OSC_STAGE_HOLD_KEY='340',OSC_STAGE_UI_FRAME='650',
             OSC_STAGE_UI_LUA="local c=GetCamera('WorldCamera'); c:RestoreSettings({Focus={640,0,370},"
                              "Zoom=120,Pitch=1.55,Heading=math.pi}); c:HoldRotation(); c:SetZoom(130,4)")
    run=subprocess.run([str(engine),'--init',env['OSC_FAF_INIT'],'--fa-path',env['OSC_FA_PATH'],
         '--faf-data',env['OSC_FAF_PATH'],'--capture-lobby-launch','--no-fow',
         '--capture-frames','690,700','--capture-dir',str(out)],
         env=env,capture_output=True,text=True,errors='replace',timeout=240)
    text=run.stdout+run.stderr
    (out/'run.log').write_text(text, encoding="utf-8")
    whole=[int(n) for n,total in re.findall(r'resolved-segments=(\d+)/(\d+) ',text) if n==total]
    assert whole and max(whole)>=2000, f'not every line is drawn: {re.findall("resolved-segments=[0-9/]+",text)}: {out}'
    zooms=[float(z) for z in re.findall(r'zoom-curve frame=(?:690|700) zoom=([\d.]+)',text)]
    assert len(zooms)==2 and 120<zooms[0]<zooms[1]<130, f'the camera does not zoom out slowly: {zooms}: {out}'
    # Nothing moves but the camera, slowly: there are frames for which no line is built.
    assert f'none built of {max(whole)}' in text, f'lines that stand still are built again: {out}'
    print(f'command739 PASS: {max(whole)} lines at once')

def capture(engine, root, enabled, shift=True):
    out=root/(('on' if enabled else 'off') if shift else 'free')
    out.mkdir()
    env=dict(os.environ,OSC_MUTE_AUDIO='1',OSC_STAGE_LUA=STAGE,OSC_COMMAND_GRAPH_TRACE='1',
             OSC_STAGE_UI_FRAME='650')
    if shift: env['OSC_STAGE_HOLD_KEY']='340' # GLFW_KEY_LEFT_SHIFT
    env['OSC_STAGE_UI_LUA']=(
        "UISelectionByCategory('ENGINEER TECH3',false,false,false,false); "
        "local n=table.getn(GetSelectedUnits() or {}); "
        "assert(n==4,'four engineers not selected: '..n); "
        "local c=GetCamera('WorldCamera'); "
        "c:RestoreSettings({Focus={652,0,380},Zoom=120,Pitch=1.55,Heading=math.pi}); c:HoldRotation(); "
        f"ConExecute('ui_WaypointLineScale {1 if enabled else 0}'); "
        "LOG('[command739] selected=4')")
    cmd=[str(engine),'--init',env['OSC_FAF_INIT'],'--fa-path',env['OSC_FA_PATH'],
         '--faf-data',env['OSC_FAF_PATH'],'--capture-lobby-launch','--no-fow',
         '--camera-x','652','--camera-z','380','--camera-dist','120',
         '--camera-pitch','1.55','--camera-yaw','0','--camera-fov','0.785398',
         '--capture-frames','700','--capture-dir',str(out)]
    with (out/'run.log').open('w', encoding="utf-8") as log:
        result=subprocess.run(cmd,env=env,stdout=log,stderr=subprocess.STDOUT,timeout=240)
    text=(out/'run.log').read_text(errors='replace', encoding="utf-8")
    assert result.returncode==0, f'engine exit {result.returncode}: {out}'
    for marker in ('Session started','GameState: loading -> game','[command739] selected=4'):
        assert marker in text,f'missing {marker}: {out}'
    assert text.count('[command739] queued lane=')==4, f'four orders not queued: {out}'
    if not shift:
        assert 'resolved-segments=' not in text, f'lines are drawn without Shift: {out}'
        return out
    # A patrol has a line back as well, so there are more lines than orders.
    populations = re.findall(r'resolved-segments=(\d+)/(\d+) ', text)
    assert any(int(n) == int(total) and int(total) >= 4 for n, total in populations), \
        f'complete four-order graph not resolved: {populations}: {out}'
    for kind in ('Move','Patrol','Reclaim','BuildMobile'):
        assert f'UNITCOMMAND_{kind},' in text, f'missing {kind} material: {out}'
    assert '[command-739] missing authored' not in text, f'missing material: {out}'
    return out

def score(root):
    w,h,on=read_rgba8_png(root/'on/frame_700.png')
    ow,oh,off=read_rgba8_png(root/'off/frame_700.png')
    assert (w,h)==(ow,oh)
    # Each of the four lines crosses the middle, in a strip of its own.
    bands=[]
    active=None
    changed_total=delta_total=0
    for y in range(int(h*.1),int(h*.85)):
        changes=[]
        for x in range(int(w*.46),int(w*.54)):
            i=(y*w+x)*4
            d=max(abs(on[i+c]-off[i+c]) for c in range(3))
            if d>8: changes.append(d)
        if len(changes)>4:
            if active is None: active=[y,y,0]
            active[1]=y; active[2]+=len(changes)
            changed_total+=len(changes); delta_total+=sum(changes)
        elif active is not None:
            bands.append(active); active=None
    if active: bands.append(active)
    substantial=[b for b in bands if b[2]>40]
    sampled=(int(h*.85)-int(h*.1))*(int(w*.54)-int(w*.46))
    print(f'command739 bands={substantial}; changed={changed_total}/{sampled} ROI pixels; '
          f'mean max-channel delta on changed={delta_total/max(1,changed_total):.3f}')
    assert len(substantial)==4, f'expected four isolated ribbon lanes: {substantial}'
    print(f'command739 PASS: {root}')

def main():
    ap=argparse.ArgumentParser(description=__doc__)
    ap.add_argument('--engine',type=Path)
    ap.add_argument('--score',type=Path)
    args=ap.parse_args()
    if args.score: score(args.score); return 0
    if not all(os.environ.get(k) for k in ('OSC_FAF_INIT','OSC_FA_PATH','OSC_FAF_PATH')):
        print('command739 SKIP: mounted FA/FAF required'); return 77
    assert args.engine, '--engine is required'
    root=capture_dirs.new_dir('osc739-command-')
    print(f'command739 artifacts: {root}',flush=True)
    capture(args.engine.resolve(),root,True)
    capture(args.engine.resolve(),root,False)
    capture(args.engine.resolve(),root,True,shift=False)
    score(root)
    many(args.engine.resolve(),root)
    return 0

if __name__=='__main__':
    raise SystemExit(capture_dirs.run(main))
