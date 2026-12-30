#!/usr/bin/env python3
"""A match does not become another one because somebody looks at it.

The same match of four computers twice: once without a window, and once with one, the game's
interface in it, an observer in front of it, and a thread in the simulation that makes garbage
all the time. Every part of the hash of the simulation has to be the same at every tick where
both say it, but for lua_state: there FAF keeps the time of the computer's clock.

FAF asks its weak tables who is there, and who is dead leaves them when Lua collects its
garbage. If that goes by how full the memory is, the two matches part on this map before tick
4500.
"""
from __future__ import annotations

import argparse
import os
from pathlib import Path
import re
import subprocess

import capture_dirs

SKIP = 77
MAP = "/maps/SCMP_038/SCMP_038_scenario.lua"
TICKS = 4500
STOPS = range(500, TICKS + 1, 500)
WATCHER = """
ForkThread(function()
    while true do
        for i = 1, 20000 do local unused = {i, {}} end
        WaitTicks(10)
    end
end)
SetFocusArmy(-1)
"""


def hashes(log: str) -> dict[int, dict[str, str]]:
    return {int(tick): {name: value for name, value in (part.split("=") for part in parts.split())
                        if name not in ("total", "lua_state")}
            for tick, parts in re.findall(r"SYNC tick=(\d+) (.*)", log)}


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--engine", type=Path, required=True)
    parser.add_argument("--profile", choices=("faf", "vanilla"), required=True)
    args = parser.parse_args()
    init = os.getenv("OSC_FAF_INIT" if args.profile == "faf" else "OSC_VANILLA_INIT")
    fa = os.getenv("OSC_FA_PATH")
    if not init or not fa or not Path(init).is_file() or not Path(fa).is_dir():
        print("watched match: SKIP, the game's folder and an init file are needed")
        return SKIP

    out = capture_dirs.new_dir("osc-watched-match-")
    match = [str(args.engine.resolve()), "--init", init, "--fa-path", fa, "--map", MAP,
             "--ai-armies", "4", "--seed", "3"]
    # The interface sets itself up in the first 600 frames (ProfileStops). Then half a second is
    # drawn before each picture, that is five ticks.
    frames = ",".join(str(600 + 30 * n) for n in range(1, len(STOPS) + 1))
    runs = {
        "alone": (["--ai-skirmish", "--ticks", str(TICKS), "--sync-digest"], {}),
        "watched": (["--width", "640", "--height", "360", "--capture-frames", frames,
                     "--capture-dir", str(out)],
                    {"OSC_STAGE_LUA": WATCHER, "OSC_CAPTURE_SYNC": "1",
                     "OSC_PROFILE_STOPS": ",".join(f"{tick - 5}@200" for tick in STOPS)}),
    }
    logs = {name: out / f"{name}.log" for name in runs}
    started = {}
    for name, (options, variables) in runs.items():
        with logs[name].open("w") as log:
            started[name] = subprocess.Popen(match + options, stdin=subprocess.DEVNULL, stdout=log,
                                             stderr=subprocess.STDOUT,
                                             env=os.environ | {"OSC_MUTE_AUDIO": "1"} | variables)
    # Their exit codes do not count: --ai-skirmish gives 1 when a script of the game has failed.
    try:
        for run in started.values():
            run.wait(timeout=500)
    finally:
        for run in started.values():
            run.kill()

    texts = {name: path.read_text(encoding="utf-8", errors="replace") for name, path in logs.items()}
    assert "OSC_STAGE_LUA ran" in texts["watched"], "nobody watched"
    alone, watched = hashes(texts["alone"]), hashes(texts["watched"])
    both = sorted(alone.keys() & watched.keys())
    assert len(both) == len(STOPS), f"{len(both)} of {len(STOPS)} ticks to compare"
    for tick in both:
        parts = [name for name in alone[tick] if alone[tick][name] != watched[tick][name]]
        assert not parts, f"another match at tick {tick}, in {', '.join(parts)}"
    print(f"watched match ({args.profile}): PASS, the same at {len(both)} ticks up to {both[-1]}")
    return 0


if __name__ == "__main__":
    try:
        raise SystemExit(capture_dirs.run(main))
    except (AssertionError, OSError, subprocess.TimeoutExpired) as e:
        print(f"watched match: FAIL, {e}")
        raise SystemExit(1)
