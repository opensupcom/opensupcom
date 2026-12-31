#!/usr/bin/env python3
"""Finds the names and kinds of all console variables in the original programs.

Each is 16 bytes in .data:

    +0x00  the class: bool, int, float, string, colour, ubyte, or a command
    +0x04  const char* name
    +0x08  const char* help
    +0x0c  where the value is, or the function of a command

The first and the last are written when the program starts, by

    mov   dword ptr [<record>],       <class>
    mov   dword ptr [<record>+0xc],   <place>

so they are found by looking for `mov dword ptr [abs32], imm32` (C7 05) in .text. Which class
is which is known by five variables that retail has for tests: con_TestVarBool, con_TestVar,
con_TestVarUByte, con_TestVarFloat and con_TestVarStr. All entries fall into these six groups,
and the three programs agree on every name that they share.

    python3 tools/dump_console_registry.py                # the list
    python3 tools/dump_console_registry.py --emit-inc     # writes our table
    python3 tools/dump_console_registry.py --json out.json

Load .opensupcom.env first (OSC_FA_PATH, OSC_FAF_PATH). It needs capstone and pefile.
"""
import argparse
import collections
import json
import os
import pathlib
import re
import struct
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import pe_probe  # noqa: E402

# What the first word of an entry says about its kind. For each program apart, and found by the
# entries con_TestVar*, which have their kind in their name.
TYPE_VTABLES = {
    "exe": {0x00E505F0: "Bool", 0x00E50568: "Command", 0x00E50608: "Float",
            0x00E505F8: "Int", 0x00E8FD68: "Color", 0x00E50610: "String"},
    "faf": {0x00E01790: "Bool", 0x00E01708: "Command", 0x00E017A8: "Float",
            0x00E01798: "Int", 0x00E40BB0: "Color", 0x00E017B0: "String"},
    "moho": {0x1071F428: "Bool", 0x1071F3B0: "Command", 0x1071F440: "Float",
             0x1071F430: "Int", 0x1075F8A8: "Color", 0x1071F448: "String",
             0x1071F438: "UByte"},
}

# Those entries. If one is not in its group the numbers above are of another version, and this
# fails.
WITNESS = {"Bool": "con_TestVarBool", "Int": "con_TestVar",
           "Float": "con_TestVarFloat", "String": "con_TestVarStr",
           "UByte": "con_TestVarUByte", "Command": "CON_Echo"}

NAME_RE = re.compile(r'^[A-Za-z_][A-Za-z0-9_]{2,47}$')


def binaries():
    fa = os.environ.get("OSC_FA_PATH", "")
    faf = os.environ.get("OSC_FAF_PATH", "")
    out = []
    if fa:
        out.append(("exe", os.path.join(fa, "bin", "SupremeCommander.exe")))
        out.append(("moho", os.path.join(fa, "bin", "MohoEngine.dll")))
    if faf:
        out.append(("faf", os.path.join(faf, "bin", "ForgedAlliance.exe")))
    return [(k, p) for k, p in out if os.path.exists(p)]


def scan(label, path):
    img = pe_probe.Image(path)
    lo, hi = img.base, img.base + img.total_bytes

    def cstr(va, n=400):
        b = img.at(va, n)
        if not b:
            return None
        i = b.find(b"\0")
        if i < 0:
            return None
        try:
            s = b[:i].decode("ascii")
        except UnicodeDecodeError:
            return None
        return s if all(32 <= ord(c) < 127 for c in s) else None

    # 1. Every `mov dword ptr [abs32], imm32`: that is how kind and place are written at the
    # start.
    stores, nstore = {}, 0
    for name, sva, data in img.sections:
        if name != ".text":
            continue
        i = 0
        while True:
            i = data.find(b"\xc7\x05", i)
            if i < 0 or i + 10 > len(data):
                break
            tgt = struct.unpack("<I", data[i + 2:i + 6])[0]
            imm = struct.unpack("<I", data[i + 6:i + 10])[0]
            stores.setdefault(tgt, set()).add(imm)
            nstore += 1
            i += 1

    # 2. Every entry of {pointer, name, help, x}, by its first word. The largest group is the
    # list.
    groups = collections.defaultdict(list)
    scanned = 0
    for name, sva, data in img.sections:
        for off in range(0, max(0, len(data) - 16), 4):
            v0 = struct.unpack("<I", data[off:off + 4])[0]
            if not (lo <= v0 < hi):
                continue
            v1 = struct.unpack("<I", data[off + 4:off + 8])[0]
            if not (lo <= v1 < hi):
                continue
            s = cstr(v1, 64)
            if not s or not NAME_RE.match(s):
                continue
            scanned += 1
            v2 = struct.unpack("<I", data[off + 8:off + 12])[0]
            groups[v0].append((sva + off, s, cstr(v2) if lo <= v2 < hi else None))
    if not groups:
        raise SystemExit("%s: no candidate records at all -- refusing to "
                         "report an empty registry" % label)
    base_vt, records = max(groups.items(), key=lambda kv: len(kv[1]))

    tmap = TYPE_VTABLES[label]
    out = []
    for va, nm, help_ in sorted(records):
        typ = None
        for v in stores.get(va, ()):
            if v in tmap:
                typ = tmap[v]
        storage = sorted(stores.get(va + 0xC, ()))
        out.append({"name": nm, "va": va, "type": typ,
                    "storage": storage[0] if storage else None, "help": help_})

    # 3. All of them have a kind, and those test entries the right one.
    untyped = [r["name"] for r in out if r["type"] is None]
    if untyped:
        raise SystemExit("%s: %d of %d records have no recognised type vtable "
                         "(%s ...) -- the constants in TYPE_VTABLES do not "
                         "match this build" %
                         (label, len(untyped), len(out), ", ".join(untyped[:5])))
    bytype = {r["name"]: r["type"] for r in out}
    for typ, witness in WITNESS.items():
        if witness in bytype and bytype[witness] != typ:
            raise SystemExit("%s: witness %s is typed %s, expected %s" %
                             (label, witness, bytype[witness], typ))
    return {"label": label, "path": path, "base_vtable": base_vt,
            "records": out, "candidates": scanned, "stores": nstore}


# -- Where it may be set --
# Ours and not retail's, because what changes the match must not be set in the middle of a frame
# (ConsoleRoute in src/ui/console_command.hpp).
ROUTE_BY_PREFIX = [
    ("sim_", "Sim"), ("ai_", "Sim"), ("rule_", "Sim"), ("recon_", "Sim"),
    ("wld_", "Session"),
    ("ren_", "Render"), ("cam_", "Render"), ("d3d_", "Render"),
    ("shadow_", "Render"), ("graphics_", "Render"), ("fog_", "Render"),
    ("efx_", "Render"), ("range_", "Render"), ("dbg_", "Render"),
    ("mesh_", "Render"), ("debug_", "Render"), ("dump_", "Render"),
    ("ui_", "UI"), ("lob_", "UI"), ("con_", "UI"), ("wnd_", "UI"),
    ("net_", "Engine"), ("steam_", "Engine"), ("res_", "Engine"),
    ("snd_", "Engine"), ("sc_", "Engine"), ("ed_", "Engine"),
]


def route_of(name):
    low = name.lower()
    for pfx, route in ROUTE_BY_PREFIX:
        if low.startswith(pfx):
            return route
    return "Engine"


# What our engine does with it, in our words.
NOTES = {
    "ui_SelectTolerance":
        "IMPLEMENTED. The pick tolerance in px. FAF drives it from three "
        "sliders via /lua/ui/controls/worldview.lua; -1000 is its ignore mode.",
    "ui_ExtractSnapTolerance":
        "IMPLEMENTED. How near a deposit draws a building for one, in ogrids; the shipped scripts say 4.",
    "ui_MinExtractSnapPixels":
        "IMPLEMENTED. The same distance is no less than so many pixels.",
    "ui_MaxExtractSnapPixels":
        "IMPLEMENTED. The same distance is no more than so many pixels.",
    "cam_DefaultMiniLOD":
        "LOD scale, a plain number, for the secondary minimap camera. "
        "The secondary cartographic WorldView is not rendered yet.",
    "ren_SelectBoxes": "IMPLEMENTED. Selection-ring admission.",
    "ren_Oblivion":
        "IMPLEMENTED. Suppresses world and bloom while retaining RenderUI.",
    "ren_Ui": "IMPLEMENTED. Gates UI and world-presentation overlays.",
    "ui_RenderUnitBars": "IMPLEMENTED. TLifeBar admission.",
    "ui_LifebarLOD": "IMPLEMENTED. No life bars in a view as wide as this.",
    "ui_NisRenderIcons":
        "IMPLEMENTED. The strategic icons of units.",
    "ui_RenderCustomNames": "FAF options + launchconsolecommands.lua.",
    "ui_ForceLifbarsOnEnemy":
        "FAF options + launchconsolecommands.lua. (Retail's own typo.)",
    "ren_PlayableBoundary": "IMPLEMENTED. Black beyond the ground in play.",
    "ui_FootprintMinThickness":
        "IMPLEMENTED. The least width of the lines round buildings, in pixels.",
    "ren_ViewError":
        "IMPLEMENTED. How far the ground may be drawn from its heights, of the width of the view.",
    "ren_ShoreErrorCoeff": "IMPLEMENTED. How much of ren_ViewError at a shore.",
    "ren_Ranges": "IMPLEMENTED. All range rings.",
    "range_Fill": "IMPLEMENTED. What the range rings enclose.",
    "range_RenderSelected": "IMPLEMENTED. Range rings of the selection.",
    "range_RenderHighlighted":
        "IMPLEMENTED. Range rings of the unit under the mouse.",
    "range_RenderBuild": "IMPLEMENTED. Range rings of the building in hand.",
    "range_InnerThicknessCoeff": "IMPLEMENTED. Width of the line of the smallest range.",
    "range_OuterThicknessCoeff": "IMPLEMENTED. Width of the line of the largest range.",
    "ui_CommandClickScale": "FAF ignore mode sets 0/1. No consumer yet.",
    "d3d_WindowsCursor": "FAF gamemain sets it on.",
    "cam_Free": "Free camera. gamemain.lua turns it off at boot.",
    "ui_ScreenEdgeScrollView": "Options slider. We hard-disable edge scroll "
                               "in windowed mode (AGENTS.md).",
    "ui_ArrowKeysScrollView": "Options slider. No consumer yet.",
    "ui_KeyboardPanSpeed": "Options slider. No consumer yet.",
    "ui_KeyboardPanAccelerateMultiplier": "Options slider. No consumer yet.",
    "ui_KeyboardRotateSpeed": "Options slider. No consumer yet.",
    "ui_KeyboardRotateAccelerateMultiplier": "Options slider. No consumer yet.",
    "ui_AlwaysRenderStrategicIcons": "Options slider. No consumer yet.",
    "cam_ZoomAmount": "Options slider / misckeyactions. No consumer yet.",
    "graphics_Fidelity": "IMPLEMENTED. 1 Normal, the original's Medium, and 2 High. 0 is drawn as 1.",
    "shadow_Fidelity": "IMPLEMENTED. Off, Low, Medium, High.",
    "ren_Bloom": "Options slider. Read by the renderer.",
    "ren_SkyDome": "Options slider. Read by the renderer.",
    "ren_ShadowLOD": "FAF gamemain sets 1024. Read by the renderer.",
    "ren_ShadowSize": "IMPLEMENTED. The side of the shadow map, FAF's option Shadow Resolution.",
    "ren_ShowNetworkStats": "FAF connectivity.lua toggles it.",
    "sc_FrameTimeClamp": "FAF gamemain sets 1000/fps.",
    "res_AfterPrefetchDelay": "FAF gamemain sets 100.",
    "res_PrefetcherActivityDelay": "FAF gamemain sets 1.",
}
for _n in ("net_AckDelay", "net_MaxBacklog", "net_MaxResendDelay",
           "net_MaxSendRate", "net_MinResendDelay", "net_SendDelay"):
    NOTES[_n] = "FAF gamemain.lua tunes it at boot. No consumer yet."


def emit_inc(union, path):
    lines = [
        "// GENERATED by tools/dump_console_registry.py -- DO NOT EDIT BY HAND.",
        "//",
        "// Retail's console VARIABLES, recovered from the shipped binaries'",
        "// own registry: name, type and (where we have anything to say) a note.",
        "// The retail help text is NOT copied in; the notes are ours.",
        "//",
        "// Types are named by retail's own con_TestVar* witnesses, one per",
        "// group -- see the tool's docstring for the mechanism and controls.",
        "//",
        "// COMMANDS live in console_verbs() in console_command.cpp; this file",
        "// is variables only, and the two sets are asserted disjoint by the",
        "// [449] cases in tests/test_worldview_input.cpp.",
        "",
        "// OSC_CVAR(name, type, route, note)",
        "",
    ]
    for r in union:
        note = NOTES.get(r["name"], "")
        lines.append('OSC_CVAR("%s", %s, %s,\n         "%s")' %
                     (r["name"], r["type"], r["route"], note.replace('"', '\\"')))
    pathlib.Path(path).write_text("\n".join(lines) + "\n", encoding="utf-8")
    return len(union)


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--emit-inc", metavar="PATH", nargs="?",
                    const="src/ui/console_var_table.inc")
    ap.add_argument("--json", metavar="PATH")
    args = ap.parse_args(argv)

    bins = binaries()
    if not bins:
        raise SystemExit("no retail binaries found -- source .opensupcom.env "
                         "with `set -a` first (OSC_FA_PATH / OSC_FAF_PATH)")
    scans = [scan(k, p) for k, p in bins]
    for s in scans:
        n = collections.Counter(r["type"] for r in s["records"])
        print("== %-5s %d records, %d candidate {ptr,name,help} tuples "
              "scanned, %d `mov [abs],imm` sites" %
              (s["label"], len(s["records"]), s["candidates"], s["stores"]))
        print("   %s" % ", ".join("%s=%d" % kv for kv in sorted(n.items())))

    union, conflicts = {}, []
    for s in scans:
        for r in s["records"]:
            key = r["name"].lower()
            if key in union:
                if union[key]["type"] != r["type"]:
                    conflicts.append((r["name"], union[key]["type"], r["type"]))
                continue
            union[key] = {"name": r["name"], "type": r["type"],
                          "route": route_of(r["name"]),
                          "storage": r["storage"], "from": s["label"]}
    if conflicts:
        raise SystemExit("type conflicts across binaries: %r" % conflicts)
    rows = sorted(union.values(), key=lambda r: r["name"].lower())
    cmds = [r for r in rows if r["type"] == "Command"]
    vars_ = [r for r in rows if r["type"] != "Command"]
    print("\n== union over %d binaries: %d entries = %d commands + %d variables"
          % (len(scans), len(rows), len(cmds), len(vars_)))
    byt = collections.Counter(r["type"] for r in vars_)
    print("   variables by type: %s" %
          ", ".join("%s=%d" % kv for kv in sorted(byt.items())))
    print("   0 type conflicts across the binaries that share a name")

    if args.json:
        json.dump(rows, open(args.json, "w", encoding="utf-8"), indent=1)
        print("   json -> %s" % args.json)
    if args.emit_inc:
        n = emit_inc(vars_, args.emit_inc)
        print("   %d variable rows -> %s" % (n, args.emit_inc))
    return 0


if __name__ == "__main__":
    sys.exit(main())
