#!/usr/bin/env python3
"""No key of the game's key map may also be asked for by our own code, or one press would do
two things. All code under src/ is searched for keys that are asked for by name, each is
turned into the game's name for it in the same way as the engine does it
(audit_keymap_vocabulary.py), and none of these may be bound. Shift, Ctrl, Alt and Cmd may
be asked for.
What counts: a line with glfwGetKey or is_key_pressed and a GLFW_KEY_, or a list of two such
names in one line. A single name elsewhere only translates an event. A key that is worked
out by numbers cannot be found here; for that there is --deshadow-test.
Exit codes:
  0   none
  1   some, each with what it would hide
  2   it could not be checked
  77  no game
"""

import argparse
import os
import re
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)

import audit_keymap_vocabulary as akv  # noqa: E402

REPO = os.path.dirname(HERE)

GLFW_HEADER = ("include", "GLFW", "glfw3.h")
GLFW_INCLUDE = None  # --glfw-include, from CMake; without it the usual places are tried


def glfw_headers():
    """Where GLFW's header can be: where the caller says, as the build says, or beside a build."""
    if GLFW_INCLUDE:
        yield os.path.join(GLFW_INCLUDE, *GLFW_HEADER[1:])
        return
    for build in ("build-rel", "build"):
        cache = os.path.join(REPO, build, "CMakeCache.txt")
        if os.path.isfile(cache):
            m = re.search(r"^glfw3_DIR:PATH=(.+)/share/glfw3$",
                          open(cache, errors="replace", encoding="utf-8").read(), re.M)
            if m:
                yield os.path.join(m.group(1), *GLFW_HEADER)
        yield os.path.join(REPO, build, "vcpkg_installed", "arm64-osx", *GLFW_HEADER)


def presses_keys(rel):
    """The tests press keys and do not wait for any."""
    return rel.startswith("src/diagnostics/") or rel.endswith("_gate.cpp")

MODIFIERS = ("LEFT_SHIFT", "RIGHT_SHIFT", "LEFT_CONTROL", "RIGHT_CONTROL",
             "LEFT_ALT", "RIGHT_ALT", "LEFT_SUPER", "RIGHT_SUPER",
             "CAPS_LOCK", "NUM_LOCK", "SCROLL_LOCK")

POLL_RE = re.compile(r"\bglfwGetKey\s*\(|\bis_key_pressed\s*\(")
TOKEN_RE = re.compile(r"\bGLFW_KEY_(\w+)")


class Broken(Exception):
    pass


def glfw_constants():
    """The numbers, from that header."""
    for path in glfw_headers():
        if os.path.isfile(path):
            out = {}
            for m in re.finditer(r"#define\s+GLFW_KEY_(\w+)\s+(0x[0-9A-Fa-f]+|\d+)",
                                 open(path, encoding="utf-8").read()):
                out[m.group(1)] = int(m.group(2), 0)
            if len(out) < 100:
                raise Broken(f"parsed only {len(out)} GLFW_KEY_ defines from "
                             f"{path}; the header has 122")
            return out, path
    raise Broken("no vcpkg GLFW header found at any candidate path — "
                 "configure a build tree first")


def glfw_to_vk_table():
    """GLFW's number to Windows' number, from the engine's own function."""
    path = akv.DEFAULT_KEYMAP_SOURCE
    src = open(path, encoding="utf-8", errors="replace").read()
    body = akv.function_body(src, "glfw_key_to_vk", path)
    pairs = re.findall(r"\{\s*(\d+)\s*,\s*(0x[0-9A-Fa-f]+)\s*\}", body)
    if len(pairs) < 50:
        raise Broken(f"parsed only {len(pairs)} GLFW->VK rows out of {path}")
    if "return key" not in body:
        raise Broken("no identity fall-through in glfw_key_to_vk()")
    table = {int(g): int(v, 16) for g, v in pairs}
    return table


def vk_of(glfw_code, table):
    return table.get(glfw_code, glfw_code)  # the identity fall-through


def main():
    global GLFW_INCLUDE
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--glfw-include", help="the folder that has GLFW/glfw3.h")
    GLFW_INCLUDE = ap.parse_args().glfw_include
    archives = akv.game_archives()
    if not archives:
        print("SKIPPED: no game install found — set OSC_FA_PATH and/or "
              "OSC_FAF_PATH. This audit reads the shipped keymaps out of "
              "gamedata/lua.scd and gamedata/lua.nx2.")
        return 77

    try:
        constants, header = glfw_constants()
        vk_table = glfw_to_vk_table()
    except Broken as e:
        print(f"AUDIT ERROR: {e}", file=sys.stderr)
        return 2

    try:
        name_tables = akv.key_name_tables()
        rows = akv.shipped_bindings()
    except akv.AuditBroken as e:
        print(f"AUDIT ERROR: {e}", file=sys.stderr)
        return 2

    # name -> (game, file, table, whole key)
    bound_bases = {}
    for game, member, table, key in rows:
        base = key.split("-")[-1]
        bound_bases.setdefault(base, []).append((game, member, table, key))

    # (file, line, names, whether the line asks)
    src_files = []
    for root, _dirs, files in os.walk(os.path.join(REPO, "src")):
        for f in files:
            if f.endswith((".cpp", ".hpp")):
                src_files.append(os.path.join(root, f))

    sites = []  # (rel, lineno, token, polling)
    for path in sorted(src_files):
        rel = os.path.relpath(path, REPO)
        if presses_keys(rel):
            continue
        text = open(path, encoding="utf-8", errors="replace").read()
        for lineno, raw in enumerate(text.split("\n"), 1):
            line = raw.split("//")[0]  # strip line comments
            tokens = TOKEN_RE.findall(line)
            if not tokens:
                continue
            polling = bool(POLL_RE.search(line))
            # A single name in a line that does not ask only translates an event, and so do the
            # two ends of a range. A list of them is something that is asked for.
            if not polling and not (len(tokens) >= 2 and "," in line):
                continue
            # The function itself names no key.
            if "is_key_pressed(int" in line:
                continue
            for tok in tokens:
                sites.append((rel, lineno, tok, polling))

    violations = []   # (rel, lineno, token, name, shadowed bindings)
    allowed = 0
    for rel, lineno, tok, polling in sites:
        if tok in MODIFIERS:
            allowed += 1  # modifier reads are never shadows
            continue
        # Any other key is a fault, also when nothing is bound to it now.
        code = constants.get(tok)
        name = None
        shadows = []
        if code is not None:
            vk = vk_of(code, vk_table)
            # The names differ between the games, so any of them counts.
            names = {t.get(vk) for t in name_tables.values()} - {None}
            for n in sorted(names):
                if n in bound_bases:
                    name = n
                    shadows = bound_bases[n]
                    break
            if name is None and names:
                name = sorted(names)[0]
        violations.append((rel, lineno, tok, name, shadows))

    shadowed = sorted({key for _r, _l, _t, _n, sh in violations
                       for (_g, _m, _tb, key) in sh})

    print(f"poll sites        : {len(sites)} GLFW_KEY_ reference(s) in polled "
          f"lines under src/ ({allowed} allowed: modifier reads)")
    print(f"shipped bindings  : {len(rows)} over {len(archives)} install(s) "
          f"(header: {os.path.relpath(header, REPO)})")

    if violations:
        print()
        print(f"FAIL: {len(violations)} key poll(s) outside the whitelist; "
              f"{len(shadowed)} shipped binding(s) shadowed:")
        for rel, lineno, tok, name, sh in violations:
            what = f"retail name {name!r}" if name else "no retail name"
            print(f"  {rel}:{lineno}: GLFW_KEY_{tok} — {what}, "
                  f"shadows {len(sh)} binding(s)")
            for g, m, tb, key in sh[:12]:
                print(f"      {g}:{m.split('/')[-1]}:{tb}['{key}']")
            if len(sh) > 12:
                print(f"      ... and {len(sh) - 12} more")
        print()
        print("A C++ poll and the keymap both act on the same press: the "
              "action fires twice, or the poll wins and a user's rebinding "
              "silently does nothing. Route the behaviour through the keymap "
              "(a console verb) or delete the poll.")
        return 1

    print(f"OK: no C++ key poll shadows any of the {len(rows)} shipped "
          f"bindings. The double-fire this audit exists to reject needs one "
          f"poll and one binding on the same key; the poll side is empty.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
