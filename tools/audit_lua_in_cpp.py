#!/usr/bin/env python3
"""Lua of ours stands in .lua files, not as text in C++.

    python3 tools/audit_lua_in_cpp.py            what there is, by file
    python3 tools/audit_lua_in_cpp.py --list     each script
    python3 tools/audit_lua_in_cpp.py --check    red if src has a script of more than 8 lines, or one with C++ values in it

A longer script goes into a `scripts` folder beside its user; cmake/embed_lua.cmake packs it into the program and
src/scripts/embedded_script.hpp runs it. The unit tests in tests/ keep theirs beside what they check.
"""
import collections
import pathlib
import re
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent
LONGEST = 8
LITERAL = re.compile(r'(?:u8)?R"(\w*)\((.*?)\)\1"|"((?:\\.|[^"\\\n])*)"', re.S)
WORD = re.compile(r"\b(local|function|then|elseif|return|rawget|rawset|pcall|import|for)\b")
SHAPE = re.compile(r"\b(local \w+ *=|function *[\w.:]*\(|return\b|then\b|\w+\()")
LUA = re.compile(r"\blocal [\w, ]+ *(=|\n|in )|\blocal function\b|function *[\w.:]*\([\w, ]*\)|\)? then\b.*?\bend\b|\breturn [\w(\[{'\"#-]|\b(rawget|rawset|pcall|import)\(", re.S)
GLUE = re.compile(r'\s*\+\s*[^;{}"]{1,160}\+\s*', re.S)


def scripts(text):
    """(line, lines, values pasted in, text) of each run of literals that is a script."""
    runs = []
    for m in LITERAL.finditer(text):
        body = m[2] if m[2] is not None else m[3].replace("\\n", "\n").replace('\\"', '"')
        gap = re.sub(r"//[^\n]*", "", text[runs[-1][1]:m.start()]) if runs else None
        if runs and (not gap.strip() or GLUE.fullmatch(gap)):
            runs[-1][1] = m.end()
            runs[-1][2] += body
            runs[-1][3] += bool(gap.strip())
        else:
            runs.append([m.start(), m.end(), body, 0])
    for start, end, body, glued in runs:
        if "#version" in body or "gl_" in body or "vec4" in body:
            continue
        # A message for the log has words of Lua in it too, but hardly its shape.
        if len(WORD.findall(body)) >= 2 and SHAPE.search(body) and LUA.search(body):
            yield text.count("\n", 0, start) + 1, len([l for l in body.split("\n") if l.strip()]), glued, body


def main():
    found = collections.defaultdict(list)
    for path in sorted((ROOT / "src").rglob("*")):
        if path.suffix in (".cpp", ".hpp", ".mm"):
            for script in scripts(path.read_text(encoding="utf-8", errors="replace")):
                found[path.relative_to(ROOT).as_posix()].append(script)
    wrong = [(f, s) for f, l in found.items() for s in l if s[1] > LONGEST or s[2] and s[1] > 1]
    if "--check" in sys.argv:
        for f, (line, lines, glued, _) in wrong:
            print(f"{f}:{line}: {lines} lines of Lua" + (", with C++ values pasted in" if glued else ""))
        print(f"{'FAIL' if wrong else 'PASS'}: {len(wrong)} script(s) belong into a .lua file")
        return 1 if wrong else 0
    for f, l in sorted(found.items(), key=lambda x: -sum(s[1] for s in x[1])):
        print(f"{f}: {len(l)} scripts, {sum(s[1] for s in l)} lines, {sum(x == f for x, _ in wrong)} to move")
        if "--list" in sys.argv:
            for line, lines, glued, body in l:
                print(f"   {line}: {lines} lines{', values pasted in' if glued else ''}: {body.strip()[:90]!r}")
    print(f"{sum(map(len, found.values()))} scripts, {len(wrong)} to move")
    return 0


if __name__ == "__main__":
    sys.exit(main())
