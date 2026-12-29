#!/usr/bin/env python3
"""Every key that the game's key maps name is one that our engine can name.

lua/keymap/defaultKeyMap.lua ties names such as 'Ctrl-Shift-1' to actions, and the
engine makes such a name of each key that is pressed (src/ui/keymap.cpp). If it writes
one in another way the key does nothing, and nothing complains.

For every key in every defaultKeyMap and debugKeyMap of both games, it checks that the
engine knows the modifiers (Ctrl, Shift, Alt) and the key itself. What the engine can
name is worked out as the engine does it:

    glfw_to_key_name(key, mods) = modifiers .. keyNames[ glfw_key_to_vk(key) ]

with the table glfw_key_to_vk from our source and keyNames.lua from the game.

Exit codes:
  0   all are known
  1   some are not, and are listed
  2   it could not be checked
  77  no game

  python3 tools/audit_keymap_vocabulary.py
  python3 tools/audit_keymap_vocabulary.py --keymap-source /tmp/candidate.cpp
"""

import argparse
import os
import re
import sys
import zipfile


class AuditBroken(Exception):
    """It could not be checked: exit code 2."""

REPO = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
DEFAULT_KEYMAP_SOURCE = os.path.join(REPO, "src", "ui", "keymap.cpp")

# Where the key maps are. FAF has three, and the player chooses.
KEYMAP_MEMBERS = (
    "lua/keymap/defaultKeyMap.lua",
    "lua/keymap/hotbuildKeyMap.lua",
    "lua/keymap/alternativeKeyMap.lua",
)

MODIFIER_TOKENS = ("Ctrl", "Shift", "Alt")


# -- What the games bind --

def game_archives():
    """(name, path) of every installation that is there."""
    out = []
    fa = os.environ.get("OSC_FA_PATH")
    if fa and os.path.isfile(os.path.join(fa, "gamedata", "lua.scd")):
        out.append(("vanilla", os.path.join(fa, "gamedata", "lua.scd")))
    faf = os.environ.get("OSC_FAF_PATH")
    if faf and os.path.isfile(os.path.join(faf, "gamedata", "lua.nx2")):
        out.append(("faf", os.path.join(faf, "gamedata", "lua.nx2")))
    return out


def balanced_table(text, open_brace_idx):
    depth = 0
    for j in range(open_brace_idx, len(text)):
        if text[j] == "{":
            depth += 1
        elif text[j] == "}":
            depth -= 1
            if depth == 0:
                return text[open_brace_idx + 1:j]
    raise ValueError("unbalanced table literal")


def parse_key_tables(text):
    """{table: [keys]} for every table whose name ends in KeyMap."""
    out = {}
    for m in re.finditer(r"^\s*(\w*[Kk]ey[Mm]ap)\s*=\s*\{", text, re.M):
        body = balanced_table(text, m.end() - 1)
        keys = re.findall(r"\[\s*'([^']*)'\s*\]\s*=\s*'[^']*'", body)
        if keys:
            out.setdefault(m.group(1), []).extend(keys)
    return out


def shipped_bindings():
    """(game, file, table, key) for all of them."""
    rows = []
    for label, arch in game_archives():
        with zipfile.ZipFile(arch) as z:
            names = {n.lower(): n for n in z.namelist()}
            for member in KEYMAP_MEMBERS:
                real = names.get(member.lower())
                if not real:
                    continue
                text = z.read(real).decode("latin-1")
                tables = parse_key_tables(text)
                if not tables:
                    raise AuditBroken(
                        f"{label}:{member} parsed to zero key tables — the "
                        f"parser is broken, not the corpus")
                for tname, keys in tables.items():
                    for k in keys:
                        rows.append((label, member, tname, k))
    return rows


# -- What the engine can name --

def function_body(src, name, path):
    # The function itself and not a call: a `{` follows its parameters.
    m = re.search(r"^[^\n;{}]*\b%s\s*\([^)]*\)\s*(?:const\s*)?\{"
                  % re.escape(name), src, re.M)
    if not m:
        raise AuditBroken(f"no {name}() in {path}")
    return balanced_table(src, m.end() - 1)


def reachable_vks(path):
    """Every number of Windows that glfw_key_to_vk() can give: its table, and what it passes on
    unchanged (digits, letters, the blank). Both have to be found.
    """
    src = open(path, "r", encoding="utf-8", errors="replace").read()
    body = function_body(src, "glfw_key_to_vk", path)

    pairs = re.findall(r"\{\s*(\d+)\s*,\s*(0x[0-9A-Fa-f]+)\s*\}", body)
    if len(pairs) < 50:
        raise AuditBroken(
            f"parsed only {len(pairs)} GLFW->VK rows out of {path}; the parser "
            "no longer matches the source and would pass vacuously")
    if "return key" not in body:
        raise AuditBroken(
            f"no identity fall-through (`return key`) in glfw_key_to_vk() in "
            f"{path}; letters and digits reach their VK through it, so without "
            "it this audit would be measuring a third of the real vocabulary")

    vks = {int(vk, 16) for _glfw, vk in pairs}
    vks |= set(range(0x30, 0x3A))   # 0-9, identity
    vks |= set(range(0x41, 0x5B))   # A-Z, identity
    vks.add(0x20)                   # space, identity
    return vks


def emitted_modifiers(path):
    """The beginnings that key_name() adds: Ctrl-, Shift-, Alt-."""
    src = open(path, "r", encoding="utf-8", errors="replace").read()
    body = function_body(src, "KeyMapRegistry::key_name", path)
    mods = {lit[:-1] for lit in re.findall(r'name\s*\+=\s*"([^"]+)"', body)
            if lit.endswith("-")}
    if not mods:
        raise AuditBroken(
            f"parsed no modifier prefixes out of {path}; every multi-modifier "
            "binding would be judged against an empty set")
    return mods


def key_name_tables():
    """{number: name}, from the file that the engine loads. FAF has one of its own, with one
    name more (Chevron).
    """
    out = {}
    fa = os.environ.get("OSC_FA_PATH")
    faf = os.environ.get("OSC_FAF_PATH")
    sources = {
        "vanilla": [os.path.join(fa or "", "gamedata", "mohodata.scd")],
        # The last one counts, so FAF's comes last.
        "faf": [os.path.join(fa or "", "gamedata", "mohodata.scd"),
                os.path.join(faf or "", "gamedata", "lua.nx2")],
    }
    for label, archives in sources.items():
        names = {}
        for arch in archives:
            if not os.path.isfile(arch):
                continue
            with zipfile.ZipFile(arch) as z:
                real = {n.lower(): n for n in z.namelist()}.get(
                    "lua/keymap/keynames.lua")
                if not real:
                    continue
                text = z.read(real).decode("latin-1")
                for hexcode, name in re.findall(
                        r"\[\s*'([0-9A-Fa-f]+)'\s*\]\s*=\s*'([^']*)'", text):
                    code = int(hexcode, 16)
                    if 0x00 <= code <= 0xFF:   # the exe's own validator
                        names[code] = name
        if names:
            if len(names) < 100:
                raise AuditBroken(
                    f"{label}: parsed only {len(names)} entries out of "
                    "lua/keymap/keyNames.lua; the real file has 165")
            out[label] = names
    return out


def emitted_vocabulary(keymap_source, key_names):
    """The names that the engine can give in one game."""
    vocab = {key_names[vk] for vk in reachable_vks(keymap_source)
             if vk in key_names}
    if len(vocab) < 40:
        raise AuditBroken(
            f"composed only {len(vocab)} emittable key names; the two hops no "
            "longer connect and this audit would pass vacuously")
    return vocab



def main():
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--keymap-source", default=DEFAULT_KEYMAP_SOURCE,
                    help="C++ file holding glfw_to_key_name() (default: "
                         "src/ui/keymap.cpp)")
    ap.add_argument("--quiet", action="store_true")
    args = ap.parse_args()

    archives = game_archives()
    if not archives:
        print("SKIPPED: no game install found — set OSC_FA_PATH and/or "
              "OSC_FAF_PATH (see .opensupcom.env). This audit reads the "
              "shipped keymap out of gamedata/lua.scd and gamedata/lua.nx2.")
        return 77

    mods = emitted_modifiers(args.keymap_source)
    name_tables = key_name_tables()
    rows = shipped_bindings()

    missing = {g for g, _, _, _ in rows} - set(name_tables)
    if missing:
        raise AuditBroken(
            f"found shipped key maps for {sorted(missing)} but no "
            "lua/keymap/keyNames.lua for them — the engine loads that file at "
            "runtime, so without it there is no vocabulary to check against")

    vocab = {g: emitted_vocabulary(args.keymap_source, t)
             for g, t in name_tables.items()}

    if not args.quiet:
        for g in sorted(vocab):
            print(f"engine vocabulary : {g}: {len(vocab[g])} base names from "
                  f"{len(name_tables[g])} keyNames.lua entries reachable "
                  f"through glfw_key_to_vk(), modifiers {sorted(mods)}")
        print(f"shipped bindings  : {len(rows)} over "
              f"{len({(g, m, t) for g, m, t, _ in rows})} tables in "
              f"{len(archives)} install(s)")

    bad = []
    for game, member, table, key in rows:
        parts = key.split("-")
        base, prefixes = parts[-1], parts[:-1]
        unknown_mods = [p for p in prefixes if p not in mods]
        if unknown_mods or base not in vocab[game]:
            bad.append((game, member, table, key, base, unknown_mods))

    if bad:
        print()
        print(f"FAIL: {len(bad)} of {len(rows)} shipped bindings name a key "
              f"this engine cannot emit.")
        print("Each one is silently dead: the key is pressed, a different "
              "name is produced, no binding matches, nothing runs.")
        print()
        by_base = {}
        for game, member, table, key, base, um in bad:
            by_base.setdefault((base, tuple(um)), []).append(
                f"{game}:{member.split('/')[-1]}:{table}['{key}']")
        for (base, um), where in sorted(by_base.items()):
            what = f"base name {base!r}" if not um else \
                   f"base {base!r} + unknown modifier(s) {list(um)}"
            print(f"  {what}  ({len(where)} binding(s))")
            for w in sorted(where):
                print(f"      {w}")
        print()
        print("The authority for these names is lua/keymap/keyNames.lua in "
              "mohodata.scd, which is keyed by Windows virtual-key code in "
              "hex. Conform to it rather than inventing spellings.")
        return 1

    if not args.quiet:
        print(f"OK: all {len(rows)} shipped bindings resolve.")
    return 0


if __name__ == "__main__":
    try:
        sys.exit(main())
    except AuditBroken as e:
        print(f"AUDIT ERROR: {e}", file=sys.stderr)
        sys.exit(2)
