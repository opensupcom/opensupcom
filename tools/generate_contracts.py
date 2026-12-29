#!/usr/bin/env python3
"""Makes checks for our functions for scripts from the lists in refs/:

    refs/live-surface.tsv    which there are in the running program, and whose they are
    refs/faf_engine_api.tsv  what they take and what they return
    refs/luadoc_*.tsv        in which of the two Lua states retail has them

There are two kinds of rows:

    CALLED         it takes no arguments, and what it returns is a plain Lua type. The
                   check calls it and looks at that
    presence-only  all others. The check only says that it is there and that it is ours,
                   and nothing of what it does

A list of names that must not be called, such as ExitGame(), is in this file, each with
its reason. Rows with arguments are written by hand in refs/binding-contracts.tsv.
"""
from __future__ import annotations

import argparse
import os
import sys
from collections import Counter

REPO = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
LIVE = os.path.join(REPO, "refs", "live-surface.tsv")
FAF = os.path.join(REPO, "refs", "faf_engine_api.tsv")
OUT = os.path.join(REPO, "refs", "binding-contracts-generated.tsv")

# Functions without arguments that must not be called for a test, each with its reason.
REFUSE = {
    "ExitApplication": "quits the process",
    "ExitGame": "ends the session",
    "RestartSession": "tears the session down and rebuilds it",
    "SessionEndGame": "ends the session",
    "ReturnToLobby": "leaves the session",
    "LaunchSinglePlayerSession": "starts a game",
    "SavePreferences": "writes to the user's prefs file",
    "ResumeSim": "changes sim run state under the harness",
    "ClearFrame": "destroys every UI control",
    "EndLoggingStats": "closes a log the engine may still be writing",
    "GarbageCollect": "perturbs every measurement taken after it",
    "CopyCurrentReplay": "writes a file",
    "LanHost": "opens a listening socket",
    "LanJoin": "opens a network connection",
    "GpgNetSend": "sends to an external process",
    # These wait, and a test cannot: "attempt to yield across metamethod/C-call boundary".
    "SuspendCurrentThread": "yields; FAF: 'suspends the current thread "
                            "indefinitely'. The runner is not a coroutine",
    "WaitFor": "yields",
    "WaitSeconds": "yields",
    "WaitTicks": "yields",
    "WaitFrames": "yields",
    "CurrentThread": "returns the running thread; meaningless outside one",
}

# What FAF's list says a function returns, and Lua's word for it. Only where it is certain.
# `moho.CPrefetchSet` is not in it, because retail returns something else than we do. Neither is
# `-`, which means that nothing is said, and not that nothing is returned.
RETURN_TYPES = {
    "number": "number",
    "float": "number",
    "integer": "number",
    "int": "number",
    "string": "string",
    "FileName": "string",
    "boolean": "boolean",
    "bool": "boolean",
}


def read_live():
    """[(state, name, verdict)], without methods."""
    out = []
    with open(LIVE, encoding="utf-8") as f:
        for line in f:
            if line.startswith("#") or line.startswith("state\t"):
                continue
            c = line.rstrip("\n").split("\t")
            if len(c) == 7 and c[1] == "global":
                out.append((c[0], c[2], c[5]))
    return out


def read_faf():
    """{name: (parameters, results)}."""
    out = {}
    if not os.path.exists(FAF):
        return out
    with open(FAF, encoding="utf-8") as f:
        for line in f:
            if line.startswith("#") or line.startswith("state\t"):
                continue
            c = line.rstrip("\n").split("\t")
            if len(c) >= 6 and c[1] == "<global>":
                out[c[2]] = (c[3].strip(), c[4].strip())
    return out


HEADER = """\
# Contracts made by tools/generate_contracts.py from refs/live-surface.tsv (which functions there are,
# and whose), refs/faf_engine_api.tsv (parameters and types) and LUADOC (the Lua state). Do not edit;
# make it again with:
#
#     python3 tools/generate_contracts.py --write
#
# If a function has no parameters and a type that we can check, it is called and the type is
# compared. All others are `presence-only`: the function is there and it is ours, and the row says
# nothing about what it does. Rows with arguments are written by hand in refs/binding-contracts.tsv,
# which also explains the columns.
#
name\tdirection\tvm\tlifetime\treceiver\targs\treturns\terror_args\tside_effect\tevidence
"""


def generate(hand_written_names):
    live = read_live()
    faf = read_faf()
    rows, stats = [], Counter()

    for state, name, verdict in sorted(live):
        if verdict != "retail-engine":
            stats["skipped:" + verdict] += 1
            continue
        if (name, state) in hand_written_names:
            # Somebody has written a better row by hand.
            stats["skipped:hand-written"] += 1
            continue

        params, freturn = faf.get(name, (None, None))
        # The simulation only exists in a match.
        lifetime = "game" if state == "sim" else "any"

        if name in REFUSE:
            rows.append((name, "lua->c", state, lifetime, "global", "-",
                         "presence-only", "-", "destructive",
                         "REFUSED: " + REFUSE[name]))
            stats["presence-only:refused"] += 1
            continue
        if params is None:
            rows.append((name, "lua->c", state, lifetime, "global", "-",
                         "presence-only", "-", "reads-state",
                         "LUADOC documents it; FAF's stubs do not, so no "
                         "shape is claimed"))
            stats["presence-only:no-faf-shape"] += 1
            continue
        if params != "":
            rows.append((name, "lua->c", state, lifetime, "global", "-",
                         "presence-only", "-", "reads-state",
                         "FAF stub: (" + params + ") -> " + (freturn or "-") +
                         "; arguments cannot be synthesized here"))
            stats["presence-only:needs-args"] += 1
            continue
        mapped = RETURN_TYPES.get(freturn)
        if mapped is None:
            rows.append((name, "lua->c", state, lifetime, "global", "-",
                         "presence-only", "-", "reads-state",
                         "FAF stub returns " + freturn + ", whose "
                         "representation is not pinned; see the named "
                         "protocols in binding-contracts.tsv"))
            stats["presence-only:unpinned-return"] += 1
            continue

        rows.append((name, "lua->c", state, lifetime, "global", "",
                     mapped, "-", "reads-state",
                     "FAF stub: () -> " + (freturn or "-")))
        stats["called"] += 1
    return rows, stats


def read_hand_written():
    path = os.path.join(REPO, "refs", "binding-contracts.tsv")
    out = set()
    if not os.path.exists(path):
        return out
    with open(path, encoding="utf-8") as f:
        for line in f:
            if line.startswith("#") or line.startswith("name\t"):
                continue
            c = line.rstrip("\n").split("\t")
            if len(c) >= 3:
                out.add((c[0], c[2]))
    return out


def main():
    ap = argparse.ArgumentParser(
        description=__doc__,
        formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--write", action="store_true",
                    help="write refs/binding-contracts-generated.tsv")
    args = ap.parse_args()

    if not os.path.exists(LIVE):
        sys.exit("missing {}; regenerate with:\n"
                 "  python3 tools/state_placement_audit.py --regenerate\n"
                 "  python3 tools/live_surface_contract.py --update"
                 .format(os.path.relpath(LIVE, REPO)))

    rows, stats = generate(read_hand_written())
    called = stats["called"]
    presence = sum(v for k, v in stats.items() if k.startswith("presence-only"))

    if args.write:
        with open(OUT, "w", encoding="utf-8") as f:
            f.write(HEADER)
            for r in rows:
                f.write("\t".join(r) + "\n")
        print("wrote {} ({} rows)".format(os.path.relpath(OUT, REPO),
                                          len(rows)))

    print("{} rows: {} CALLED (shape checked), {} presence-only"
          .format(len(rows), called, presence))
    for k, v in sorted(stats.items()):
        print("  {:32s} {}".format(k, v))
    if presence:
        print("\nA presence-only row asserts the name is present and C answers "
              "it. It asserts NOTHING about behaviour, and the runner reports "
              "it that way.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
