#!/usr/bin/env python3
"""Brings the column `status` of tools/invented_triage.tsv up to date. The file lists functions
of ours that retail does not have, each with a letter that a person has given it; only the
status is worked out:

    removed:<hash>  taken out, see refs/deleted-bindings.tsv
    live-c          a script that asks for the name gets ours
    live-lua        it is there, but the script's own
    absent          neither taken out nor there, so somebody has to look

The files write a class in different ways (ui_bitmap_methods, bitmap_methods), so names are
compared without `ui`, `methods` and underscores, or by a table of exceptions. A name that
fits nowhere is reported and gets no status.
"""
from __future__ import annotations

import argparse
import os
import sys

REPO = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
TRIAGE = os.path.join(REPO, "tools", "invented_triage.tsv")
DELETED = os.path.join(REPO, "refs", "deleted-bindings.tsv")
LIVE = os.path.join(REPO, "refs", "live-surface.tsv")

HEADER = ["name", "table", "bucket", "lua_calls", "evidence", "status"]

# Names that differ within a word, so that no rule finds them.
ALIASES = {
    # One list has the short name, the others the long one.
    "animmanipulator": "animationmanipulator",
}


def norm(name: str) -> str:
    t = name.lower().replace("_", "")
    if t.startswith("ui"):
        t = t[2:]
    if t.endswith("methods"):
        t = t[:-7]
    return ALIASES.get(t, t)


def read_rows(path, skip_header_prefix):
    """[(is it data, line, columns)], with comments and empty lines."""
    out = []
    with open(path, encoding="utf-8") as f:
        for line in f:
            line = line.rstrip("\n")
            if line.startswith("#") or not line.strip():
                out.append((False, line, None))
            elif line.startswith(skip_header_prefix):
                out.append((False, line, None))
            else:
                out.append((True, line, line.split("\t")))
    return out


def live_index():
    """({class: {method: owner}}, {global: owner})."""
    methods, globals_ = {}, {}
    with open(LIVE, encoding="utf-8") as f:
        for line in f:
            if line.startswith("#") or line.startswith("state\t"):
                continue
            c = line.rstrip("\n").split("\t")
            if len(c) != 7:
                continue
            kind, name, owner = c[1], c[2], c[4]
            if kind == "global":
                # Both states can have it. If one of them has ours, ours can be called.
                prev = globals_.get(name)
                globals_[name] = owner if prev is None or owner.startswith("c") else prev
            elif kind.startswith("moho:"):
                methods.setdefault(norm(kind[5:]), {})[name] = owner
    return methods, globals_


def deleted_index():
    """({(class, method): checksum}, {global: checksum})."""
    methods, globals_ = {}, {}
    with open(DELETED, encoding="utf-8") as f:
        for line in f:
            if line.startswith("#") or line.startswith("name\t"):
                continue
            c = line.rstrip("\n").split("\t")
            if len(c) < 3:
                continue
            name, kind, removed_in = c[0], c[1], c[2]
            if kind == "method" and "." in name:
                cls, m = name.split(".", 1)
                methods[(norm(cls), m)] = removed_in
            elif kind == "global":
                globals_[name] = removed_in
    return methods, globals_


def resolve_class(key, live_methods, unresolved):
    """The name in the running program for a class of the ledger, or None."""
    if key in live_methods:
        return key
    cands = [k for k in live_methods if k.startswith(key) or key.startswith(k)]
    if len(cands) == 1:
        return cands[0]
    unresolved.append((key, sorted(cands)))
    return None


def status_for(row, live_methods, live_globals, del_methods, del_globals,
               unresolved):
    name, table = row[0], row[1]

    if table == "<global>":
        if name in del_globals:
            return "removed:" + del_globals[name]
        owner = live_globals.get(name)
        if owner is None:
            return "absent"
        return "live-c" if owner.startswith("c") else "live-lua"

    key = norm(table)
    if (key, name) in del_methods:
        return "removed:" + del_methods[(key, name)]
    resolved = resolve_class(key, live_methods, unresolved)
    if resolved is None:
        return None
    owner = live_methods[resolved].get(name)
    if owner is None:
        return "absent"
    return "live-c" if owner.startswith("c") else "live-lua"


def main():
    ap = argparse.ArgumentParser(
        description=__doc__,
        formatter_class=argparse.RawDescriptionHelpFormatter)
    g = ap.add_mutually_exclusive_group(required=True)
    g.add_argument("--write", action="store_true",
                   help="rewrite invented_triage.tsv with a fresh status column")
    g.add_argument("--check", action="store_true",
                   help="fail if the checked-in status column is stale")
    args = ap.parse_args()

    live_methods, live_globals = live_index()
    del_methods, del_globals = deleted_index()

    rows = read_rows(TRIAGE, "name\t")
    unresolved = []
    out_lines, stale = [], []
    counts = {}

    for is_data, raw, cols in rows:
        if not is_data:
            out_lines.append(raw)
            continue
        base = cols[:5]
        st = status_for(base, live_methods, live_globals, del_methods,
                        del_globals, unresolved)
        if st is None:
            # Unknown: the line stays as it is.
            out_lines.append(raw)
            continue
        counts[st] = counts.get(st, 0) + 1
        had = cols[5] if len(cols) > 5 else None
        if had != st:
            stale.append((base[0], base[1], had, st))
        out_lines.append("\t".join(base + [st]))

    if unresolved:
        print("UNRESOLVED class names ({}): status left untouched, nothing "
              "assumed".format(len(unresolved)))
        for key, cands in unresolved:
            print("  {} -> live candidates {}".format(key, cands))

    for k in sorted(counts):
        print("  {:16s} {}".format(k, counts[k]))

    if args.check:
        if stale:
            print("\ninvented_triage.tsv status column is STALE ({} rows):"
                  .format(len(stale)))
            for name, table, had, want in stale[:40]:
                print("  {}.{}: {} -> {}".format(table, name, had, want))
            print("\nRegenerate: python3 tools/invented_triage_status.py --write")
            return 1
        print("\ninvented_triage.tsv status column is current.")
        return 0

    # With the head first.
    header_written = False
    final = []
    for line in out_lines:
        if not header_written and line.startswith("name\t"):
            final.append("\t".join(HEADER))
            header_written = True
        else:
            final.append(line)
    with open(TRIAGE, "w", encoding="utf-8") as f:
        f.write("\n".join(final) + "\n")
    print("\nwrote {}".format(os.path.relpath(TRIAGE, REPO)))
    return 0


if __name__ == "__main__":
    sys.exit(main())
