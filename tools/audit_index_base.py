#!/usr/bin/env python3
"""Every place where the number of an army goes from Lua to C++ or back.

Lua counts armies from 1 and C++ from 0. If one is not converted the wrong army is
asked, and nothing complains. Each place is in tests/data/index-base-audit.tsv, where
a person has said that it is right; a new or a changed one fails.

It reads text and not C++. It knows

  * calls of resolve_army() and resolve_bone_index()
  * luaL_checkinteger, checknumber, optnumber and lua_tonumber with +1 or -1
  * lua_pushnumber of army()+1 or index()+1, or with a comment that says so
  * functions that do nothing else (entity_GetArmy and others)

It does not see a number that goes through a helper in another file, an alias, a
template, a macro or an accessor.
"""
from __future__ import annotations

import argparse
import hashlib
import pathlib
import re
import sys
from collections import Counter

REPO = pathlib.Path(__file__).resolve().parent.parent
AUDIT = REPO / "tests" / "data" / "index-base-audit.tsv"

RESOLVE_ARMY = re.compile(r"\bresolve_army\s*\(")
RESOLVE_BONE = re.compile(r"\bresolve_bone_index\s*\(")

# Lua to C++: a number read, with 1 added or taken off
LUA_READ_CONV = re.compile(
    r"(?:luaL_(?:checkinteger|checknumber|optnumber)|"
    r"lua_tonumber|lua_tointeger)"
    r"\s*\([^)]*\)"
    r"\s*[+\-]\s*1\b")

# C++ to Lua: a number pushed, with 1 added or taken off
LUA_PUSH_CONV = re.compile(
    r"lua_pushnumber\s*\([^)]*"
    r"(?:army\s*\(\s*\)|index\s*\(\s*\)|army_idx|army_index|\.army\b)"
    r"[^)]*[+\-]\s*1[^)]*\)")

# or with a comment that says so, in the same line or the one before
LUA_PUSH_DOC = re.compile(r"lua_pushnumber\s*\([^)]+\)")
DOC_1BASED = re.compile(r"//.*(?:1-based|1.based|FA expects|for Lua|1→0|0→1)",
                         re.IGNORECASE)

# functions that do nothing else
FN_ARMY_LUA_OUT = frozenset((
    "entity_GetArmy", "brain_GetArmyIndex", "proj_GetArmy",
    "blip_GetArmy", "l_ListArmies", "l_GetFocusArmy",
    "GetFocusArmy",
))
FN_ARMY_LUA_IN = frozenset((
    "l_SetFocusArmy", "SetFocusArmy", "l_OkayToMessWithArmy",
    "l_CreateUnit", "l_CreateUnit2", "l_CreateInitialArmyUnit",
    "l_ChangeUnitArmy", "l_create_building_unit", "GetArmyScore",
))
FN_EFFECT = frozenset((
    "l_CreateEmitterAtEntity", "l_CreateEmitterAtBone",
    "l_CreateAttachedEmitter", "l_CreateTrail",
    "l_CreateBeamEmitter", "l_CreateAttachedBeam",
    "l_AttachBeamEntityToEntity", "l_CreateLightParticle",
    "l_CreateDecal", "l_CreateSplat", "l_CreateSplatOnBone",
))
FN_WEAPON = frozenset(("unit_GetWeapon",))
FN_BLIP = frozenset(("entity_GetBlip", "unit_GetBlip"))
FN_ALLY = frozenset(("l_IsAlly", "l_IsEnemy", "l_IsNeutral"))

FN_ALL = frozenset().union(FN_ARMY_LUA_OUT, FN_ARMY_LUA_IN, FN_EFFECT,
                            FN_WEAPON, FN_BLIP, FN_ALLY)
FN_ALL_SORTED = sorted(FN_ALL, key=len, reverse=True)
FUNC_DEF = re.compile(r"\b(" + "|".join(FN_ALL_SORTED) + r")\s*\(")


def fingerprint(lines: list[str], idx: int, radius: int = 4) -> str:
    lo = max(0, idx - radius)
    hi = min(len(lines), idx + radius + 1)
    c = " ".join(" ".join(lines[lo:hi]).split())
    return hashlib.sha1(c.encode()).hexdigest()[:12]


def enc_fn(lines: list[str], idx: int) -> str:
    for i in range(idx, max(-1, idx - 100), -1):
        raw = lines[i].strip()
        if not raw or raw[0] in "#/":
            continue
        m = re.match(
            r"^(?:static\s+)?[\w]+[\w:<>,\s*&]*?\b([\w~]+)\s*\([^)]*\)\s*$", raw)
        if not m:
            m = re.match(
                r"^(?:static\s+)?[\w:<>,&*~\s]+?\b([\w~]+)\s*\([^)]*$", raw)
        if m and m.group(1) not in (
                "if", "for", "while", "switch", "return",
                "else", "case", "goto", "assert", "sizeof"):
            return m.group(1)
    return "?"


def scan() -> list[tuple]:
    sites: list[tuple] = []

    for pat in ("*.cpp", "*.hpp"):
        for path in sorted((REPO / "src").rglob(pat)):
            rel = path.relative_to(REPO).as_posix()
            scan_file(rel, path, sites)
    return dedup_sites(sites)


def scan_file(rel: str, path: pathlib.Path, sites: list[tuple]):
    text = path.read_text(errors="ignore", encoding="utf-8")
    lines = text.splitlines()

    for i, line in enumerate(lines):
        s = line.strip()
        if not s or s.startswith("//") or s.startswith("#"):
            continue
        if s.startswith("#"):
            continue

        if RESOLVE_ARMY.search(s):
            sites.append(make(rel, i, lines, "lua->cpp", "army",
                              "resolve_army", "via resolve_army wrapper"))
            continue
        if RESOLVE_BONE.search(s):
            sites.append(make(rel, i, lines, "lua->cpp", "bone",
                              "resolve_bone_index",
                              "0-based both sides via resolve_bone_index"))
            continue

        fdm = FUNC_DEF.search(s)
        if fdm:
            fname = fdm.group(1)
            if not re.search(
                    r'(?:^|static\s+|int\s+|i32\s+|void\s+)'
                    + re.escape(fname) + r'\s*\(', s):
                continue
            if not s.rstrip().endswith("{"):
                continue

            if fname in FN_ARMY_LUA_OUT:
                d, k = "cpp->lua", "army"
            elif fname in FN_ARMY_LUA_IN:
                d, k = "lua->cpp", "army"
            elif fname in FN_EFFECT:
                d, k = "lua->cpp", "army"
            elif fname in FN_WEAPON:
                d, k = "lua->cpp", "weapon"
            elif fname in FN_BLIP:
                d, k = "lua->cpp", "army"
            elif fname in FN_ALLY:
                d, k = "lua->cpp", "army"
            else:
                continue

            conv = "none"
            for j in range(i + 1, min(len(lines), i + 35)):
                js = lines[j].strip()
                cm = re.search(r"[+\-]\s*1\b", js)
                if cm:
                    conv = cm.group(0).replace(" ", "")
                    break

            sites.append(make(rel, i, lines, d, k, conv, ""))
            continue

        if LUA_READ_CONV.search(s):
            nearby = " ".join(lines[max(0, i - 3):min(len(lines), i + 4)])
            if re.search(r"\bbone\b", nearby, re.IGNORECASE):
                k = "bone"
            elif re.search(r"\bweapon\b", nearby, re.IGNORECASE):
                k = "weapon"
            else:
                k = "army"
            cm = re.search(r"[+\-]\s*1\b", s)
            conv = cm.group(0).replace(" ", "") if cm else "none"
            sites.append(make(rel, i, lines, "lua->cpp", k, conv, ""))
            continue

        if LUA_PUSH_CONV.search(s):
            cm = re.search(r"[+\-]\s*1\b", s)
            conv = cm.group(0).replace(" ", "") if cm else "none"
            sites.append(make(rel, i, lines, "cpp->lua", "army", conv, ""))
            continue

        if LUA_PUSH_DOC.search(s):
            prev = lines[i - 1].strip() if i > 0 else ""
            if DOC_1BASED.search(prev):
                if re.search(r"(?:army\s*\(\s*\)|brain->index\s*\(\s*)", s):
                    cm = re.search(r"[+\-]\s*1\b", s)
                    conv = cm.group(0).replace(" ", "") if cm else "none"
                    sites.append(make(rel, i, lines, "cpp->lua", "army", conv, ""))


def make(rel, i, lines, direction, kind, conversion, note):
    return (rel, i + 1, direction, kind, conversion,
            enc_fn(lines, i), fingerprint(lines, i), note)


def dedup_sites(sites: list[tuple]) -> list[tuple]:
    deduped: list[tuple] = []
    seen: set[tuple[str, str]] = set()
    for s in sorted(sites, key=lambda s: (s[0], s[1])):
        k = (s[0], s[6])
        if k in seen:
            continue
        seen.add(k)
        deduped.append(s)
    return deduped


def load_audit() -> dict[tuple[str, str], list[str]]:
    """The list, by file and fingerprint. Columns: file, fingerprint, disposition, note."""
    rows: dict[tuple[str, str], list[str]] = {}
    if not AUDIT.exists():
        return rows
    for raw in AUDIT.read_text(encoding="utf-8").splitlines():
        if not raw.strip() or raw.startswith("#"):
            continue
        cols = raw.split("\t")
        if len(cols) >= 4:
            rows[(cols[0], cols[1])] = cols[2:]
    return rows


def fmt_row(site, audit):
    rel, ln, direction, kind, conv, fn, fpr, _ = site
    k = (rel, fpr)
    if k in audit:
        rec = audit[k]
        disp, note = rec[0], rec[1] if len(rec) > 1 else ""
    else:
        disp, note = "open", "UNCLASSIFIED"
    return "\t".join([rel, str(ln), direction, kind, conv, fn, fpr, disp, note])


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--check", action="store_true")
    ap.add_argument("-v", "--verbose", action="store_true",
                    help="show full output even in check mode")
    args = ap.parse_args()

    sites = scan()
    audit = load_audit()

    def key(s): return (s[0], s[6])

    unclassified = [s for s in sites if key(s) not in audit]

    dirs = Counter(f"{s[2]} {s[3]}" for s in sites)

    if not args.check or args.verbose:
        print("file\tline\tdirection\tkind\tconversion\tfunction\tfingerprint\t"
              "disposition\tnote")
        for s in sorted(sites, key=lambda s: (s[0], s[1])):
            print(fmt_row(s, audit))

    if not args.check:
        dir_summary = ", ".join(f"{v} {k}" for k, v in sorted(dirs.items()))
        print(f"\n# {len(sites)} sites detected ({dir_summary}), "
              f"{len(unclassified)} unclassified", file=sys.stderr)
        return 0

    if unclassified:
        print("INDEX-BASE AUDIT: unclassified sites found.\n"
              "Add rows to tests/data/index-base-audit.tsv.")
        for s in sorted(unclassified, key=lambda s: (s[0], s[1])):
            rel, ln, d, k, c, fn, fpr, _ = s
            print(f"  {rel}:{ln}  {fn}()  {d} {k} conv={c}  fp={fpr}")
        return 1

    stale = [k for k in audit if k not in {key(s) for s in sites}]
    if stale:
        print("INDEX-BASE AUDIT: stale ledger rows (code moved/removed).")
        for rel, fpr in stale:
            print(f"  {rel}  fp={fpr}")
        return 1

    dir_summary = ", ".join(f"{v} {k}" for k, v in sorted(dirs.items()))
    print(f"index-base audit: {len(sites)} detected ({dir_summary}), "
          f"{len(sites)} matched.")
    print("  KNOWN BLIND SPOTS: indices via helpers, typedefs, templates, "
          "accessors, macros, and effect functions with no +/-1.")
    print("  This is a TEXT-SCANNER ratchet, NOT an exhaustive certificate.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
