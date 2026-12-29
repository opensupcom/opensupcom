#!/usr/bin/env python3
"""All functions and methods that scripts can call, ours and those of the original.

It puts together

  refs/retail_bindings.txt     from retail's program: name, class, signature
  refs/luadoc_1.5.3599.tsv     retail's own list (LUADOC in its console), which also
                               says in which of the two Lua states each one is
  refs/faf_engine_api.tsv      FAF's own list, apart from the others, because FAF has
                               more than retail
  our source                   what we register, and where

and writes one row for each class and name:

  name          as scripts call it
  luadoc_state  Sim | User | Unsafe | -        (- if it is not in retail's list)
  luadoc_scope  Sim | User | Core | -          (Core is in both)
  class         retail's class, or <global>
  our_status    see below
  our_where     our table, or <global>
  our_states    sim | user | both | -          by the function that registers it
  lua_calls     how often the game's scripts call that name
  lua_top_file  the script that calls it most
  signature     from refs/retail_bindings.txt; "-" in the public tree

The status:

  present       all right
  in_family     on a base class
  stdlib        Lua's own
  stubbed       ours does nothing
  misplaced     on another class
  missing       retail has it and we do not
  faf           FAF has it and retail does not
  osc           ours on purpose, such as the match in the local network
  shadowed      the game's scripts define it themselves, so ours is not reached that way.
                That does not prove that nobody needs it: another class of the same
                table may not define it, or a script calls moho.<class>.<name> itself
  invented      nobody calls it and nobody has it, as far as is known. Retail's lists are
                not complete, so have a look before you delete one

    python3 tools/binding_ledger.py                    # write it, with a summary
    python3 tools/binding_ledger.py --summary          # only the summary
    python3 tools/binding_ledger.py --query missing --state Sim --called
    python3 tools/binding_ledger.py --query invented
    python3 tools/binding_ledger.py --check            # fails if it got worse
    python3 tools/binding_ledger.py --update-baseline  # the numbers as they are now

--check needs no game. It fails if missing, misplaced, stubbed, shadowed or invented has grown,
over all or for one state and class. It does not see that a function was registered in the
wrong state; tools/state_placement_audit.py does.

It also fails if one of our classes has a method that neither retail's class nor FAF's has,
nor one of their bases, unless tools/invented_triage.tsv has a row with the reason. The
status above does not tell, because it goes by the name alone.

lua_calls is a search in the text. It counts comments, counts a file twice that is in two
archives, and does not know the class: Unit.GetVelocity shows 23, all of them calls for
projectiles. It says what to look at first and proves nothing.
"""
import argparse
import glob
import json
import os
import re
import sys
import zipfile
from collections import defaultdict, Counter

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import local_refs  # noqa: E402
from audit_binding_placement import (  # noqa: E402
    RETAIL_CLASS_TO_TABLE, ancestors_of, parse_method_tables,
    parse_retail_bindings, _strip_comments,
)

REPO_ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
LUADOC = os.path.join(REPO_ROOT, "refs", "luadoc_1.5.3599.tsv")
# Not the full table of refs/local/: the ledger is in git, and its last column would have the
# game's help texts.
RETAIL = local_refs.public("retail_bindings.txt")
LEDGER_OUT = os.path.join(REPO_ROOT, "tools", "binding_ledger.tsv")
BASELINE_OUT = os.path.join(REPO_ROOT, "tools", "binding_ledger_baseline.json")
DEFAULT_FA = os.environ.get("OSC_FA_PATH", "OSC_FA_PATH-is-not-set")
# FAF, whose scripts are the ones that run.
DEFAULT_FAF = os.environ.get("OSC_FAF_PATH", "OSC_FAF_PATH-is-not-set")

GLOBAL_SRC = [
    os.path.join(REPO_ROOT, "src", "lua", "moho_bindings.cpp"),
    os.path.join(REPO_ROOT, "src", "lua", "sim_bindings.cpp"),
    os.path.join(REPO_ROOT, "src", "lua", "blueprint_bindings.cpp"),
    os.path.join(REPO_ROOT, "src", "lua", "engine_bindings.cpp"),
    os.path.join(REPO_ROOT, "src", "main.cpp"),
] + sorted(glob.glob(os.path.join(REPO_ROOT, "src", "lua", "bindings", "*.cpp")))
# All files of that folder, because the tables are spread over them.
METHOD_SRC = [os.path.join(REPO_ROOT, "src", "lua", "moho_bindings.cpp")] + sorted(
    glob.glob(os.path.join(REPO_ROOT, "src", "lua", "bindings", "*.cpp")))

# In which of the two Lua states a function that registers is called. The tables of methods are
# made in both, unlike in retail.
FN_STATE = {
    "register_sim_bindings": "sim",
    "register_ui_bindings": "user",
    "register_lan_ui_bindings": "user",
    "register_economy_bindings": "user",
    "register_faf_extensions": "both",
    "register_front_end_fallback_bindings": "user",
    "register_core_bindings": "both",
    "register_init_bindings": "both",
    "register_blueprint_bindings": "both",
    "register_blueprint_store_bindings": "both",
    "register_moho_bindings": "both",
    "main": "user",
    "load_global_init": "user",
}
METHOD_TABLE_STATES = "both"  # see the NOTE above

# Classes that only the other list has.
EXTRA_CLASS_TO_TABLE = {
    "CMauiGroup": "ui_group_methods",
    "Shield": "shield_methods",
    "CEconomyEvent": None,           # port: empty_methods
    "CDecalHandle": "decal_handle_methods",
    "CStorageManipulator": None,     # port: empty_methods
    "CFootPlantManipulator": None,   # port: empty_methods
}

STATUSES = ("present", "stubbed", "in_family", "misplaced", "missing",
            "faf", "shadowed", "osc", "invented", "stdlib")

# Functions of ours that no list has, on purpose, such as those for a match in the local
# network.
OSC_INTENTIONAL = {
    # A match in the local network; retail has its own service for that.
    "LanHost": "LAN multiplayer",
    "LanJoin": "LAN multiplayer",
    "LanNetStatus": "LAN multiplayer",
}

# These must not grow: each is something that is missing or wrong. A function that does nothing
# is not one that is there. What FAF has beyond retail and what is our own may grow.
RATCHET_STATUSES = ("missing", "misplaced", "stubbed", "shadowed", "invented")

# The library of Lua has a `print` of its own.
LUA_STDLIB = {"print"}


def class_to_table(cls):
    if cls in EXTRA_CLASS_TO_TABLE:
        return EXTRA_CLASS_TO_TABLE[cls]
    return RETAIL_CLASS_TO_TABLE.get(cls)


# -- Reading retail's list --

def parse_luadoc(path):
    """{(scope, class, name): (state, description)}. With the scope, because 14 functions are
    in both states.
    """
    out = {}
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
            desc = parts[3].strip() if len(parts) > 3 else ""
            if not name or state == "state":
                continue
            scope, _, cls = scoped_class.partition(".")
            out[(scope, cls or "<global>", name)] = (state, desc)
    return out


# -- Reading what we register --

_FN_DEF = re.compile(r"^[A-Za-z_][\w\s:<>,*&\[\]]*?([A-Za-z_]\w*)\s*\(")
_REG = re.compile(r'register_function\(\s*"([^"]+)"\s*,\s*([A-Za-z0-9_]*)')
_STUB_HELPER = re.compile(
    r'\b(set_stub|set_bool_fn|set_nil_fn|set_num_fn|set_table_fn)'
    r'\(\s*"([^"]+)"')


def parse_globals_with_state(paths):
    """(all names, those that do nothing, {name: states}, {name: files})."""
    names, stubs = set(), set()
    states = defaultdict(set)
    where = defaultdict(set)
    for path in paths:
        if not os.path.exists(path):
            continue
        base = os.path.basename(path)
        src = _strip_comments(open(path, encoding="utf-8").read())
        current_fn = None
        for line in src.split("\n"):
            if line and line[0] not in " \t}":
                m = _FN_DEF.match(line)
                if m and not line.rstrip().endswith(";"):
                    current_fn = m.group(1)
            elif line.startswith("}"):
                current_fn = None
            state = FN_STATE.get(current_fn, "?")
            for m in _REG.finditer(line):
                name, fn = m.group(1), m.group(2)
                names.add(name)
                states[name].add(state)
                where[name].add(base)
                if "noop" in fn.lower():
                    stubs.add(name)
            for m in _STUB_HELPER.finditer(line):
                name = m.group(2)
                names.add(name)
                stubs.add(name)
                states[name].add(state)
                where[name].add(base)
    return names, stubs, states, where


def merge_states(state_set):
    """One word for several states."""
    s = set(state_set)
    s.discard("?")
    if not s:
        return "?" if state_set else "-"
    if "both" in s or s == {"sim", "user"}:
        return "both"
    return next(iter(s))


# -- How often the scripts call it --

_CALL = re.compile(rb"([:.])?\s*\b([A-Za-z_]\w*)\s*\(")


def count_lua_calls(fa_path):
    """Of every .lua in retail's archives: ({name: calls}, {method: calls}, {name: the file
    with the most}, number of files).
    """
    gcalls, mcalls = Counter(), Counter()
    per_file = defaultdict(Counter)
    defines = defaultdict(set)
    scanned = 0
    gamedata = os.path.join(fa_path, "gamedata")
    if not os.path.isdir(gamedata):
        return gcalls, mcalls, {}, 0, defines
    for scd in sorted(os.listdir(gamedata)):
        if not scd.endswith(".scd"):
            continue
        full = os.path.join(gamedata, scd)
        try:
            zf = zipfile.ZipFile(full)
        except (zipfile.BadZipFile, OSError):
            continue
        with zf:
            for info in zf.infolist():
                if not info.filename.lower().endswith(".lua"):
                    continue
                try:
                    data = zf.read(info)
                except (zipfile.BadZipFile, OSError, RuntimeError):
                    continue
                scanned += 1
                label = "{}:{}".format(scd, info.filename)
                for m in _CALL.finditer(data):
                    prefix, name = m.group(1), m.group(2).decode("ascii", "replace")
                    if prefix:
                        mcalls[name] += 1
                    else:
                        gcalls[name] += 1
                    per_file[name][label] += 1
                for m in _DEF_GLOBAL.finditer(data):
                    n = (m.group(1) or m.group(2)).decode("ascii", "replace")
                    defines[n].add("lua_global")
                for m in _DEF_METHOD.finditer(data):
                    n = (m.group(1) or m.group(2)).decode("ascii", "replace")
                    defines[n].add("lua_method")
    top = {n: c.most_common(1)[0][0] for n, c in per_file.items() if c}
    return gcalls, mcalls, top, scanned, defines


# -- FAF's scripts --
# FAF has scripts of its own, and functions that retail does not know. It counts what they call
# and also what they define: a name that is only called has to come from the engine, and one
# that they define themselves must not.
FAF_ARCHIVES = (".nx2", ".nmd", ".faf", ".scd")

# A global function, at the beginning of a line.
_DEF_GLOBAL = re.compile(rb"^[ \t]*(?:function[ \t]+([A-Za-z_]\w*)[ \t]*\(|"
                         rb"([A-Za-z_]\w*)[ \t]*=[ \t]*function[ \t]*\()", re.M)
# A method: function C:M( or function C.M(, or M = function(self within a class.
_DEF_METHOD = re.compile(rb"^[ \t]*function[ \t]+[A-Za-z_]\w*[:.]([A-Za-z_]\w*)"
                         rb"[ \t]*\(|^[ \t]+([A-Za-z_]\w*)[ \t]*=[ \t]*"
                         rb"function[ \t]*\([ \t]*self\b", re.M)


LUA_SURFACE = os.path.join(REPO_ROOT, "refs", "lua_surface.tsv")

# FAF's own list of what its engine has, made by tools/parse_faf_engine_api.py. Kept apart,
# because it says nothing of retail.
FAF_API = os.path.join(REPO_ROOT, "refs", "faf_engine_api.tsv")


def load_faf_api(path=FAF_API):
    """(global names, {table: names}, {(table or '', name): signature}). The tables have the
    same names as ours.
    """
    globals_, methods, sigs = set(), defaultdict(set), {}
    if not os.path.exists(path):
        return globals_, methods, sigs
    with open(path, encoding="utf-8") as f:
        for line in f:
            if line.startswith("#"):
                continue
            p = line.rstrip("\n").split("\t")
            if len(p) < 6 or p[0] == "state":
                continue
            _state, table, name, params, rets, desc = p[:6]
            sig = "(%s)%s" % (params, "" if rets == "-" else " -> " + rets)
            if table == "<global>":
                globals_.add(name)
                sigs[("", name)] = sig
            else:
                tbl = table.replace("moho.", "")
                methods[tbl].add(name)
                sigs[(tbl, name)] = sig
    return globals_, methods, sigs


def write_lua_surface(gcalls, mcalls, fgcalls, fmcalls, defines, top_file,
                      scanned):
    """What the scripts of both games call and define, written to refs/, so that --check needs
    no game. One line for each name.
    """
    names = (set(gcalls) | set(mcalls) | set(fgcalls) | set(fmcalls)
             | set(defines))
    with open(LUA_SURFACE, "w", encoding="utf-8") as f:
        f.write("# GENERATED by tools/binding_ledger.py --rescan. "
                "Do not hand-edit.\n")
        f.write("# What the shipped Lua CALLS and DEFINES, in both corpora:\n"
                "#   retail = the .scd archives of the retail FA install\n"
                "#   faf    = the .nx2/.nmd/.faf archives of the FAForever\n"
                "#            install, which is the Lua init_faf.lua boots\n"
                "# lua_defines is the load-bearing column: a name the Lua\n"
                "# defines for itself must NOT be reimplemented in C++.\n")
        f.write("# %d lua files scanned\n" % scanned)
        f.write("name\tretail_global\tretail_method\tfaf_global\tfaf_method"
                "\tlua_defines\tlua_top_file\n")
        for n in sorted(names):
            f.write("%s\t%d\t%d\t%d\t%d\t%s\t%s\n" % (
                n, gcalls.get(n, 0), mcalls.get(n, 0), fgcalls.get(n, 0),
                fmcalls.get(n, 0), ",".join(sorted(defines.get(n, ()))) or "-",
                top_file.get(n, "-")))


def load_lua_surface(path=LUA_SURFACE):
    """(calls and calls of methods of both games, what is defined, the file with the most,
    number of files).
    """
    g, m, fg, fm = Counter(), Counter(), Counter(), Counter()
    defines, top = defaultdict(set), {}
    scanned = 0
    if not os.path.exists(path):
        return g, m, fg, fm, defines, top, 0
    with open(path, encoding="utf-8") as f:
        for line in f:
            if line.startswith("#"):
                if "lua files scanned" in line:
                    scanned = int(line.split()[1])
                continue
            p = line.rstrip("\n").split("\t")
            if len(p) < 7 or p[0] == "name":
                continue
            n = p[0]
            g[n], m[n], fg[n], fm[n] = int(p[1]), int(p[2]), int(p[3]), int(p[4])
            if p[5] != "-":
                defines[n] = set(p[5].split(","))
            top[n] = p[6]
    return g, m, fg, fm, defines, top, scanned


def count_faf_lua(faf_path):
    """(calls, calls of methods, what is defined, number of files). Empty without FAF."""
    gcalls, mcalls = Counter(), Counter()
    defines = defaultdict(set)
    scanned = 0
    gamedata = os.path.join(faf_path, "gamedata")
    if not os.path.isdir(gamedata):
        return gcalls, mcalls, defines, 0
    for arc in sorted(os.listdir(gamedata)):
        if not arc.endswith(FAF_ARCHIVES):
            continue
        try:
            zf = zipfile.ZipFile(os.path.join(gamedata, arc))
        except (zipfile.BadZipFile, OSError):
            continue
        with zf:
            for info in zf.infolist():
                if not info.filename.lower().endswith(".lua"):
                    continue
                try:
                    data = zf.read(info)
                except (zipfile.BadZipFile, OSError, RuntimeError):
                    continue
                scanned += 1
                for m in _CALL.finditer(data):
                    name = m.group(2).decode("ascii", "replace")
                    if m.group(1):
                        mcalls[name] += 1
                    else:
                        gcalls[name] += 1
                for m in _DEF_GLOBAL.finditer(data):
                    n = (m.group(1) or m.group(2)).decode("ascii", "replace")
                    defines[n].add("lua_global")
                for m in _DEF_METHOD.finditer(data):
                    n = (m.group(1) or m.group(2)).decode("ascii", "replace")
                    defines[n].add("lua_method")
    return gcalls, mcalls, defines, scanned


# -- The ledger --

def build_ledger(fa_path, count_calls=True, faf_path=None, rescan=False):
    faf_path = faf_path or DEFAULT_FAF
    luadoc = parse_luadoc(LUADOC)
    retail_by_class, retail_all = parse_retail_bindings(RETAIL)
    retail_desc = {}
    with open(RETAIL, encoding="utf-8") as f:
        for line in f:
            if line.startswith("#"):
                continue
            p = line.rstrip("\n").split("\t")
            if len(p) >= 3 and p[1] != "class":
                retail_desc.setdefault((p[1].strip(), p[0].strip()), p[2].strip())

    our_methods, our_method_stubs = parse_method_tables(
        "\n".join(open(f, encoding="utf-8").read() for f in METHOD_SRC))
    our_globals, our_global_stubs, our_global_states, our_global_where = \
        parse_globals_with_state(GLOBAL_SRC)

    name_tables = defaultdict(set)
    for tbl, names in our_methods.items():
        for n in names:
            name_tables[n].add(tbl)

    # From refs/ and not from a game, or the result would depend on the computer. --rescan
    # writes it anew.
    gcalls, mcalls, fgcalls, fmcalls, lua_defs, top_file, scanned = \
        load_lua_surface()
    if count_calls and rescan:
        gcalls, mcalls, top_file, scanned, rdefs = count_lua_calls(fa_path)
        fgcalls, fmcalls, fdefs, fscanned = count_faf_lua(faf_path)
        scanned += fscanned
        lua_defs = defaultdict(set)
        for src in (rdefs, fdefs):
            for n, kinds in src.items():
                lua_defs[n] |= kinds
        write_lua_surface(gcalls, mcalls, fgcalls, fmcalls, lua_defs, top_file,
                          scanned)

    faf_g, faf_m, faf_sigs = load_faf_api()
    faf_m_any = set().union(*faf_m.values()) if faf_m else set()

    def faf_declares(name, is_global, where=""):
        if is_global:
            return name in faf_g
        tables = {t.strip() for t in where.split(",") if t.strip()}
        return (any(name in faf_m.get(t, ()) for t in tables)
                or name in faf_m_any)

    def faf_signature(name, is_global, where=""):
        if is_global:
            return faf_sigs.get(("", name), "-")
        for t in (t.strip() for t in where.split(",")):
            if (t, name) in faf_sigs:
                return faf_sigs[(t, name)]
        return "-"

    def classify_unknown(name, is_global, where=""):
        # FAF's list first: what it names is real, even if no script here calls it.
        if name in OSC_INTENTIONAL:
            return "osc"
        if faf_declares(name, is_global, where):
            return "faf"
        """Split what neither refs/ source knows about into three actions.

        The old single `invented` bucket lumped together things that want
        opposite treatment, which is why it sat at 171 with nobody willing to
        touch it. Splitting it by what the shipped Lua does with the name:

          faf       called by the game's Lua, never defined there -> a real
                    engine binding our retail-only refs cannot see. KEEP; this
                    is the FAF extended surface (WaitTicks, BitmapWidth, ...).
          shadowed  the Lua DEFINES it, so the script supplies its own and ours
                    is shadowed dead code. REMOVE; a C++ reimplementation of a
                    shipped script function is the shim the north star forbids.
          invented  neither corpus calls or defines it. Ours alone. REVIEW.
        """
        want = "lua_global" if is_global else "lua_method"
        if want in lua_defs.get(name, ()):
            return "shadowed"
        calls = ((gcalls.get(name, 0) + fgcalls.get(name, 0)) if is_global
                 else (mcalls.get(name, 0) + fmcalls.get(name, 0)))
        return "faf" if calls else "invented"

    keys = set(luadoc.keys())
    luadoc_cls_name = {(c, n) for (_s, c, n) in luadoc}
    for cls, names in retail_by_class.items():
        for n in names:
            if (cls, n) not in luadoc_cls_name:
                keys.add(("-", cls, n))

    rows = []
    seen_ours = set()

    for scope, cls, name in sorted(keys):
        state, desc = luadoc.get((scope, cls, name), ("-", ""))
        if not desc:
            desc = retail_desc.get((cls, name), "")
        tbl = class_to_table(cls)

        if cls == "<global>":
            if name in our_globals:
                status = "stubbed" if name in our_global_stubs else "present"
                where = "<global>"
                states = merge_states(our_global_states.get(name, set()))
            elif name in LUA_STDLIB:
                status, where, states = "stdlib", "lua base lib", "both"
            else:
                status, where, states = "missing", "-", "-"
            calls = gcalls.get(name, 0)
            seen_ours.add(("<global>", name))
        else:
            holders = set(name_tables.get(name, set()))
            if name in our_globals:
                holders.add("<global>")
            on_tbl = bool(tbl) and name in our_methods.get(tbl, set())
            if on_tbl:
                status = ("stubbed" if name in our_method_stubs.get(tbl, set())
                          else "present")
                where = tbl
            elif tbl is None:
                # Without a table for the class all of its methods are missing, also when
                # another class has one of that name.
                status, where = "missing", "no port table for this class"
            elif not holders:
                status, where = "missing", "-"
            elif tbl and (ancestors_of(tbl) & holders):
                status = "in_family"
                where = ",".join(sorted(ancestors_of(tbl) & holders))
            else:
                status, where = "misplaced", ",".join(sorted(holders))
            states = METHOD_TABLE_STATES if status not in ("missing",) else "-"
            if where == "user_unit_methods":
                states = "user"
            calls = mcalls.get(name, 0)
            for h in holders:
                seen_ours.add((h, name))

        is_g = cls == "<global>"
        rows.append(dict(
            name=name, luadoc_state=state, luadoc_scope=scope, cls=cls,
            our_status=status, our_where=where, our_states=states,
            lua_calls=calls,
            faf_calls=(fgcalls if is_g else fmcalls).get(name, 0),
            lua_defines=",".join(sorted(lua_defs.get(name, ()))) or "-",
            faf_api=faf_signature(name, is_g, where if not is_g else ""),
            lua_top_file=top_file.get(name, "-"),
            signature=desc.replace("\t", " "),
        ))

    luadoc_names = {n for (_s, _c, n) in luadoc}

    # What we register and retail does not have, by what the scripts do with the name.
    for name in sorted(our_globals):
        if name in retail_all or name in luadoc_names:
            continue
        rows.append(dict(
            name=name, luadoc_state="-", luadoc_scope="-", cls="<global>",
            our_status=classify_unknown(name, True), our_where="<global>",
            our_states=merge_states(our_global_states.get(name, set())),
            lua_calls=gcalls.get(name, 0), faf_calls=fgcalls.get(name, 0),
            lua_defines=",".join(sorted(lua_defs.get(name, ()))) or "-",
            faf_api=faf_signature(name, True),
            lua_top_file=top_file.get(name, "-"), signature="",
        ))
    for name in sorted(name_tables):
        if name in retail_all or name in luadoc_names:
            continue
        rows.append(dict(
            name=name, luadoc_state="-", luadoc_scope="-",
            cls=",".join(sorted(name_tables[name])),
            our_status=classify_unknown(name, False,
                                        ",".join(sorted(name_tables[name]))),
            our_where=",".join(sorted(name_tables[name])),
            our_states=METHOD_TABLE_STATES, lua_calls=mcalls.get(name, 0),
            faf_calls=fmcalls.get(name, 0),
            lua_defines=",".join(sorted(lua_defs.get(name, ()))) or "-",
            faf_api=faf_signature(name, False, ",".join(sorted(name_tables[name]))),
            lua_top_file=top_file.get(name, "-"), signature="",
        ))

    apply_live_stubs(rows)
    rows.sort(key=lambda r: (r["cls"], r["name"]))
    return rows, scanned


# -- What does nothing --
# Asked of the running program (opensupcom --dump-stubs), because the source does not say it: a
# function that does nothing gives way to a real one that was there before. The answer is a file
# beside the ledger.
LIVE_STUBS = os.path.join(REPO_ROOT, "tools", "live_stubs.tsv")


def read_live_stubs(path=LIVE_STUBS):
    """(global names, (table, method)). Empty without the file."""
    globals_, methods = set(), set()
    if not os.path.exists(path):
        return globals_, methods
    with open(path, encoding="utf-8") as f:
        for line in f:
            if line.startswith("#") or not line.strip():
                continue
            p = line.rstrip("\n").split("\t")
            if len(p) < 3:
                continue
            if p[1] == "global":
                globals_.add(p[2])
            elif p[1].startswith("moho:"):
                methods.add((p[1].split(":", 1)[1], p[2]))
    return globals_, methods


def apply_live_stubs(rows):
    """Sets the status by it, both ways."""
    g_stubs, m_stubs = read_live_stubs()
    if not g_stubs and not m_stubs:
        return  # no dump committed yet; fall back to the parsed guess
    stub_tables = defaultdict(set)
    for tbl, name in m_stubs:
        stub_tables[name].add(tbl)

    for r in rows:
        if r["our_status"] in ("stdlib",):
            continue
        if r["cls"] == "<global>":
            live = r["name"] in g_stubs
        else:
            # The tables of a row.
            where = r["our_where"] if r["our_where"] not in ("-",) else r["cls"]
            tables = {t.strip() for t in where.split(",")}
            tables.add(class_to_table(r["cls"]) or "")
            live = bool(tables & stub_tables.get(r["name"], set()))

        if live:
            # It is there and does nothing.
            r["our_status"] = "stubbed"
        elif r["our_status"] == "stubbed" and r["our_where"] != "user_unit_methods":
            # A real one was there first. The dump does not have the interface's units.
            r["our_status"] = "present"


COLUMNS = ["name", "luadoc_state", "luadoc_scope", "cls", "our_status",
           "our_where", "our_states", "lua_calls", "faf_calls", "lua_defines",
           "faf_api", "lua_top_file", "signature"]
HEADERS = ["name", "luadoc_state", "luadoc_scope", "class", "our_status",
           "our_where", "our_states", "lua_calls", "faf_calls", "lua_defines",
           "faf_api", "lua_top_file", "signature"]


HEAD = """\
# Every function of the engine that scripts can call: whether we have it, and how often the
# games' scripts call it. Made by tools/binding_ledger.py, not by hand.
# Sources: refs/luadoc_1.5.3599.tsv (state and class), refs/retail_bindings.txt (signatures),
# src/lua/*.cpp and src/main.cpp (what we register), and {} shipped .lua files.
# lua_calls counts the name in the text, comments and strings included, and is the same for all
# rows with that name, whatever the class. It is a hint and no proof.
# LUADOC is not complete, so 'invented' means: look at it.
"""


def write_ledger(rows, scanned, path=LEDGER_OUT):
    with open(path, "w", encoding="utf-8") as f:
        f.write(HEAD.format(scanned))
        f.write("\t".join(HEADERS) + "\n")
        for r in rows:
            f.write("\t".join(str(r[c]) for c in COLUMNS) + "\n")


def summarise(rows, scanned):
    by_status = Counter(r["our_status"] for r in rows)
    print("ledger rows: {}   shipped .lua scanned: {}".format(len(rows), scanned))
    print()
    print("{:<12} {:>6} {:>8}   {}".format(
        "status", "rows", "called", "of which called by shipped Lua"))
    for st in STATUSES:
        sel = [r for r in rows if r["our_status"] == st]
        called = [r for r in sel if r["lua_calls"] > 0]
        print("{:<12} {:>6} {:>8}".format(st, len(sel), len(called)))
    print()
    print("missing, by Lua state (LUADOC's attribution):")
    miss = [r for r in rows if r["our_status"] == "missing"]
    for state in ("Sim", "User", "Unsafe", "-"):
        sel = [r for r in miss if r["luadoc_state"] == state]
        called = [r for r in sel if r["lua_calls"] > 0]
        if sel:
            print("  {:<8} {:>4} missing, {:>4} called by shipped Lua".format(
                state, len(sel), len(called)))
    print()
    print("top 25 MISSING by shipped-Lua call count "
          "(the actual to-do list):")
    for r in sorted(miss, key=lambda r: -r["lua_calls"])[:25]:
        if r["lua_calls"] == 0:
            break
        print("  {:>6}  {:<8} {:<22} {:<34} {}".format(
            r["lua_calls"], r["luadoc_state"], r["cls"], r["name"],
            r["lua_top_file"][:44]))
    return by_status


def query(rows, args):
    sel = rows
    if args.query:
        sel = [r for r in sel if r["our_status"] == args.query]
    if args.state:
        sel = [r for r in sel if r["luadoc_state"] == args.state]
    if args.cls:
        sel = [r for r in sel if r["cls"] == args.cls]
    if args.called:
        sel = [r for r in sel if r["lua_calls"] > 0]
    sel.sort(key=lambda r: -r["lua_calls"])
    print("{:>6}  {:<7} {:<24} {:<34} {:<12} {}".format(
        "calls", "state", "class", "name", "status", "where"))
    for r in sel:
        print("{:>6}  {:<7} {:<24} {:<34} {:<12} {}".format(
            r["lua_calls"], r["luadoc_state"], r["cls"][:24], r["name"][:34],
            r["our_status"], r["our_where"][:40]))
    print("\n{} rows".format(len(sel)))


# -- Methods that the original's class does not have --
OFFERED = os.path.join(REPO_ROOT, "tools", "offered_bindings.tsv")
REASONS = os.path.join(REPO_ROOT, "tools", "invented_triage.tsv")

# Retail's class, where RETAIL_CLASS_TO_TABLE does not lead to it.
MOHO_TO_RETAIL = {
    "MotorFallDown": "MotorFallDown",
    "ScriptTask_Methods": "CUnitScriptTask",
    "userDecal_methods": "ScriptedDecal",
}
# The base in the original, where ours has none.
ORIGINAL_BASE = {"blip_methods": "entity_methods", "UIWorldView": "control_methods"}

_MOHO_CLASS = re.compile(r'\{\s*"(\w+)"\s*,\s*(\w+)\s*,\s*(?:"(\w+)"|nullptr)\s*\}')


def read_moho_classes():
    """{class for the scripts: (our table, its base)}, from moho_classes[]."""
    with open(METHOD_SRC[0], encoding="utf-8") as f:
        src = _strip_comments(f.read())
    body = src[src.index("MohoClassDef moho_classes[]"):]
    body = body[:body.index("\n};")]
    return {m.group(1): (m.group(2), m.group(3)) for m in _MOHO_CLASS.finditer(body)}


def methods_without_original():
    """[(our table, method)] that need a reason and have none. The methods are from the source,
    and from the running program's list, which also has those whose function has no name.
    """
    classes = read_moho_classes()
    retail, _ = parse_retail_bindings(RETAIL)
    for (_scope, cls, name) in parse_luadoc(LUADOC):
        retail[cls].add(name)
    _, faf, _ = load_faf_api()
    tables, _ = parse_method_tables(
        "\n".join(open(f, encoding="utf-8").read() for f in METHOD_SRC))

    ours = defaultdict(set)
    for moho, (table, _base) in classes.items():
        ours[moho] |= tables.get(table, set())
    with open(OFFERED, encoding="utf-8") as f:
        for line in f:
            p = line.rstrip("\n").split("\t")
            if len(p) > 2 and p[1].startswith("moho:") and p[2][:2] != "__":
                ours[p[1][5:]].add(p[2])

    def originals(moho):
        table, base = classes.get(moho, (None, None))
        base = base or ORIGINAL_BASE.get(moho)
        found = {c for c in retail if class_to_table(c) == table and table}
        if moho in MOHO_TO_RETAIL:
            found.add(MOHO_TO_RETAIL[moho])
        names = set(faf.get(moho, ())).union(*(retail[c] for c in found))
        return names | originals(base) if base else names

    extra = {(classes[c][0] if c in classes else c, n)
             for c, names in ours.items() for n in names - originals(c)}
    with open(REASONS, encoding="utf-8") as f:
        rows = [line.rstrip("\n").split("\t") for line in f if not line.startswith("#")]
    return sorted(extra - {(p[1], p[0]) for p in rows if p[-1].startswith("live-")})


def check_methods():
    """1 if a method has no original and no reason."""
    extra = methods_without_original()
    for table, name in extra:
        print("FAIL: {}.{}: the original's class has no such method. Take it out, or give the "
              "reason in {}".format(table, name, os.path.relpath(REASONS, REPO_ROOT)))
    if not extra:
        print("PASS: every method is on a class where the original has it, or has its reason.")
    return 1 if extra else 0


# -- Comparing with the baseline --
# Five numbers must not grow, over all and for each state and class, so that a gain in one place
# cannot hide a loss in another. How often scripts call something is not part of it, so no game
# is needed.

def compute_baseline(rows):
    """The numbers for the baseline: `global` over all, `by_state_class` for each."""
    by_cell = defaultdict(lambda: defaultdict(int))
    global_counts = defaultdict(int)
    for r in rows:
        st = r["our_status"]
        if st not in RATCHET_STATUSES:
            continue
        global_counts[st] += 1
        cell = "{}|{}".format(r["luadoc_state"], r["cls"])
        by_cell[cell][st] += 1
    return {
        "_schema_version": 1,
        "_description": (
            "The limits of tools/binding_ledger.py: how many functions may be "
            "missing, misplaced, stubbed, shadowed or invented, over all and "
            "for each state and class. None may grow. "
            "Regenerate deliberately: python3 tools/binding_ledger.py "
            "--update-baseline"),
        "statuses": list(RATCHET_STATUSES),
        "global": {st: global_counts[st] for st in RATCHET_STATUSES},
        "by_state_class": {
            cell: {st: by_cell[cell][st] for st in RATCHET_STATUSES}
            for cell in sorted(by_cell)
        },
    }


def _diff_counts(baseline, current):
    """(what has grown, what has shrunk), each as (cell, status, before, now). The cell is
    "GLOBAL" or "state|class".
    """
    regressions, improvements = [], []
    b_cells = baseline.get("by_state_class", {})
    c_cells = current.get("by_state_class", {})
    for cell in ["GLOBAL"] + sorted(set(b_cells) | set(c_cells)):
        if cell == "GLOBAL":
            b = baseline.get("global", {})
            c = current.get("global", {})
        else:
            b = b_cells.get(cell, {})
            c = c_cells.get(cell, {})
        for st in RATCHET_STATUSES:
            old, new = b.get(st, 0), c.get(st, 0)
            if new > old:
                regressions.append((cell, st, old, new))
            elif new < old:
                improvements.append((cell, st, old, new))
    return regressions, improvements


def check_baseline(rows, path):
    """0 if nothing has grown, 1 if something has, 2 without a baseline. If something has
    shrunk it says so.
    """
    rel = os.path.relpath(path, REPO_ROOT)
    if not os.path.exists(path):
        print("error: baseline {} not found. Create it with:\n"
              "  python3 tools/binding_ledger.py --update-baseline".format(rel))
        return 2
    with open(path, encoding="utf-8") as f:
        baseline = json.load(f)

    current = compute_baseline(rows)
    regressions, improvements = _diff_counts(baseline, current)

    if regressions:
        print("FAIL: binding coverage REGRESSED vs baseline "
              "({} cell/status pair(s) grew):".format(len(regressions)))
        for cell, st, old, new in regressions:
            print("  {:<28} {:<9} {} -> {}".format(cell, st, old, new))
        print()
        print("Counts may only DECREASE. If the growth is expected (e.g. you "
              "are auditing a new retail class), record it deliberately:")
        print("  python3 tools/binding_ledger.py --update-baseline")
        return 1

    if improvements:
        print("PASS (binding coverage improved since baseline):")
        for cell, st, old, new in improvements:
            print("  {:<28} {:<9} {} -> {}".format(cell, st, old, new))
        print()
        print("baseline is STALE — record the improvement so future "
              "regressions are caught:")
        print("  python3 tools/binding_ledger.py --update-baseline")
        return 0

    g = current["global"]
    print("PASS: binding coverage matches baseline "
          "({} cells, no change).".format(len(current["by_state_class"])))
    print("  " + ", ".join("{}={}".format(st, g[st]) for st in RATCHET_STATUSES))
    return 0


def write_baseline(rows, path=BASELINE_OUT):
    baseline = compute_baseline(rows)
    with open(path, "w", encoding="utf-8") as f:
        json.dump(baseline, f, indent=2, sort_keys=False)
        f.write("\n")
    g = baseline["global"]
    print("wrote {} ({} global statuses, {} state|class cells)".format(
        os.path.relpath(path, REPO_ROOT),
        len(g), len(baseline["by_state_class"])))
    print("  " + ", ".join("{}={}".format(st, g[st]) for st in RATCHET_STATUSES))


def main():
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--fa-path", default=DEFAULT_FA,
                    help="Forged Alliance install (for shipped-Lua call counts)")
    ap.add_argument("--faf-path", default=DEFAULT_FAF,
                    help="FAForever install — the Lua we actually boot. Its "
                         ".nx2/.nmd/.faf archives supply faf_calls and "
                         "lua_defines, which is what separates the `faf` and "
                         "`shadowed` statuses out of `invented`.")
    ap.add_argument("--rescan", action="store_true",
                    help="re-scan both installs and rewrite refs/lua_surface.tsv "
                         "(the committed corpus facts). Needs --fa-path and "
                         "--faf-path to exist; do it when FAF updates.")
    ap.add_argument("--no-calls", action="store_true",
                    help="skip the .scd scan (fast, but lua_calls all 0)")
    ap.add_argument("--summary", action="store_true",
                    help="print the summary without rewriting the ledger")
    ap.add_argument("--query", choices=STATUSES, help="list rows with this status")
    ap.add_argument("--state", help="filter: Sim | User | Unsafe | -")
    ap.add_argument("--cls", metavar="CLASS", help="filter: retail class name")
    ap.add_argument("--called", action="store_true",
                    help="filter: only rows the shipped Lua actually calls")
    ap.add_argument("--check", action="store_true",
                    help="compare counts against tools/binding_ledger_baseline.json; "
                         "exit NON-ZERO if a ratcheted status grows. "
                         "Improvements pass but hint at --update-baseline.")
    ap.add_argument("--update-baseline", action="store_true",
                    help="rewrite tools/binding_ledger_baseline.json with the "
                         "current counts (deliberate, not automatic)")
    args = ap.parse_args()

    # No counting of calls, so that it works without a game.
    if args.check or args.update_baseline:
        rows, _ = build_ledger(args.fa_path, count_calls=False,
                               faf_path=args.faf_path)
        if args.update_baseline:
            write_baseline(rows)
            return 0
        return max(check_baseline(rows, BASELINE_OUT), check_methods())

    rows, scanned = build_ledger(args.fa_path, count_calls=not args.no_calls,
                                 faf_path=args.faf_path, rescan=args.rescan)
    if args.query or args.state or args.cls or args.called:
        query(rows, args)
        return 0
    if not args.summary:
        write_ledger(rows, scanned)
        print("wrote {}".format(os.path.relpath(LEDGER_OUT, REPO_ROOT)))
        print()
    summarise(rows, scanned)
    return 0


if __name__ == "__main__":
    sys.exit(main())
