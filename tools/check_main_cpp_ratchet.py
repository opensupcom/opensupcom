#!/usr/bin/env python3
"""src/main.cpp must not grow back into what it was. Three numbers, each with a limit in this
file:
  its lines
  the `--options` that are written in it
  the blocks at the top level of main()
They are printed on every run. A new test belongs into src/diagnostics/, and only the call
into main.cpp. Lowering a limit is always fine; raising one needs its reason in the commit.
    python3 tools/check_main_cpp_ratchet.py
    python3 tools/check_main_cpp_ratchet.py --file F    # another file
That it does fail is tested in tools/test_check_main_cpp_ratchet.py.
"""
from __future__ import annotations

import argparse
import os
import re
import sys

REPO = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))

# The limits. After a merge run this tool and take what it says: two branches have each their
# own number, and neither fits the result.
MAIN_LINES_SEALED = 1175
MAIN_FLAG_LITERALS_SEALED = 48
MAIN_DEPTH1_BLOCKS_SEALED = 57



def find_main_span(lines: list[str]) -> tuple[int, int]:
    """First and last line of main()'s body, from 0."""
    start = next(i for i, l in enumerate(lines)
                 if l.startswith("int main("))
    depth = 0
    opened = False
    for i in range(start, len(lines)):
        depth += lines[i].count("{") - lines[i].count("}")
        if "{" in lines[i]:
            opened = True
        if opened and depth == 0:
            return start, i
    raise SystemExit("main.cpp: unbalanced braces after int main(")


def depth1_guarded_blocks(lines: list[str], start: int, end: int) -> int:
    """How many blocks begin at the top level of main()."""
    depth = 0
    primed = False
    blocks = 0
    i = start
    while i <= end:
        opens = lines[i].count("{") - lines[i].count("}")
        if not primed:
            depth += opens
            if depth == 1:
                primed = True
            i += 1
            continue
        if depth == 1 and opens > 0:
            blocks += 1
            d = opens
            j = i
            while j <= end and d > 0:
                j += 1
                d += lines[j].count("{") - lines[j].count("}")
            i = j + 1          # j already consumed this block's close brace
            continue
        depth += opens
        i += 1
    return blocks


FIXTURE_BEGIN = re.compile(r"//\s*OSC-FIXTURE-DRIVE BEGIN (\S+)")
FIXTURE_END = re.compile(r"//\s*OSC-FIXTURE-DRIVE END (\S+)")


def fixture_spans(lines: list[str]) -> list[tuple[int, int, str]]:
    """(start, end, name) of the Lua that only a test uses, between OSC-FIXTURE-DRIVE BEGIN and
    END. It is counted apart and has no limit. A span without its end is an error, and so is
    one inside main().
    """
    spans, open_at, open_name = [], None, None
    for i, l in enumerate(lines):
        b = FIXTURE_BEGIN.search(l)
        e = FIXTURE_END.search(l)
        if b:
            if open_at is not None:
                raise SystemExit(
                    f"main-cpp-ratchet: nested OSC-FIXTURE-DRIVE BEGIN at line "
                    f"{i + 1} (already open since {open_at + 1})")
            open_at, open_name = i, b.group(1)
        elif e:
            if open_at is None:
                raise SystemExit(
                    f"main-cpp-ratchet: OSC-FIXTURE-DRIVE END at line {i + 1} "
                    f"with no matching BEGIN")
            if e.group(1) != open_name:
                raise SystemExit(
                    f"main-cpp-ratchet: OSC-FIXTURE-DRIVE END '{e.group(1)}' at "
                    f"line {i + 1} closes '{open_name}'")
            spans.append((open_at, i, open_name))
            open_at, open_name = None, None
    if open_at is not None:
        raise SystemExit(
            f"main-cpp-ratchet: unterminated OSC-FIXTURE-DRIVE BEGIN "
            f"'{open_name}' at line {open_at + 1}")
    return spans


def measure(path: str) -> dict:
    text = open(path, encoding="utf-8").read()
    lines = text.split("\n")
    start, end = find_main_span(lines)
    body = "\n".join(lines[start:end + 1])
    total = len(lines) - 1 if lines[-1] == "" else len(lines)

    spans = fixture_spans(lines)
    for s, e, name in spans:
        if not (e < start or s > end):
            raise SystemExit(
                f"main-cpp-ratchet: fixture span '{name}' (lines {s + 1}-{e + 1}) "
                f"overlaps int main()'s body ({start + 1}-{end + 1}). The "
                f"exemption may not be used to hide dispatch regrowth inside "
                f"main() -- move the code out or drop the markers.")
    fixture = sum(e - s + 1 for s, e, _ in spans)

    return {
        "lines": total - fixture,
        "total": total,
        "fixture": fixture,
        "fixture_spans": spans,
        "flags": len(set(re.findall(r'"(--[A-Za-z0-9_.=-]+)"', body))),
        "blocks": depth1_guarded_blocks(lines, start, end),
    }


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--file", default=os.path.join(REPO, "src", "main.cpp"))
    args = ap.parse_args()

    m = measure(args.file)
    checks = [
        ("production lines", m["lines"], MAIN_LINES_SEALED),
        ("flag literals in main()", m["flags"], MAIN_FLAG_LITERALS_SEALED),
        ("depth-1 blocks in main()", m["blocks"], MAIN_DEPTH1_BLOCKS_SEALED),
    ]
    failed = False
    print(f"main-cpp-ratchet: {args.file}")
    # Always printed, so that everybody sees how much is left out.
    print(f"  {'file total (unsealed)':<26} {m['total']:>6}")
    print(f"  {'gate-only fixture drive':<26} {m['fixture']:>6}"
          + (f"   [{', '.join(n for _, _, n in m['fixture_spans'])}]"
             if m["fixture_spans"] else "   [none]"))
    for name, got, sealed in checks:
        verdict = "ok" if got <= sealed else "FAIL"
        if got > sealed:
            failed = True
        print(f"  {name:<26} {got:>6} / {sealed:<6} {verdict}")
    if failed:
        print("ratchet tripped: shrink main.cpp or lower the seal ON PURPOSE "
              "in a commit that says why.")
        return 1
    print(f"ratchet holds ({len(checks)} checks, all within seal).")
    return 0


if __name__ == "__main__":
    sys.exit(main())
