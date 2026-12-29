#!/usr/bin/env python3
"""Runs the checks of refs/binding-contracts*.tsv: does each function that scripts call do what is
written there? Some rows need the menu, some a match, and some a match that has run for a while, so
the program is started for each.

Each run has to end well, with one head, one sum, and an answer for every row of its file. No row
may fail, and over all runs every row has to be looked at at least once. `skipped` means that the
row does not call the function; such rows are counted apart. Without a game it skips (77).
"""
from __future__ import annotations

import collections
import os
import pathlib
import re
import subprocess
import sys
import tempfile

REPO = pathlib.Path(__file__).resolve().parent.parent
HEAD = "# contract run"
SUM = re.compile(r"^# (\d+) pass, (\d+) skipped, (\d+) not-in-this-boot, (\d+) failing$")
GOOD = ("pass", "skipped", "not-in-this-boot")

Rows = collections.Counter  # of (name, state)


def rows_of(text: str) -> Rows:
    """The rows of a file of contracts."""
    lines = [l.split("\t") for l in text.split("\n") if l.strip() and not l.startswith("#")]
    head, body = lines[0], lines[1:]
    name, vm = head.index("name"), head.index("vm")
    return Rows((c[name], c[vm]) for c in body)


def judge(label: str, wanted: Rows, code: int, output: str) -> tuple[list[str], dict]:
    """What is wrong with one run, and the verdicts it has given for each row."""
    lines = output.split("\n")
    heads = [i for i, l in enumerate(lines) if l.startswith(HEAD)]
    sums = [m for l in lines if (m := SUM.match(l))]
    if len(heads) != 1 or len(sums) != 1:
        return [f"{label}: {len(heads)} heads and {len(sums)} sums, exit {code}; "
                "the program did not get through its rows"], {}
    verdicts = collections.defaultdict(list)
    for l in lines[heads[0] + 1:]:
        c = l.split("\t")
        if not l.startswith("#") and len(c) >= 3:
            verdicts[c[0], c[1]].append(c[2])
    got = Rows({k: len(v) for k, v in verdicts.items()})
    wrong = [f"{label}: no answer for {name} ({vm})" for name, vm in sorted(wanted - got)]
    wrong += [f"{label}: an answer for {name} ({vm}), which is in no row"
              for name, vm in sorted(got - wanted)]
    wrong += [f"{label}: {name} ({vm}): {v}" for (name, vm), all_of in sorted(verdicts.items())
              for v in all_of if v not in GOOD]
    if code != 0 and not wrong:
        wrong.append(f"{label}: every row is good, but the program ended with {code}")
    return wrong, verdicts


def not_seen(files: dict[str, Rows], results: list[tuple[str, dict]]) -> list[str]:
    """The rows that no run could look at."""
    out = []
    for file, wanted in files.items():
        for key in sorted(wanted):
            seen = [v for f, verdicts in results if f == file for v in verdicts.get(key, [])]
            if all(v == "not-in-this-boot" for v in seen):
                out.append(f"{file}: no run could look at {key[0]} ({key[1]})")
    return out


def only_skipped(files: dict[str, Rows], results: list[tuple[str, dict]]) -> list[str]:
    """The rows that every run which had them skipped, for want of an object to call them on or by
    the table itself."""
    out = []
    for file, wanted in files.items():
        for key in sorted(wanted):
            seen = {v for f, verdicts in results if f == file for v in verdicts.get(key, [])}
            if "skipped" in seen and seen <= {"skipped", "not-in-this-boot"}:
                out.append(key[0])
    return out


def main() -> int:
    env = os.environ.get
    engine = REPO / env("OSC_ENGINE", "build-rel/opensupcom")
    init, game = env("OSC_INIT", ""), env("OSC_FA_PATH", "")
    if not (os.access(engine, os.X_OK) and os.path.isfile(init) and os.path.isdir(game)):
        print(f"SKIP: needs the engine and a game: engine={engine} init={init} fa={game}")
        return 77
    match = ["--map", env("OSC_MAP", "/maps/SCMP_009/SCMP_009_scenario.lua")]
    by_hand, made, taken_out, receivers = (
        f"refs/binding-contracts{x}.tsv" for x in ("", "-generated", "-deleted", "-receivers"))
    # Before the first ticks there are neither brains nor weapons to ask.
    runs = [("menu", by_hand, []), ("menu", made, []), ("match", by_hand, match), ("match", made, match),
            ("match, 60 ticks", taken_out, match + ["--ticks", "60"]),
            ("match, 60 ticks", receivers, match + ["--ticks", "60"])]
    files = {f: rows_of((REPO / f).read_text(encoding="utf-8")) for _, f, _ in runs}
    wrong, results = [], []
    # A folder of its own for the settings: a player's own do not matter and are not changed.
    with tempfile.TemporaryDirectory(prefix="contract-") as folder:
        for where, file, more in runs:
            run = subprocess.run(
                [str(engine), "--contract-test", "--contract-file", file, "--init", init,
                 "--fa-path", game, "--config", f"{folder}/config.json", *more],
                cwd=REPO, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, text=True, errors="replace")
            label = f"{where}, {file}"
            bad, verdicts = judge(label, files[file], run.returncode, run.stdout)
            wrong += bad
            results.append((file, verdicts))
            count = collections.Counter(v for all_of in verdicts.values() for v in all_of)
            print(f"{label}: {sum(files[file].values())} rows, " +
                  ", ".join(f"{n} {v}" for v, n in sorted(count.items())))
    wrong += not_seen(files, results)
    quiet = only_skipped(files, results)
    print(f"{len(quiet)} names are only skipped: {', '.join(quiet)}")
    for line in wrong:
        print("FAIL:", line)
    print(f"{len(wrong)} fault(s)" if wrong else "PASS: every row has its answer in every run, and none fails")
    return 1 if wrong else 0


if __name__ == "__main__":
    sys.exit(main())
