#!/usr/bin/env python3
"""tools/check_gridpresence_signatures.py on logs made here, also with the message that goes over two
lines.
"""
from __future__ import annotations

import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)

from check_gridpresence_signatures import check  # noqa: E402

DEATH = ("Forked-thread error: /lua/ai/gridpresence.lua:168: attempt to "
         "perform arithmetic on field `?' (a nil value) [forked at "
         "@/lua/ai/gridpresence.lua:97] (stack unwound;\n"
         " Lua 5.0 resume errors carry no traceback)")

FOREIGN = ("Forked-thread error: /lua/sim/someother.lua:12: attempt to index "
           "a nil value (stack unwound;\n Lua 5.0 resume errors carry no "
           "traceback)")

FAIL_SUMMARY = ("[FAIL] ai-skirmish: {n} forked sim thread(s) died with a Lua "
                "error (see 'Forked-thread error' logs above)")


def main() -> int:
    failures = 0

    def expect(name: str, cond: bool, detail: str = "") -> None:
        nonlocal failures
        print(f"[{'PASS' if cond else 'FAIL'}] {name}"
              + (f" — {detail}" if detail and not cond else ""))
        failures += 0 if cond else 1

    # Good: two of the kind that is allowed, with two AIs.
    text = f"{DEATH}\n{DEATH}\n{FAIL_SUMMARY.format(n=2)}\n"
    rc, report = check(text, ai_armies=2)
    expect("canonical 2x gridpresence passes at bound", rc == 0, report)
    expect("report names the count", "2 tolerated" in report, report)

    # Good: none.
    rc, report = check("all quiet\n", ai_armies=2)
    expect("zero deaths passes vacuously", rc == 0 and "0 deaths" in report,
           report)

    # Bad: another one among them.
    text = f"{DEATH}\n{FOREIGN}\n{FAIL_SUMMARY.format(n=2)}\n"
    rc, report = check(text, ai_armies=2)
    expect("foreign signature is rejected", rc == 1 and "NEW defects" in report,
           report)

    # Bad: more than there are AIs.
    text = "\n".join([DEATH] * 3) + "\n" + FAIL_SUMMARY.format(n=3) + "\n"
    rc, report = check(text, ai_armies=2)
    expect("over-bound death count is rejected",
           rc == 1 and "exceeds the structural bound" in report, report)

    # The program's own summary is not one of them.
    rc_total, _ = __import__("check_gridpresence_signatures").counts(
        FAIL_SUMMARY.format(n=2))
    expect("FAIL summary line is not a death", rc_total == 0)

    # Bad: the program counts two, and none is found.
    rc, report = check(f"{FAIL_SUMMARY.format(n=2)}\n", ai_armies=2)
    expect("summary/signature mismatch is rejected",
           rc == 1 and "refuses to be blind" in report, report)

    print(f"\nfixtures: {6 - failures}/6 passed")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
