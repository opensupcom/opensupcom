#!/usr/bin/env python3
"""The icon of a radar contact is also drawn between the places of two ticks, and does not jump from
one to the next ten times a second. Whether it moves evenly is not checked.

With OSC_BLIP_TRACE=1 the program writes, for each picture, where it has drawn the icon and
where the contact was in the last tick. The second must repeat, or nothing has moved, and
the first must have more different values than the second.
"""
from __future__ import annotations

import argparse
import os
from pathlib import Path
import re
import subprocess

import capture_dirs

SKIP = 77

# A radar of the player's and an enemy that moves within its reach and that nobody sees, so that
# there is only an icon.
STAGE = """
ForkThread(function()
    WaitSeconds(1)
    local brain = ArmyBrains[1]
    local acus = brain:GetListOfUnits(categories.COMMAND, false)
    local acu = acus and acus[1]
    if not acu then LOG('[blip-gate] no ACU') return end
    local p = acu:GetPosition()
    local r = CreateUnitHPR('ueb3101', 1, p[1] + 12, p[2], p[3] + 12, 0, 0, 0)
    LOG('[blip-gate] radar=' .. tostring(r ~= nil))
    -- On dry land all the way: no radar sees a tank on the bed of the lake south-east of here.
    local e = CreateUnitHPR('uel0106', 2, p[1] + 70, p[2], p[3] + 10, 0, 0, 0)
    if not e then LOG('[blip-gate] enemy spawn failed') return end
    LOG('[blip-gate] enemy=' .. tostring(e:GetEntityId()))
    WaitSeconds(1)
    IssueMove({e}, {p[1] + 70, p[2], p[3] - 40})
    LOG('[blip-gate] enemy moving')
end)
"""

LINE = re.compile(
    r"\[BlipIcon\] id=(\d+) current=(\d) blend=[-\d.]+ "
    r"admitted=\(([-\d.]+),([-\d.]+)\) tick=\(([-\d.]+),([-\d.]+)\)")


def score(log: str) -> int:
    if "[blip-gate] enemy moving" not in log:
        print("blip-interp: FAIL — the fixture never issued the move order, "
              "so there is no moving contact to measure")
        return 1
    rows = [m for m in LINE.finditer(log) if m.group(2) == "1"]
    if len(rows) < 30:
        print(f"blip-interp: FAIL — only {len(rows)} traced frames of a live "
              f"contact; needs at least 30 to span several sim ticks. Is "
              f"OSC_BLIP_TRACE set, and is the unit actually a radar contact?")
        return 1
    # The last 60 pictures: by then it is on its way.
    rows = rows[-60:]
    admitted = [(r.group(3), r.group(4)) for r in rows]
    raw = [(r.group(5), r.group(6)) for r in rows]
    n_admitted = len(set(admitted))
    n_raw = len(set(raw))
    print(f"blip-interp: over {len(rows)} frames — raw tick positions "
          f"{n_raw} distinct, admitted positions {n_admitted} distinct")

    if n_raw < 2:
        print("blip-interp: FAIL — the raw position never changed, so the "
              "contact is not moving and this window proves nothing "
              "(vacuous population).")
        return 1
    if n_raw > len(rows) // 2:
        print(f"blip-interp: FAIL — the raw column has {n_raw} distinct values "
              f"over {len(rows)} frames, so it is not tick-quantised and the "
              f"instrument is not measuring what it claims.")
        return 1
    if n_admitted <= n_raw:
        print(f"blip-interp: FAIL — the blip is drawn at {n_admitted} distinct "
              f"positions over {len(rows)} frames against {n_raw} sim ticks, "
              f"so it STEPS once per tick instead of tracking. Route "
              f"the contact through RenderTransformInterpolator::position() "
              f"the way the visible-unit icon does.")
        return 1
    print(f"blip-interp: PASS — {n_admitted} drawn positions over {n_raw} sim "
          f"ticks, so the contact is interpolated between them")
    return 0


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--engine", type=Path, required=True)
    args = parser.parse_args()
    init = os.getenv("OSC_FAF_INIT")
    fa = os.getenv("OSC_FA_PATH")
    faf = os.getenv("OSC_FAF_PATH")
    if not init or not fa or not Path(init).is_file() or not Path(fa).is_dir():
        print("blip-interp: SKIP — FAF init and FA installation required")
        return SKIP

    work = capture_dirs.new_dir("osc695-blip-")
    log_path = work / "run.log"
    command = [str(args.engine.resolve()), "--init", init, "--fa-path", fa,
               "--map", "/maps/SCMP_009/SCMP_009_scenario.lua",
               "--camera-x", "672", "--camera-z", "346",
               "--camera-dist", "260", "--camera-pitch", "1.3",
               "--camera-fov", "0.785",
               "--capture-frames", "600", "--capture-dir", str(work)]
    if faf:
        command += ["--faf-data", faf]
    env = dict(os.environ)
    env["OSC_STAGE_LUA"] = STAGE
    env["OSC_BLIP_TRACE"] = "1"
    env["OSC_MUTE_AUDIO"] = "1"
    with log_path.open("w", encoding="utf-8") as output:
        subprocess.run(command, stdin=subprocess.DEVNULL, stdout=output,
                       stderr=subprocess.STDOUT, timeout=300, env=env)
    return score(log_path.read_text(errors="replace", encoding="utf-8"))


if __name__ == "__main__":
    try:
        raise SystemExit(capture_dirs.run(main))
    except (OSError, RuntimeError, ValueError, subprocess.TimeoutExpired) as e:
        print(f"blip-interp: FAIL — {e}")
        raise SystemExit(1)
