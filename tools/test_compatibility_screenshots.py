#!/usr/bin/env python3
"""tools/compatibility_baseline.py without a game or a graphics card: when two pictures count
as different, and every other question of `verify`, each with one case that fails.
"""

from __future__ import annotations

import importlib.util
import pathlib
import sys

SPEC = importlib.util.spec_from_file_location(
    "cb", pathlib.Path(__file__).resolve().parent / "compatibility_baseline.py")
cb = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(cb)

GRID = 16 * 16
failures: list[str] = []


def sig(cells: list[int]) -> str:
    assert len(cells) == GRID
    return "".join(f"{c:02x}" for c in cells)


def frame(signature: str, black: float = 0.1, size: str = "1600x900") -> dict:
    return {"size": size, "black_fraction": black, "signature": signature}


def block(**frames) -> dict:
    return {"status": "CAPTURED", "frames": frames}


def check(name: str, old: dict, new: dict, *,
          expect_changes: bool, expect_in: str = "") -> None:
    got = cb.compare_screenshots(old, new)
    if bool(got) != expect_changes:
        failures.append(f"{name}: expected "
                        f"{'changes' if expect_changes else 'no changes'}, "
                        f"got {got}")
    elif expect_in and not any(expect_in in g for g in got):
        failures.append(f"{name}: missing {expect_in!r} in {got}")
    else:
        print(f"  ok  {name}")


print("compatibility screenshot fixtures")

FLAT = sig([0x80] * GRID)

# The same picture is the same.
check("identical captures are unchanged",
      block(**{"60": frame(FLAT)}), block(**{"60": frame(FLAT)}),
      expect_changes=False)

# A few cells that change a little, as with another driver: no fault.
noisy = [0x80] * GRID
for i in range(0, 40, 4):
    noisy[i] = 0x80 + cb.SIGNATURE_CELL_TOLERANCE - 1
check("sub-tolerance drift across many cells passes",
      block(**{"60": frame(FLAT)}), block(**{"60": frame(sig(noisy))}),
      expect_changes=False)

# A black screen is one.
check("the screen going black is caught",
      block(**{"60": frame(FLAT, black=0.1)}),
      block(**{"60": frame(sig([0x00] * GRID), black=1.0)}),
      expect_changes=True, expect_in="signature differs in 256")

# So is one that is black in more places, whatever the numbers say.
check("a black_fraction jump is reported even at an identical signature",
      block(**{"60": frame(FLAT, black=0.05)}),
      block(**{"60": frame(FLAT, black=0.95)}),
      expect_changes=True, expect_in="black_fraction")

check("a black_fraction wobble inside tolerance passes",
      block(**{"60": frame(FLAT, black=0.100)}),
      block(**{"60": frame(FLAT, black=0.100 + cb.BLACK_FRACTION_TOLERANCE / 2)}),
      expect_changes=False)

# Part of the interface is gone: only some cells change, and that has to be enough.
partial = [0x80] * GRID
for i in range(cb.SIGNATURE_MAX_CELLS + 1):
    partial[i] = 0xFF
check("a localised change just over the cell limit is caught",
      block(**{"60": frame(FLAT)}), block(**{"60": frame(sig(partial))}),
      expect_changes=True, expect_in="signature differs")

just_under = [0x80] * GRID
for i in range(cb.SIGNATURE_MAX_CELLS):
    just_under[i] = 0xFF
check("a localised change just under the cell limit passes",
      block(**{"60": frame(FLAT)}), block(**{"60": frame(sig(just_under))}),
      expect_changes=False)

check("a frame appearing or disappearing is reported",
      block(**{"60": frame(FLAT)}),
      block(**{"60": frame(FLAT), "180": frame(FLAT)}),
      expect_changes=True, expect_in="frame 180 added")

# One made without a display is no fault, but it is said.
check("NO DISPLAY vs CAPTURED reports the status, not a regression",
      block(**{"60": frame(FLAT)}),
      {"status": "NO DISPLAY", "reason": "no window"},
      expect_changes=True, expect_in="not compared")

check("NO DISPLAY on both sides is silent",
      {"status": "NO DISPLAY", "reason": "no window"},
      {"status": "NO DISPLAY", "reason": "no window"},
      expect_changes=False)

# Another size of the window is no fault.
check("the same signature at a different resolution passes",
      block(**{"60": frame(FLAT, size="1600x900")}),
      block(**{"60": frame(FLAT, size="2560x1440")}),
      expect_changes=False)



def program(**changed) -> dict:
    """A measurement in which everything holds, but for what is changed (vanilla only)."""
    ticks = range(50, cb.TICKS + 1, 50)
    menu, game = sig([0x00] * 128 + [0xA0] * 128), sig([0x60] * GRID)
    good = {
        "sim_digest": {"checkpoints": [f"BASELINE tick={t} checksum={t:08x} entities=5355 armies=4 threads=62"
                                       for t in ticks]},
        "alliance_census": {"checkpoints": [f"ALLIANCE tick={t} armies=4 ordered_pairs=12 allied=6 enemy=6 "
                                            "neutral=0 allied_civ=6 allied_nonciv=0 asym=0" for t in ticks]},
        "session_cycle": {"transitions": list(cb.CYCLE), "smoke": "0 unique issues, 0 total occurrences"},
        "screenshots": block(**{"frontend/180": frame(menu, 0.8),
                                "game/60": frame(game, 0.0), "game/180": frame(game, 0.0)}),
    }
    return {row: {"vanilla": changed.get(row, value), "faf": value} for row, value in good.items()}


GOOD = program()


def holds(name: str, first: dict, *, fault: str = "") -> None:
    got = cb.broken(first, GOOD["sim_digest"])
    if (len(got) != 1 or fault not in got[0]) if fault else got:
        failures.append(f"{name}: expected {fault or 'nothing'}, got {got}")
    else:
        print(f"  ok  {name}")


def lines(row: str, old: str, new: str) -> dict:
    return program(**{row: {"checkpoints": [line.replace(old, new) for line
                                            in program()[row]["vanilla"]["checkpoints"]]}})


holds("a program that does everything passes", GOOD)
# Other game data: more units, another count of allies. Nothing here may mind.
holds("other game data passes", lines("alliance_census", "allied=6 enemy=6 neutral=0 allied_civ=6",
                                      "allied=0 enemy=12 neutral=0 allied_civ=0"))
holds("two runs of one program that part are named with the tick",
      lines("sim_digest", "checksum=00000096", "checksum=deadbeef"), fault="tick=150")
holds("a skirmish that stopped half way",
      program(sim_digest={"checkpoints": GOOD["sim_digest"]["vanilla"]["checkpoints"][:3]}), fault="did not run")
holds("an army allied with one that plays",
      lines("alliance_census", "allied_civ=6 allied_nonciv=0", "allied_civ=4 allied_nonciv=2"), fault="who is allied")
holds("two armies that disagree about being allied",
      lines("alliance_census", "asym=0", "asym=1"), fault="who is allied")
holds("no census at all", program(alliance_census={"checkpoints": []}), fault="nothing printed")
holds("a session that never gets back to the front end",
      program(session_cycle={"transitions": cb.CYCLE[:-1], "smoke": "0 unique issues, 0 total occurrences"}),
      fault="the way through two games")
holds("a session that complains",
      program(session_cycle={"transitions": cb.CYCLE, "smoke": "2 unique issues, 9 total occurrences"}),
      fault="the way through two games")
SHOWN = GOOD["screenshots"]["vanilla"]["frames"]
holds("a black game",
      program(screenshots=block(**(SHOWN | {"game/180": frame(sig([0x00] * GRID), 1.0)}))), fault="game/180 is black")
holds("a game that still shows the front end",
      program(screenshots=block(**(SHOWN | {"game/180": SHOWN["frontend/180"] | {"black_fraction": 0.2},
                                            "frontend/180": SHOWN["frontend/180"] | {"black_fraction": 0.2}}))),
      fault="looks like the front end")
holds("a capture that failed", program(screenshots={"status": "FAILED", "reason": "no manifest"}), fault="no manifest")
holds("a machine without a screen says so and passes",
      program(screenshots={"status": "NO DISPLAY", "reason": "no window"}))

if failures:
    print(f"\n{len(failures)} FAILURE(S)\n")
    for f in failures:
        print(f)
    sys.exit(1)
print("\nall compatibility baseline fixtures pass")
