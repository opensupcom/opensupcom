#!/usr/bin/env python3
r"""Is each of our functions in the Lua state where retail has it, that of the simulation or that
of the interface?

It compares tools/live_bindings.tsv, which the running program has written
(--dump-bindings-live), with refs/luadoc_1.5.3599.tsv, retail's own list:

  WRONG STATE   it is in the other state only
  ABSENT        it is not in its state
  BOTH          it is in both and belongs into one. Some of these are on purpose, because
                a few groups are registered in both

The tables of methods are listed apart: ours are all in both states, and retail's are not.

    python3 tools/state_placement_audit.py               # the differences
    python3 tools/state_placement_audit.py --check       # fails if there are more than before
    python3 tools/state_placement_audit.py --update      # writes the numbers anew
                                                         # (tools/state_placement_baseline.json)
    python3 tools/state_placement_audit.py --dump PATH   # another list

A new list needs a game and a map, because without a match there is no simulation; one
without `states-built=sim,user` is refused. --regenerate does this:

    ./build-rel/opensupcom --dump-bindings-live tools/live_bindings.tsv \
        --init <init.lua> --fa-path <FA dir> --map <scenario>
"""
import argparse
import json
import os
import subprocess
import sys
from collections import defaultdict

REPO_ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
LUADOC = os.path.join(REPO_ROOT, "refs", "luadoc_1.5.3599.tsv")
DEFAULT_DUMP = os.path.join(REPO_ROOT, "tools", "live_bindings.tsv")
BASELINE = os.path.join(REPO_ROOT, "tools", "state_placement_baseline.json")
OPENSUPCOM = os.path.join(REPO_ROOT, "build-rel", "opensupcom")

# -- Reading retail's list --

def parse_luadoc(path):
    """({name: {"Sim", "User"}}, {(class, name): {"Sim", "User"}}). What the list calls Core is
    in both states.
    """
    global_states = defaultdict(set)
    method_states = defaultdict(set)
    if not os.path.exists(path):
        sys.exit("missing LUADOC: {}".format(path))
    with open(path, encoding="utf-8") as f:
        for line in f:
            line = line.rstrip("\n")
            if not line or line.startswith("#"):
                continue
            parts = line.split("\t")
            if len(parts) < 3:
                continue
            state, scoped_class, name = (p.strip() for p in parts[:3])
            if not name or state == "state":
                continue
            scope, _, cls = scoped_class.partition(".")
            # Core is in both states, and so is the one that is called Unsafe.
            if scope == "Core" or state == "Unsafe":
                state = "Both"
            if cls == "<global>":
                global_states[name].add(state)
            else:
                method_states[(cls, name)].add(state)
    return global_states, method_states


def expected_states(state_set):
    """'sim', 'user' or 'both'."""
    s = set()
    for st in state_set:
        if st == "Sim":
            s.add("sim")
        elif st == "User":
            s.add("user")
        elif st == "Both":
            s.add("sim")
            s.add("user")
    if s == {"sim", "user"}:
        return "both"
    if s == {"sim"}:
        return "sim"
    if s == {"user"}:
        return "user"
    return "-"


# -- Reading what the running program has --

def read_dump_header(path):
    """The lines `# key=value` at the beginning. {} if there are none, and then the file is not
    from a running program.
    """
    out = {}
    with open(path, encoding="utf-8") as f:
        for line in f:
            if not line.startswith("#"):
                break
            body = line[1:].strip()
            if body.startswith("osc-live-binding-dump"):
                out["format"] = body
            elif "=" in body:
                k, v = body.split("=", 1)
                out[k.strip()] = v.strip()
    return out


def parse_live_dump(path):
    """({name: states}, the same with only functions of C, {(table, method): states}). Only
    functions of C count as the engine's, because scripts define many names of their own,
    and one of those could hide that ours is missing.
    """
    live_globals = defaultdict(set)
    live_engine_globals = defaultdict(set)
    live_moho_methods = defaultdict(set)
    if not os.path.exists(path):
        sys.exit("missing live dump: {}\nRun: {} --dump-bindings-live {} "
                 "--init <init.lua> --fa-path <FA dir> --map <scenario>"
                 .format(path, os.path.relpath(OPENSUPCOM, REPO_ROOT), path))
    header = read_dump_header(path)
    if header.get("format") != "osc-live-binding-dump v1":
        sys.exit("{} is not a live binding dump.\nMake it with "
                 "--dump-bindings-live, whose first line is "
                 "'# osc-live-binding-dump v1'. --dump-bindings starts no "
                 "game.".format(path))
    if header.get("states-built") != "sim,user":
        sys.exit("{} was produced by a boot that built states-built={!r}.\n"
                 "This audit compares BOTH states against LUADOC, and a boot "
                 "that never built the sim state is missing ~158 sim globals "
                 "for a legitimate reason — reading that as a finding would be "
                 "an error of input, not of the engine. Re-capture with --map."
                 .format(path, header.get("states-built")))
    with open(path, encoding="utf-8") as f:
        for line in f:
            line = line.rstrip("\n")
            if not line or line.startswith("#"):
                continue
            parts = line.split("\t")
            if len(parts) < 4:
                continue
            state, kind, name = parts[0], parts[1], parts[2]
            if state not in ("sim", "user"):
                continue
            origin = parts[4] if len(parts) > 4 else "c"
            if kind == "global":
                live_globals[name].add(state)
                if origin == "c":
                    live_engine_globals[name].add(state)
            elif kind.startswith("moho:"):
                tbl = kind.split(":", 1)[1]
                live_moho_methods[(tbl, name)].add(state)
    return live_globals, live_engine_globals, live_moho_methods


# -- Comparing --

def diff_globals(luadoc_states, live_states):
    """{wrong_state: [(name, expected, found)], absent: [(name, expected)], both_extra: [(name,
    expected, found)]}
    """
    wrong_state = []
    absent = []
    both_extra = []

    for name, ld_states in sorted(luadoc_states.items()):
        exp = expected_states(ld_states)
        live_set = live_states.get(name, set())
        if live_set == {"sim", "user"}:
            live = "both"
        elif live_set == {"sim"}:
            live = "sim"
        elif live_set == {"user"}:
            live = "user"
        else:
            live = "-"

        if live == "-":
            # It is not there at all.
            absent.append((name, exp))
            continue

        if exp == "both":
            # In both according to the list: one is enough here.
            continue

        # In one state only.
        if live == "both":
            both_extra.append((name, exp, "both"))
        elif live == exp:
            pass  # correct
        else:
            wrong_state.append((name, exp, live))

    return {
        "wrong_state": wrong_state,
        "absent": absent,
        "both_extra": both_extra,
    }


def moho_table_states(live_moho_methods):
    """{table: states}."""
    tables = defaultdict(set)
    for (tbl, _meth), states in live_moho_methods.items():
        tables[tbl] |= states
    return tables


def assess_moho_both_states(live_moho_methods):
    """(text, tables in both states, tables in one). Ours are made in both, unlike in retail."""
    tables = moho_table_states(live_moho_methods)
    in_both = sorted(t for t, s in tables.items() if s == {"sim", "user"})
    in_one = sorted((t, s) for t, s in tables.items()
                    if s != {"sim", "user"})
    return in_both, in_one


# -- The report --

def print_report(diff, in_both_moho, in_one_moho, luadoc_states,
                 live_states, live_all):
    # functions
    ws = diff["wrong_state"]
    ab = diff["absent"]
    be = diff["both_extra"]

    print("=" * 72)
    print("State-Placement Audit (live surface vs LUADOC)")
    print("=" * 72)
    print()
    print("GLOBALS")
    print("-" * 72)
    print("  wrong_state : {:>3}  (global LUADOC puts in X, live has in Y only)".format(len(ws)))
    print("  absent      : {:>3}  (LUADOC says state X, not live in X at all)".format(len(ab)))
    print("  both_extra  : {:>3}  (LUADOC says one state, live has both)".format(len(be)))
    print()

    if ws:
        print("WRONG STATE ({}):".format(len(ws)))
        for name, exp, live in ws:
            print("  {:<40} expected={:<5} live={}".format(name, exp, live))
        print()

    if ab:
        print("ABSENT FROM ASSIGNED STATE ({}):".format(len(ab)))
        for name, exp in ab:
            print("  {:<40} expected={}".format(name, exp))
        print()

    # Names that the list gives to the engine and that a script defines. That may be right,
    # because the game has these scripts, but it is not the engine that has them.
    supplied_by_lua = sorted(
        (name, exp, "+".join(sorted(live_all.get(name, ()))))
        for name, exp in ab if live_all.get(name))
    if supplied_by_lua:
        print("DOCUMENTED AS ENGINE, SUPPLIED BY SHIPPED LUA ({}):"
              .format(len(supplied_by_lua)))
        for name, exp, where in supplied_by_lua:
            print("  {:<40} expected={:<5} lua-defined in={}"
                  .format(name, exp, where))
        print()

    # methods
    print("-" * 72)
    print("MOHO METHOD TABLES")
    print("-" * 72)
    print("  tables in both states : {}".format(len(in_both_moho)))
    print("  tables in one state   : {}".format(len(in_one_moho)))
    if in_one_moho:
        print("  tables in one state only:")
        for tbl, s in in_one_moho:
            print("    {} -> {}".format(tbl, s))
    print()
    print("register_moho_bindings is called for BOTH states "
          "(SimLoader::boot_sim in sim_loader.cpp and main() in main.cpp).")
    print("Every moho class method table exists in both states. Retail does NOT")
    print("do this. In ours a script can reach a class whose objects are in the other state.")


# -- The baseline --

def counts_for_baseline(diff, dump_path):
    return {
        "wrong_state_globals": len(diff["wrong_state"]),
        "both_extra_globals": len(diff["both_extra"]),
        "absent_globals": len(diff["absent"]),
        "drifted_globals": len(dump_drift(dump_path)),
    }


def dump_drift(dump_path):
    """Functions that the source registers and the list from the running program does not have.
    That happens when the list is old or from a run that ended too early. The number must
    not grow.
    """
    dump_names = set()
    if os.path.exists(dump_path):
        with open(dump_path, encoding="utf-8") as f:
            for line in f:
                if line.startswith("#"):
                    continue
                p = line.rstrip("\n").split("\t")
                if len(p) >= 3 and p[1] == "global":
                    dump_names.add(p[2])
    ledger = os.path.join(REPO_ROOT, "tools", "binding_ledger.tsv")
    source_names = set()
    if os.path.exists(ledger):
        with open(ledger, encoding="utf-8") as f:
            for line in f:
                if line.startswith("#") or line.startswith("name\t"):
                    continue
                p = line.rstrip("\n").split("\t")
                if len(p) >= 5 and p[3] == "<global>" and p[4] in (
                        "present", "stubbed", "invented"):
                    source_names.add(p[0])
    return sorted(source_names - dump_names)


def run_check(diff, dump_path):
    if not os.path.exists(BASELINE):
        print("error: baseline {} missing; run --update to create it."
              .format(BASELINE))
        return 2
    baseline = json.load(open(BASELINE, encoding="utf-8"))
    current = counts_for_baseline(diff, dump_path)
    regressed = []
    for key in ("wrong_state_globals", "both_extra_globals", "drifted_globals"):
        if current[key] > baseline.get(key, 0):
            regressed.append((key, baseline.get(key, 0), current[key]))
    if regressed:
        print("STATE-PLACEMENT AUDIT REGRESSED (grew vs baseline):")
        for key, old, new in regressed:
            print("  {}: {} -> {}".format(key, old, new))
        if any(k == "drifted_globals" for k, _, _ in regressed):
            print("\n  drifted_globals grew. The dump is a live boot, so this "
                  "is almost certainly a\n  CAPTURE problem rather than a "
                  "code one: a stale checked-in TSV, or a boot\n  that did not "
                  "get far enough to register these. Re-capture before "
                  "reading\n  them as findings:")
            for n in dump_drift(dump_path):
                print("    {}".format(n))
        return 1
    print("state-placement audit OK (wrong_state/both did not grow vs baseline).")
    print("  " + ", ".join("{}={}".format(k, current[k]) for k in current))
    return 0


def run_update(diff, dump_path):
    current = counts_for_baseline(diff, dump_path)
    with open(BASELINE, "w", encoding="utf-8") as f:
        json.dump(current, f, indent=2, sort_keys=True)
        f.write("\n")
    print("wrote baseline: {}".format(os.path.relpath(BASELINE, REPO_ROOT)))
    print("  " + ", ".join("{}={}".format(k, current[k]) for k in current))


# -- The program --

def main():
    ap = argparse.ArgumentParser(
        description=__doc__,
        formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--dump", default=DEFAULT_DUMP,
                    help="path to the live binding dump")
    ap.add_argument("--check", action="store_true",
                    help="gate: exit 1 if wrong_state/both grew vs baseline")
    ap.add_argument("--update", action="store_true",
                    help="rewrite the baseline with today's counts")
    ap.add_argument("--regenerate", action="store_true",
                    help="re-capture the live dump by BOOTING the engine "
                         "(needs a game install; see --init/--fa-path/--map)")
    # To make the list the game has to run.
    ap.add_argument("--init", default=os.environ.get(
        "OSC_INIT", "OSC_INIT-is-not-set"))
    ap.add_argument("--fa-path", default=os.environ.get(
        "OSC_FA_PATH",
        "OSC_FA_PATH-is-not-set"))
    ap.add_argument("--map", default=os.environ.get(
        "OSC_MAP", "/maps/SCMP_009/SCMP_009_scenario.lua"))
    args = ap.parse_args()

    dump_path = args.dump

    if args.regenerate:
        if not os.path.exists(OPENSUPCOM):
            sys.exit("opensupcom binary not found: {}".format(OPENSUPCOM))
        for p in (args.init, args.fa_path):
            if not os.path.exists(p):
                sys.exit("cannot capture a live dump: {} does not exist.\n"
                         "A live dump is a real boot, so it needs the game "
                         "install. Pass --init/--fa-path/--map or set "
                         "OSC_INIT/OSC_FA_PATH/OSC_MAP.".format(p))
        # With a map, or there is no simulation.
        print("Re-capturing live dump by booting the engine...", file=sys.stderr)
        subprocess.run([OPENSUPCOM, "--dump-bindings-live", dump_path,
                        "--init", args.init, "--fa-path", args.fa_path,
                        "--map", args.map],
                       stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL,
                       check=True)

    luadoc_states, _method_states = parse_luadoc(LUADOC)
    live_globals, live_engine, live_moho = parse_live_dump(dump_path)

    # Only the engine's own functions count.
    diff = diff_globals(luadoc_states, live_engine)
    in_both_moho, in_one_moho = assess_moho_both_states(live_moho)

    if args.check:
        return run_check(diff, dump_path)
    if args.update:
        run_update(diff, dump_path)
        return 0

    print_report(diff, in_both_moho, in_one_moho, luadoc_states,
                 live_engine, live_globals)
    return 0


if __name__ == "__main__":
    sys.exit(main())
