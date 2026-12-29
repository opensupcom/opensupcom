#!/usr/bin/env python3
"""Makes a table of what FAF's engine offers to scripts, from its own descriptions.

FAForever/fa has them in its folder engine/: a file for each class, apart for the two Lua
states, with the kinds of parameters and results. The classes have the same names there as
our tables. FAF's engine has more than retail's, so this says nothing of retail, and the
table is kept apart from those of retail.

    python3 tools/parse_faf_engine_api.py --from <clone of FAForever/fa>
        # copies the clone's engine/ to refs/local/faf_engine_docs/engine/ and
        # writes refs/local/faf_engine_api.tsv, with the descriptions
    python3 tools/parse_faf_engine_api.py
        # writes that table again from the copy
    python3 tools/parse_faf_engine_api.py --names
        # brings refs/faf_engine_api.tsv up to date, without the descriptions

Git ignores refs/local/: FAForever/fa states no licence for most of the stubs, so
neither they nor their descriptions are in the public source tree. The table in
refs/ has names, parameters and return types.
"""
import argparse
import os
import re
import shutil
import sys

import local_refs

REPO = local_refs.REPO
DOCS = "faf_engine_docs/engine"
TABLE = "faf_engine_api.tsv"

# `---@class moho.unit_methods` names the table.
_CLASS = re.compile(r"^---@class\s+moho\.(\w+)", re.M)
# A method.
_METHOD = re.compile(r"^function\s+[\w.]+[:.](\w+)\s*\(([^)]*)\)", re.M)
# A global function: at the beginning of a line.
_GLOBAL = re.compile(r"^function\s+(\w+)\s*\(([^)]*)\)", re.M)
_RETURN = re.compile(r"^---@return\s+(\S+)", re.M)
_DESC = re.compile(r"^---\s+(.+)$")


def state_of(fname):
    """engine/Sim/X.lua -> Sim. Core is for both states."""
    head = fname.split("__")[0]
    if head in ("Sim", "User", "Core", "Unsafe"):
        return head
    base = os.path.splitext(fname)[0]
    return base if base in ("Sim", "User", "Core", "Unsafe") else "-"


def preceding_block(lines, idx):
    """The lines with ---@ right above a function."""
    desc, rets = [], []
    i = idx - 1
    while i >= 0:
        line = lines[i].strip()
        if not line.startswith("---"):
            break
        m = _RETURN.match(line)
        if m:
            rets.insert(0, m.group(1))
        else:
            d = _DESC.match(line)
            # Only the words, without @param and the like.
            if d and not d.group(1).startswith("@"):
                desc.insert(0, d.group(1).strip())
        i -= 1
    return " ".join(desc), ",".join(rets)


def copy_stubs(clone):
    """engine/Sim/CAiBrain.lua -> refs/local/faf_engine_docs/engine/Sim__CAiBrain.lua"""
    root = os.path.join(clone, "engine")
    if not os.path.isdir(root):
        sys.exit("no engine/ folder in %s" % clone)
    stubs = local_refs.for_writing(DOCS)
    shutil.rmtree(stubs, ignore_errors=True)    # a file the clone has lost must not stay
    os.makedirs(stubs)
    for folder, _, names in os.walk(root):
        for name in names:
            if name.endswith(".lua"):
                path = os.path.join(folder, name)
                flat = os.path.relpath(path, root).replace(os.sep, "__")
                shutil.copyfile(path, os.path.join(stubs, flat))


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--from", dest="clone", metavar="DIR",
                    help="a clone of https://github.com/FAForever/fa")
    ap.add_argument("--names", action="store_true",
                    help="write refs/%s, without the descriptions" % TABLE)
    args = ap.parse_args()
    if args.clone:
        copy_stubs(args.clone)
    stubs = local_refs.full(DOCS)
    if not os.path.isdir(stubs):
        sys.exit("no copy of FAF's stubs yet -- run this with --from")
    rows = []
    for fname in sorted(os.listdir(stubs)):
        if not fname.endswith(".lua"):
            continue
        path = os.path.join(stubs, fname)
        text = open(path, encoding="utf-8", errors="replace").read()
        lines = text.split("\n")
        cls = _CLASS.search(text)
        table = "moho." + cls.group(1) if cls else "<global>"
        state = state_of(fname)

        # The place of each line.
        line_at = {}
        pos = 0
        for n, line in enumerate(lines):
            line_at[pos] = n
            pos += len(line) + 1

        rx = _METHOD if cls else _GLOBAL
        for m in rx.finditer(text):
            name, params = m.group(1), m.group(2).strip()
            n = line_at.get(m.start(), 0)
            desc, rets = preceding_block(lines, n)
            rows.append((state, table, name, params, rets or "-",
                         "-" if args.names else desc.replace("\t", " ") or "-",
                         fname))

    seen, uniq = set(), []
    for r in rows:
        if (r[0], r[1], r[2]) in seen:
            continue
        seen.add((r[0], r[1], r[2]))
        uniq.append(r)
    uniq.sort()

    out = local_refs.public(TABLE) if args.names else local_refs.for_writing(TABLE)
    with open(out, "w", encoding="utf-8") as f:
        f.write("# GENERATED by tools/parse_faf_engine_api.py from "
                "engine/ of FAForever/fa. Do not hand-edit.\n")
        f.write("# FAF's OWN engine API stubs -- the third binding reference, "
                "and the only one that\n# knows about FAF's patched engine. "
                "Presence here is NOT evidence vanilla FA has\n# the binding, "
                "nor that retail's signature matches.\n")
        f.write("state\ttable\tname\tparams\treturns\tdescription\tsource\n")
        for r in uniq:
            f.write("\t".join(r) + "\n")

    from collections import Counter
    by_state = Counter(r[0] for r in uniq)
    globals_ = sum(1 for r in uniq if r[1] == "<global>")
    print("wrote %s: %d entries (%d globals, %d methods across %d tables)" % (
        os.path.relpath(out, REPO), len(uniq), globals_, len(uniq) - globals_,
        len({r[1] for r in uniq if r[1] != "<global>"})))
    print("  by state:", dict(by_state))


if __name__ == "__main__":
    main()
