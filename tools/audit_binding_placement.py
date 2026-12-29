#!/usr/bin/env python3
"""Which functions of retail's list (refs/retail_bindings.txt) we register, and for which
class. Writes a report for people to read; the check that counts is tools/binding_ledger.py
--check, which also knows the two Lua states.
  missing    retail has it and we do not
  stubbed    ours does nothing
  misplaced  ours is on another class. One that is on a base class is only listed as in_family
  extra      ours, and in no class of retail. That list is not complete, so this only means: have a look
    python3 tools/audit_binding_placement.py [--retail-bindings PATH]
It goes to build-rel/reports/binding-audit-report.md.
"""
import glob
import os
import re
import sys
from collections import defaultdict

REPO_ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
DEFAULT_RETAIL = os.path.join(REPO_ROOT, "refs", "retail_bindings.txt")
REPORT_OUT = os.path.join(
    REPO_ROOT, "build-rel", "reports", "binding-audit-report.md")

# Global functions are registered by register_function and the helpers beside it, and those of
# classes stand in tables.
GLOBAL_SRC = [
    os.path.join(REPO_ROOT, "src", "lua", "moho_bindings.cpp"),
    os.path.join(REPO_ROOT, "src", "lua", "sim_bindings.cpp"),
    os.path.join(REPO_ROOT, "src", "lua", "blueprint_bindings.cpp"),
    os.path.join(REPO_ROOT, "src", "lua", "engine_bindings.cpp"),
    os.path.join(REPO_ROOT, "src", "main.cpp"),
]
# All files of that folder, because the tables are spread over them.
METHOD_SRC = [os.path.join(REPO_ROOT, "src", "lua", "moho_bindings.cpp")] + sorted(
    glob.glob(os.path.join(REPO_ROOT, "src", "lua", "bindings", "*.cpp")))

# -- Retail's class and our table --
# Several classes share one, because the engine's functions for Entity serve units, projectiles
# and others. None if there is no table.
RETAIL_CLASS_TO_TABLE = {
    "<global>": None,           # globals are not a method table
    # Entity family
    "Entity": "entity_methods",
    "Unit": "unit_methods",
    "UserUnit": "user_unit_methods",    # kMethods of ui_user_unit.cpp
    "Projectile": "projectile_methods",
    "Prop": "prop_methods",
    "CollisionBeamEntity": "collision_beam_methods",
    # the AI
    "CAiBrain": "aibrain_methods",
    "CPlatoon": "platoon_methods",
    "CAiNavigatorImpl": "navigator_methods",
    "CAiPersonality": "aipersonality_methods",
    "CAiAttackerImpl": None,        # port: empty_methods placeholder
    # what an army sees
    "ReconBlip": "blip_methods",
    # weapons
    "UnitWeapon": "weapon_methods",
    # manipulators
    "IAniManipulator": "manipulator_methods",
    "CAimManipulator": "aim_manipulator_methods",
    "CAnimationManipulator": "animation_manipulator_methods",
    "CRotateManipulator": "rotate_manipulator_methods",
    "CSlideManipulator": "slide_manipulator_methods",
    "CThrustManipulator": "thrust_manipulator_methods",
    "CBuilderArmManipulator": "builder_arm_methods",
    "CBoneEntityManipulator": None,     # port: empty
    "CCollisionManipulator": "collision_manipulator_methods",
    "CSlaveManipulator": None,          # port: empty
    # effects, decals, damage
    "IEffect": "ieffect_methods",
    "ScriptedDecal": None,              # port: empty (userDecal_methods)
    "CDecalHandle": "decal_handle_methods",
    "CDamage": None,                    # port: empty
    "EntityCategory": "entity_category_methods",
    "CPrefetchSet": None,               # port: empty
    "CUnitScriptTask": None,            # port: empty
    "MotorFallDown": None,              # port: empty
    "CPathDebugger": None,              # port: empty
    # the camera
    "CameraImpl": "camera_methods",
    # the interface
    "CMauiControl": "ui_control_methods",
    "CMauiBitmap": "ui_bitmap_methods",
    "CMauiBorder": "ui_border_methods",
    "CMauiCursor": "ui_cursor_methods",
    "CMauiEdit": "ui_edit_methods",
    "CMauiFrame": "ui_frame_methods",
    "CMauiHistogram": "ui_histogram_methods",
    "CMauiItemList": "ui_item_list_methods",
    "CMauiMovie": "ui_movie_methods",
    "CMauiScrollbar": "ui_scrollbar_methods",
    "CMauiText": "ui_text_methods",
    "CMauiMesh": None,                  # port: empty
    "CMauiLuaDragger": "ui_dragger_methods",
    # the world view, the lobby
    "CUIWorldView": "ui_worldview_methods",
    "CUIWorldMesh": "ui_world_mesh_methods",
    "CUIMapPreview": "ui_map_preview_methods",
    "CLobby": "ui_lobby_methods",
    "CDiscoveryService": "ui_discovery_methods",
    "CSteamDiscoveryService": None,     # port: empty
    "CLuaWldUIProvider": "ui_wlduiprovider_methods",
}

# A table and the one below it, as in moho_classes[]. What is found there is in the right place.
BASE_OF = {
    "unit_methods": "entity_methods",
    "projectile_methods": "entity_methods",
    "prop_methods": "entity_methods",
    "shield_methods": "entity_methods",
    "collision_beam_methods": "entity_methods",
    "aim_manipulator_methods": "manipulator_methods",
    "animation_manipulator_methods": "manipulator_methods",
    "builder_arm_methods": "manipulator_methods",
    "rotate_manipulator_methods": "manipulator_methods",
    "slide_manipulator_methods": "manipulator_methods",
    "thrust_manipulator_methods": "manipulator_methods",
    "collision_manipulator_methods": "manipulator_methods",
}


def ancestors_of(table):
    """All tables below `table`."""
    out = set()
    t = table
    while t in BASE_OF:
        t = BASE_OF[t]
        out.add(t)
    return out


# -- Reading --

def parse_retail_bindings(path):
    """By class, and all names. Without comments and the head line."""
    by_class = defaultdict(set)
    all_names = set()
    if not path or not os.path.exists(path):
        return by_class, all_names
    with open(path, encoding="utf-8") as f:
        for line in f:
            line = line.rstrip("\n")
            if not line or line.startswith("#"):
                continue
            parts = line.split("\t")
            if len(parts) < 2:
                continue
            name, cls = parts[0].strip(), parts[1].strip()
            if not name or cls == "class":
                continue
            by_class[cls].add(name)
            all_names.add(name)
    return by_class, all_names


def _strip_comments(src):
    # Without comments, because old lines may stand in them.
    src = re.sub(r"/\*.*?\*/", "", src, flags=re.S)
    src = re.sub(r"//[^\n]*", "", src)
    return src


def parse_method_tables(src):
    """The tables, and which of their entries do nothing."""
    src = _strip_comments(src)
    tables = defaultdict(set)
    stubs = defaultdict(set)
    for m in re.finditer(
        # `static` may be missing, because tables in files of their own have none.
        r"(?:static |extern )?const Method(?:Entry)? (\w+)\[\]\s*=\s*\{(.*?)\n\};", src, re.S
    ):
        name_tbl, body = m.group(1), m.group(2)
        if name_tbl == "kMethods":  # what a unit is for the interface, a table of its own shape
            name_tbl = "user_unit_methods"
        if name_tbl == "empty_methods":
            continue  # shared placeholder, holds no real class's methods
        for em in re.finditer(r'\{\s*"([^"]+)"\s*,\s*([A-Za-z0-9_]+)', body):
            meth, fn = em.group(1), em.group(2)
            tables[name_tbl].add(meth)
            if "noop" in fn.lower() or name_tbl == "user_unit_methods" and fn.startswith("stub_"):
                stubs[name_tbl].add(meth)
    return tables, stubs


def parse_globals(src):
    """The global functions of a file, and which of them do nothing: those whose second
    argument has such a name, and those of the helpers.
    """
    src = _strip_comments(src)
    names = set()
    stubs = set()
    # All of them.
    for m in re.finditer(r'register_function\(\s*"([^"]+)"\s*,', src):
        names.add(m.group(1))
    # Those that do nothing.
    for m in re.finditer(r'register_function\(\s*"([^"]+)"\s*,\s*([A-Za-z0-9_]+)', src):
        if "noop" in m.group(2).lower():
            stubs.add(m.group(1))
    # set_str is not among them, because another function of that name fills tables.
    for helper in ("set_stub", "set_bool_fn", "set_nil_fn", "set_num_fn"):
        for m in re.finditer(helper + r'\(\s*"([^"]+)"', src):
            names.add(m.group(1))
            stubs.add(m.group(1))
    return names, stubs


# -- Comparing --

def audit(retail_by_class, retail_all_names, our_methods, our_method_stubs,
          our_globals, our_global_stubs):
    """The four lists for each class, and what is extra."""
    # name -> tables
    our_name_tables = defaultdict(set)
    for tbl, names in our_methods.items():
        for n in names:
            our_name_tables[n].add(tbl)

    our_all_names = set(our_globals) | set(our_name_tables.keys())

    buckets = {c: {"missing": [], "stubbed": [], "misplaced": [], "in_family": []}
               for c in retail_by_class}
    extra = {"<global>": [], "methods": []}

    for cls, rnames in retail_by_class.items():
        tbl = RETAIL_CLASS_TO_TABLE.get(cls)
        if cls == "<global>":
            for name in sorted(rnames):
                if name not in our_globals:
                    buckets[cls]["missing"].append(name)
                elif name in our_global_stubs:
                    buckets[cls]["stubbed"].append(name)
                # all right
            continue

        fam = ancestors_of(tbl) if tbl else set()
        for name in sorted(rnames):
            on_tbl = tbl and name in our_methods.get(tbl, set())
            on_stub = tbl and name in our_method_stubs.get(tbl, set())
            if on_tbl:
                if on_stub:
                    buckets[cls]["stubbed"].append(name)
                # in the right table
                continue
            # Somewhere else?
            holders = our_name_tables.get(name, set()) | (
                {"<global>"} if name in our_globals else set())
            if not holders:
                buckets[cls]["missing"].append(name)
            elif fam & holders:
                # On a base class, which is fine.
                buckets[cls]["in_family"].append(name)
            else:
                buckets[cls]["misplaced"].append((name, sorted(holders)))

    # What retail does not have.
    for name in sorted(our_globals):
        if name not in retail_all_names:
            extra["<global>"].append(name)
    for name in sorted(our_name_tables.keys()):
        if name not in retail_all_names:
            extra["methods"].append(name)

    return buckets, extra


def write_report(buckets, extra, retail_by_class, retail_all_names,
                 our_globals, our_methods):
    lines = []
    lines.append("# TF.22 — Lua binding-surface audit")
    lines.append("")
    lines.append("Machine-checked comparison of OpenSupcom's registered Lua "
                 "bindings against the")
    lines.append("retail SupremeCommander.exe dump (`refs/retail_bindings.txt`, "
                 "1214 unique name+class pairs).")
    lines.append("Generated by `tools/audit_binding_placement.py`.")
    lines.append("")
    lines.append("## Buckets")
    lines.append("- **missing** — retail has (name, class); we do not register "
                 "it at all.")
    lines.append("- **stubbed** — we register it on the right class, but as a "
                 "known stub (stub_noop / set_stub / set_bool_fn / set_nil_fn / "
                 "set_num_fn).")
    lines.append("- **misplaced** — we register it on a DIFFERENT class than "
                 "retail (placement regression).")
    lines.append("- **in_family** — we register it on the shared base / a "
                 "sibling in the inheritance family (expected; resolves through "
                 "inheritance — NOT a regression).")
    lines.append("- **extra** — we register it; retail dump has no such name in "
                 "any class (shim/invention detector — REVIEW, the dump is a "
                 "described-functions dump and is incomplete; GpgNetSend is "
                 "real but absent).")
    lines.append("")

    lines.append("## Summary by class")
    lines.append("")
    lines.append("| class | retail | missing | stubbed | misplaced | in_family |")
    lines.append("|---|---:|---:|---:|---:|---:|")
    for cls in sorted(retail_by_class.keys()):
        b = buckets[cls]
        lines.append("| `{}` | {} | {} | {} | {} | {} |".format(
            cls, len(retail_by_class[cls]), len(b["missing"]),
            len(b["stubbed"]), len(b["misplaced"]), len(b["in_family"])))
    lines.append("| **extra (globals)** | — | {} | | | |".format(
        len(extra["<global>"])))
    lines.append("| **extra (methods)** | — | {} | | | |".format(
        len(extra["methods"])))
    lines.append("")

    tot = lambda key: sum(len(buckets[c][key]) for c in retail_by_class)
    lines.append("**Totals**: missing={}, stubbed={}, misplaced={}, "
                 "in_family={}, extra-globals={}, extra-methods={}".format(
                     tot("missing"), tot("stubbed"), tot("misplaced"),
                     tot("in_family"), len(extra["<global>"]),
                     len(extra["methods"])))
    lines.append("")

    # The lists.
    def fmt_list(names, cls):
        if not names:
            return ["_(none)_"]
        return ["`{}`".format(n) for n in names]

    for cls in sorted(retail_by_class.keys()):
        b = buckets[cls]
        if not (b["missing"] or b["stubbed"] or b["misplaced"]):
            continue
        lines.append("## `{}`".format(cls))
        if b["missing"]:
            lines.append("- **missing** ({}): {}".format(
                len(b["missing"]), ", ".join(fmt_list(b["missing"], cls))))
        if b["stubbed"]:
            lines.append("- **stubbed** ({}): {}".format(
                len(b["stubbed"]), ", ".join(fmt_list(b["stubbed"], cls))))
        if b["misplaced"]:
            lines.append("- **misplaced** ({}):".format(len(b["misplaced"])))
            for name, holders in b["misplaced"]:
                lines.append("    - `{}`: on {} (expected `{}`)".format(
                    name, ", ".join("`{}`".format(h) for h in holders),
                    RETAIL_CLASS_TO_TABLE.get(cls)))
        if cls == "<global>" and extra["<global>"]:
            lines.append("- **extra / REVIEW** ({}): {}".format(
                len(extra["<global>"]), ", ".join(
                    "`{}`".format(n) for n in extra["<global>"])))
        lines.append("")

    if extra["methods"]:
        lines.append("## Extra method registrations (REVIEW)")
        lines.append("Methods we register that appear nowhere in the retail "
                     "dump. Most are **retail Lua callbacks** the C++ "
                     "described-functions dump does not list (``On*`` unit-script "
                     "hooks like ``OnMotionHorzEventChange`` / ``OnLostTarget``; "
                     "engine→Lua event sinks) — NOT inventions, just absent from "
                     "this dump. The actionable subset is port-only helpers with "
                     "no retail counterpart.")
        lines.append("")
        for name in extra["methods"]:
            holders = sorted(our_name_tables_get(our_methods, name))
            lines.append("- `{}` on {}".format(
                name, ", ".join("`{}`".format(h) for h in holders)))
        lines.append("")

    os.makedirs(os.path.dirname(REPORT_OUT), exist_ok=True)
    with open(REPORT_OUT, "w", encoding="utf-8") as f:
        f.write("\n".join(lines) + "\n")


def our_name_tables_get(our_methods, name):
    out = []
    for tbl, names in our_methods.items():
        if name in names:
            out.append(tbl)
    return out


def count(buckets, extra, retail_by_class):
    tot = lambda key: sum(len(buckets[c][key]) for c in retail_by_class)
    return {
        "missing": tot("missing"),
        "stubbed": tot("stubbed"),
        "misplaced": tot("misplaced"),
        "in_family": tot("in_family"),
        "extra_globals": len(extra["<global>"]),
        "extra_methods": len(extra["methods"]),
    }


def main():
    retail_path = DEFAULT_RETAIL
    args = sys.argv[1:]
    for i, a in enumerate(args):
        if a == "--retail-bindings" and i + 1 < len(args):
            retail_path = args[i + 1]
    retail_path = retail_path or os.environ.get("OSC_RETAIL_BINDINGS")

    if not retail_path or not os.path.exists(retail_path):
        print("error: retail bindings not found (looked for {}). Pass "
              "--retail-bindings PATH or set OSC_RETAIL_BINDINGS.".format(
                  retail_path))
        return 2

    retail_by_class, retail_all_names = parse_retail_bindings(retail_path)

    method_src = "\n".join(open(f, encoding="utf-8").read() for f in METHOD_SRC)
    our_methods, our_method_stubs = parse_method_tables(method_src)

    our_globals = set()
    our_global_stubs = set()
    for path in GLOBAL_SRC:
        if not os.path.exists(path):
            continue
        src = open(path, encoding="utf-8").read()
        names, stubs = parse_globals(src)
        our_globals |= names
        our_global_stubs |= stubs

    buckets, extra = audit(retail_by_class, retail_all_names, our_methods,
                           our_method_stubs, our_globals, our_global_stubs)
    counts = count(buckets, extra, retail_by_class)

    write_report(buckets, extra, retail_by_class, retail_all_names,
                 our_globals, our_methods)

    print("== Binding surface audit (vs retail dump) ==")
    for k in ("missing", "stubbed", "misplaced", "in_family",
              "extra_globals", "extra_methods"):
        print("  {:14} {}".format(k, counts[k]))
    print("  report   -> {}".format(os.path.relpath(REPORT_OUT, REPO_ROOT)))
    return 0


if __name__ == "__main__":
    sys.exit(main())
