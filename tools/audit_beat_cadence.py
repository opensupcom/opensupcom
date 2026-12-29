#!/usr/bin/env python3
"""Every call of `call_on_beat` comes once for a beat and not once for a frame.

In retail gamemain.OnBeat comes once for each beat of the simulation (exe
0x00843810). check_beat_cadence_gate.cmake measures that in a running program, but
not a loop that is added later, and this finds one in the source.

A call is fine if it is
  (a) the function itself (src/core/game_state.hpp),
  (b) in one of the two loops over beats, in main() and in harness_beat(), or
  (c) in no loop at all, which is one beat on purpose.
Any other is a fault, such as one in `for (int i = 0; i < count; i++)`.

  python3 tools/audit_beat_cadence.py --selftest  # does it find what it has to?
  python3 tools/audit_beat_cadence.py --check     # exit 1 for a fault
  python3 tools/audit_beat_cadence.py             # every call
"""

from __future__ import annotations

import argparse
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
SRC = ROOT / "src"

# The two places that may call it: both loop over beats.
SANCTIONED_LOOPS = (
    # the frame loop of main()
    re.compile(r"\bb\s*<\s*beats_this_frame\b"),
    # harness_beat()
    re.compile(r"\bi\s*<\s*beats\b"),
    # the test of the beat at the end of a match, one beat at a time
    re.compile(r"\bi\s*<\s*fr\.beats\b"),
)

CALL = re.compile(r"\bcall_on_beat\s*\(")
RAW_OPEN = re.compile(r'R"([^\s()\\]{0,16})\(')
LOOP_HEAD = re.compile(r"^\s*(for|while)\s*\(")


def strip_comments(text: str) -> str:
    """The text without its comments, line by line as before, because main.cpp has calls in
    comments. Raw strings are passed over whole: a single quote in the Lua inside one would
    confuse the search for `//`.
    """
    out = []
    i, n = 0, len(text)
    in_block = in_line = in_str = False
    while i < n:
        c = text[i]
        nxt = text[i + 1] if i + 1 < n else ""
        if in_line:
            if c == "\n":
                in_line = False
                out.append(c)
            else:
                out.append(" ")
        elif in_block:
            if c == "*" and nxt == "/":
                in_block = False
                out.append("  ")
                i += 2
                continue
            out.append("\n" if c == "\n" else " ")
        elif in_str:
            out.append(c)
            if c == "\\":
                out.append(nxt)
                i += 2
                continue
            if c == '"':
                in_str = False
        else:
            if c == "/" and nxt == "/":
                in_line = True
                out.append("  ")
                i += 2
                continue
            if c == "/" and nxt == "*":
                in_block = True
                out.append("  ")
                i += 2
                continue
            m = RAW_OPEN.match(text, i)
            if m:
                delim = m.group(1)
                close = ")" + delim + '"'
                end = text.find(close, m.end())
                if end < 0:
                    end = n
                body = text[i:end + len(close)]
                out.append("".join("\n" if ch == "\n" else " " for ch in body))
                i = end + len(close)
                continue
            if c == '"':
                in_str = True
            out.append(c)
        i += 1
    return "".join(out)


def enclosing_loops(lines: list[str], call_line: int) -> list[tuple[int, str]]:
    """The loops around a line, from the inside out. Goes backwards and counts braces."""
    found = []
    depth = 0
    i = call_line - 1  # index of the call line
    while i >= 0:
        line = lines[i]
        seg = line if i != call_line - 1 else line[: line.find("call_on_beat")]
        for ch in reversed(seg):
            if ch == "}":
                depth += 1
            elif ch == "{":
                depth -= 1
                if depth < 0:
                    # The brace that opens the block. What stands before it may begin some lines
                    # above.
                    header = lines[i]
                    j = i
                    while j > 0 and not LOOP_HEAD.match(header) and \
                            not re.search(r"[;}]\s*$", lines[j - 1]):
                        j -= 1
                        header = lines[j] + " " + header
                        if LOOP_HEAD.match(lines[j]):
                            break
                    if LOOP_HEAD.match(header.lstrip()) or \
                            LOOP_HEAD.match(lines[j]):
                        found.append((j + 1, header.strip()))
                    depth = 0
        i -= 1
    return found


def scan(path: Path) -> list[dict]:
    text = strip_comments(path.read_text(encoding="utf-8", errors="replace"))
    lines = text.splitlines()
    rows = []
    for idx, line in enumerate(lines, start=1):
        if not CALL.search(line):
            continue
        # Not the function itself.
        if "inline bool call_on_beat" in line or "call_on_beat(lua_State" in line:
            continue
        loops = enclosing_loops(lines, idx)
        sanctioned = any(
            any(p.search(h) for p in SANCTIONED_LOOPS) for _, h in loops
        )
        rows.append({
            "file": str(path.relative_to(ROOT)),
            "line": idx,
            "loops": loops,
            "ok": (not loops) or sanctioned,
        })
    return rows



# -- Examples --
# First of all the checker has to find them.
FIXTURES = [
    ("frame loop is the defect", """
static void pump(lua_State* uL, int count) {
    for (int i = 0; i < count; i++) {
        osc::core::call_on_beat(uL, 1.0 / 30.0);
    }
}
""", 1),
    ("beat loop is fine", """
int harness_beat(lua_State* uL, double dt) {
    const int beats = osc::lua::beats_for_frame(acc, dt);
    for (int i = 0; i < beats; ++i) {
        osc::core::call_on_beat(uL, 0.1);
    }
}
""", 0),
    ("production loop is fine", """
            for (int b = 0; b < beats_this_frame; ++b) {
                osc::core::call_on_beat(ui_lua_state.raw(), 0.1);
            }
""", 0),
    ("one deliberate beat, no loop", """
    osc::core::call_on_beat(uL, 1.0 / 30.0);
""", 0),
    ("a while loop over frames is the defect too", """
    while (now < deadline) {
        osc::core::call_on_beat(uL, 1.0 / 30.0);
    }
""", 1),
    ("commented-out call is not a call", """
// osc::core::call_on_beat(uL, 1.0 / 30.0) used to live in the frame loop
    for (int i = 0; i < count; i++) { do_nothing(); }
""", 0),
    # A raw string with one quote in it, and behind it a call in a comment, which must not
    # count.
    ("raw string with a stray quote does not resurrect a comment", '''
    auto r = do_string(R"(
        LOG('one " stray quote')
    )");
    for (int i = 0; i < count; i++) {
        // osc::core::call_on_beat(uL, 1.0 / 30.0);
        do_nothing();
    }
''', 0),
]


def selftest() -> int:
    """Through the same functions as --check."""
    failures = 0
    for name, body, want in FIXTURES:
        lines = strip_comments(body).splitlines()
        got = 0
        for idx, line in enumerate(lines, start=1):
            if not CALL.search(line):
                continue
            loops = enclosing_loops(lines, idx)
            ok = (not loops) or any(
                any(p.search(h) for p in SANCTIONED_LOOPS) for _, h in loops)
            if not ok:
                got += 1
        mark = "ok  " if got == want else "FAIL"
        print(f"  [{mark}] {name}: {got} offender(s), want {want}")
        if got != want:
            failures += 1
    print(f"fixtures: {len(FIXTURES)} case(s), {failures} failing")
    return 1 if failures else 0


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--check", action="store_true",
                    help="exit non-zero if any call site beats per frame")
    ap.add_argument("--selftest", action="store_true",
                    help="run the fixtures: prove this detector can still FAIL")
    args = ap.parse_args()

    if args.selftest:
        return selftest()

    rows = []
    for path in sorted(SRC.rglob("*.cpp")) + sorted(SRC.rglob("*.hpp")):
        rows.extend(scan(path))

    offenders = [r for r in rows if not r["ok"]]

    # How many calls there are at all, or 0 faults would say nothing.
    print(f"call_on_beat call sites: {len(rows)}  "
          f"per-beat: {len(rows) - len(offenders)}  "
          f"per-frame (offenders): {len(offenders)}")
    for r in rows:
        mark = "FRAME" if not r["ok"] else "beat "
        where = "; ".join(f"{ln}: {h[:70]}" for ln, h in r["loops"]) or \
            "(not in a loop)"
        print(f"  [{mark}] {r['file']}:{r['line']}  in {where}")

    if len(rows) == 0:
        print("FAIL: no call_on_beat call site found at all — this audit's "
              "regex no longer matches the code it audits, so its zero means "
              "nothing.", file=sys.stderr)
        return 2

    if offenders and args.check:
        print(f"\nFAIL: {len(offenders)} of {len(rows)} call_on_beat call "
              f"site(s) run inside a FRAME loop.", file=sys.stderr)
        for r in offenders:
            print(f"  {r['file']}:{r['line']}", file=sys.stderr)
        print("\nRetail dispatches OnBeat once per SIM BEAT (gamemain.lua:436; "
              "exe 0x00843810, one caller). Route the call through "
              "osc::lua::beats_for_frame — see harness_beat in src/diagnostics/ui_frames.cpp — "
              "or lift it out of the loop if it means one deliberate beat.",
              file=sys.stderr)
        return 1

    return 0


if __name__ == "__main__":
    sys.exit(main())
