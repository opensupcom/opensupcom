#!/usr/bin/env python3
"""The simulation gives the same numbers as when tests/data/determinism-digest.tsv was
written.

twin_run_determinism.py runs one program twice and finds what differs by chance. This one
holds the numbers against a file, so it also finds what a new compiler, a compiler flag or
another processor changes. In a network match a single bit that differs lets two computers
run apart; the flags against that are in the main CMakeLists.txt.

The match is a small one made in tests/determinism_probe.cpp: two armies, two units, one
order, 100 ticks. It needs no game. It says nothing of paths, weapons or the game's scripts.

The file says on which processor it was written. Two processors agree only if the same file
passes on both.

    python3 tools/determinism_digest.py --probe build-rel/tests/osc_determinism_probe --write
    python3 tools/determinism_digest.py --probe build-rel/tests/osc_determinism_probe --check
"""
from __future__ import annotations

import argparse
import pathlib
import platform
import re
import subprocess
import sys

REPO = pathlib.Path(__file__).resolve().parent.parent
PIN = REPO / "tests" / "data" / "determinism-digest.tsv"

LINE = re.compile(r"^SYNC tick=(\d+)\s+(.*)$")

# In the order in which the program prints them. `total` is last, because the others only say
# where to look.
FIELDS = [
    "clock_rng_ids",
    "armies",
    "scheduler",
    "entities",
    "unit_orders",
    "weapons",
    "economy_events",
    "lua_state",
    "total",
]


def run_probe(probe: pathlib.Path) -> list[tuple[int, dict[str, str]]]:
    try:
        proc = subprocess.run([str(probe)], capture_output=True, text=True,
                              timeout=300)
    except FileNotFoundError:
        print(f"SKIP: no determinism probe at {probe} — build the "
              f"osc_determinism_probe target", file=sys.stderr)
        sys.exit(77)
    except subprocess.TimeoutExpired:
        print("determinism_digest: probe did not finish in 300s",
              file=sys.stderr)
        sys.exit(1)
    if proc.returncode != 0:
        print(f"determinism_digest: probe exited {proc.returncode}\n"
              f"{proc.stderr}", file=sys.stderr)
        sys.exit(1)

    rows: list[tuple[int, dict[str, str]]] = []
    for raw in proc.stdout.splitlines():
        m = LINE.match(raw.strip())
        if not m:
            continue
        fields = dict(tok.split("=", 1) for tok in m.group(2).split()
                      if "=" in tok)
        rows.append((int(m.group(1)), fields))
    if not rows:
        # Without a line there is nothing to compare, and an empty list would always fit.
        print("determinism_digest: probe emitted no SYNC lines — refusing to "
              "seal or check an empty digest stream", file=sys.stderr)
        sys.exit(1)
    return rows


def load_pin(path: pathlib.Path) -> list[tuple[int, dict[str, str]]]:
    if not path.exists():
        print(f"determinism_digest: no pin at {path} — seal one with "
              f"--write (deliberately, after reading why it moved)",
              file=sys.stderr)
        sys.exit(2)
    rows: list[tuple[int, dict[str, str]]] = []
    header: list[str] | None = None
    for lineno, raw in enumerate(
            path.read_text(encoding="utf-8").splitlines(), 1):
        if not raw.strip() or raw.startswith("#"):
            continue
        cols = raw.split("\t")
        if header is None:
            header = cols
            if header[0] != "tick" or header[1:] != FIELDS:
                sys.exit(f"determinism_digest: {path}:{lineno}: unexpected "
                         f"columns {cols} (want tick + {FIELDS})")
            continue
        if len(cols) != len(header):
            sys.exit(f"determinism_digest: {path}:{lineno}: {len(cols)} "
                     f"columns, want {len(header)}")
        rows.append((int(cols[0]), dict(zip(header[1:], cols[1:]))))
    if not rows:
        sys.exit(f"determinism_digest: {path} has a header and no rows — an "
                 "empty pin passes every check vacuously")
    return rows


def write_pin(path: pathlib.Path, rows) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    with open(path, "w", encoding="utf-8") as f:
        f.write("# Checksums of the simulation in tests/determinism_probe.cpp, every 10 ticks.\n"
                "# Written by tools/determinism_digest.py --write.\n"
                "#\n"
                f"# SEALED ON: {platform.system()} {platform.machine()} "
                f"(python {platform.python_version()})\n"
                "# Two processors agree only if this file passes --check on both.\n")
        f.write("\t".join(["tick"] + FIELDS) + "\n")
        for tick, fields in rows:
            f.write("\t".join([str(tick)] +
                              [fields.get(k, "?") for k in FIELDS]) + "\n")


def check(pin, live) -> int:
    if len(pin) != len(live):
        print(f"DIVERGED: checkpoint count {len(pin)} (pinned) != {len(live)} "
              f"(this run)", file=sys.stderr)
        return 1
    for (ptick, pf), (ltick, lf) in zip(pin, live):
        if ptick != ltick:
            print(f"DIVERGED: tick sequence {ptick} != {ltick}",
                  file=sys.stderr)
            return 1
        for field in FIELDS:
            if pf.get(field) != lf.get(field):
                print(f"DIVERGED at tick {ptick}, component {field}: "
                      f"pinned {pf.get(field)} != this run {lf.get(field)}",
                      file=sys.stderr)
                print(f"  this machine: {platform.system()} "
                      f"{platform.machine()}", file=sys.stderr)
                print("  If this is a DIFFERENT architecture from the one in "
                      "the file header, this is a\n"
                      "  cross-architecture desync and the FP pin in "
                      "CMakeLists.txt did not hold.\n"
                      "  If it is the SAME architecture, something changed "
                      "the sim's arithmetic.", file=sys.stderr)
                return 1
    print(f"determinism pin holds: {len(pin)} checkpoints x {len(FIELDS)} "
          f"components, {platform.system()} {platform.machine()}")
    return 0


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--probe", required=True,
                    help="path to the osc_determinism_probe binary")
    mode = ap.add_mutually_exclusive_group(required=True)
    mode.add_argument("--check", action="store_true")
    mode.add_argument("--write", action="store_true")
    ap.add_argument("--pin", default=str(PIN))
    args = ap.parse_args()

    live = run_probe(pathlib.Path(args.probe))
    pin_path = pathlib.Path(args.pin)
    if args.write:
        write_pin(pin_path, live)
        print(f"sealed {pin_path} ({len(live)} checkpoints) on "
              f"{platform.system()} {platform.machine()}")
        return 0
    return check(load_pin(pin_path), live)


if __name__ == "__main__":
    sys.exit(main())
