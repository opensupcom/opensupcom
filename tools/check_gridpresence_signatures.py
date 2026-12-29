#!/usr/bin/env python3
"""Looks into the log of a run for the one error that is allowed there: a thread of FAF's
gridpresence script that ends. The run itself is in
tests/check_gridpresence_tolerance.cmake. A message goes over two lines, so all lines
are joined first. No other script may end so, and there may be at most one for each army of
an AI. None at all is fine.
"""
from __future__ import annotations

import re
import sys

DEATH_RE = re.compile(
    r"Forked-thread error: /lua/[A-Za-z0-9_/.-]+\.lua:[0-9]+:")
TOLERATED_RE = re.compile(
    r"Forked-thread error: /lua/ai/gridpresence\.lua:[0-9]+:")
SUMMARY_RE = re.compile(r"(\d+) forked sim thread\(s\) died")


def flatten(text: str) -> str:
    return text.replace("\n", " ")


def counts(text: str) -> tuple[int, int]:
    flat = flatten(text)
    total = len(DEATH_RE.findall(flat))
    tolerated = len(TOLERATED_RE.findall(flat))
    return total, tolerated


def check(text: str, ai_armies: int) -> tuple[int, str]:
    """(exit code, text)."""
    total, tolerated = counts(text)

    # The program counts them itself. If its number is another one, this search is wrong.
    summary = SUMMARY_RE.search(flatten(text))
    if summary is not None and int(summary.group(1)) != total:
        return 1, (
            f"gridpresence tolerance gate: engine reported "
            f"{summary.group(1)} dead forked thread(s) but the signature "
            f"matcher counted {total} — reporting or parsing has drifted; "
            f"the gate refuses to be blind.")

    if total > ai_armies:
        return 1, (
            f"gridpresence tolerance gate: {total} dead forked threads "
            f"exceeds the structural bound of one UpdateThread per AI brain "
            f"({ai_armies}). Something new is killing threads.")

    if total != tolerated:
        return 1, (
            f"gridpresence tolerance gate: {tolerated} of {total} deaths "
            f"name the shipped gridpresence script — the rest are NEW "
            f"defects.")

    if total == 0:
        return 0, ("gridpresence tolerance gate: 0 deaths this run — the "
                   "mounted FAF has no such error (any more). "
                   "There was nothing to tolerate.")

    return 0, (f"gridpresence tolerance gate: {total} tolerated death(s), "
               f"bound {ai_armies} (= ai_armies), all gridpresence.")


def main(argv: list[str]) -> int:
    import argparse
    ap = argparse.ArgumentParser()
    ap.add_argument("--log-file", required=True,
                    help="captured engine output (stdout+stderr merged)")
    ap.add_argument("--ai-armies", type=int, required=True)
    args = ap.parse_args()

    with open(args.log_file, encoding="utf-8", errors="replace") as fh:
        text = fh.read()

    rc, report = check(text, args.ai_armies)
    print(report)
    return rc


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
