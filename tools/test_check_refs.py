#!/usr/bin/env python3
"""Fixtures for local_refs.py and check_refs.py: which table is read, and that a filled field
is found in every column that has to stay empty.
    python3 tools/test_check_refs.py
"""
import os
import sys
import tempfile

import check_refs
import local_refs

failed = count = 0


def check(name, ok):
    global failed, count
    count += 1
    if not ok:
        failed += 1
        print("FAILED " + name)


with tempfile.TemporaryDirectory() as refs:
    check("without a table of one's own, the one in refs/",
          local_refs.full("a.tsv", refs) == os.path.join(refs, "a.tsv"))
    mine = local_refs.for_writing("a.tsv", refs)
    check("one's own is in refs/local/", mine == os.path.join(refs, "local", "a.tsv"))
    open(mine, "w", encoding="utf-8").close()
    check("with one, that one", local_refs.full("a.tsv", refs) == mine)
    check("what goes into git reads the one in refs/",
          local_refs.public("a.tsv", refs) == os.path.join(refs, "a.tsv"))
with open(os.path.join(local_refs.REPO, ".gitignore"), encoding="utf-8") as f:
    check("git ignores refs/local/", "/refs/local/" in f.read().split("\n"))

for name, (width, heading, empty) in check_refs.EMPTY.items():
    head = "# a comment\n" + ("\t".join(["heading"] * width) + "\n" if heading else "")
    row = ["x"] * width
    for at in empty:
        row[at] = "-"
    check(name + ": names only", not check_refs.filled(name, head + "\t".join(row) + "\n"))
    for at in empty:
        full = row[:at] + ["Turns the thing"] + row[at + 1:]
        found = check_refs.filled(name, head + "\t".join(full) + "\n")
        check("%s: column %d" % (name, at), [n for n, _what in found] == [2 + heading])
    check(name + ": a column too few", check_refs.filled(name, head + "\t".join(row[1:]) + "\n"))
head = "\t".join(["heading"] * 10) + "\n"
row = "\t".join(["x"] * 9) + "\tFAF stub: () -> number"
check("a contract with its types", not check_refs.filled(check_refs.CONTRACTS, head + row))
check("and with a description", check_refs.filled(check_refs.CONTRACTS, head + row + " — Turns the thing"))

print("%d of %d passed" % (count - failed, count))
sys.exit(1 if failed else 0)
