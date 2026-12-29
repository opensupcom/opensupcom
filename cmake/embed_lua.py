#!/usr/bin/env python3
"""embed_lua.py <group> <source folder> <out .hpp> <out .cpp>: packs the .lua files of a folder into a C++ source.

`scripts/ai_report.lua` of the group `diagnostics` becomes osc::scripts::diagnostics::ai_report. Called by
osc_embed_lua() in cmake/embed_lua.cmake."""
import pathlib
import re
import sys

PIECE = 8000  # Visual C++ takes no longer literal than 16,380 characters.


def literal(text: str) -> str:
    out, piece = [], ""
    for line in text.splitlines(keepends=True):
        if len(piece) + len(line) > PIECE:
            out.append(piece)
            piece = ""
        piece += line
    return "\n    ".join('R"lua(%s)lua"' % p for p in out + [piece])


def main(group, folder, header, source):
    here = pathlib.Path(folder)
    root = here
    while not (root / "vcpkg.json").exists():
        root = root.parent
    names, entries = [], []
    for path in sorted(here.glob("*.lua")):
        name = path.stem
        if not re.fullmatch(r"[a-z][a-z0-9_]*", name):
            sys.exit(f"{path}: the name has to be one of C++: small letters, digits and _")
        text = path.read_text(encoding="utf-8")
        if ')lua"' in text:
            sys.exit(f'{path}: contains )lua" and cannot be packed')
        names.append(name)
        entries.append('const EmbeddedScript %s{"@%s",\n    %s};' % (
            name, path.relative_to(root).as_posix(), literal(text)))
    made = f"// Made from {here.relative_to(root).as_posix()} by cmake/embed_lua.py.\n"
    files = {
        header: made + '#pragma once\n#include "scripts/embedded_script.hpp"\n\n'
                f"namespace osc::scripts::{group} {{\n" + "".join(
                    f"extern const EmbeddedScript {n};\n" for n in names) + "}\n",
        source: made + f'#include "{pathlib.Path(header).parent.name}/{pathlib.Path(header).name}"\n\n'
                f"namespace osc::scripts::{group} {{\n" + "\n".join(entries) + "\n}\n",
    }
    for path, text in files.items():
        path = pathlib.Path(path)
        path.parent.mkdir(parents=True, exist_ok=True)
        if not path.exists() or path.read_text(encoding="utf-8") != text:
            path.write_text(text, encoding="utf-8")


if __name__ == "__main__":
    main(*sys.argv[1:5])
