#!/usr/bin/env python3
"""A player's log tells about the match, and does not retell it.

What happens again and again, a platoon, a building site, a repair, is in the log from
`debug` on. The same short game of two AI armies is played at both levels: at `debug` those
lines are there, and at `info`, which a player has, not one of them. What a report needs is
still there, and the game is the same one: the level decides what is written.
"""
from __future__ import annotations

import argparse
import os
from pathlib import Path
import re
import subprocess

SKIP = 77
TICKS = 4000  # enough for factories, engineers and platoons
LINE = re.compile(r"^\[[^]]*\] \[(\w+)\] (.*)")
UNITS = re.compile(r"  Tick \d+: .* units alive")
# How such a line begins, and whether a game as short as this has to have some. Without a window
# there are no icons: that their line is quiet is not seen here.
EVENTS = {
    "MakePlatoon: ": True, "FormPlatoon: ": True, "start_build: entity": True,
    "finish_build: entity": True, "start_repair: ": False, "repair complete: ": False,
    "Reclaim start: ": False, "Reclaim complete: ": False, "_c_CreateShield: entity": False,
    "BlueprintCommand: ": False, "Transport: ": False, "[wedge] ": False, "[THREADS] ": True,
    "[StrategicIcon] zoom=": False,
}
# What a report begins with, and in the end how long the match was.
NEEDED = ["OpenSupcom v", "System: ", "FA path: ", "Init file: ", "FAF data: ", "Game: ",
          "FAF files: ", "  Map: ", "  Armies: ", "  Sim random seed "]
LAST = re.compile(r"Sim: \d+ armies, .* \d+ ticks")


def play(engine: Path, init: str, level: str, *how: str) -> list[str]:
    """What a run wrote below `warning`, without the time."""
    env = dict(os.environ, OSC_MUTE_AUDIO="1")
    env.pop("OSC_THREAD_PROFILE", None)  # who asks for a profile gets its lines
    done = subprocess.run(
        [str(engine), "--init", init, "--fa-path", env["OSC_FA_PATH"],
         "--map", "/maps/SCMP_009/SCMP_009_scenario.lua", "--seed", "1",
         "--log-level", level, *how],
        env=env, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
        text=True, errors="replace", timeout=300)
    found = map(LINE.match, done.stdout.splitlines())
    return [m[2] for m in found if m and m[1] not in ("warning", "error", "critical")]


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--engine", required=True, type=Path)
    args = parser.parse_args()
    for key in ("OSC_FAF_INIT", "OSC_FA_PATH"):
        if not os.environ.get(key):
            print(f"quiet-log: SKIP missing {key}")
            return SKIP
    engine, init = args.engine.resolve(), os.environ["OSC_FAF_INIT"]
    game = ("--ai-skirmish", "--ai-armies", "2", "--ticks", str(TICKS))
    loud, quiet = (play(engine, init, level, *game) for level in ("debug", "info"))

    def having(lines: list[str], start: str) -> int:
        return sum(line.startswith(start) for line in lines)

    print(f"quiet-log: {len(loud)} lines at debug, {len(quiet)} at info")
    absent = [e for e, always in EVENTS.items() if always and not having(loud, e)]
    assert not absent, f"nothing to be quiet about: no {absent} at debug"
    said = {e: n for e in EVENTS if (n := having(quiet, e))}
    assert not said, f"a player's log has {said}"
    gone = [n for n in NEEDED if not having(quiet, n)]
    assert not gone, f"a player's log is without {gone}"

    units, same = ([line for line in lines if UNITS.match(line)] for lines in (loud, quiet))
    assert len(units) >= TICKS // 100, f"the game ended after {units[-1:]}"
    assert units == same, "the game is another one at debug, first at " + next(
        (f"{a!r} and {b!r}" for a, b in zip(units, same) if a != b), "its end")

    end = play(engine, init, "info", "--ticks", "10")
    assert end and LAST.match(end[-1]), f"the last line is not how the match stood: {end[-1:]}"
    print(f"quiet-log: PASS, and the same {len(units)} counts of units at both levels")
    return 0


if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except (AssertionError, OSError, subprocess.TimeoutExpired) as error:
        print(f"quiet-log: FAIL {error}")
        raise SystemExit(1)
