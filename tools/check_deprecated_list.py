#!/usr/bin/env python3
"""The list in src/lua/deprecated_bindings.cpp has to be the same as the rows of the ledger
that say `shadowed`: functions of ours whose name the game's scripts define as well. Whether a script
reaches ours all the same is not known from that; the list says which ones the program watches
(--deprecation-evidence).
    python3 tools/check_deprecated_list.py --engine build-rel/opensupcom
"""
import argparse
import csv
import os
import subprocess
import sys

REPO = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
LEDGER = os.path.join(REPO, "tools", "binding_ledger.tsv")


def ledger_shadowed():
    with open(LEDGER, encoding="utf-8") as f:
        rows = list(csv.DictReader(
            [l for l in f if not l.startswith("#")], delimiter="\t"))
    want = set()
    for r in rows:
        if r["our_status"] != "shadowed":
            continue
        if r["class"] == "<global>":
            want.add(("<global>", r["name"]))
        else:
            for t in {t.strip() for t in r["our_where"].split(",") if t.strip()}:
                want.add((t, r["name"]))
    return want


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--engine", required=True)
    args = ap.parse_args()

    out = subprocess.run([args.engine, "--dump-deprecated"],
                         capture_output=True, text=True, timeout=120)
    if out.returncode != 0:
        sys.exit("--dump-deprecated failed (exit %d)" % out.returncode)
    have = set()
    for line in out.stdout.splitlines():
        if line.startswith("#") or not line.strip():
            continue
        p = line.split("\t")
        if len(p) == 2:
            have.add((p[0], p[1]))

    want = ledger_shadowed()
    missing = want - have
    extra = have - want
    if not missing and not extra:
        print("deprecation list matches the ledger (%d entries)." % len(want))
        return

    for t, n in sorted(missing):
        print("  NOT INSTRUMENTED: %s.%s is `shadowed` in the ledger but absent "
              "from deprecated_bindings.cpp" % (t, n))
    for t, n in sorted(extra):
        print("  STALE: %s.%s is instrumented but is no longer `shadowed` — it "
              "may have been implemented or reclassified" % (t, n))
    sys.exit("\ndeprecation list and ledger disagree (%d missing, %d stale).\n"
             "Regenerate the kDeprecated table in "
             "src/lua/deprecated_bindings.cpp from:\n"
             "  python3 tools/binding_ledger.py --query shadowed"
             % (len(missing), len(extra)))


if __name__ == "__main__":
    main()
