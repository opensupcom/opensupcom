#!/usr/bin/env python3
"""The game's own script decides that somebody has lost, and gets to say so.

The result screen only comes when Sync.GameResult does, and in FAF only
AbstractVictoryCondition:DefeatForArmy sends that, from a thread that runs until
IsGameOver(). If the engine ended the match or paused it by itself the thread would stop
too early.

Two runs: in one the commander of another army dies, and in the other the player's own.
DefeatForArmy has to be called in both.
"""
from __future__ import annotations

import argparse
import os
from pathlib import Path
import subprocess

import capture_dirs

SKIP = 77

# Listens to the script that decides who has lost, and then kills a commander. The wrapper is on
# the object itself, because the script calls itself by `self`.
STAGE = """
local vcs = import('/lua/sim/victorycondition/VictoryConditionSingleton.lua')
local inst = vcs.GetSingleton()
LOG('[chain-gate] singleton=' .. tostring(inst ~= nil))
local evals = 0
local baseE = inst.EvaluateVictoryCondition
inst.EvaluateVictoryCondition = function(self)
    evals = evals + 1
    return baseE(self)
end
local baseD = inst.DefeatForArmy
inst.DefeatForArmy = function(self, b)
    LOG('[chain-gate] DefeatForArmy ' .. tostring(b.Name))
    return baseD(self, b)
end
ForkThread(function()
    WaitSeconds(3)
    LOG('[chain-gate] evals before kill = ' .. tostring(evals))
    local brain = ArmyBrains[%d]
    local n = 0
    for _, u in brain:GetListOfUnits(categories.COMMAND, false) do
        if not IsDestroyed(u) then u:Kill(); n = n + 1 end
    end
    LOG('[chain-gate] killed ' .. tostring(n) .. ' commander(s)')
    WaitSeconds(12)
    LOG('[chain-gate] evals after kill = ' .. tostring(evals))
end)
"""


def run(engine: Path, init: str, fa: str, faf: str | None, brain: int) -> str:
    work = capture_dirs.new_dir(f"osc699-chain-{brain}-")
    log_path = work / "run.log"
    # With frames and not with --ticks, because OSC_STAGE_LUA is run when the camera is placed.
    # In a capture each frame is 1/60 s.
    command = [str(engine.resolve()), "--init", init, "--fa-path", fa,
               "--map", "/maps/SCMP_009/SCMP_009_scenario.lua",
               "--capture-frames", "1000", "--capture-dir", str(work)]
    if faf:
        command += ["--faf-data", faf]
    env = dict(os.environ)
    env["OSC_STAGE_LUA"] = STAGE % brain
    env["OSC_MUTE_AUDIO"] = "1"
    with log_path.open("w", encoding="utf-8") as output:
        subprocess.run(command, stdin=subprocess.DEVNULL, stdout=output,
                       stderr=subprocess.STDOUT, timeout=600, env=env)
    return log_path.read_text(errors="replace", encoding="utf-8")


def judge(name: str, log: str, army_name: str) -> int:
    # First: the commander has died.
    if "[chain-gate] singleton=true" not in log:
        print(f"chain[{name}]: FAIL — the shipped victory singleton was never "
              f"built; the run never reached the subject")
        return 1
    if "[chain-gate] killed 1 commander(s)" not in log:
        print(f"chain[{name}]: FAIL — the fixture killed no commander, so the "
              f"verdict below would be over an empty population")
        return 1
    if f"[chain-gate] DefeatForArmy {army_name}" not in log:
        print(f"chain[{name}]: FAIL — the shipped victory condition never "
              f"reached DefeatForArmy({army_name}) in 12 s of sim after the "
              f"commander died. `Sync.GameResult` is therefore never sent and "
              f"the whole shipped result screen is unreachable. Check "
              f"IsGameOver() and whether main() paused the sim on its own "
              f"verdict.")
        return 1
    print(f"chain[{name}]: PASS — DefeatForArmy({army_name}) delivered")
    return 0


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--engine", type=Path, required=True)
    args = parser.parse_args()
    init = os.getenv("OSC_FAF_INIT")
    fa = os.getenv("OSC_FA_PATH")
    faf = os.getenv("OSC_FAF_PATH")
    if not init or not fa or not Path(init).is_file() or not Path(fa).is_dir():
        print("gameover-chain: SKIP — FAF init and FA installation required")
        return SKIP

    failures = 0
    # 1. An army that nobody plays: the match goes on.
    failures += judge("non-focus", run(args.engine, init, fa, faf, 2), "ARMY_2")
    # 2. The player's own: the match is over.
    failures += judge("focus", run(args.engine, init, fa, faf, 1), "ARMY_1")
    print(f"gameover-chain: {2 - failures} of 2 arms passed")
    return 1 if failures else 0


if __name__ == "__main__":
    try:
        raise SystemExit(capture_dirs.run(main))
    except (OSError, RuntimeError, ValueError, subprocess.TimeoutExpired) as e:
        print(f"gameover-chain: FAIL — {e}")
        raise SystemExit(1)
