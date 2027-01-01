#!/usr/bin/env python3
"""What changes the match from outside of the simulation.

    python3 tools/audit_sim_writes.py            each place
    python3 tools/audit_sim_writes.py --check    red for one that is not in tests/data/sim-writes.tsv,
                                                 and for a row of it without a place

Everything that a player does goes through SimState::send_input or take_input, or a replay and a network match would miss
it. So the interface, the renderer and the frame loop call no other method of the simulation that can change it, but for
the rows of the table, each with its reason.

It goes by names: the methods of the classes in STATE that are not const, for which there is no const one beside them, and
lua_state(), which hands out the scripts of the simulation. A name that a class of another folder has as well counts when
the variable before it holds something of the simulation. What it cannot see is a free function that changes the match;
those that take a SimState or a unit stand in src/lua, and the interface has no business with them.

include_boundary.py knows which files of the renderer could change the simulation, by the types that they name. It cannot
say more here: whoever sends an order needs a SimState that is not const.
"""
from __future__ import annotations

import argparse
import collections
import pathlib
import re
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent
TABLE = "tests/data/sim-writes.tsv"
# Who looks at the match and moves it on.
OUTSIDE = ("src/ui/*.?pp", "src/renderer/*.?pp", "src/lua/bindings/ui_*.cpp", "src/lua/factory_queue.cpp",
           "src/lua/session_chat.cpp", "src/lua/sim_callbacks.cpp", "src/lua/sync_channel.cpp",
           "src/lua/mp_net_state.cpp", "src/app/*.cpp", "src/match_beat.cpp", "src/windowed_session.cpp")
GATE = {"send_input", "take_input"}
# What a match consists of, as far as somebody outside can get hold of it.
STATE = {"SimState", "EntityRegistry", "Entity", "Unit", "Prop", "Projectile", "Shield", "CollisionBeam", "Weapon",
         "ArmyBrain", "Platoon", "Navigator", "Manipulator", "IEffect", "IEffectRegistry", "ThreadManager",
         "CommandScheduler", "InfluenceMap"}

CLASS = re.compile(r"\b(?:class|struct)\s+(\w+)\s*(?:final\s*)?(?::[^{;]*)?\{")
METHOD = re.compile(r"(?:^|[;:])([^;{}()]*?)\b(\w+)\s*\(([^;{}]*)\)\s*(const\b)?[^;{}()]*(?=;)", re.S)
CALL = re.compile(r"(\w+|\)|\])\s*(?:->|\.)\s*(\w+)\s*\(")
HOLDS = re.compile(r"\b(?:" + "|".join(sorted(STATE)) + ")" r"\s*(?:[&*]|>&)\s*(?:const\s+)?(\w+)"
                   r"|\bauto\s*[&*]*\s*(\w+)\s*=[^;]*?(?:get_sim|check_unit|check_entity|registry\(\)\.find|army_at|"
                   r"get_army|entity_registry)\s*\(")


def plain(text: str) -> str:
    """Without comments and texts, line for line."""
    text = re.sub(r"/\*.*?\*/", lambda m: "\n" * m[0].count("\n"), text, flags=re.S)
    text = re.sub(r"//[^\n]*", "", text)
    return re.sub(r'"(?:\\.|[^"\\\n])*"', '""', text)


def methods(text: str):
    """(class, method, is it const) of the declarations in a header."""
    text = plain(text)
    for m in CLASS.finditer(text):
        depth, body, i = 1, [], m.end()
        while depth and i < len(text):
            c = text[i]
            if c == "{":
                depth += 1
            elif c == "}":
                depth -= 1
                if depth == 1:
                    body.append(";")
            elif depth == 1:
                body.append(c)
            i += 1
        for d in METHOD.finditer("".join(body)):
            before = d[1].strip()
            if before and d[2] != m[1] and not re.search(r"\b(static|using|friend|return|typedef)\b|=", before):
                yield m[1], d[2], bool(d[4])


def changing(root: pathlib.Path) -> tuple[dict[str, set[str]], set[str]]:
    """{method: classes of the simulation it changes}, and the names that others have too."""
    can: dict[str, set[str]] = collections.defaultdict(set)
    cannot: dict[str, set[str]] = collections.defaultdict(set)
    shared: set[str] = {"clear", "assign", "insert", "erase", "swap", "reset", "end"}  # a container's
    for header in sorted((root / "src").rglob("*.hpp")):
        for cls, name, const in methods(header.read_text(encoding="utf-8", errors="replace")):
            if header.parent.name != "sim":
                shared.add(name)
            elif cls in STATE:
                (cannot if const else can)[name].add(cls)
    names = {n: c - cannot.get(n, set()) for n, c in can.items()}
    names = {n: c for n, c in names.items() if c}
    shared |= {n for n in names if n in cannot}
    names["lua_state"] = {"SimState"}
    return names, shared - {"lua_state"}


def places(root: pathlib.Path) -> dict[tuple[str, str], list[int]]:
    """{(file, method): lines}."""
    names, shared = changing(root)
    found: dict[tuple[str, str], list[int]] = collections.defaultdict(list)
    for pattern in OUTSIDE:
        for path in sorted(root.glob(pattern)):
            text = plain(path.read_text(encoding="utf-8", errors="replace"))
            ours = {a or b for a, b in HOLDS.findall(text)} | {"sim", "sim_state"}
            for call in CALL.finditer(text):
                holder, name = call[1], call[2]
                if name not in names or name in GATE or (name in shared and holder not in ours):
                    continue
                found[path.relative_to(root).as_posix(), name].append(text.count("\n", 0, call.start(2)) + 1)
    return found


def table(path: pathlib.Path) -> dict[tuple[str, str], str]:
    rows = {}
    for line in path.read_text(encoding="utf-8").splitlines():
        if line and not line.startswith("#"):
            file, name, why = line.split("\t")
            rows[file, name] = why
    return rows


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--check", action="store_true")
    parser.add_argument("--root", type=pathlib.Path, default=ROOT)
    args = parser.parse_args()
    found = places(args.root)
    allowed = table(args.root / TABLE) if (args.root / TABLE).is_file() else {}
    if not args.check:
        for (file, name), lines in sorted(found.items()):
            print(f"{file}:{lines[0]}: {name} x{len(lines)}  {allowed.get((file, name), 'NOT IN THE TABLE')}")
        return 0
    wrong = [f"{file}:{lines[0]}: {name}() can change the match and is not in {TABLE}"
             for (file, name), lines in sorted(found.items()) if (file, name) not in allowed]
    wrong += [f"{TABLE}: {file} does not call {name}() any more"
              for file, name in sorted(allowed.keys() - found.keys())]
    wrong += [f"{TABLE}: no reason for {file}, {name}" for (file, name), why in sorted(allowed.items()) if not why.strip()]
    for line in wrong:
        print(line)
    print(f"{'FAIL' if wrong else 'PASS'}: {len(found)} places outside the simulation, {len(wrong)} wrong")
    return 1 if wrong else 0


if __name__ == "__main__":
    sys.exit(main())
