#!/usr/bin/env python3
"""Which part of the engine includes which other one, held against
tests/data/include-boundary.tsv.

  report   all of it, for reading
  capture  write the file anew
  check    the test

A part is a folder of src/, and each is a library of its own in CMake. Three kinds of
includes are forbidden: core -> lua/test, ui -> renderer/sim and map/audio -> sim. Those that
are there already are in the file; they may get fewer and never more. Any other new one fails
as well until the file is written again, so that somebody looks at it.

The renderer draws from pictures of the match (src/picture) and cannot reach the match itself:
of the simulation it may include the headers in PLAIN_SIM, which know nothing of a match, and
name nothing that is not in them. No file is excepted.

It counts files and not lines: a file that is over the line may take a second header from
there. An include without a folder, such as lua.h, belongs to no part.
"""

from __future__ import annotations

import argparse
import os
import re
import sys
from collections import defaultdict
from pathlib import Path

SRC = "src"
BASELINE = "tests/data/include-boundary.tsv"

# The libraries, in the order of CMakeLists.txt.
LAYERS = [
    "core", "vfs", "map", "sim", "picture", "audio",
    "video", "ui", "renderer", "lua", "blueprints", "app",
    # These two know nothing of the engine, so that they can be tested without files, a window
    # or Lua.
    "config", "platform", "content", "bootstrap",
    # Runs our own .lua files that are packed into the program.
    "scripts",
    # Our tests within the program. No library, they are built into it.
    "diagnostics",
]

# Files directly in src/.
ROOT_FILE_LAYER = {
    "main.cpp": "app",
    "setup_screen.cpp": "app",
    "setup_screen.hpp": "app",
    "start_notice.hpp": "app",
    "match_beat.cpp": "app",
    "match_beat.hpp": "app",
    "windowed_session.cpp": "app",
    "windowed_session.hpp": "app",
    "boot_context.hpp": "app",
}

# (from, to). For renderer -> sim see match_in_renderer().
FORBIDDEN = [
    ("core", "lua"),
    ("core", "diagnostics"),
    ("ui", "renderer"),
    ("ui", "sim"),
    ("map", "sim"),
    ("audio", "sim"),
]

# The setup screen has to work without the game's files. config and platform know nothing of the
# engine. content may use core, vfs and config, because it opens archives to see whether they
# are a game, but neither the simulation nor Lua nor the renderer.
_ENGINE = ["vfs", "map", "sim", "audio", "video", "ui",
           "renderer", "lua", "blueprints", "app", "diagnostics"]
FORBIDDEN += (
    [("config", t) for t in _ENGINE + ["platform", "content", "bootstrap"]]
    + [("platform", t) for t in _ENGINE + ["config", "content", "bootstrap"]]
    + [("content", t) for t in ["sim", "lua", "renderer", "ui", "map",
                                "audio", "video", "app", "blueprints",
                                "bootstrap", "diagnostics"]]
    # The setup screen has Lua, controls and sound, but never a simulation.
    + [("bootstrap", t) for t in ["sim", "blueprints", "map", "diagnostics"]]
)

INCLUDE_RE = re.compile(r'^\s*#\s*include\s*"([^"]+)"')


def layer_of(relpath: str) -> str | None:
    """The layer of a path below src/, or None."""
    head, _, tail = relpath.partition("/")
    if tail:
        return head if head in LAYERS else None
    return ROOT_FILE_LAYER.get(relpath)


def target_layer(include: str) -> str | None:
    """The layer that an #include names, or None if it is the same one or not ours."""
    head, _, tail = include.partition("/")
    if tail:
        return head if head in LAYERS else None
    return ROOT_FILE_LAYER.get(include)


def check_layers_known(root: str = SRC) -> list[str]:
    """Folders that are not in the list. Without this a new one would be passed over in
    silence.
    """
    unknown = []
    for name in sorted(os.listdir(root)):
        full = os.path.join(root, name)
        if not os.path.isdir(full) or name in LAYERS:
            continue
        if any(f.endswith((".cpp", ".hpp", ".h"))
               for _d, _s, fs in os.walk(full) for f in fs):
            unknown.append(name)
    return unknown


def sources(root: str = SRC):
    for dirpath, _dirs, files in os.walk(root):
        for f in sorted(files):
            if f.endswith((".cpp", ".hpp", ".h")):
                yield Path(dirpath, f).relative_to(root).as_posix()


def scan(root: str = SRC) -> dict[tuple[str, str], set[str]]:
    """{(from, to): files}."""
    edges: dict[tuple[str, str], set[str]] = defaultdict(set)
    for rel in sources(root):
        src_layer = layer_of(rel)
        if src_layer is None:
            continue
        with open(os.path.join(root, rel), errors="replace", encoding="utf-8") as fh:
            for line in fh:
                m = INCLUDE_RE.match(line)
                if not m:
                    continue
                dst = target_layer(m.group(1))
                if dst is not None and dst != src_layer:
                    edges[(src_layer, dst)].add(rel)
    return edges


# What of sim/ knows nothing of a match: how bones, meshes and skirts are, the names of an
# emitter's parameters, and what a script can wait for.
PLAIN_SIM = {"bone_data", "copied_pose", "effect_changes", "emitter_params", "mat4", "scm_parser",
             "skirt", "vectors", "waitable"}
SIM_NAME_RE = re.compile(r"(?<!\w)sim::(\w+)")
WORD_RE = re.compile(r"\w+")


def code_of(path: str) -> str:
    """The text without comments."""
    with open(path, errors="replace", encoding="utf-8") as fh:
        text = fh.read()
    return re.sub(r"//[^\n]*|/\*.*?\*/", "", text, flags=re.S)


def sim_header(include: str) -> str | None:
    head, _, tail = include.partition("/")
    return tail.removesuffix(".hpp") if head == "sim" else None


def match_in_renderer(root: str = SRC) -> list[str]:
    """Every way from renderer/ and the plain headers to the match."""
    found, known = [], set()
    plain = [f"sim/{name}.hpp" for name in sorted(PLAIN_SIM)
             if os.path.exists(os.path.join(root, f"sim/{name}.hpp"))]
    for rel in plain:
        known |= set(WORD_RE.findall(code_of(os.path.join(root, rel))))
    for rel in plain + [r for r in sources(root) if layer_of(r) == "renderer"]:
        path = os.path.join(root, rel)
        with open(path, errors="replace", encoding="utf-8") as fh:
            includes = [m.group(1) for m in map(INCLUDE_RE.match, fh) if m]
        for include in includes:
            header = sim_header(include)
            if header is not None and header not in PLAIN_SIM:
                found.append(f"{rel} includes {include}")
        if rel not in plain:
            for name in sorted(set(SIM_NAME_RE.findall(code_of(path))) - known):
                found.append(f"{rel} names sim::{name}")
    return found


def load_baseline(path: str = BASELINE):
    edges: dict[tuple[str, str], set[str]] = defaultdict(set)
    if not os.path.exists(path):
        return None
    with open(path, encoding="utf-8") as fh:
        for line in fh:
            line = line.rstrip("\n")
            if not line or line.startswith("#"):
                continue
            kind, a, b, c = line.split("\t")
            if kind == "edge":
                edges[(a, b)].add(c)
    return edges


def write_baseline(edges, path: str = BASELINE) -> None:
    with open(path, "w", encoding="utf-8") as fh:
        fh.write("# Cross-layer include edges under src/. Generated by tools/include_boundary.py;\n"
                 "# re-capture with `python3 tools/include_boundary.py capture`.\n"
                 "# Columns: kind\tfrom\tto\tfile\n")
        for (a, b) in sorted(edges):
            for f in sorted(edges[(a, b)]):
                fh.write(f"edge\t{a}\t{b}\t{f}\n")


def cmd_report(args) -> int:
    edges = scan(args.root)

    print("Cross-layer includes under src/ "
          f"({sum(len(v) for v in edges.values())} file->layer edges, "
          f"{len(edges)} distinct layer pairs)\n")

    by_src: dict[str, list] = defaultdict(list)
    for (a, b), files in edges.items():
        by_src[a].append((b, files))
    for a in sorted(by_src):
        print(f"  {a}")
        for b, files in sorted(by_src[a], key=lambda kv: -len(kv[1])):
            mark = "  <-- forbidden" if (a, b) in FORBIDDEN else ""
            print(f"      -> {b:12s} {len(files):3d}{mark}")
        print()

    print("Named classes:")
    total = 0
    for (a, b) in FORBIDDEN:
        files = edges.get((a, b), set())
        total += len(files)
        print(f"  {a} -> {b:10s} {len(files)}")
        for f in sorted(files):
            print(f"       {f}")
    print(f"  ({total} files across the named classes)\n")

    print("From the renderer to the match:")
    for line in match_in_renderer(args.root) or ["none"]:
        print(f"  {line}")
    return 0


def cmd_capture(args) -> int:
    edges = scan(args.root)
    write_baseline(edges, args.baseline)
    print(f"wrote {args.baseline}: "
          f"{sum(len(v) for v in edges.values())} edge rows")
    return 0


def cmd_check(args) -> int:
    base_edges = load_baseline(args.baseline)
    if base_edges is None:
        print(f"FAIL: no baseline at {args.baseline}; run `capture` first.")
        return 1

    unknown = check_layers_known(args.root)
    if unknown:
        print("FAIL: src/ subdirectories that are not declared layers: "
              + ", ".join(unknown))
        print("  They contain source but are INVISIBLE to this gate. Add them "
              "to LAYERS in tools/include_boundary.py and re-capture.")
        return 1

    edges = scan(args.root)
    errors: list[str] = [f"the renderer reaches the match: {line}" for line in match_in_renderer(args.root)]
    drift: list[str] = []

    # These may get fewer and never more.
    for (a, b) in FORBIDDEN:
        new = edges.get((a, b), set()) - base_edges.get((a, b), set())
        for f in sorted(new):
            errors.append(f"new forbidden include {a} -> {b}: {f}")

    # Any other change has to be looked at. Fewer is good, but it fails as well until the
    # baseline is written again, or it could grow back.
    tightened: list[str] = []
    for key in sorted(set(edges) | set(base_edges)):
        added = edges.get(key, set()) - base_edges.get(key, set())
        removed = base_edges.get(key, set()) - edges.get(key, set())
        if key in FORBIDDEN:
            added = set()           # already reported as a hard error above
            for f in sorted(removed):
                tightened.append(f"{key[0]} -> {key[1]}: {f}")
            removed = set()
        for f in sorted(added):
            drift.append(f"+ {key[0]} -> {key[1]}: {f}")
        for f in sorted(removed):
            drift.append(f"- {key[0]} -> {key[1]}: {f}")

    for line in tightened:
        print(f"TIGHTEN  removed {line}")

    for line in drift:
        print(f"DRIFT  {line}")
    for line in errors:
        print(f"ERROR  {line}")

    if errors:
        print(f"\nFAIL: {len(errors)} new forbidden dependency/-ies. "
              "These classes may shrink, never grow.")
        return 1
    if tightened and not drift:
        print(f"\nFAIL (good news): {len(tightened)} forbidden dependency/-ies "
              "removed. Re-capture so the ratchet keeps the ground it gained:\n"
              "  python3 tools/include_boundary.py capture")
        return 1
    if drift:
        print(f"\nFAIL: {len(drift)} baseline drift(s). If the change is "
              f"intended, re-capture:\n"
              f"  python3 tools/include_boundary.py capture\n"
              "and let the diff to tests/data/include-boundary.tsv be reviewed.")
        return 1
    print("OK: cross-layer include set matches the baseline.")
    return 0


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--baseline", default=BASELINE)
    ap.add_argument("--root", default=SRC,
                    help="source root to scan (tests point this at a fixture)")
    sub = ap.add_subparsers(dest="cmd", required=True)
    sub.add_parser("report").set_defaults(fn=cmd_report)
    sub.add_parser("capture").set_defaults(fn=cmd_capture)
    sub.add_parser("check").set_defaults(fn=cmd_check)
    args = ap.parse_args()
    return args.fn(args)


if __name__ == "__main__":
    sys.exit(main())
