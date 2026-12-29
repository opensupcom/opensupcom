#!/usr/bin/env python3
"""All names that scripts find in the running program, and whose they are, held against
refs/live-surface.tsv.

Counting them is not enough: a function can change from the script's to ours, or back, while
its name stays. So any row that is new, gone or has another owner fails, until the file is
written again on purpose.

A row is (state, kind, name) with its Lua type, its owner (c | lua | other) and a verdict:

    retail-engine        retail's list has it for this state, and it is C, as there
    retail-lua-owned     retail's list has it, and here a script defines it. That may be
                         right, because the game has these scripts, but it is not ours
    shipped-lua          a script's own
    lua-stdlib           Lua's own (pairs, type, ...)
    lua-assigned-native  a function of C that a script has given a name of its own, such as
                         WaitFrames = coroutine.yield
    undocumented-native  C, and not in retail's list. It has to be in
                         tools/binding_ledger.tsv, or this fails
"""
from __future__ import annotations

import argparse
import os
import sys
from collections import defaultdict

REPO = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(REPO, "tools"))

import state_placement_audit as SPA  # noqa: E402

DUMP = os.path.join(REPO, "tools", "live_bindings.tsv")
LEDGER = os.path.join(REPO, "tools", "binding_ledger.tsv")
OUT = os.path.join(REPO, "refs", "live-surface.tsv")

# Lua's own functions, one by one, or `pairs` would look like something of ours.
LUA_STDLIB = {
    "_G", "_LOADED", "_TRACEBACK", "_VERSION", "__pow",
    "assert", "collectgarbage", "coroutine", "debug", "dofile", "error",
    "gcinfo", "getfenv", "getmetatable", "io", "ipairs", "loadfile",
    "loadlib", "loadstring", "math", "newproxy", "next", "os", "pairs",
    "pcall", "print", "rawequal", "rawget", "rawset", "require", "setfenv",
    "setmetatable", "string", "table", "tonumber", "tostring", "type",
    "unpack", "xpcall",
}

# Functions of C that a script gives a name of its own, such as `WaitFrames = coroutine.yield`
# in userInit.lua. One by one, each with its line, or something of ours could hide among them.
LUA_ASSIGNED_NATIVE = {
    "WaitFrames": "/lua/userInit.lua:13 — `WaitFrames = coroutine.yield`",
    "WaitTicks": "/lua/simInit.lua:35 — `WaitTicks = coroutine.yield`",
}


def read_dump(path):
    """[(state, kind, name, type, origin)], and it has to be from a running program."""
    if not os.path.exists(path):
        sys.exit("missing live dump: {}\nRegenerate with: python3 "
                 "tools/state_placement_audit.py --regenerate".format(path))
    header = SPA.read_dump_header(path)
    # One put together afterwards would describe itself.
    if header.get("format") != "osc-live-binding-dump v1":
        sys.exit("{} is not a live binding dump (no provenance banner). "
                 "This list is about a real start; a dump made without "
                 "the game cannot answer who owns the final function, because "
                 "everything in it is a registration.".format(path))
    if header.get("states-built") != "sim,user":
        sys.exit("{} was captured from a boot that built states-built={!r}. "
                 "The contract covers both states; half a capture would "
                 "delete every row of the missing one."
                 .format(path, header.get("states-built")))
    rows = []
    with open(path, encoding="utf-8") as f:
        for line in f:
            if line.startswith("#") or not line.strip():
                continue
            p = line.rstrip("\n").split("\t")
            if len(p) >= 5 and p[0] in ("sim", "user"):
                rows.append(tuple(p[:5]))
    return rows


def ledger_status():
    """{name: status}, from the ledger."""
    out = {}
    if not os.path.exists(LEDGER):
        return out
    with open(LEDGER, encoding="utf-8") as f:
        for line in f:
            if line.startswith("#") or line.startswith("name\t"):
                continue
            p = line.rstrip("\n").split("\t")
            if len(p) >= 5:
                out[p[0]] = p[4]
    return out


def classify(rows, luadoc, ledger):
    """[(state, kind, name, type, owner, verdict, evidence)]. `origin` can end in `-wrapped`:
    some functions are wrapped to log their calls, and then the one inside counts.
    """
    out = []
    for state, kind, name, luatype, raw_origin in rows:
        wrapped = raw_origin.endswith("-wrapped")
        origin = raw_origin[:-len("-wrapped")] if wrapped else raw_origin
        # Methods by their class, `moho:<table>`, so that a method and a function of one name
        # are not mixed up.
        if kind.startswith("moho:"):
            out.append((state, kind, name, luatype, origin,
                        "moho-method",
                        "class method table; state placement is covered by "
                        "state_placement_audit.py"))
            continue

        documented = name in luadoc
        if documented and origin == "c":
            verdict, ev = "retail-engine", "LUADOC: " + "+".join(
                sorted(luadoc[name]))
        elif documented:
            verdict = "retail-lua-owned"
            ev = ("LUADOC: {} — but the live value is not a C function, so "
                  "the shipped Lua answers to this engine name"
                  .format("+".join(sorted(luadoc[name]))))
        elif name in LUA_STDLIB:
            verdict, ev = "lua-stdlib", "Lua 5.0 interpreter global"
        elif name in LUA_ASSIGNED_NATIVE:
            verdict, ev = "lua-assigned-native", LUA_ASSIGNED_NATIVE[name]
        elif origin != "c":
            verdict, ev = "shipped-lua", "defined by the shipped Lua"
        else:
            st = ledger.get(name)
            verdict = "undocumented-native"
            ev = ("binding_ledger: {}".format(st) if st
                  else "NOT IN THE LEDGER — unaccounted native global")
        out.append((state, kind, name, luatype, origin, verdict, ev))
    return sorted(out)


HEADER = """\
# Every function that a running program has, whose it is, and how we know. Made by
# tools/live_surface_contract.py from tools/live_bindings.tsv, a dump of a real start:
#
#     python3 tools/state_placement_audit.py --regenerate   # a new dump
#     python3 tools/live_surface_contract.py --update       # this file
#
# `--check` fails if a row comes, goes or changes its owner. The owner matters most: if ours takes the
# place of one of the game's scripts, no name moves and no other test sees it.
#
# columns:
#   state     sim | user
#   kind      global | moho:<class>
#   name
#   luatype   the Lua type of the value
#   owner     c | lua | other
#   verdict   see the head of tools/live_surface_contract.py
#   evidence  what the verdict rests on
#
state\tkind\tname\tluatype\towner\tverdict\tevidence
"""


def write(path, classified):
    with open(path, "w", encoding="utf-8") as f:
        f.write(HEADER)
        for row in classified:
            f.write("\t".join(row) + "\n")


def read_contract(path):
    if not os.path.exists(path):
        return None
    out = []
    with open(path, encoding="utf-8") as f:
        for line in f:
            if line.startswith("#") or line.startswith("state\t"):
                continue
            p = line.rstrip("\n").split("\t")
            if len(p) == 7:
                out.append(tuple(p))
    return sorted(out)


def summarize(classified):
    per = defaultdict(int)
    for row in classified:
        per[row[5]] += 1
    return dict(sorted(per.items(), key=lambda kv: -kv[1]))


def check(classified, contract_path=OUT):
    contract = read_contract(contract_path)
    if contract is None:
        print("error: {} missing; run --update to create it."
              .format(os.path.relpath(contract_path, REPO)))
        return 2

    # A function that has changed its owner is one change, and not one that is gone and one that
    # is new.
    now = {r[:3]: r[3:] for r in classified}
    was = {r[:3]: r[3:] for r in contract}

    added = sorted(set(now) - set(was))
    removed = sorted(set(was) - set(now))
    changed = sorted(k for k in set(now) & set(was) if now[k] != was[k])

    unaccounted = sorted(
        r[:3] for r in classified
        if r[5] == "undocumented-native" and "NOT IN THE LEDGER" in r[6])

    if not (added or removed or changed or unaccounted):
        print("live-surface contract OK: {} rows unchanged."
              .format(len(classified)))
        print("  " + ", ".join("{}={}".format(k, v)
                               for k, v in summarize(classified).items()))
        return 0

    print("LIVE SURFACE CHANGED — the contract does not describe this boot.")
    for k in added:
        print("  ADDED    {} {} {}  ({})".format(*k, "/".join(now[k])))
    for k in removed:
        print("  REMOVED  {} {} {}  (was {})".format(*k, "/".join(was[k])))
    for k in changed:
        old_owner, new_owner = was[k][1], now[k][1]
        if old_owner != new_owner:
            print("  OWNER    {} {} {}: {} -> {}   <-- who provides this "
                  "changed".format(*k, old_owner, new_owner))
        else:
            print("  CHANGED  {} {} {}: {} -> {}".format(
                *k, "/".join(was[k]), "/".join(now[k])))
    for k in unaccounted:
        print("  UNACCOUNTED NATIVE  {} {} {} — a C global that LUADOC does "
              "not document and the ledger does not classify. Add a "
              "ledger row saying what it is."
              .format(*k))
    print("\nIf the change is intended, regenerate with --update and say why "
          "in the commit.")
    return 1


def main():
    ap = argparse.ArgumentParser(
        description=__doc__,
        formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--dump", default=DUMP)
    # For the test, which changes a copy and never the file itself, because several tests read
    # that.
    ap.add_argument("--contract", default=OUT, metavar="PATH",
                    help="contract file to check against / write (default: "
                         "refs/live-surface.tsv)")
    ap.add_argument("--check", action="store_true",
                    help="gate: fail on any added/removed row or owner change")
    ap.add_argument("--update", action="store_true",
                    help="rewrite the contract from the current live dump")
    args = ap.parse_args()

    luadoc, _methods = SPA.parse_luadoc(SPA.LUADOC)
    classified = classify(read_dump(args.dump), luadoc, ledger_status())

    if args.update:
        write(args.contract, classified)
        print("wrote {} ({} rows)".format(os.path.relpath(args.contract, REPO),
                                          len(classified)))
        print("  " + ", ".join("{}={}".format(k, v)
                               for k, v in summarize(classified).items()))
        return 0
    if args.check:
        return check(classified, args.contract)

    for k, v in summarize(classified).items():
        print("{:22s} {}".format(k, v))
    return 0


if __name__ == "__main__":
    sys.exit(main())
