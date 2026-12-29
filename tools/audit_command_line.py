#!/usr/bin/env python3
"""The option table (src/config/command_line.cpp) and the code that reads it have to agree. The
program itself refuses a name that is not in the table; this finds what is left, without
running anything:
  a name that the program reads and the table does not have
  a name in the table that nobody reads, so that it would do nothing
  a test whose row does not say that it is one, so that it would open a window
An option is read by main.cpp and the other files that get the command line (args.has("--x") and
the like, asked("--x"), the tables kGates and kSuites), by command_line.cpp itself, or by
src/config (cli_flag of field_registry()).
    python3 tools/audit_command_line.py    # exit 1 for any of them
"""
import re
import sys
from pathlib import Path

REPO = Path(__file__).resolve().parent.parent

ROW = re.compile(r'(?:^\s*\{|\b(?:test|report|fixture)\()"(--[a-z0-9-]+)"', re.M)
READ = re.compile(r'\b(?:args\.)?(?:has|text|number|integer|seed|list|asked)'
                  r'\(\s*"(--[a-z0-9-]+)"')
DISPATCH = re.compile(r'^\s*\{"(--[a-z0-9-]+)",', re.M)
SETTING = re.compile(r'\{\s*"[^"]*"\s*,\s*"(--[^"]*)"\s*,\s*"[^"]*"\s*\}')
QUIET = re.compile(r'\b(?:test|report)\("(--[a-z0-9-]+)"')
ASKED = re.compile(r'\basked\(\s*"(--[a-z0-9-]+)"')
COMMENT = re.compile(r"^\s*//.*$", re.M)


def audit(main, table, settings):
    """The rows, names that are read and not in the table, names that nobody reads, tests that
    do not say so.
    """
    main, table = COMMENT.sub("", main), COMMENT.sub("", table)
    rows = set(ROW.findall(table))
    read = set(READ.findall(main)) | set(DISPATCH.findall(main))
    known = read | set(READ.findall(table)) | set(SETTING.findall(settings))
    run = set(DISPATCH.findall(main)) | set(ASKED.findall(main))
    return (rows, sorted(known - rows), sorted(rows - known),
            sorted((run & rows) - set(QUIET.findall(table))))


def readers():
    """What main.cpp and the files beside it say that take a CommandLine."""
    for path in sorted((REPO / "src").rglob("*.cpp")):
        text = path.read_text(encoding="utf-8")
        if path.name != "command_line.cpp" and '#include "config/command_line.hpp"' in text:
            yield text


def main():
    text = lambda path: (REPO / "src" / path).read_text(encoding="utf-8")
    rows, unknown, unread, watched = audit("\n".join(readers()), text("config/command_line.cpp"),
                                           text("config/host_config.cpp"))
    for name in unknown:
        print(f"FAIL: {name} is read and is not in the option table")
    for name in unread:
        print(f"FAIL: {name} is in the option table and nobody reads it")
    for name in watched:
        print(f"FAIL: {name} runs a test, and its row is neither test() nor report()")
    if len(rows) < 100:
        print(f"FAIL: found only {len(rows)} options, so this looked in the wrong place")
        return 1
    if not unknown and not unread and not watched:
        print(f"ok: {len(rows)} options, each of them read")
    return 1 if unknown or unread or watched else 0


if __name__ == "__main__":
    sys.exit(main())
