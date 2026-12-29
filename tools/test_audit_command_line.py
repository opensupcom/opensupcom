#!/usr/bin/env python3
"""Fixtures for audit_command_line.py: each mistake it is there for is seen."""
import sys

from audit_command_line import audit

TABLE = '''
        {"--map", Text, Game, Needs::Nothing, false, "path", "start here"},
        {"--fa-path", Text, Game, Needs::Nothing, false, "folder", "the game"},
        report("--dump", Flag, Needs::Nothing, "", "print"),
        fixture("--capture-unit", Text, "bp", "a unit"),
        test("--aa-test", Needs::Map, "aircraft"),
        test("--ui-test", Needs::Map, "frames"),
        test("--draw-test", Needs::Map, "both die"),
'''
SETTINGS = '{"content.faPath", "--fa-path", "OSC_FA_PATH"},\n{"x.y", "", ""},'
MAIN = '''
    args.text("--map"); args.has("--dump");
    args.text(
        "--capture-unit", "none");
    // args.has("--commented-out")
    if (asked("--draw-test")) {}
    {"--aa-test", run_aa_gate},
    {"--ui-test", suite<osc::test::test_ui>},
'''

CASES = [
    ("clean", MAIN, TABLE, [], [], []),
    ("a typo in main.cpp", MAIN.replace('"--dump"', '"--dmup"'), TABLE,
     ["--dmup"], ["--dump"], []),
    ("a gate nobody dispatches", MAIN.replace('    {"--aa-test", run_aa_gate},\n', ""),
     TABLE, [], ["--aa-test"], []),
    ("a row that was lost", MAIN, TABLE.replace('"--map"', '"--mop"'), ["--map"], ["--mop"],
     []),
    ("a setting without a row", MAIN, TABLE.replace('"--fa-path"', '"--fa-pth"'),
     ["--fa-path"], ["--fa-pth"], []),
    ("a test whose row would open a window", MAIN,
     TABLE.replace('test("--aa-test", Needs::Map, "aircraft")',
                   '{"--aa-test", Flag, Game, Needs::Map, false, "", "aircraft"}'),
     [], [], ["--aa-test"]),
]

failed = 0
for name, main, table, *wanted in CASES:
    _, *got = audit(main, table, SETTINGS)
    ok = got == wanted
    print("ok  " if ok else "FAIL", name, "" if ok else got)
    failed += not ok
sys.exit(1 if failed else 0)
