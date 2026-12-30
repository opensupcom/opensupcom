#!/usr/bin/env python3
"""Shots are still seen from far away, compared with a picture without them."""
import argparse
import os
import re
from pathlib import Path
import subprocess

import capture_dirs
from check_water_surface_capture import read_rgba8_png


def capture(engine, output, enabled, named=False, glow=False):
    directory = capture_dirs.new_dir("on-" if enabled else "off-", output)
    env = os.environ.copy()
    env["OSC_MUTE_AUDIO"] = "1"
    env["OSC_STAGE_UI_FRAME"] = "650"
    env["OSC_STAGE_UI_LUA"] = (
        "local c=GetCamera('WorldCamera'); c:RestoreSettings({Focus={650,0,380},"
        "Zoom=200,Pitch=1.2,Heading=math.pi}); c:HoldRotation(); "
        "ConExecute('ren_bloom 1'); "  # the glow is seen through it; the option is off
        "ConExecute('UI_forceWeaponsToYellow true'); "
        f"ConExecute('UI_StrategicProjectileLOD {128 if enabled or named else 100000}'); "
        f"ConExecute('UI_RenProjectileIcons {'true' if enabled else 'false'}'); "
        f"ConExecute('UI_RenProjectileGlow {'true' if glow else 'false'}'); "
        "ConExecute('UI_RenProjectileGlowMin 1'); ConExecute('UI_RenProjectileGlowMax 1')")
    ids = "{'TIFMissileNuke01','TIFMissileNuke02'}" if named else "{'TDFGauss01','TDFGauss05'}"
    env["OSC_STAGE_LUA"] = (
        "ForkThread(function() WaitTicks(90); "
        "local u=CreateUnit('uel0105',1,650,GetTerrainHeight(650,380),380); "
        # What homes begins only with a target: the shell it comes out of hands on its own.
        "local shell=u:CreateProjectileAtBone('/projectiles/TDFGauss01/TDFGauss01_proj.bp',0); "
        "shell:SetNewTarget(u); "
        f"for i,id in {ids} do "
        "local p=shell:CreateChildProjectile('/projectiles/'..id..'/'..id..'_proj.bp'); "
        "p:SetVelocity(0,0,0); p:SetBallisticAcceleration(0); p:SetAcceleration(0); "
        "p:TrackTarget(false); "
        "p:SetCollideSurface(false); p:SetCollideEntity(false); p:SetLifetime(100); "
        "Warp(p,{645+i*3,GetTerrainHeight(650,380)+4,380}); "
        "LOG('[692] projectile='..p:GetEntityId()..' size='..tostring(p:GetBlueprint().Display.StrategicIconSize)); "
        "end; shell:Destroy(); end)")
    command = [str(engine), "--init", env["OSC_FAF_INIT"], "--fa-path", env["OSC_FA_PATH"],
               "--faf-data", env["OSC_FAF_PATH"], "--capture-lobby-launch", "--no-fow",
               "--camera-x", "650", "--camera-z", "380", "--camera-dist", "200",
               "--camera-pitch", "1.2", "--camera-yaw", "0", "--camera-fov", "0.785398",
               "--capture-frames", "700", "--capture-dir", str(directory)]
    result = subprocess.run(command, env=env, capture_output=True, timeout=180)
    log = (result.stdout + result.stderr).decode("utf-8", errors="replace")
    (directory / "run.log").write_text(log, encoding="utf-8")
    assert result.returncode == 0, f"engine failed: {directory}"
    for marker in ("Session started", "GameState: loading -> game", "[ProjectileMarker] corpus"):
        assert marker in log, f"missing {marker}: {directory}"
    assert log.count("[692] projectile=") == 2, f"not two live projectiles: {directory}"
    return directory


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--engine", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    for variable in ("OSC_FA_PATH", "OSC_FAF_PATH", "OSC_FAF_INIT"):
        if not os.environ.get(variable):
            print(f"{variable} absent: licensed FAF marker capture SKIPPED")
            return 77
    args.output.mkdir(parents=True, exist_ok=True)
    on_dir = capture(args.engine.resolve(), args.output, True)
    off_dir = capture(args.engine.resolve(), args.output, False)
    w,h,on = read_rgba8_png(on_dir / "frame_700.png")
    ow,oh,off = read_rgba8_png(off_dir / "frame_700.png")
    assert (w,h) == (ow,oh)
    pixels = [(y*w+x)*4 for y in range(int(h*.42), int(h*.51))
              for x in range(int(w*.47), int(w*.53))]
    yellow = lambda p,i: p[i]>180 and p[i+1]>180 and p[i+2]<80
    changed = {i // 4 for i in pixels if yellow(on,i) and not yellow(off,i)}
    added = len(changed)
    areas = []
    while changed:
        todo = [changed.pop()]
        area = 0
        while todo:
            pixel = todo.pop()
            area += 1
            for neighbor in (pixel-1, pixel+1, pixel-w, pixel+w):
                if neighbor in changed:
                    changed.remove(neighbor)
                    todo.append(neighbor)
        areas.append(area)
    log = (on_dir / "run.log").read_text(encoding="utf-8")
    sizes = [float(s) for s in re.findall(r"\[692\] projectile=\d+ size=([\d.]+)", log)]
    # The size counts pixels of the interface; the log names a scale that is not 1.
    scale = re.search(r"UI scale: content scale ([\d.]+)", log)
    scale = float(scale[1]) if scale else 1.0
    assert len(sizes) == 2 and all(s > 0 and s.is_integer() for s in sizes), sizes
    print(f"marker pixels added={added}/{len(pixels)} ROI pixels; {on_dir} versus {off_dir}")
    print(f"connected marker areas={sorted(areas)}; authored sizes={sizes}, scale={scale}")
    assert sorted(areas) == sorted(max(1, int(s*scale + 0.5))**2 for s in sizes), (
        "two live projectiles did not each produce their authored square at the scale "
        "of the interface")
    named_dir = capture(args.engine.resolve(), args.output, True, named=True)
    hidden_dir = capture(args.engine.resolve(), args.output, False, named=True)
    glow_dir = capture(args.engine.resolve(), args.output, True, named=True, glow=True)
    nw,nh,named = read_rgba8_png(named_dir / "frame_700.png")
    hw,hh,hidden = read_rgba8_png(hidden_dir / "frame_700.png")
    gw,gh,glow = read_rgba8_png(glow_dir / "frame_700.png")
    assert (nw,nh) == (hw,hh) == (gw,gh) == (w,h)
    census = re.search(r"named-blueprints=(\d+)/(\d+) distinct-textures=(\d+)/(\d+)",
                       (named_dir / "run.log").read_text(encoding="utf-8"))
    assert census, "named texture loader did not report its population"
    resolved,total,files,paths = map(int, census.groups())
    assert total > 0 and paths > 0 and resolved == total and files == paths, census.group()
    for label,a,b in (("named icon",named,hidden), ("alpha glow through bloom",glow,named)):
        deltas = [max(abs(a[i+c]-b[i+c]) for c in range(3)) for i in pixels]
        changed = [d for d in deltas if d > 2]
        print(f"{label}: changed={len(changed)}/{len(pixels)} ROI pixels, "
              f"mean max-channel delta over changed={sum(changed)/max(1,len(changed)):.3f}")
        assert len(changed) > 4, f"{label} has no measurable pixels in paired control"
        if label == "alpha glow through bloom":
            signed = sum(sum(a[i:i+3])-sum(b[i:i+3]) for i in pixels)
            print(f"glow signed RGB sum delta={signed}")
            assert signed > 0, "glow must ADD light, not merely change or erase underlying bloom"
    print(census.group(), named_dir, hidden_dir, glow_dir)
    return 0


if __name__ == "__main__":
    raise SystemExit(capture_dirs.run(main))
