#!/usr/bin/env python3
"""A match that is played again from its file is the same match.

A player's match, from the main menu, with the game's interface in a hidden window: a computer as an ally and
one as an enemy, and a script that clicks, builds, queues, pauses units and the game, gives, pings, destroys and looks at
other armies (tests/data/replay-player.lua). The engine writes it into the profile's LastGame. A second process plays that
file without a window and without an interface, and each checksum in it has to be the same. SessionIsReplay() says yes
there, and FAF's scripts do more for that: it must not matter.

Then the same with one byte of one order changed. Now the match has to part from its file, after that order, and the
engine has to say from which tick on. A file that breaks off is played up to there, also one from another version of the
program, which is said. One whose map is not there is refused.
"""
from __future__ import annotations

import argparse
import collections
import os
from pathlib import Path
import re
import struct
import subprocess
import time

import capture_dirs

SKIP = 77
TICKS = 6000
PLAYER = Path(__file__).resolve().parent.parent / "tests" / "data" / "replay-player.lua"
# When the script runs: the start, a click just before the interface is ready to be played fast (frame 600), the thread
# that gives orders, and clicks while the frames before a picture are drawn. The fourth and later belong to the stops.
FRAMES = (5, 560, 590, 610, 640, 670, 700)
STOPS = (1500, 2500, 3500, TICKS)
PICTURES = (630, 660, 690, 760)
COLLECT = 170  # ticks between two collections of garbage, not the usual number: it has to come from the file
INPUT, CHECKSUM, END = 1, 2, 3
ORDER, CALLBACK, MODE = 1, 2, 3
PLACED = (2, 16, 20)  # move, patrol, build: the orders of the clicks (CommandType)


def records(data: bytes):
    """(kind, tick, where its body begins, its length) of each record behind the head."""
    magic, form, head = struct.unpack_from("<4sII", data)
    assert magic == b"OSCR", f"{magic} is no replay"
    at = 12 + head
    while at < len(data):
        kind, tick, length = struct.unpack_from("<BII", data, at)
        yield kind, tick, at + 9, length
        at += 9 + length


def what_was_sent(data: bytes):
    """(tick, kind, name or type, where the body of that kind begins) of each input."""
    for kind, tick, at, _ in records(data):
        if kind != INPUT:
            continue
        units = struct.unpack_from("<I", data, at + 4)[0]
        at += 8 + 4 * units
        what = data[at]
        name = data[at + 2]  # the type of an order
        if what in (CALLBACK, MODE):
            length = struct.unpack_from("<I", data, at + 1)[0]
            name = data[at + 5:at + 5 + length].decode()
        yield tick, what, name, at + 1


def run(engine: Path, log: Path, options: list[str], variables: dict[str, str] | None = None) -> tuple[int, str, float]:
    begin = time.monotonic()
    with log.open("w") as out:
        code = subprocess.run([str(engine), *options], stdin=subprocess.DEVNULL, stdout=out, stderr=subprocess.STDOUT,
                              env=os.environ | {"OSC_MUTE_AUDIO": "1"} | (variables or {}), timeout=500).returncode
    return code, log.read_text(encoding="utf-8", errors="replace"), time.monotonic() - begin


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--engine", type=Path, required=True)
    parser.add_argument("--profile", choices=("faf", "vanilla"), required=True)
    args = parser.parse_args()
    init, fa = os.getenv("OSC_FAF_INIT" if args.profile == "faf" else "OSC_VANILLA_INIT"), os.getenv("OSC_FA_PATH")
    if not init or not fa or not Path(init).is_file() or not Path(fa).is_dir():
        print("replay: SKIP, the game's folder and an init file are needed")
        return SKIP
    engine = args.engine.resolve()
    out = capture_dirs.new_dir("osc-replay-")
    game = ["--init", init, "--fa-path", fa]

    code, log, took = run(engine, out / "played.log", game + [
        "--config", str(out / "config.json"), "--seed", "7", "--width", "1280", "--height", "720",
        "--capture-frames", ",".join(map(str, PICTURES)), "--capture-dir", str(out)], {
            "OSC_LUA_GC_EVERY": str(COLLECT), "OSC_STAGE_UI_LUA": PLAYER.read_text(encoding="utf-8"), "OSC_STAGE_UI_FRAME": ",".join(map(str, FRAMES)),
            "OSC_PROFILE_STOPS": ",".join(f"{tick}@40" for tick in STOPS)})
    assert code == 0, f"the match ended with exit code {code}"
    assert "[stage-ui] OSC_STAGE_UI_LUA raised" not in log, "the player's script raised"
    watched = set(re.findall(r"\[player\] army on the screen: (-?\d+)", log))
    assert watched == {"2", "-1"}, f"the player was to look at army 2 and at all, and saw {watched}"
    # The panels hear that no army is on the screen before their next OnBeat.
    raised = [line for line in log.splitlines() if "OnBeat error" in line or "OnSync error" in line]
    assert not raised, f"the interface raised {len(raised)} times: {raised[0]}"
    files = list(out.glob("replays/*/LastGame.OSCReplay"))
    assert len(files) == 1, f"the match is in {files}, not in one LastGame"
    data = files[0].read_bytes()

    sent = list(what_was_sent(data))
    counts = collections.Counter((what, name) for _, what, name, _ in sent)
    print(f"replay ({args.profile}): played in {took:.0f} s, {len(data)} bytes, {len(sent)} inputs: "
          + ", ".join(f"{name} {n}" for (_, name), n in sorted(counts.items(), key=str)))
    *_, (last, ticks, _, _) = records(data)
    assert last == END and ticks >= TICKS, f"the file ends with a record {last} at tick {ticks}"
    kinds = collections.Counter(what for _, what, _, _ in sent)
    assert min(kinds[ORDER], kinds[CALLBACK], kinds[MODE]) >= 10, f"too little was sent: {dict(kinds)}"
    clicked = sum(n for (what, kind), n in counts.items() if what == ORDER and kind in PLACED)
    assert clicked >= len(FRAMES) - 2, f"{clicked} of the {len(FRAMES) - 2} clicks became an order"
    missing = [name for name in ("GiveUnitsToPlayer", "ToggleSelfDestruct", "SpawnPing", "SetPaused", "SetFireState",
                                 "SetRepeatQueue", "CustomName") if not any(name == seen for _, seen in counts)]
    assert not missing, f"the player did not send {missing}"

    code, log, took = run(engine, out / "again.log", game + ["--replay", str(files[0])])
    said = [line for line in log.splitlines() if "that was recorded" in line]
    assert code == 0 and said, f"exit code {code}: {said}"
    print(f"replay ({args.profile}): played again in {took:.0f} s. {said[-1].split('] ')[-1]}")
    assert f"to its last tick {ticks} " in said[-1], "it was not played to its end"

    def replay(name: str, content: bytes) -> tuple[int, str]:
        file = out / f"{name}.OSCReplay"
        file.write_bytes(content)
        return run(engine, out / f"{name}.log", game + ["--log-level", "debug", "--replay", str(file)])[:2]

    # One bit of the place where the first building was ordered: half an ogrid there.
    at, tick = next((at, tick) for tick, what, _, at in sent if what == ORDER and data[at + 2:at + 6] != bytes(4))
    broken = bytearray(data)
    broken[at + 4] ^= 1
    code, log = replay("broken", broken)
    parted = re.search(r"From tick (\d+) on \([\d:]+\) this is not the match that was recorded, and at tick (\d+) it "
                       r"still was\. What differs: ([^.]+)\.( What is still the same: [^.]+)?", log)
    assert code == 1 and parted, f"a changed order was not noticed: exit code {code}"
    assert int(parted[2]) <= tick < int(parted[1]), f"it parts between {parted[2]} and {parted[1]}, and not at tick {tick}"
    print(f"replay ({args.profile}): with an order of tick {tick} changed it parts at {parted[1]}: {parted[3]}.{parted[4] or ''}")
    assert "orders" in parted[3].split(", "), "a changed order is not among what differs"

    # As after a crash in the middle of a record, and with another version of the program in its head.
    begin = next(at for _, tick, at, _ in records(data) if tick >= 1000)
    code, log = replay("cut", data[:16] + b"9" + data[17:begin + 2])
    assert code == 0 and "The recording breaks off there" in log, f"a file that breaks off: exit code {code}"
    assert "It was recorded with OpenSupcom 9" in log, "nothing says that another version recorded it"
    collected = [int(tick) for tick in re.findall(r"garbage collected after tick (\d+)", log) if int(tick)]
    assert collected and collected == [COLLECT * (n + 1) for n in range(len(collected))], \
        f"garbage was collected after the ticks {collected}, and not each {COLLECT}"

    code, log = replay("nowhere", data.replace(b"SCMP_038", b"SCMP_938"))
    assert code == 2 and "its map /maps/SCMP_938" in log, f"a map that is not there: exit code {code}"
    print(f"replay ({args.profile}): PASS")
    return 0


if __name__ == "__main__":
    try:
        raise SystemExit(capture_dirs.run(main))
    except (AssertionError, OSError, subprocess.TimeoutExpired) as e:
        print(f"replay: FAIL, {e}")
        raise SystemExit(1)
