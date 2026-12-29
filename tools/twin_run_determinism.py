#!/usr/bin/env python3
"""Runs the program twice in the same way and says where the two first differ."""

from __future__ import annotations

import argparse
import re
import subprocess
import sys

LINE = re.compile(r"^SYNC tick=(\d+)\s+(.*)$")


def parse(text: str) -> list[tuple[int, dict[str, str]]]:
    rows: list[tuple[int, dict[str, str]]] = []
    for raw in text.splitlines():
        match = LINE.match(raw.strip())
        if not match:
            continue
        fields: dict[str, str] = {}
        for token in match.group(2).split():
            if "=" in token:
                key, value = token.split("=", 1)
                fields[key] = value
        rows.append((int(match.group(1)), fields))
    return rows


def first_difference(
    left: list[tuple[int, dict[str, str]]],
    right: list[tuple[int, dict[str, str]]],
) -> str | None:
    for index in range(max(len(left), len(right))):
        if index >= len(left) or index >= len(right):
            return f"checkpoint_count at index {index}"
        left_tick, left_fields = left[index]
        right_tick, right_fields = right[index]
        if left_tick != right_tick:
            return f"tick_sequence at index {index}: {left_tick} != {right_tick}"
        ordered = [
            "clock_rng_ids",
            "armies",
            "scheduler",
            "entities",
            "unit_orders",
            "weapons",
            "economy_events",
            "lua_state",
            "total",
        ]
        for field in ordered:
            if left_fields.get(field) != right_fields.get(field):
                return (
                    f"tick {left_tick}, field {field}: "
                    f"{left_fields.get(field)} != {right_fields.get(field)}"
                )
    return None


def run(command: list[str]) -> list[tuple[int, dict[str, str]]]:
    completed = subprocess.run(
        command, check=False, text=True, stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT
    )
    if completed.returncode != 0:
        raise RuntimeError(
            f"probe exited {completed.returncode}:\n{completed.stdout[-4000:]}"
        )
    rows = parse(completed.stdout)
    if not rows:
        raise RuntimeError("probe emitted no SYNC checkpoints")
    return rows


def self_test() -> None:
    left = parse(
        "SYNC tick=10 total=aa clock_rng_ids=1 armies=2 scheduler=3 "
        "entities=4 unit_orders=5 weapons=6 economy_events=7 lua_state=8\n"
    )
    assert first_difference(left, left) is None
    right = parse(
        "SYNC tick=10 total=bb clock_rng_ids=1 armies=2 scheduler=3 "
        "entities=9 unit_orders=5 weapons=6 economy_events=7 lua_state=8\n"
    )
    assert first_difference(left, right) == "tick 10, field entities: 4 != 9"


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--self-test", action="store_true")
    parser.add_argument("command", nargs=argparse.REMAINDER)
    args = parser.parse_args()
    if args.self_test:
        self_test()
        print("twin-run parser self-test: PASS")
        return 0
    command = args.command
    if command and command[0] == "--":
        command = command[1:]
    if not command:
        parser.error("provide a probe command after --")
    try:
        left = run(command)
        right = run(command)
    except RuntimeError as error:
        print(f"TWIN-RUN ERROR: {error}", file=sys.stderr)
        return 2
    difference = first_difference(left, right)
    if difference:
        print(f"TWIN-RUN DIVERGED: first difference {difference}", file=sys.stderr)
        return 1
    print(f"TWIN-RUN PASS: {len(left)} checkpoints match across two processes")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
