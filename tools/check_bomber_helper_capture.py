#!/usr/bin/env python3
"""The body that a falling aircraft hits shields with is not drawn. The game's scripts make it
(AirUnit:OnKilled, ShieldCollider:OnCreate). A second run makes it visible, to compare with.
"""
import argparse
import os
from pathlib import Path
import subprocess

import capture_dirs
from check_water_surface_capture import read_rgba8_png


def capture(engine, output, visible):
    folder = capture_dirs.new_dir("visible-" if visible else "hidden-", output)
    env = os.environ.copy()
    env["OSC_MUTE_AUDIO"] = "1"
    env["OSC_STAGE_UI_FRAME"] = "650"
    env["OSC_STAGE_UI_LUA"] = (
        "local c=GetCamera('WorldCamera'); c:RestoreSettings({Focus={650,0,380},"
        "Zoom=65,Pitch=1.2,Heading=math.pi}); c:HoldRotation(); ConExecute('ren_Ui false')")
    env["OSC_STAGE_LUA"] = (
        "ForkThread(function() WaitTicks(100); "
        "local u=CreateUnit('uea0103',1,650,GetTerrainHeight(650,380)+15,380); "
        "WaitTicks(10); u:Kill(); assert(u.colliderProj); "
        "LOG('[693] live bomber collider='..u.colliderProj:GetEntityId()); "
        + ("u.colliderProj:SetVizToFocusPlayer('Always'); " if visible else "")
        + "end)")
    command = [str(engine), "--init", env["OSC_FAF_INIT"],
               "--fa-path", env["OSC_FA_PATH"], "--faf-data", env["OSC_FAF_PATH"],
               "--capture-lobby-launch", "--camera-x", "650", "--camera-z", "380",
               "--camera-dist", "65", "--camera-yaw", "0", "--camera-pitch", "1.2",
               "--camera-fov", "0.785398", "--no-fow",
               "--capture-frames", "790,820", "--capture-dir", str(folder)]
    result = subprocess.run(command, env=env, capture_output=True, timeout=180)
    log = (result.stdout + result.stderr).decode("utf-8", errors="replace")
    (folder / "run.log").write_text(log, encoding="utf-8")
    assert result.returncode == 0, f"engine failed: {folder}/run.log"
    for marker in ("Session started", "GameState: loading -> game",
                   "[693] live bomber collider="):
        assert marker in log, f"missing population {marker}: {folder}"
    return folder


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--engine", required=True, type=Path)
    parser.add_argument("--output", required=True, type=Path)
    args = parser.parse_args()
    for variable in ("OSC_FA_PATH", "OSC_FAF_INIT", "OSC_FAF_PATH"):
        if not os.environ.get(variable):
            print(f"{variable} absent: licensed FAF bomber capture SKIPPED")
            return 77
    args.output.mkdir(parents=True, exist_ok=True)
    hidden = capture(args.engine.resolve(), args.output, False)
    visible = capture(args.engine.resolve(), args.output, True)
    # Only frame 820: at 790 there is still the flash of the explosion.
    for frame in (820,):
        w, h, off = read_rgba8_png(hidden / f"frame_{frame}.png")
        vw, vh, on = read_rgba8_png(visible / f"frame_{frame}.png")
        assert (w, h) == (vw, vh)
        # Only the part of the picture where the box would be.
        points = [(y*w+x)*4 for y in range(int(h*.38), int(h*.49))
                  for x in range(int(w*.50), int(w*.60))]
        bright_off = sum(min(off[i:i+3]) > 230 for i in points)
        bright_on = sum(min(on[i:i+3]) > 230 for i in points)
        print(f"frame {frame}: bright hidden={bright_off} visible={bright_on} "
              f"of {len(points)} ROI pixels; {hidden} versus {visible}", flush=True)
        assert bright_on > 50, "visible control never drew the authored box"
        assert bright_off < bright_on / 4, "invisible bomber collider is still drawn"
    return 0


if __name__ == "__main__":
    raise SystemExit(capture_dirs.run(main))
