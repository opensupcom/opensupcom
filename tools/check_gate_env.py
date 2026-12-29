#!/usr/bin/env python3
"""A test must not skip because the environment is not set, for ctest counts that as passed.

1. tests/CMakeLists.txt has no `$ENV{` within an add_test, because that is filled in when
   the build is configured and not when the test runs.
2. Every OSC_* variable that .opensupcom.env has and that the tests read is set, and what
   it names is there.
3. The same for VK_ICD_FILENAMES, without which no test can draw. Which tests that is, is
   found in the scripts.

Without .opensupcom.env there is no game on this computer, the tests may skip, and 2 and 3
only report.

Exit codes: 0 fine, 1 a fault. Never 77, because the first needs nothing.
"""
from __future__ import annotations

import argparse
import os
import re
import sys

REPO = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
CMAKELISTS = os.path.join(REPO, "tests", "CMakeLists.txt")


def find_env_file():
    """.opensupcom.env, here or above. It is not in git, so a worktree has none of its own."""
    d = REPO
    for _ in range(6):
        candidate = os.path.join(d, ".opensupcom.env")
        if os.path.exists(candidate):
            return candidate
        parent = os.path.dirname(d)
        if parent == d:
            break
        d = parent
    return None


ENV_FILE = find_env_file()

# Those that name a game. The others are for building.
GAME_VAR_RE = re.compile(r"^OSC_(FA_PATH|FAF_PATH|VANILLA_INIT|FAF_INIT|INIT)$")


def add_test_blocks(text):
    """(line, text) of every add_test(...). By counting parentheses, because one goes over many
    lines.
    """
    blocks = []
    for m in re.finditer(r"\badd_test\s*\(", text):
        depth, i = 1, m.end()
        while i < len(text) and depth:
            if text[i] == "(":
                depth += 1
            elif text[i] == ")":
                depth -= 1
            i += 1
        blocks.append((text.count("\n", 0, m.start()) + 1, text[m.end():i - 1]))
    return blocks


def check_no_configure_time_env(report):
    """1. No $ENV{} within an add_test."""
    with open(CMAKELISTS, encoding="utf-8") as fh:
        text = fh.read()
    blocks = add_test_blocks(text)
    bad = []
    for line, body in blocks:
        for hit in re.findall(r"\$ENV\{[A-Za-z_][A-Za-z0-9_]*\}", body):
            bad.append((line, hit))
    report.append("add_test blocks scanned: {}; blocks capturing $ENV{{}} at "
                  "configure time: {}".format(len(blocks), len(bad)))
    if not bad:
        return []
    return ["tests/CMakeLists.txt:{}: add_test captures {} at CMAKE CONFIGURE "
            "TIME.\n"
            "    A build directory configured from a shell without "
            "./.opensupcom.env sourced\n"
            "    freezes an EMPTY value, the gate takes its skip branch, and "
            "ctest counts the\n"
            "    skip toward '100% tests passed'. Resolve the path in the "
            "driver script or the\n"
            "    tool instead, when the test RUNS — see "
            "tests/osc_game_env.cmake.".format(line, hit)
            for line, hit in bad]


def parse_env_file(path):
    """The assignments NAME="value" of the file. $OSC_VANILLA_INIT is the only thing in it that
    has to be filled in.
    """
    out = {}
    with open(path, encoding="utf-8") as fh:
        for raw in fh:
            line = raw.strip()
            if not line or line.startswith("#"):
                continue
            name, _, value = line.partition("=")
            name, value = name.strip(), value.strip()
            if not name or not _:
                continue
            if len(value) >= 2 and value[0] == value[-1] and value[0] in "\"'":
                value = value[1:-1]
            for ref, val in out.items():
                value = value.replace("$" + ref, val)
            out[name] = value
    return out


def vars_the_suite_reads():
    """Every OSC_* name in tests/ and tools/. Searched for, so that no list has to be kept."""
    names = set()
    pat = re.compile(r"\bOSC_[A-Z0-9_]+\b")
    for root in (os.path.join(REPO, "tests"), os.path.join(REPO, "tools")):
        for dirpath, _, files in os.walk(root):
            for fn in files:
                if not fn.endswith((".cmake", ".txt", ".py", ".sh", ".cpp",
                                    ".hpp")):
                    continue
                path = os.path.join(dirpath, fn)
                try:
                    with open(path, encoding="utf-8", errors="replace") as fh:
                        names.update(pat.findall(fh.read()))
                except OSError:
                    continue
    return names


def check_environment(report):
    """2. If this computer has a game the tests must see it."""
    read_by_suite = vars_the_suite_reads()

    if ENV_FILE is None:
        # Without the file: if one path is set in the shell and others are not, some tests would
        # run and others not.
        live = sorted(n for n in read_by_suite
                      if GAME_VAR_RE.match(n) and os.environ.get(n))
        allg = sorted(n for n in read_by_suite if GAME_VAR_RE.match(n))
        report.append("no .opensupcom.env found at or above the repo root; "
                      "{} of {} game-path variable(s) exported in this "
                      "environment".format(len(live), len(allg)))
        if not live:
            report.append("no game install configured for this shell — every "
                          "game-dependent gate SKIPS legitimately")
            return []
        missing = [n for n in allg if n not in live]
        if missing:
            return ["{} of {} game-path variable(s) are exported but {} "
                    "are not: {}. A partly-configured shell makes some gates "
                    "measure and others skip, and ctest counts the skips "
                    "toward '100% tests passed'."
                    .format(len(live), len(allg), len(missing),
                            ", ".join(missing))]
        return []

    report.append("declaration file: " + os.path.relpath(ENV_FILE, REPO))
    declared = parse_env_file(ENV_FILE)
    required = sorted(n for n in declared
                      if GAME_VAR_RE.match(n) and n in read_by_suite)

    undeclared = sorted(n for n in read_by_suite
                        if GAME_VAR_RE.match(n) and n not in declared)

    missing, stale, ok = [], [], []
    for name in required:
        live = os.environ.get(name)
        if not live:
            missing.append(name)
        elif not os.path.exists(live):
            stale.append((name, live))
        else:
            ok.append(name)

    report.append(
        "game-path variables declared in .opensupcom.env AND read by the "
        "suite: {} ({} exported and valid, {} unset, {} stale)"
        .format(len(required), len(ok), len(missing), len(stale)))
    if undeclared:
        report.append(
            "NOTE: {} game-path variable(s) the suite reads are NOT declared "
            "in .opensupcom.env — the gates that need them run on a partial "
            "corpus or skip: {}".format(len(undeclared), ", ".join(undeclared)))

    errors = []
    if missing:
        errors.append(
            "{} of {} game-path variable(s) are declared in "
            "./.opensupcom.env but NOT set in this environment: {}.\n"
            "    Every gate that needs them is about to SKIP, and ctest counts "
            "a skip toward\n"
            "    '100% tests passed'. This is fixable in one command:\n"
            "        set -a; source ./.opensupcom.env; set +a\n"
            "    then re-run ctest from that shell."
            .format(len(missing), len(missing) + len(ok) + len(stale),
                    ", ".join(missing)))
    for name, value in stale:
        errors.append(
            "{} is set to '{}', which does not exist. The gate that needs it "
            "would skip on a path that used to be right — fix the value in "
            "./.opensupcom.env.".format(name, value))
    return errors


RENDER_VAR = "VK_ICD_FILENAMES"

# The program's messages by which a test that draws knows that it cannot. Whoever looks for one
# of them needs Vulkan.
RENDER_SKIP_MARKERS = (
    "Failed to create Vulkan instance",
    "windowing_extensions_not_present",
    "no Vulkan device",
)


def renderer_dependent_gates():
    """The tests that skip without Vulkan."""
    found = []
    for rel in ("tests", "tools"):
        root = os.path.join(REPO, rel)
        for dirpath, _, files in os.walk(root):
            for fn in sorted(files):
                if not fn.endswith((".cmake", ".py")):
                    continue
                path = os.path.join(dirpath, fn)
                # Not this file, which has all of them.
                if os.path.abspath(path) == os.path.abspath(__file__):
                    continue
                try:
                    with open(path, encoding="utf-8", errors="replace") as fh:
                        text = fh.read()
                except OSError:
                    continue
                if any(m in text for m in RENDER_SKIP_MARKERS):
                    found.append(os.path.relpath(path, REPO))
    return sorted(found)


def check_renderer_environment(report):
    """3. If a Vulkan driver is named here the tests must see it."""
    gates = renderer_dependent_gates()
    if not gates:
        report.append("renderer-dependent gates: none found")
        return []

    declared = parse_env_file(ENV_FILE) if ENV_FILE else {}
    if RENDER_VAR not in declared:
        # None is named: perhaps there is none.
        report.append(
            "{} is not declared in .opensupcom.env — {} rendering gate(s) skip "
            "legitimately on this machine".format(RENDER_VAR, len(gates)))
        return []

    live = os.environ.get(RENDER_VAR)
    report.append(
        "renderer-dependent gates: {} ({}); {} is {}"
        .format(len(gates), ", ".join(gates), RENDER_VAR,
                "exported" if live else "NOT EXPORTED"))

    if not live:
        return [
            "{} is declared in ./.opensupcom.env but NOT set in this "
            "environment.\n"
            "    All {} rendering gate(s) are about to SKIP, and ctest counts a "
            "skip toward\n"
            "    '100% tests passed': {}\n"
            "    Hidden-window rendering disturbs nobody — that is what "
            "--capture-frames is for.\n"
            "    Fix in one command:\n"
            "        set -a; source ./.opensupcom.env; set +a"
            .format(RENDER_VAR, len(gates), ", ".join(gates))]
    if not os.path.exists(live):
        return [
            "{} is set to '{}', which does not exist. The {} rendering gate(s) "
            "would skip on a path that used to be right — fix the value in "
            "./.opensupcom.env.".format(RENDER_VAR, live, len(gates))]
    return []


def skippable_test_census(report):
    """How many tests can skip at all, because ctest counts one that has skipped as passed."""
    with open(CMAKELISTS, encoding="utf-8") as fh:
        text = fh.read()
    names = set(re.findall(
        r"set_tests_properties\s*\(\s*([A-Za-z0-9_$\{\}]+)[^)]*"
        r"SKIP_RETURN_CODE", text))
    report.append("registered tests that can record a SKIP: {} ({})"
                  .format(len(names), ", ".join(sorted(names)) or "none"))


def main():
    ap = argparse.ArgumentParser(
        description=__doc__,
        formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--check", action="store_true", default=True)
    ap.parse_args()

    report, errors = [], []
    errors += check_no_configure_time_env(report)
    errors += check_environment(report)
    errors += check_renderer_environment(report)
    skippable_test_census(report)

    for line in report:
        print(line)
    if errors:
        print("")
        for e in errors:
            print("FAIL: " + e)
        return 1
    print("gate environment OK")
    return 0


if __name__ == "__main__":
    sys.exit(main())
