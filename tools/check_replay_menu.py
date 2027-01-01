#!/usr/bin/env python3
"""A match is found in the menu again and watched, with the game's own interface in a hidden window.

The first program plays a match for half a minute of the game: the player builds, may neither look at another army nor change
the speed. A click on the button of the pause holds the match, and "Game Paused" stands on the screen; another one lets it go on.
Then the player presses End Game: the match stands still, and there is the score. The match is saved there, in FAF in a box of
ours, where the name is typed; not under the name of the last match, though the scripts let that through. The second program comes
another day (tests/data/replay-watcher.lua):

  - Replays, by the menu's own button, and the list. A damaged file, one of the other game and one whose map is not there each
    give one dialog with the reason, not the scripts' own on top, and the list stays. One file is deleted.
  - LastGame. It begins with everybody on the screen. A click in the score panel shows one army, the slider makes it faster,
    a pause holds it, without a word, as in the original. Restart Replay, and End Replay in the middle: the menu.
  - Another one, in which the watcher orders everything that the interface can send. It has to be the match that was recorded
    all the same, checksum for checksum, up to its end: "Replay over", no further tick, and one can still look round.
  - One with an order changed, by Load Replay in the menu of the one before. It stops where it becomes another match, and the
    player reads why.

A tick is said to cost 7 ms there, so a frame has time for two: what ten times the speed needs is there, and what FAF's +50
asks for on top is dropped.
"""
from __future__ import annotations

import argparse
import os
from pathlib import Path
import re
import struct
import subprocess
import time

import capture_dirs
import check_replay

SKIP = 77
WATCHER = Path(__file__).resolve().parent.parent / "tests" / "data" / "replay-watcher.lua"
EVERY, FRAMES = 10, 15000  # the script runs so often, and one that has got stuck ends there
TICK_MS, TICKS_A_FRAME = 7, 2
A_DAY_IN_2001 = 1_000_000_000
NAME = f"Ambush Pass {time.strftime('%Y-%m-%d')}"  # what our box proposes: SCMP_038 and the date


class Log:
    """What the interface's script and the engine have said."""

    def __init__(self, text: str):
        self.text = text
        self.states = {}
        for name, *values in re.findall(r"\[watcher\] ([\w ]+): tick (\d+), speed (-?\d+), army (-?\d+), replay (\w+), "
                                        r"paused (\w+), over (\w+), again (\w+)", text):
            self.states.setdefault(name, []).append(
                dict(zip(("tick", "speed", "army", "replay", "paused", "over", "again"),
                         [int(v) if v.lstrip("-").isdigit() else v == "true" for v in values])))

    def seen(self, name: str) -> str:
        """The texts on the screen when the script looked, in the order in which they were made: so the lines of a
        dialog stand together."""
        texts = re.findall(rf"\[stage-ui\] {name} text \S+ \w+ '(.*)'", self.text)
        assert texts, f"nobody looked at '{name}'"
        return " ".join(" ".join(texts).split())

    def state(self, name: str, n: int = 0) -> dict:
        assert len(self.states.get(name, [])) > n, f"the script has not come to '{name}'"
        return self.states[name][n]


def damaged_ones(folder: Path, last: bytes) -> int:
    """Files that cannot be played, one that parts, and an old one. The tick of the order that is changed."""
    def write(name: str, content: bytes) -> Path:
        file = folder / f"{name}.OSCReplay"
        file.write_bytes(content)
        return file

    write("Broken", last[:40])
    os.utime(write("Old", last), (A_DAY_IN_2001, A_DAY_IN_2001))
    write("Lost map", last.replace(b"SCMP_038", b"SCMP_938"))
    other, at = bytearray(last), 12
    for _ in ("version", "commit"):
        at += 4 + struct.unpack_from("<I", last, at)[0]
    other[at] ^= 1  # FAF or not
    write("Other", bytes(other))
    # One bit of the place where the first building was ordered: half an ogrid.
    place, tick = next((at, tick) for tick, what, _, at in check_replay.what_was_sent(last)
                       if what == check_replay.ORDER and last[at + 2:at + 6] != bytes(4))
    parts = bytearray(last)
    parts[place + 4] ^= 1
    write("Parts", bytes(parts))
    return tick


def last_tick(replay: Path) -> int:
    *_, (kind, tick, _, _) = check_replay.records(replay.read_bytes())
    assert kind == check_replay.END, f"{replay.name} breaks off"
    return tick


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--engine", type=Path, required=True)
    parser.add_argument("--profile", choices=("faf", "vanilla"), required=True)
    parser.add_argument("--pictures", default="", help="frames of the second part to look at, with commas")
    args = parser.parse_args()
    faf = args.profile == "faf"
    init, fa = os.getenv("OSC_FAF_INIT" if faf else "OSC_VANILLA_INIT"), os.getenv("OSC_FA_PATH")
    if not init or not fa or not Path(init).is_file() or not Path(fa).is_dir():
        print("replay menu: SKIP, the game's folder and an init file are needed")
        return SKIP
    home = capture_dirs.new_dir("osc-replay-menu-")

    def run(part: str, frames: str, tick_ms: int) -> Log:
        begin = time.monotonic()
        with (home / f"{part}.log").open("w") as out:
            code = subprocess.run(
                [str(args.engine.resolve()), "--init", init, "--fa-path", fa, "--config", str(home / "config.json"),
                 "--seed", "1234567890123456",  # of 64 bits, as from the clock
                 "--width", "1280", "--height", "720", "--capture-frames", frames, "--capture-dir", str(home / part)],
                stdin=subprocess.DEVNULL, stdout=out, stderr=subprocess.STDOUT, timeout=400,
                env=os.environ | {"OSC_MUTE_AUDIO": "1", "OSC_STAGE_TICK_MS": str(tick_ms),
                                  "OSC_STAGE_UI_LUA": f"local FAF, PART, MAP_AND_DAY = {str(faf).lower()}, '{part}', '{NAME}'\n"
                                                      + WATCHER.read_text(encoding="utf-8"),
                                  "OSC_STAGE_UI_FRAME": ",".join(map(str, range(300, FRAMES, EVERY)))}).returncode
        log = Log((home / f"{part}.log").read_text(encoding="utf-8", errors="replace"))
        assert "[watcher] done" in log.text and code >= 0, \
            f"'{part}' ended with exit code {code} after: {re.findall(r'.watcher. (.*)', log.text)[-2:]}"
        for fault in ("OSC_STAGE_UI_LUA raised", "[stage-ui] there is no", "OnBeat error", "OnSync error"):
            assert fault not in log.text, next(line for line in log.text.splitlines() if fault in line)
        print(f"replay menu ({args.profile}): '{part}' took {time.monotonic() - begin:.0f} s")
        return log

    # -- The match --
    played = run("play", str(FRAMES), 0)
    now = played.state("played")
    assert (now["speed"], now["army"], now["replay"]) == (0, 1, False), f"a player has got what only a watcher may: {now}"
    assert now["again"], "a match that was started here cannot be started again, say the scripts"
    stands, still, on = played.state("pause"), played.state("pause", 1), played.state("no pause")
    assert stands["paused"] and still["tick"] == stands["tick"] < on["tick"] and not on["paused"], f"a pause: {played.states}"
    said = [("Game Paused" in played.seen(name), "Game Resumed" in played.seen(name)) for name in ("played", "pause", "no pause")]
    assert said == [(False, False), (True, False), (False, True)], f"Game Paused and Game Resumed are to be read: {said}"
    left = played.state("left")
    assert "Continue" in played.seen("left") and left["over"] and left["tick"] <= 302, f"End Game leads to no score: {left}"
    folder = next((home / "replays").iterdir())
    last = folder / "LastGame.OSCReplay"
    content = last.read_bytes()
    ours = "Only your last match is kept"
    assert (ours in played.seen("left")) == faf, "the box to save the replay belongs on FAF's score screen, and on no other"
    if faf:
        assert NAME in played.seen("left") and "Continue" in played.seen("escape"), "Escape in the box has left the score screen"
        assert "There is a replay with this name" in played.seen("taken"), "LastGame would be written over without a question"
        assert "Saved." in played.seen("saved"), f"after saving the player reads {played.seen('saved')}"
    assert "The next match is written over LastGame" in played.seen("protected"), "LastGame is not protected"
    assert sorted(f.name for f in folder.iterdir()) == ["LastGame.OSCReplay", "Mine.OSCReplay"]
    recorded = last_tick(folder / "Mine.OSCReplay")
    assert 200 < recorded <= last_tick(last), f"Mine ends at tick {recorded}"
    changed = damaged_ones(folder, content)

    # -- Another day --
    log = run("watch", f"{args.pictures},{FRAMES}".strip(","), TICK_MS)
    names = ("Broken", "LastGame", "Lost map", "Mine", "Old", "Other", "Parts")
    missing = [name for name in names if name not in log.seen("list")]
    assert not missing, f"the list has no {missing}"
    date = time.strftime("%m/%d/%Y %H:%M:%S", time.localtime(A_DAY_IN_2001))
    assert date in log.seen("list"), f"the list does not say {date}: {log.seen('list')}"
    assert "Unable to launch" not in log.text.replace("REPLAY_0000", ""), "the scripts' own dialog came as well"
    for name, why in (("Broken", "Broken is damaged"), ("Other", "Other cannot be played: it was played with"),
                      ("Lost map", "Lost map cannot be played: its map /maps/SCMP_938")):
        assert why in log.seen(f"refused {name}"), f"{name}: the player reads {log.seen(f'refused {name}')}"
        assert why not in log.seen(f"after {name}") and "LastGame" in log.seen(f"after {name}"), f"{name}: the list is gone"
    assert date not in log.seen("deleted") and not (folder / "Old.OSCReplay").exists(), "Old is still there"

    begin = log.state("begin")
    assert (begin["speed"], begin["army"], begin["replay"]) == (0, -1, True), f"the replay begins with {begin}"
    assert not begin["again"], "a replay can be started again like a match, say the scripts"
    assert log.state("army 2")["army"] == 2 and log.state("all")["army"] == -1, f"the panel shows {log.states}"
    assert 0 < log.state("faster")["speed"] <= 10, f"the slider set {log.state('faster')}"
    stands, still = log.state("paused"), log.state("paused", 1)
    assert stands["paused"] and still["tick"] == stands["tick"] < log.state("on")["tick"], f"a pause: {log.states['paused']}"
    assert "Game Paused" not in log.seen("paused"), "a pause of the watcher's is announced as a player's"
    assert log.state("again")["tick"] < stands["tick"] and log.state("again")["replay"], "Restart Replay"

    assert ours not in log.seen("score"), "a replay that is watched can be saved again"

    units = [int(n) for n in re.findall(r"has (\d+) units in hand", log.text)]
    assert log.state("army 1")["army"] == 1 and units and units[0] > 0, f"the watcher had nothing to order: {units}"
    fast, faster = log.state("fast"), log.state("fast", 1)
    assert fast["speed"] == (50 if faf else 10), f"full speed is {fast['speed']}"
    frames = 7 * EVERY  # the script has waited for six runs of itself
    due = min(frames / 6 * 10 ** (fast["speed"] / 10), frames * TICKS_A_FRAME)
    assert abs(faster["tick"] - fast["tick"] - due) <= 2, \
        f"{faster['tick'] - fast['tick']} ticks in {frames} frames at {fast['speed']:+d}, not {due:.0f}"

    ends = log.states["end"]
    assert len(ends) == 3 and {(e["tick"], e["over"]) for e in ends} == {(recorded, True)}, \
        f"the match has {recorded} ticks, and at its end: {ends}"
    assert "Replay over" in log.seen("end") + log.seen("stays"), "nobody says that it is over"
    same = f"The replay is the match that was recorded, to its last tick {recorded} "
    assert same in log.text, "the watcher has changed the match"

    parted = log.states["parted"]
    from_tick = re.search(r"From tick (\d+) on \([\d:]+\) this is not the match that was recorded", log.text)
    assert from_tick and changed < int(from_tick[1]) == parted[0]["tick"] == parted[-1]["tick"], \
        f"with the order of tick {changed} changed: {parted}"
    assert "The replay stops here, at 0:" in log.seen("parted") and "Replay over" not in log.seen("parted"), \
        f"the player reads {log.seen('parted')}"
    assert "The replay stops here" not in log.seen("looks round") and parted[-1]["army"] == 2, "one cannot look round"

    assert last.read_bytes() == content, "a replay that is watched has changed LastGame"
    print(f"replay menu ({args.profile}): {recorded} ticks watched, {faster['tick'] - fast['tick']} of them in {frames} frames; "
          f"with an order of tick {changed} changed it stops at {from_tick[1]}. PASS")
    return 0


if __name__ == "__main__":
    try:
        raise SystemExit(capture_dirs.run(main))
    except (AssertionError, OSError, StopIteration, subprocess.TimeoutExpired) as e:
        print(f"replay menu: FAIL, {e}")
        raise SystemExit(1)
