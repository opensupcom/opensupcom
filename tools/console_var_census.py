#!/usr/bin/env python3
"""Every name that the game's scripts set in the console is one that our engine knows.

It finds each call of ConExecute and ConExecuteSave in the archives of both games and looks
for its name in our two tables, console_verbs() in src/ui/console_command.cpp and
src/ui/console_var_table.inc. One that is in neither is a fault, unless the original program
and FAF's do not know it either: since 3841 some of FAF's scripts also serve another engine.

Finding nothing would look like finding no fault, so there are three lowest numbers:

  * `--min-entries`   scripts that were read (3000)
  * `--min-sites`     calls (150)
  * `--min-names`     different names (50)

Some names are put together: gamemain.lua goes through a table rangePrefs, and
multifunction.lua uses info.Pref. These are found in the tables of the same file. Where a
person or the simulation gives the name there is none to check, and that is counted.

    python3 tools/console_var_census.py                      # the list
    python3 tools/console_var_census.py --check              # exit 1 for a fault
    python3 tools/console_var_census.py --check --registry   # also against retail's own
                                                             # list, if pefile is there
"""
import argparse
import collections
import os
import pathlib
import re
import sys
import zipfile

VAN = ("lua.scd", "units.scd", "projectiles.scd", "effects.scd", "env.scd",
       "schook.scd", "mods.scd", "textures.scd", "mohodata.scd")
FAF = ("lua.nx2", "units.nx2", "projectiles.nx2", "effects.nx2", "env.nx2",
       "schook.nx2", "mods.nx2", "textures.nx2")

CALL = re.compile(rb'ConExecute(?:Save)?\s*\(')
STRLIT = re.compile(rb"""(['"])((?:\\.|(?!\1).)*)\1""", re.S)
PREF = re.compile(rb"""Pref\s*=\s*['"]([A-Za-z_][A-Za-z0-9_]*)['"]""")
# A table of names, which gamemain.lua goes through with ConExecute.
PREFTBL = re.compile(rb'[A-Za-z_][A-Za-z0-9_]*Prefs\s*=\s*\{([^}]*)\}', re.S)
PREFKEY = re.compile(rb'([A-Za-z_][A-Za-z0-9_]*)\s*=')
# A function around the text.
WRAP = re.compile(rb'[A-Za-z_][A-Za-z0-9_.:]*\s*\(')
TOK = re.compile(r'^[A-Za-z_][A-Za-z0-9_]*')

ROOT = pathlib.Path(__file__).resolve().parent.parent


def corpora():
    out = []
    fa = os.environ.get("OSC_FA_PATH")
    faf = os.environ.get("OSC_FAF_PATH")
    if fa:
        out.append(("vanilla", pathlib.Path(fa) / "gamedata", VAN))
    if faf:
        out.append(("faf", pathlib.Path(faf) / "gamedata", FAF))
    return out


def balanced_arg(data, i):
    """`i` is behind the '('. Returns the argument, with its quotes counted."""
    depth, j, n = 1, i, len(data)
    while j < n and depth > 0:
        c = data[j:j + 1]
        if c in (b'"', b"'"):
            q, j = c, j + 1
            while j < n:
                if data[j:j + 1] == b'\\':
                    j += 2
                    continue
                if data[j:j + 1] == q:
                    j += 1
                    break
                j += 1
            continue
        if c == b'(':
            depth += 1
        elif c == b')':
            depth -= 1
        j += 1
    return data[i:j - 1] if depth == 0 else None


def scan_corpus():
    entries = sites = 0
    names = collections.defaultdict(list)     # name -> [ "corpus:file:line" ]
    dynamic = []                              # unresolved sites
    for label, base, arcs in corpora():
        for a in arcs:
            ap = base / a
            if not ap.exists():
                continue
            with zipfile.ZipFile(ap) as z:
                for entry in sorted(z.namelist()):
                    if not entry.endswith(".lua"):
                        continue
                    entries += 1
                    data = z.read(entry)
                    if b"ConExecute" not in data:
                        continue
                    prefs = [m.group(1).decode("latin-1")
                             for m in PREF.finditer(data)]
                    for tbl in PREFTBL.finditer(data):
                        prefs += [k.group(1).decode("latin-1")
                                  for k in PREFKEY.finditer(tbl.group(1))]
                    prefs = sorted(set(prefs))
                    for m in CALL.finditer(data):
                        sites += 1
                        line = data.count(b"\n", 0, m.start()) + 1
                        where = "%s:%s:%d" % (label, entry, line)
                        arg = balanced_arg(data, m.end())
                        tok = None
                        if arg is not None:
                            a = arg.lstrip()
                            w = WRAP.match(a)      # string.format("...", ...)
                            if w:
                                a = a[w.end():].lstrip()
                            # Only a text at the beginning is the name. In `i..' true'` it is
                            # the value.
                            if a[:1] in (b'"', b"'"):
                                lit = STRLIT.match(a)
                                if lit:
                                    t = TOK.match(
                                        lit.group(2).decode("latin-1").strip())
                                    tok = t.group(0) if t else None
                        if tok:
                            names[tok].append(where)
                            continue
                        # A name put together: it is one of the file's own Prefs.
                        if prefs:
                            for p in prefs:
                                names[p].append(where + " [via Pref=]")
                        else:
                            dynamic.append(where)
    return entries, sites, names, dynamic


def our_tables():
    cpp = (ROOT / "src/ui/console_command.cpp").read_text(errors="replace", encoding="utf-8")
    verbs = set(re.findall(r'\{"([A-Za-z_][A-Za-z0-9_]*)",\s*R::', cpp))
    # Both tables, because console_var.cpp has both: the one that is made from retail's program,
    # and the one for what FAF adds.
    cvars = set()
    tables = ["src/ui/console_var_table.inc", "src/ui/console_var_table_faf.inc"]
    for rel in tables:
        path = ROOT / rel
        if not path.exists():
            # It says so, or its names would seem unknown.
            print("WARNING: %s is missing -- its names will read as UNHEARD"
                  % rel)
            continue
        inc = path.read_text(errors="replace", encoding="utf-8")
        cvars |= set(re.findall(r'OSC_CVAR\("([A-Za-z_][A-Za-z0-9_]*)"', inc))
    return verbs, cvars


def unknown_to_the_programs(names):
    """Those that stand neither in the original program nor in FAF's; none if one is not there."""
    paths = [pathlib.Path(os.environ.get("OSC_FA_PATH", "")) / "bin" / "SupremeCommander.exe",
             pathlib.Path(os.environ.get("OSC_FAF_PATH", "")) / "bin" / "ForgedAlliance.exe"]
    if not all(p.is_file() for p in paths):
        return []
    programs = [p.read_bytes().lower() for p in paths]
    return [n for n in names if not any(n.lower().encode() in p for p in programs)]


def retail_registry():
    """Retail's own list, if pefile is there."""
    try:
        sys.path.insert(0, str(ROOT / "tools"))
        import dump_console_registry as dcr  # noqa: F401
        import pe_probe  # noqa: F401
    except BaseException as exc:      # pe_probe SystemExits without capstone
        return None, "not available (%s)" % exc
    try:
        bins = dcr.binaries()
        if not bins:
            return None, "no retail binaries on this machine"
        names = {}
        for k, p in bins:
            for r in dcr.scan(k, p)["records"]:
                names.setdefault(r["name"].lower(), r["type"])
        return names, "%d entries over %d binaries" % (len(names), len(bins))
    except BaseException as exc:                            # pragma: no cover
        return None, "scan refused: %s" % exc


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--check", action="store_true",
                    help="exit non-zero on an unresolved name or a floor miss")
    ap.add_argument("--registry", action="store_true",
                    help="also resolve every name against the retail binaries")
    ap.add_argument("--min-entries", type=int, default=3000)
    ap.add_argument("--min-sites", type=int, default=150)
    ap.add_argument("--min-names", type=int, default=50)
    args = ap.parse_args(argv)

    # The least numbers above are those of both games together.
    missing = [name for name, folder, _ in corpora() if not any(folder.glob("lua.*"))]
    if len(corpora()) < 2 or missing:
        print("SKIP: this counts the scripts of both games, and OSC_FA_PATH or OSC_FAF_PATH is "
              "not set or has none (`set -a; . ./.opensupcom.env; set +a`)")
        return 77

    entries, sites, names, dynamic = scan_corpus()
    verbs, cvars = our_tables()
    low_verbs = {v.lower() for v in verbs}
    low_cvars = {v.lower() for v in cvars}

    resolved_verb, resolved_var, unresolved = [], [], []
    for n in sorted(names, key=str.lower):
        if n.lower() in low_verbs:
            resolved_verb.append(n)
        elif n.lower() in low_cvars:
            resolved_var.append(n)
        else:
            unresolved.append(n)

    ci = {n.lower() for n in names}
    print("== corpus: %d .lua entries scanned, %d ConExecute call sites, "
          "%d distinct spellings = %d names case-insensitively"
          % (entries, sites, len(names), len(ci)))
    if len(ci) != len(names):
        # Without case, because the scripts write one name in two ways.
        seen = {}
        for n in names:
            seen.setdefault(n.lower(), []).append(n)
        for k, v in sorted(seen.items()):
            if len(v) > 1:
                print("   two spellings of one name: %s" % " / ".join(sorted(v)))
    print("== engine: %d console commands, %d console variables"
          % (len(verbs), len(cvars)))
    print("== resolved %d of %d names: %d commands + %d variables"
          % (len(resolved_verb) + len(resolved_var), len(names),
             len(resolved_verb), len(resolved_var)))
    if dynamic:
        print("== %d call site(s) whose name could not be resolved statically:"
              % len(dynamic))
        for d in dynamic[:10]:
            print("     %s" % d)
    elsewhere = unknown_to_the_programs(unresolved)
    unresolved = [n for n in unresolved if n not in elsewhere]
    for n in elsewhere:
        print("   ELSEWHERE  %-36s %s, and neither program has it" % (n, names[n][0]))
    for n in unresolved:
        print("   UNHEARD  %-38s %s" % (n, names[n][0]))

    failures = []
    if entries < args.min_entries:
        failures.append("only %d .lua entries scanned (floor %d) -- a corpus "
                        "this small cannot support any verdict"
                        % (entries, args.min_entries))
    if sites < args.min_sites:
        failures.append("only %d ConExecute call sites (floor %d)"
                        % (sites, args.min_sites))
    if len(names) < args.min_names:
        failures.append("only %d distinct names (floor %d)"
                        % (len(names), args.min_names))
    if unresolved:
        failures.append("%d of %d names reach neither table: %s"
                        % (len(unresolved), len(names), ", ".join(unresolved)))

    if args.registry:
        reg, why = retail_registry()
        if reg is None:
            print("== retail registry: SKIPPED -- %s" % why)
        else:
            print("== retail registry: %s" % why)
            missing = [n for n in names if n.lower() not in reg and n not in elsewhere]
            for n in sorted(missing, key=str.lower):
                print("   NOT-IN-RETAIL %-34s %s" % (n, names[n][0]))
            print("   %d of %d shipped-Lua names are registered by retail"
                  % (len(names) - len(missing), len(names)))
            # `dbg` is known; any other one is new.
            unexpected = [n for n in missing if n.lower() != "dbg"]
            if unexpected:
                failures.append("names the shipped Lua sets that RETAIL does "
                                "not register either, beyond the known `dbg`: "
                                "%s" % ", ".join(sorted(unexpected)))

    if failures:
        for f in failures:
            print("FAIL: %s" % f)
        return 1 if args.check else 0
    print("PASS: every one of the %d names the shipped Lua ConExecutes "
          "resolves to a console command or a console variable" % (len(names) - len(elsewhere)))
    return 0


if __name__ == "__main__":
    sys.exit(main())
