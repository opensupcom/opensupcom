#!/usr/bin/env python3
"""What grows when matches are played one after the other in one process.

    set -a; source ./.opensupcom.env; set +a
    python3 tools/memory_run.py build-rel/opensupcom /tmp/memory              # five matches
    python3 tools/memory_run.py build-rel/opensupcom /tmp/memory --ticks 36000 --maps SCMP_009
    python3 tools/memory_run.py --read /tmp/memory/run.log                    # an old log

The engine runs with a hidden window at ten times the speed: a player who does
nothing against AIs, as the lobby would start it. It writes `[memory]` lines while
a match runs, at its end and after it (src/app/memory_census.cpp). The lines after
the matches are the ones to compare: each match is over then, and what is still
there is kept or leaked. The first match loads what every match needs, so growth
is counted from the second on. The same map twice in a row tells a leak from what
another map brings.

It measures and says what grew; it is no gate and always ends with 0 when the
matches were played.
"""
from __future__ import annotations

import argparse
import os
import pathlib
import re
import subprocess
import sys

MAPS = "SCMP_009,SCMP_009,SCMP_039,SCMP_039,SCMP_009"  # four players each
SPEED = 10
FRAMES_A_TICK = 6 / SPEED  # capture mode is 60 frames a second, the sim 10 ticks
LINE = re.compile(r"\[memory\] ([^:]+):(.*)$")

STAGE = """
local run, maps = osc_stage_run, {{ {maps} }}
local match = math.floor((run + 1) / 2)
if math.mod(run, 2) == 0 then
    ConExecute('WLD_GameSpeed {speed}')
elseif not maps[match] then
    ExitGame()
else
    local s = '/maps/' .. maps[match] .. '/' .. maps[match] .. '_scenario.lua'
    local players = {{ {{ Human = true, PlayerName = 'One', Faction = 1, Team = 1, StartSpot = 1 }} }}
    for i = 2, {players} do
        players[i] = {{ Human = false, PlayerName = 'AI ' .. i, AIPersonality = '{ai}',
            Faction = math.mod(i, 4) + 1, Team = 1, StartSpot = i }}
    end
    LaunchSinglePlayerSession({{ ScenarioFile = s,
        GameOptions = {{ ScenarioFile = s, Victory = 'sandbox' }}, PlayerOptions = players }})
end
"""


def read(log: str) -> list[tuple[str, dict[str, int]]]:
    rows = []
    for line in log.splitlines():
        if found := LINE.search(line):
            fields = dict(part.split("=") for part in found[2].split())
            rows.append((found[1], {k: int(v) for k, v in fields.items()}))
    return rows


def table(rows: list[dict[str, int]], keys: list[str], names: list[str]) -> None:
    print(f"{'':18}" + "".join(f"{name:>12}" for name in names))
    for key in keys:
        print(f"{key:18}" + "".join(f"{row.get(key, 0):12}" for row in rows))


def report(rows: list[tuple[str, dict[str, int]]]) -> int:
    after = [values for when, values in rows if when == "after a match"]
    ends = [values for when, values in rows if when == "at the end of a match"]
    if not after:
        print("no match was played to its end")
        return 1
    print("\nWhile the matches ran, and at the end of each:")
    playing = [(when, values) for when, values in rows if when != "after a match"]
    keys = list(dict.fromkeys(k for _, values in playing for k in values))
    table([v for _, v in playing], keys,
          ["END" if when.startswith("at the end") else "" for when, _ in playing])
    print("\nAfter each match:")
    keys = list(dict.fromkeys(k for values in after for k in values))
    table(after, keys, [f"match {i + 1}" for i in range(len(after))])
    if len(after) < 3:
        return 0
    print("\nGrew from the second match to the last:")
    grown = [(k, after[1].get(k, 0), after[-1].get(k, 0)) for k in keys
             if after[-1].get(k, 0) > after[1].get(k, 0)]
    for key, first, last in grown:
        print(f"  {key}: {first} -> {last} (+{last - first}, "
              f"{(last - first) / (len(after) - 2):.0f} a match)")
    if not grown:
        print("  nothing")
    return 0 if len(ends) == len(after) else 1


def play(args: argparse.Namespace) -> str:
    maps = args.maps.split(",")
    length = int(args.ticks * FRAMES_A_TICK) + 60
    starts = [5 + i * length for i in range(len(maps) + 1)]
    frames = [f for start in starts for f in (start, start + 20)]
    env = os.environ.copy()
    env.update(OSC_MUTE_AUDIO="1", OSC_MEMORY_TICKS=str(max(args.ticks // 6, 500)),
               OSC_STAGE_UI_FRAME=",".join(map(str, frames)),
               OSC_STAGE_UI_LUA=STAGE.format(
                   maps=", ".join(f"'{m}'" for m in maps), speed=SPEED,
                   players=args.players, ai=args.ai))
    init = env.get("OSC_FAF_INIT" if args.game == "faf" else "OSC_VANILLA_INIT", "")
    command = [str(args.engine), "--init", init, "--fa-path", env.get("OSC_FA_PATH", ""),
               "--capture-frames", str(starts[-1] + 60), "--capture-dir", str(args.output)]
    args.output.mkdir(parents=True, exist_ok=True)
    log = args.output / "run.log"
    with log.open("w", encoding="utf-8") as out:
        code = subprocess.run(command, env=env, stdout=out, stderr=subprocess.STDOUT,
                              check=False).returncode
    print(f"the engine ended with {code}; log: {log}")
    return log.read_text(encoding="utf-8", errors="replace")


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("engine", nargs="?", type=pathlib.Path)
    parser.add_argument("output", nargs="?", type=pathlib.Path)
    parser.add_argument("--read", type=pathlib.Path)
    parser.add_argument("--game", choices=("faf", "vanilla"), default="faf")
    parser.add_argument("--maps", default=MAPS)
    parser.add_argument("--ticks", type=int, default=6000, help="of each match")
    parser.add_argument("--players", type=int, default=4)
    parser.add_argument("--ai", default="adaptive")
    args = parser.parse_args()
    if args.read:
        return report(read(args.read.read_text(encoding="utf-8", errors="replace")))
    if not args.engine or not args.output:
        parser.error("an engine and an output folder, or --read")
    text = play(args)
    for line in text.splitlines():
        if "were never freed" in line or "still allocated" in line:
            print(line)
    return report(read(text))


if __name__ == "__main__":
    sys.exit(main())
