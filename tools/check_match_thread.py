#!/usr/bin/env python3
"""A match that is calculated beside the drawing is the same match, and no frame waits for it.

  same    Four computers, without a window, with one thread and with two, the last also with pauses at odd moments,
          drawn from a number: before a picture is handed over, before it is taken, and in the middle of a beat. Every
          part of the hash of the simulation is the same at every tick where two of them say it, but for lua_state, where
          FAF keeps the time of the computer's clock.
  even    Each beat is stretched to 60 ms, and the clock on the wall counts. On one thread every one of them is a frame
          that takes as long; on two hardly any frame does, while the match has as many beats.
  goes    Matches begin, are paused, restarted, lost, left, and the window is closed, with beats stretched and at odd
          moments, so that one is always being calculated.
  fault   Something goes wrong in a beat. The program ends, and says why.
  stuck   A beat never comes to its end, and the window is closed. The program ends all the same.
"""
from __future__ import annotations

import argparse
import os
from pathlib import Path
import re
import subprocess
import time

import capture_dirs

SKIP = 77
MAP = "/maps/SCMP_038/SCMP_038_scenario.lua"
STAGE = Path(__file__).resolve().parent.parent / "tests" / "data" / "match-thread.lua"
TICKS = 3000
SHORT = 600    # ticks for a build with a sanitizer, which takes ten times as long
EVERY = 50     # ticks from hash to hash
SLOW_MS = 60
SECONDS = 8
TIMEOUT = 2400 # seconds; the tests' own limit is shorter


class Runs:
    def __init__(self, engine: Path, init: str, fa: str, out: Path):
        self.out = out
        self.game = [str(engine.resolve()), "--init", init, "--fa-path", fa, "--config", str(out / "config.json")]

    def run(self, name: str, options: list[str], codes: tuple[int, ...] = (0,), **variables: object) -> str:
        log = self.out / f"{name}.log"
        with log.open("w") as text:
            code = subprocess.run(self.game + options, stdin=subprocess.DEVNULL, stdout=text, stderr=subprocess.STDOUT,
                                  env=os.environ | {"OSC_MUTE_AUDIO": "1"} | {k: str(v) for k, v in variables.items()},
                                  timeout=TIMEOUT).returncode
        said = log.read_text(encoding="utf-8", errors="replace")
        assert code in codes, f"'{name}' ended with exit code {code}"
        for fault in ("asks the match while", "OnBeat error", "OnSync error", "OSC_STAGE_UI_LUA raised"):
            assert fault not in said, f"'{name}': " + next(line for line in said.splitlines() if fault in line)
        return said

    def window(self, name: str, way: str, frames: str, options: list[str], **more: object) -> str:
        return self.run(name, options + ["--match-thread", way, "--width", "640", "--height", "360", "--capture-frames",
                                         frames, "--capture-dir", str(self.out / name)], **more)

    def real(self, name: str, way: str, options: list[str], **more: object) -> str:
        """By the clock on the wall, for SECONDS."""
        return self.run(name, options + ["--match-thread", way, "--width", "640", "--height", "360", "--hidden-window"],
                        OSC_STAGE_UI_FRAME=60, OSC_NO_WINDOW=1, OSC_STAGE_UI_LUA=f"ForkThread(function() "
                        f"WaitSeconds({SECONDS}) ExitApplication() end)", **more)


def hashes(log: str) -> dict[int, dict[str, str]]:
    return {int(tick): {name: value for name, value in (part.split("=") for part in parts.split())
                        if name not in ("total", "lua_state")}
            for tick, parts in re.findall(r"SYNC tick=(\d+) (.*)", log)}


def beside(log: str) -> list[tuple[int, int, int]]:
    """Of each match: beats beside the drawing, frames drawn meanwhile, frames whose beat was not ready."""
    return [tuple(map(int, found)) for found in re.findall(
        r"\[beside\] (\d+) beats were calculated beside the drawing, and (\d+) frames drawn meanwhile. In (\d+) ", log)]


def frames(log: str) -> tuple[int, int]:
    """How many frames there were in the match, and how many of them took over 50 ms."""
    found = re.search(r"\[frames\] playing: (\d+) in .* over 50 ms (\d+)", log)
    assert found, "the log does not say how long the frames were"
    return int(found[1]), int(found[2])


def check_same(runs: Runs, odd: list[int], ticks: int) -> str:
    match = ["--map", MAP, "--ai-armies", "4", "--seed", "3"]
    alone = hashes(runs.run("alone", match + ["--ai-skirmish", "--ticks", str(ticks), "--sync-digest"], codes=(0, 1)))
    # The first ten seconds are drawn, for the interface sets itself up in them, then a few before each stop.
    stops = f"{ticks // 3}@200,{ticks * 2 // 3}@80,{ticks - 60}@200"
    told, busy = [], 0
    for name, way, more in [("one thread", "off", {}), ("two threads", "on", {})] + [
            (f"odd moments {n}", "on", {"OSC_STAGE_ODD_MOMENTS": n}) for n in odd]:
        log = runs.window(name.replace(" ", "-"), way, "900,1200,1500", match,
                          OSC_PROFILE_STOPS=stops, OSC_STAGE_BEAT_SYNC=EVERY, **more)
        there = hashes(log)
        common = sorted(there.keys() & alone.keys())
        assert len(common) >= ticks // EVERY - 4, f"{name}: only {len(common)} hashes to compare"
        for tick in common:
            other = [part for part, value in there[tick].items() if value != alone[tick][part]]
            assert not other, f"{name}: at tick {tick} it is another match, in {', '.join(other)}"
        ways = beside(log)
        assert bool(ways) == (way == "on"), f"{name}: {ways}"
        if ways:
            busy += ways[0][1]
            told.append(f"{name} {ways[0][1]}")
    if busy <= 50:
        name, busy = check_long_beats(runs, match, alone)
        told.append(f"{name} {busy}")
    assert busy > 50, f"hardly any frame was drawn while a beat was calculated: {told}"
    return f"{len(common)} hashes to tick {common[-1]} are the same; frames during beats: {', '.join(told)}"


def check_long_beats(runs: Runs, match: list[str], alone: dict[int, dict[str, str]]) -> tuple[str, int]:
    """Where the processor draws, a frame takes longer than the beat that began in it, and none is drawn during beats. So
    here a beat takes four frames, as long as they are when each of them is drawn."""
    drawn = re.search(r"\[frames\] playing: .*?middle ([\d.]+) ms", runs.window("each-drawn", "on", "60", match))
    assert drawn, "the log does not say how long a frame was"
    long_ms = 4 * max(1, round(float(drawn[1])))
    name = f"beats of {long_ms} ms"
    log = runs.window("long-beats", "on", "400", match, OSC_STAGE_BEAT_SYNC=EVERY, OSC_STAGE_BEAT_MS=long_ms)
    there = hashes(log)
    assert there.keys() & alone.keys(), f"{name}: no hash to compare"
    for tick in there.keys() & alone.keys():
        assert there[tick] == alone[tick], f"{name}: at tick {tick} it is another match"
    return name, beside(log)[0][1]


def check_even(runs: Runs) -> str:
    match = ["--map", MAP, "--ai-armies", "4", "--seed", "3"]
    one, two = (runs.real(f"slow-{way}", way, match, OSC_STAGE_BEAT_MS=SLOW_MS) for way in ("off", "on"))
    (count, long), (count_beside, long_beside) = frames(one), frames(two)
    alone = int(re.search(r"\[beatcadence\] frames=\d+ sim_ticks=(\d+)", one)[1])
    beats, meanwhile, _ = beside(two)[0]
    # Waiting for orders too there is not enough time for all of them, and the match has to go on all the same.
    beats_waiting = beside(runs.real("slow-waits", "on", match, OSC_STAGE_BEAT_MS=SLOW_MS, OSC_MATCH_BEGIN_LATER=50))[0][0]
    said = (f"beats of {SLOW_MS} ms in {SECONDS} s: {alone} on one thread, {beats} beside the drawing, {beats_waiting} when each "
            f"waits for orders; over 50 ms {long} of {count} frames and {long_beside} of {count_beside}, {meanwhile} during beats")
    assert min(alone, beats, beats_waiting) >= 20, f"too few beats: {said}"
    assert beats > alone * 0.8 and beats_waiting > alone * 0.8, f"the match has lost beats: {said}"
    assert long > alone * 0.8, f"on one thread a frame did not take as long as its beat: {said}"
    assert count_beside / 3 < meanwhile < count_beside, f"the frames were not drawn during beats: {said}"
    assert long_beside <= count_beside / 200 + 2, f"frames waited for beats: {said}"
    return said


def check_goes(runs: Runs, odd: list[int], short: bool) -> str:
    said = []
    for n in odd:
        # The commander of the second match has 40 seconds to die and to lose it.
        at = [60, 700, 760, 820, 900, 1700, 4100, 4300, 5000, 5100, 5300, 6000]
        if short:
            # Nobody dies. ThreadSanitizer itself does not get through more than a few minutes, see gates.md.
            at = [60, 700, 760, 820, 900, 1100, 1150, 1250, 1900, 1950, 2050, 2700]
        log = runs.window(f"goes-{n}", "on", "9000", [], codes=(1,), # closed before its picture
                          OSC_STAGE_UI_LUA="SHORT = true\n" * short + STAGE.read_text(encoding="utf-8"), OSC_STAGE_UI_FRAME=",".join(map(str, at)),
                          OSC_STAGE_ODD_MOMENTS=n, OSC_STAGE_BEAT_MS=20, OSC_NO_WINDOW=1)
        came = re.findall(r"\[comes and goes\] ([\w ]+), paused (\w+)", log)
        assert [what for what, _ in came] == ["orders", "pause", "no pause", "restart", "dies", "leaves", "ends", "leaves",
                                              "closes"], f"{came}"
        assert [paused for what, paused in came if "pause" in what] == ["true", "false"], f"{came}"
        begun, over = log.count("=== The match has started ==="), log.count("Session ended by the shipped victory condition")
        menus = log.count("=== Back in the main menu ===")
        assert (begun, over, menus) == (4, 1 if short else 2, 2), f"{begun} matches began, {over} came to their end, {menus} times the menu"
        assert short or "Session ended by the shipped victory condition (defeat)" in log, "the lost match was not lost"
        matches = beside(log)
        assert len(matches) == 4 and all(beats > 10 for beats, _, _ in matches), f"{matches}"
        assert "[error]" not in re.sub(r".*\[capture\].*", "", log), next(
            line for line in log.splitlines() if "[error]" in line and "[capture]" not in line)
        said.append(str(sum(beats for beats, _, _ in matches)))
    return f"4 matches each came and went in {' and '.join(said)} beats"


def check_fault(runs: Runs) -> str:
    log = runs.window("fault", "on", "3000", ["--map", MAP, "--ai-armies", "2", "--seed", "3"], codes=(1,),
                      OSC_STAGE_BEAT_FAULT=20)
    for said in ("The match has a fault: this fault was asked for", "The game could not go on: this fault was asked for"):
        assert said in log, f"the log does not say '{said}'"
    return "a fault in a beat ends the program with a word"


def check_stuck(runs: Runs) -> str:
    begin = time.monotonic()
    log = runs.window("stuck", "on", "3000", ["--map", MAP, "--ai-armies", "2", "--seed", "3"], codes=(1,),
                      OSC_STAGE_BEAT_MS=3600_000, OSC_STAGE_CLOSE_AT=200)
    assert "so the program ends without it" in log, "the log does not say that the beat did not end"
    return f"a beat without an end does not keep the program, which was there for {time.monotonic() - begin:.0f} s"


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--engine", type=Path, required=True)
    parser.add_argument("--profile", choices=("faf", "vanilla"), required=True)
    parser.add_argument("--part", choices=("same", "even", "goes", "fault", "stuck"), action="append", help="all without it")
    parser.add_argument("--short", action="store_true", help="for a build with a sanitizer")
    parser.add_argument("--odd", type=int, nargs="+", default=[1, 2], help="the numbers for the odd moments")
    args = parser.parse_args()
    init, fa = os.getenv("OSC_FAF_INIT" if args.profile == "faf" else "OSC_VANILLA_INIT"), os.getenv("OSC_FA_PATH")
    if not init or not fa or not Path(init).is_file() or not Path(fa).is_dir():
        print("match thread: SKIP, the game's folder and an init file are needed")
        return SKIP
    runs = Runs(args.engine, init, fa, capture_dirs.new_dir("osc-match-thread-"))
    parts = {"same": lambda: check_same(runs, args.odd, SHORT if args.short else TICKS), "even": lambda: check_even(runs),
             "goes": lambda: check_goes(runs, args.odd, args.short), "fault": lambda: check_fault(runs), "stuck": lambda: check_stuck(runs)}
    for name in args.part or parts:
        print(f"match thread ({args.profile}), {name}: {parts[name]()}", flush=True)
    return 0


if __name__ == "__main__":
    try:
        raise SystemExit(capture_dirs.run(main))
    except (AssertionError, OSError, subprocess.TimeoutExpired) as e:
        print(f"match thread: FAIL, {e}")
        raise SystemExit(1)
