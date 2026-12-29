#!/usr/bin/env python3
"""The tables git has carry names, and no text or address of the game or of FAF.

    python3 tools/check_refs.py

Needs no game files. The filled tables belong in refs/local/ (tools/local_refs.py).
"""
import os
import subprocess
import sys

import local_refs

# table -> (columns in a row, whether the first row names them, the columns that stay empty)
EMPTY = {
    "refs/retail_bindings.txt": (7, False, {2: "help text", 3: "address", 4: "address",
                                            5: "address", 6: "address"}),
    "refs/luadoc_1.5.3599.tsv": (4, False, {3: "description"}),
    "refs/faf_engine_api.tsv": (7, True, {5: "description"}),
    "tools/binding_ledger.tsv": (13, True, {12: "signature"}),
    "refs/binding-contracts-generated.tsv": (10, True, {}),
}
# Its last column says where a row is from: "FAF stub: () -> number", and no more.
CONTRACTS = "refs/binding-contracts-generated.tsv"

# table -> what has to be done to its text before it is judged
REDUCED = {}


def filled(name, text):
    """[(line, what)] of the fields that say something and must not."""
    out = []
    width, heading, empty = EMPTY[name]
    for n, line in enumerate(text.split("\n"), 1):
        if not line or line.startswith("#"):
            continue
        if heading:
            heading = False
            continue
        cells = line.split("\t")
        if len(cells) != width:
            out.append((n, "%d columns, not %d" % (len(cells), width)))
        if name == CONTRACTS and cells[-1].startswith("FAF stub") and " — " in cells[-1]:
            out.append((n, "description: " + cells[-1]))
        out += [(n, "%s: %s" % (what, cells[at])) for at, what in sorted(empty.items())
                if at < len(cells) and cells[at].strip() not in ("", "-")]
    return out


def main():
    bad = 0
    for name in EMPTY:
        with open(os.path.join(local_refs.REPO, name), encoding="utf-8") as f:
            text = f.read()
        found = filled(name, REDUCED.get(name, str)(text))
        bad += len(found)
        for n, what in found[:5]:
            print("%s:%d: %s" % (name, n, what[:120]))
        if len(found) > 5:
            print("%s: and %d more" % (name, len(found) - 5))
    tracked = subprocess.run(["git", "-C", local_refs.REPO, "ls-files", "refs/local"],
                             capture_output=True, text=True).stdout.split()
    for path in tracked:
        bad += 1
        print("%s: git has it, and it is for your own copy of the game only" % path)
    if bad:
        print("FAIL: %d filled field(s). They are the game's or FAF's, not ours: keep them in\n"
              "refs/local/, where tools/pe_anchor.py and tools/parse_faf_engine_api.py write them." % bad)
        return 1
    print("PASS: %d tables, names only" % len(EMPTY))
    return 0


if __name__ == "__main__":
    sys.exit(main())
