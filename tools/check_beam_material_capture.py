#!/usr/bin/env python3
"""Four beams of the game are drawn, compared with the same picture without them. They stay
until their owner takes them away, also one with Lifetime = 2, and then they are gone.
"""
import argparse
import os
from pathlib import Path
import re
import subprocess

import capture_dirs
from check_water_surface_capture import read_rgba8_png


def capture(engine, output, control):
    folder = capture_dirs.new_dir("control-" if control else "beam-", output)
    env = os.environ.copy()
    env["OSC_MUTE_AUDIO"] = "1"
    env["OSC_STAGE_LUA"] = """
local beams={}
local Entity=import('/lua/sim/Entity.lua').Entity
local names={'build_beam_01_emit.bp','aeon_build_beam_01_emit.bp',
             'seraphim_build_beam_01_emit.bp','seraphim_build_beam_02_emit.bp'}
for i,name in names do
    local a=Entity(); local b=Entity()
    local z=665+(i-2.5)*4
    local y=GetTerrainHeight(341,z)+6
    Warp(a,{329,y,z}); Warp(b,{353,y,z})
    local beam=AttachBeamEntityToEntity(a,-2,b,-2,-1,'/effects/emitters/'..name)
    assert(beam); table.insert(beams,beam)
end
assert(table.getn(beams)==4)
LOG('BEAM_FIXTURE authored=4')
""" + ("for _,b in beams do b:Destroy() end\n" if control else "") + """
ForkThread(function()
    WaitTicks(70)
    for _,b in beams do b:Destroy() end
    LOG('BEAM_FIXTURE destroyed=4')
end)
"""
    cmd = [str(engine), "--init", env["OSC_FAF_INIT"], "--fa-path", env["OSC_FA_PATH"],
           "--map", "/maps/SCMP_009/SCMP_009_scenario.lua", "--no-fow",
           "--camera-x", "341", "--camera-z", "665", "--camera-dist", "65",
           "--camera-yaw", "0", "--camera-pitch", "1.2", "--camera-fov", ".785398",
           "--capture-frames", "180,360,480", "--capture-dir", str(folder)]
    result = subprocess.run(cmd, env=env, capture_output=True, text=True, timeout=240)
    log = result.stdout + result.stderr
    (folder / "run.log").write_text(log, encoding="utf-8")
    assert result.returncode == 0, f"capture failed: {folder}/run.log"
    assert "BEAM_FIXTURE authored=4" in log and "BEAM_FIXTURE destroyed=4" in log, folder
    rows = re.findall(r'\[capture\] beams matched=(\d+).*?submitted=(\d+) waiting=(\d+)', log)
    expected = [(0,0,0)]*3 if control else [(4,4,0),(4,4,0),(0,0,0)]
    assert [tuple(map(int,r)) for r in rows] == expected, (folder, rows, expected)
    return folder


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--engine', type=Path, required=True)
    p.add_argument('--output', type=Path, required=True)
    args = p.parse_args()
    for name in ('OSC_FA_PATH','OSC_FAF_INIT'):
        if not os.environ.get(name):
            print(f'{name} absent: licensed beam capture SKIPPED')
            return 77
    args.output.mkdir(parents=True, exist_ok=True)
    on = capture(args.engine.resolve(), args.output, False)
    off = capture(args.engine.resolve(), args.output, True)
    for frame in (180,360,480):
        w,h,a = read_rgba8_png(on / f'frame_{frame}.png')
        bw,bh,b = read_rgba8_png(off / f'frame_{frame}.png')
        assert (w,h)==(bw,bh)
        # Four strips with a beam in each. The rest of the picture has other units with effects
        # of their own, and beyond x = 1550 there can be pieces of the commander's arrival. A
        # beam that is left over would show in its whole strip.
        lanes = [(590,660),(715,800),(850,950),(980,1060)]
        for lane,(lo,hi) in enumerate(lanes):
            deltas = [sum(abs(a[i+c]-b[i+c]) for c in range(3))/3
                      for y in range(round(h*lo/1800),round(h*hi/1800))
                      for x in range(round(w*1100/3200),round(w*1550/3200))
                      for i in [(y*w+x)*4]]
            changed = [d for d in deltas if d>1]
            print(f'frame {frame} lane {lane+1}: changed={len(changed)}/{len(deltas)} '
                  f'({len(changed)/len(deltas):.6%}); mean RGB delta on changed='
                  f'{sum(changed)/max(1,len(changed)):.4f}; {on} versus {off}', flush=True)
            if frame<480:
                assert len(changed)>80, f'lane {lane+1}: authored beam produced no pixel contribution'
                assert sum(changed)/len(changed)>3, 'beam pixels indistinguishable from noise'
            else:
                # A few pixels may differ by a trace: at most 0.01% of a strip, and none by more
                # than 3 of 255.
                assert len(changed) <= len(deltas)*0.0001 and max(deltas, default=0) <= 3, \
                    f'lane {lane+1}: destroyed beam still contributes pixels'
    return 0


if __name__=='__main__':
    raise SystemExit(capture_dirs.run(main))
