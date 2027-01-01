#!/usr/bin/env python3
"""Every test that is registered can fail, and every test that was written is registered.

--check fails for each of these:

  C1   a test whose program or script does not exist. All tests are asked for, from ctest
       itself
  C2a  a tests/*.cmake that no test runs or includes
  C2b  a tests/*.cpp that is in no list of sources. Comments do not count
  C2c  a test within the program that no test of ctest runs by its option: every run_* in
       src/main.cpp, and every run_*_gate, run_*_gates and run_*_test elsewhere in src/

--report also counts what cannot be decided so, and never fails for it:

  C2d  options for tests that no test of ctest names
  C3   tests that want a count to be 0 and do not check that there was anything to count
  C4   "passed" printed in both branches of an `if`

An exception needs a row with its reason in tests/data/gate-census.tsv, and a row that
nothing needs any more is a fault, too.

Exit codes: 0 fine, 1 a fault. Never 77, because it can always run.
"""
from __future__ import annotations

import argparse
import glob
import json
import os
import re
import subprocess
import sys
from pathlib import Path

# The real path, because on macOS the temporary folder of the tests is a link, and one file
# would have two names.
REPO = os.path.realpath(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
TESTS = os.path.join(REPO, "tests")
CMAKELISTS = os.path.join(TESTS, "CMakeLists.txt")
MAIN_CPP = os.path.join(REPO, "src", "main.cpp")
OPTIONS_CPP = os.path.join(REPO, "src", "config", "command_line.cpp")
# The tests called test_*, and suite_tools.cpp.
SUITES = sorted(glob.glob(os.path.join(REPO, "src", "diagnostics", "*suite*.cpp")))

# A row of main.cpp's kGates or kSuites: the flag, and what it runs.
TABLE_ROW = re.compile(
    r'\{"(--[a-z0-9-]+)",(.*?)\},?\s*(?=\{"--|\};)', re.S)
LEDGER = os.path.join(TESTS, "data", "gate-census.tsv")

KINDS = {"unregistered-script", "unreached-engine-gate", "unresolvable-command",
         "orphan-test-source"}

INTERPRETERS = {"bash", "sh", "zsh", "python", "python3", "pe_python.sh"}



def registered_tests(build_dir, report, tests_json=None, config=None):
    """Every test, from ctest itself, because the unit tests are only known after the build."""
    if tests_json:
        # Only for this tool's own test, and it says so.
        report.append(f"DENOMINATOR SOURCE: --tests-json {tests_json} "
                      f"(FIXTURE INPUT, not ctest)")
        try:
            return json.load(open(tests_json, encoding="utf-8"))["tests"]
        except (OSError, ValueError, KeyError) as exc:
            report.append(f"FAIL: --tests-json {tests_json} unusable: {exc}")
            return None
    report.append("DENOMINATOR SOURCE: ctest --show-only=json-v1")
    try:
        out = subprocess.run(
            ["ctest", "--test-dir", build_dir, "--show-only=json-v1"]
            # Without it ctest leaves out most tests of a build folder for Debug and Release.
            + (["-C", config] if config else []),
            capture_output=True, encoding="utf-8", timeout=300)
    except (OSError, subprocess.SubprocessError) as exc:
        report.append(f"FAIL: could not run ctest --show-only in {build_dir}: {exc}")
        return None
    if out.returncode != 0:
        report.append(f"FAIL: ctest --show-only in {build_dir} exited "
                      f"{out.returncode}: {out.stderr.strip()[:400]}")
        return None
    try:
        return json.loads(out.stdout)["tests"]
    except (ValueError, KeyError) as exc:
        report.append(f"FAIL: ctest --show-only produced no usable JSON: {exc}")
        return None



def program_name(path):
    """On Windows it ends in .exe."""
    return os.path.basename(path).removesuffix(".exe")


def input_paths(cmd):
    """(path, what for) for every file that a test reads. Not those that it makes, and not
    those that must not exist.
    """
    if not cmd:
        return
    yield cmd[0], "executable"
    n = len(cmd)
    for i, arg in enumerate(cmd):
        if arg == "-P" and i + 1 < n:
            yield cmd[i + 1], "-P script"
        elif program_name(arg) in INTERPRETERS:
            for follow in cmd[i + 1:]:
                if follow.startswith("-"):
                    continue
                if "=" in follow and not follow.startswith("/"):
                    continue          # `cmake -E env VAR=value bash script.sh`
                yield follow, f"script for {program_name(arg)}"
                break


def check_c1(tests, report):
    """What a test calls has to exist."""
    offenders, checked = [], 0
    for t in tests:
        cmd = t.get("command")
        if not cmd:
            offenders.append((t["name"], "registered with NO COMMAND at all"))
            continue
        for path, role in input_paths(cmd):
            checked += 1
            if os.path.isabs(path):
                if not os.path.isfile(path):
                    offenders.append((t["name"], f"{role} does not exist: {path}"))
            elif not any(os.path.isfile(os.path.join(d, path))
                         for d in os.environ.get("PATH", "").split(os.pathsep)):
                offenders.append((t["name"], f"{role} not on PATH: {path}"))
    report.append(f"C1 registered tests examined: {len(tests)}; "
                  f"command paths resolved: {checked}; offenders: {len(offenders)}")
    return offenders



def registered_scripts(tests):
    """The scripts that tests run."""
    out = set()
    for t in tests:
        for path, _role in input_paths(t.get("command") or []):
            if os.path.isabs(path):
                out.add(os.path.realpath(path))
    return out


def include_closure(seeds):
    """These and all that they include."""
    seen, frontier = set(seeds), set(seeds)
    while frontier:
        nxt = set()
        for f in frontier:
            if not os.path.isfile(f):
                continue
            try:
                txt = open(f, encoding="utf-8", errors="replace").read()
            except OSError:
                continue
            for m in re.finditer(
                    r'include\s*\(\s*"?\$\{CMAKE_CURRENT_LIST_DIR\}/'
                    r'([A-Za-z0-9_\-.]+)"?\s*\)', txt):
                p = os.path.realpath(os.path.join(os.path.dirname(f), m.group(1)))
                if p not in seen:
                    seen.add(p)
                    nxt.add(p)
        frontier = nxt
    return seen


def check_c2a(tests, report):
    """Every script in tests/ is run by a test."""
    on_disk = {os.path.realpath(os.path.join(TESTS, f))
               for f in os.listdir(TESTS)
               if f.endswith(".cmake") or f.endswith(".sh")}
    reachable = include_closure(registered_scripts(tests))
    offenders = sorted(on_disk - reachable)
    report.append(f"C2a gate scripts in tests/ (*.cmake, *.sh): {len(on_disk)}; "
                  f"reachable from a registration (incl. transitive include()): "
                  f"{len(on_disk & reachable)}; offenders: {len(offenders)}")
    return [(Path(p).relative_to(os.path.realpath(REPO)).as_posix(),
             "no registered test runs it and nothing registered includes it")
            for p in offenders]



def strip_cmake_comments(text):
    out = []
    for line in text.splitlines():
        quoted, kept = False, []
        for ch in line:
            if ch == '"':
                quoted = not quoted
            if ch == "#" and not quoted:
                break
            kept.append(ch)
        out.append("".join(kept))
    return "\n".join(out)


def check_c2b(report):
    """Every tests/*.cpp is in a list of sources. Without comments, because a name in one
    builds nothing.
    """
    text = strip_cmake_comments(open(CMAKELISTS, encoding="utf-8").read())
    listed = set()
    for pattern in (r"add_executable\s*\(([^)]*)\)",
                    r"target_sources\s*\(([^)]*)\)"):
        for m in re.finditer(pattern, text, re.S):
            # One of src/ is there with its folder, and is no test.
            listed |= set(re.findall(r"(?<![A-Za-z0-9_\-/])([A-Za-z0-9_\-]+\.cpp)", m.group(1)))
    on_disk = {f for f in os.listdir(TESTS) if f.endswith(".cpp")}
    offenders = sorted(on_disk - listed)
    stale = sorted(listed - on_disk)
    report.append(f"C2b test sources in tests/: {len(on_disk)}; named in a "
                  f"target source list (add_executable or target_sources): "
                  f"{len(on_disk & listed)}; offenders: "
                  f"{len(offenders) + len(stale)}")
    # No fault, but it is counted: a source that is only built with an option.
    for m in re.finditer(r"if\s*\(\s*([A-Za-z0-9_]+)\s*\)(.*?)endif\s*\(",
                         text, re.S):
        guarded = set(re.findall(r"([A-Za-z0-9_\-]+\.cpp)", m.group(2)))
        guarded &= on_disk
        for f in sorted(guarded):
            cases = len(re.findall(
                r"\bTEST_CASE\s*\(",
                open(os.path.join(TESTS, f), encoding="utf-8",
                     errors="replace").read()))
            report.append(f"  C2b NOTE: {f} is compiled only when "
                          f"{m.group(1)} is ON, so its {cases} TEST_CASE(s) "
                          f"are absent from the default suite")
    rows = [(f, "in tests/ but in no add_executable source list — it compiles "
                "into nothing and its TEST_CASEs never run")
            for f in offenders]
    rows += [(f, "named in an add_executable source list but not on disk")
             for f in stale]
    return rows



def strip_cpp_comments(text):
    """Without comments, but with strings: a name in a comment must not count."""
    out, i, n = [], 0, len(text)
    while i < n:
        c = text[i]
        if c == "/" and i + 1 < n and text[i + 1] == "/":
            j = text.find("\n", i)
            i = n if j < 0 else j
        elif c == "/" and i + 1 < n and text[i + 1] == "*":
            j = text.find("*/", i + 2)
            i = n if j < 0 else j + 2
            out.append(" ")
        elif c in "\"'":
            j = i + 1
            while j < n:
                if text[j] == "\\":
                    j += 2
                    continue
                if text[j] == c:
                    break
                j += 1
            out.append(text[i:j + 1])
            i = j + 1
        else:
            out.append(c)
            i += 1
    return "".join(out)


def engine_harness_defs(src):
    """Every function of the program that is a test, with its kind: {name: ending}. Those named
    run_* in main.cpp, and three in files of their own.
    """
    names = {fn: ("gate" if fn.endswith(("_gate", "_gates"))
                  else "test" if fn.endswith("_test") else "other")
             for fn in re.findall(r"^static int (run_[a-z0-9_]+)\(", src, re.M)}
    src_root = os.path.join(REPO, "src")
    for dirpath, _dirs, files in os.walk(src_root):
        for f in sorted(files):
            if not f.endswith((".cpp", ".cc")):
                continue
            path = os.path.join(dirpath, f)
            if os.path.realpath(path) == os.path.realpath(MAIN_CPP):
                continue
            try:
                text = open(path, encoding="utf-8", errors="replace").read()
            except OSError:
                continue
            for fn in re.findall(r"^(?:static )?int (run_[a-z0-9_]+)\(",
                                 text, re.M):
                if fn.endswith(("_gate", "_gates")):
                    names.setdefault(fn, "gate")
                elif fn.endswith("_test"):
                    names.setdefault(fn, "test")
    return names


def engine_gate_flags():
    """Which options run it. Most stand in the table kGates; the others are called behind a
    condition. If the statement with the call names no option, the innermost condition
    around it that names one counts.
    """
    src = strip_cpp_comments(
        open(MAIN_CPP, encoding="utf-8", errors="replace").read())
    bool_to_flag = dict(re.findall(
        r"\b(?:const\s+)?bool\s+([a-z0-9_]+)\s*=\s*(?:args\.has|asked)\("
        r'"(--[a-z0-9-]+)"\)', src))
    str_to_flag = dict(re.findall(
        r"\bstd::string\s+([a-z0-9_]+)\s*=\s*args\.text\(\s*"
        r'"(--[a-z0-9-]+)"', src))

    def flags_in(text):
        found = set(re.findall(r'"(--[a-z0-9-]+)"', text))
        for name in re.findall(r"\b([a-z0-9_]+)\b", text):
            if name in bool_to_flag:
                found.add(bool_to_flag[name])
            if name in str_to_flag:
                found.add(str_to_flag[name])
        return found

    def innermost_guard(pos):
        """The options of the nearest `if` that names any."""
        i, depth = pos, 0
        while i > 0:
            ch = src[i]
            if ch == "}":
                depth += 1
            elif ch == "{":
                if depth == 0:
                    j = i - 1
                    while j > 0 and src[j] not in ";}{":
                        j -= 1
                    header = src[j + 1:i]
                    if re.search(r"\b(if|else)\b", header):
                        found = flags_in(header)
                        if found:
                            return found
                else:
                    depth -= 1
            i -= 1
        return set()

    harnesses = engine_harness_defs(src)
    in_table = {}
    for flag, run in TABLE_ROW.findall(src):
        for fn in re.findall(r"\brun_[a-z0-9_]+", run):
            in_table.setdefault(fn, set()).add(flag)
    dispatch = {}
    for fn in harnesses:
        found = set(in_table.get(fn, ()))
        for m in re.finditer(r"(?<![A-Za-z0-9_])" + re.escape(fn) + r"\s*\(",
                             src):
            line_start = src.rfind("\n", 0, m.start()) + 1
            line_end = src.find("\n", m.start())
            line = src[line_start:line_end if line_end > 0 else len(src)]
            if re.match(r"\s*(?:static\s+)?int\s+" + re.escape(fn), line):
                continue                      # the definition / declaration
            stmt = max(src.rfind(";", 0, m.start()),
                       src.rfind("{", 0, m.start()),
                       src.rfind("}", 0, m.start())) + 1
            here = flags_in(src[stmt:m.start()])
            if not here:
                here = innermost_guard(m.start())
            found |= here
        if found:
            dispatch[fn] = found
    return sorted(harnesses), dispatch


def reachability_corpus(tests):
    """Where an option has to be found to count as used: only in scripts that tests run. Not in
    tools that no test runs, and not in the program itself, which has every option in it.
    """
    corpus = json.dumps(tests)
    for path in sorted(include_closure(registered_scripts(tests))):
        if not os.path.isfile(path):
            continue
        if not path.endswith((".cmake", ".sh", ".py")):
            continue
        corpus += open(path, encoding="utf-8", errors="replace").read()
    return corpus


def check_c2c(tests, report):
    """Every test of the program is run by a test of ctest."""
    gates, dispatch = engine_gate_flags()
    kinds = engine_harness_defs(strip_cpp_comments(
        open(MAIN_CPP, encoding="utf-8", errors="replace").read()))
    corpus = reachability_corpus(tests)
    offenders = []
    reached = {"gate": 0, "test": 0, "other": 0}
    total = {"gate": 0, "test": 0, "other": 0}
    for g in gates:
        kind = kinds.get(g, "other")
        total[kind] += 1
        flags = dispatch.get(g, set())
        if not flags:
            offenders.append((g, "no CLI flag dispatches it in src/main.cpp"))
        elif any(f in corpus for f in flags):
            reached[kind] += 1
        else:
            offenders.append(
                (g, "its flag(s) " + ", ".join(sorted(flags)) +
                    " are named by no registered test"))
    report.append(
        f"C2c engine harness entry points: {len(gates)}; reachable from a "
        f"registered test: {sum(reached.values())}; offenders: "
        f"{len(offenders)}")
    # By kind, to see if a whole kind is missing.
    for kind in ("gate", "test", "other"):
        report.append(f"  C2c run_*_{kind if kind != 'other' else '<other>'}: "
                      f"{total[kind]} defined, {reached[kind]} reachable, "
                      f"{total[kind] - reached[kind]} not")
    return offenders



def parse_ledger(report):
    rows, errors = {}, 0
    if not os.path.isfile(LEDGER):
        report.append(f"FAIL: no ledger at {LEDGER}")
        return rows, 1
    with open(LEDGER, encoding="utf-8") as fh:
        for n, raw in enumerate(fh, 1):
            line = raw.rstrip("\n")
            if not line.strip() or line.lstrip().startswith("#"):
                continue
            parts = line.split("\t")
            if len(parts) != 3:
                report.append(f"FAIL: {LEDGER}:{n}: expected "
                              f"'kind<TAB>name<TAB>reason', got {line!r}")
                errors += 1
                continue
            kind, name, reason = (p.strip() for p in parts)
            if kind not in KINDS:
                report.append(f"FAIL: {LEDGER}:{n}: unknown kind {kind!r}")
                errors += 1
                continue
            if not name or not reason:
                report.append(f"FAIL: {LEDGER}:{n}: empty column")
                errors += 1
                continue
            rows[(kind, name)] = reason
    return rows, errors



def report_c2d(tests, report):
    """Only listed: options for tests that no test of ctest names. Not all of them need one,
    because some only print something for a person.
    """
    src = open(MAIN_CPP, encoding="utf-8", errors="replace").read()
    if not os.path.isfile(OPTIONS_CPP):
        report.append("C2d (heuristic, NOT enforced): no option table "
                      "— flag census not taken")
        return
    table = open(OPTIONS_CPP, encoding="utf-8", errors="replace").read()
    flags = sorted({f for f in re.findall(r'"(--[a-z0-9-]+)"', table)
                    if f.endswith("-test")})
    corpus = reachability_corpus(tests)
    unreached = [f for f in flags if f not in corpus]
    report.append(f"C2d (REPORTED, NOT enforced) CLI `--*-test` flags in "
                  f"command_line.cpp's option table: {len(flags)}; named by "
                  f"at least one registered test: {len(flags) - len(unreached)}"
                  f"; named by none: {len(unreached)}")
    for f in unreached:
        report.append(f"  C2d unreached flag: {f}")
    report_c2e(src, unreached, report)


def report_c2e(src, unreached, report):
    """Only listed: which of those print [PASS] or [FAIL], so that somebody has written a test
    that nobody runs. The option is followed to its function, and the text of that is
    searched. One without a function is counted apart. Such an option has to be run and read
    before it becomes a test, because some print FAILED and end well.
    """
    bodies = _handler_bodies(src)
    bracket, worded, aid, unresolved = [], [], [], []
    for flag in unreached:
        body = bodies.get(flag)
        if body is None:
            unresolved.append(flag)
            continue
        # Three calls deep, because many only call another function.
        reach = _verdict_reach(body, bodies)
        if reach == "bracket":
            bracket.append(flag)
        elif reach == "worded":
            worded.append(flag)
        else:
            aid.append(flag)
    # Some print [PASS] and others PASSED. Both are counted, each by itself.
    report.append(
        f"C2e (REPORTED, NOT enforced) of those {len(unreached)} unreached "
        f"flags: {len(bracket)} dispatch a handler containing a [PASS]/[FAIL] "
        f"literal; {len(worded)} more print a bare PASSED/FAILED verdict "
        f"instead; {len(bracket) + len(worded)} gate-shaped in total; "
        f"{len(aid)} print no verdict at all (aids); {len(unresolved)} have no "
        f"resolvable handler")
    for f in bracket:
        report.append(f"  C2e gate-shaped [PASS]/[FAIL], unread: {f} -> "
                      + bodies[f + "\0name"])
    for f in worded:
        report.append(f"  C2e gate-shaped PASSED/FAILED, unread: {f} -> "
                      + bodies[f + "\0name"])
    for f in aid:
        report.append(f"  C2e aid (no verdict literal): {f} -> "
                      + bodies[f + "\0name"])
    for f in unresolved:
        report.append(f"  C2e no resolvable handler: {f}")


# What stands before the call itself.
_NOT_A_HANDLER = {"has", "text", "number", "integer", "asked", "finish", "atoi",
                  "atof", "stoi", "stof", "strtol", "strtoul", "strtod",
                  "static_cast", "printf", "fprintf", "exit", "spdlog", "info",
                  "error", "warn", "debug", "format", "string", "size_t",
                  "if", "for", "while", "switch", "return", "sizeof"}


def _verdict_reach(body, bodies, depth=3):
    """"bracket", "worded" or None, with the functions that it calls."""
    seen, frontier, best = set(), [body], None
    for _ in range(depth):
        nxt = []
        for b in frontier:
            if "[PASS]" in b or "[FAIL]" in b:
                return "bracket"
            if best is None and re.search(r"\b(PASSED|FAILED)\b", b):
                best = "worded"
            for name in re.findall(
                    r"\b(?:osc::)?(?:test::)?((?:test|run)_[a-z0-9_]*)\s*\(", b):
                if name in bodies and name not in seen:
                    seen.add(name)
                    nxt.append(bodies[name])
        if not nxt:
            break
        frontier = nxt
    return best


def _first_handler_call(tail, bodies):
    """The first call that can be the test: one named test_* or run_*, or else the first
    function that is known.
    """
    calls = [m.group(1) for m in re.finditer(
        r"\b(?:osc::)?(?:test::)?([a-z_][a-z0-9_]*)\s*\(", tail)]
    for name in calls:
        if (name.startswith(("test_", "run_", "dump_", "check_"))
                and name in bodies):
            return name
    for name in calls:
        if name not in _NOT_A_HANDLER and name in bodies:
            return name
    return None


def _handler_bodies(src):
    """{option: the text of its function}, and under `option + " name"` its name."""
    stripped = strip_cpp_comments(src)
    all_src = "\n".join([stripped] + [
        strip_cpp_comments(open(path, encoding="utf-8", errors="replace").read())
        for path in SUITES])

    # Every function of these files, by its braces.
    bodies = {}
    for m in re.finditer(r"^(?:[A-Za-z_][A-Za-z0-9_:<>,& *]*\s+)?"
                         r"([A-Za-z_][A-Za-z0-9_]*)\s*\([^;{]*\)\s*\{",
                         all_src, re.M):
        name = m.group(1)
        i = all_src.index("{", m.start())
        depth, j = 0, i
        while j < len(all_src):
            if all_src[j] == "{":
                depth += 1
            elif all_src[j] == "}":
                depth -= 1
                if depth == 0:
                    break
            j += 1
        bodies.setdefault(name, all_src[i:j])

    bool_to_flag = dict(re.findall(
        r"\b(?:const\s+)?bool\s+([a-z0-9_]+)\s*=\s*(?:args\.has|asked)\("
        r'"(--[a-z0-9-]+)"\)', stripped))
    flag_to_bool = {v: k for k, v in bool_to_flag.items()}

    # By name as well as by option, so that calls can be followed. Options begin with `--`, so
    # the two do not mix.
    out = dict(bodies)
    for flag, run in TABLE_ROW.findall(stripped):
        for name in re.findall(r"\b(?:run|test)_[a-z0-9_]+", run):
            if name in bodies:
                out[flag] = bodies[name]
                out[flag + "\0name"] = name
                break
    for flag, ident in flag_to_bool.items():
        if flag in out:
            continue
        # The first call behind the condition.
        for m in re.finditer(r"if\s*\([^)]{0,300}?\b" + re.escape(ident) +
                             r"\b[^)]{0,300}?\)\s*\{?", stripped):
            tail = stripped[m.end():m.end() + 600]
            name = _first_handler_call(tail, bodies)
            if name:
                out[flag] = bodies[name]
                out[flag + "\0name"] = name
                break
    # Where the option itself stands in the condition.
    for m in re.finditer(r'(?:args\.has|asked)\("(--[a-z0-9-]+)"\)'
                         r"[^)]{0,300}?\)\s*\{?", stripped):
        flag = m.group(1)
        if flag in out:
            continue
        tail = stripped[m.end():m.end() + 600]
        name = _first_handler_call(tail, bodies)
        if name:
            out[flag] = bodies[name]
            out[flag + "\0name"] = name
    return out


def report_c3_c4(tests, report):
    """Two kinds of faults that can only be guessed at. Both are printed and never fail."""
    # A test that wants a count to be 0 should also want some other count not to be, or it may
    # have looked at nothing.
    src = open(MAIN_CPP, encoding="utf-8", errors="replace").read()
    gates, _ = engine_gate_flags()
    bodies = {}
    for g in gates:
        m = re.search(r"^static int %s\(" % re.escape(g), src, re.M)
        if not m:
            continue
        depth, i, start = 0, m.start(), None
        while i < len(src):
            if src[i] == "{":
                depth += 1
                if start is None:
                    start = i
            elif src[i] == "}":
                depth -= 1
                if depth == 0 and start is not None:
                    break
            i += 1
        bodies[g] = src[m.start():i]
    denom = re.compile(r"<\s*1\b|==\s*0\b|<=\s*0\b|\.empty\(\)|"
                       r"denominator|vacuous|empty population", re.I)
    without = sorted(g for g, b in bodies.items() if not denom.search(b))
    report.append(f"C3 (heuristic, NOT enforced) engine gate functions: "
                  f"{len(bodies)}; with a positive-denominator or "
                  f"vacuity guard in the body: {len(bodies) - len(without)}; "
                  f"without one: {len(without)}")
    for g in without:
        report.append(f"  C3 no visible denominator guard: {g}")

    # "Passed" is printed in both branches of an `if`.
    echo_files = SUITES + [MAIN_CPP]
    for d in (TESTS, os.path.join(REPO, "tools")):
        echo_files += [os.path.join(d, f) for f in sorted(os.listdir(d))
                       if f.endswith((".cmake", ".py", ".sh"))]
    printer = re.compile(r"(message\s*\(|print\s*\(|spdlog::(info|warn)|"
                         r"\bLOG\s*\(|\becho\b|std::cout|printf)")
    verdict = re.compile(r"\b(PASSED|PASS|SUCCESS|OK)\b")
    # Within seven lines after the `else`, because there may be another `if` in between.
    sites, both_branches = 0, []
    for path in echo_files:
        try:
            lines = open(path, encoding="utf-8",
                         errors="replace").read().splitlines()
        except OSError:
            continue
        hits = {i for i, l in enumerate(lines)
                if printer.search(l) and verdict.search(l)}
        sites += len(hits)
        for i, line in enumerate(lines):
            if not re.search(r"^\s*(\}\s*)?else\b", line):
                continue
            after = any(j in hits for j in range(i + 1, min(len(lines), i + 8)))
            before = any(j in hits for j in range(max(0, i - 10), i))
            if after and before:
                both_branches.append(f"{Path(path).relative_to(REPO).as_posix()}:{i + 1}")
    report.append(f"C4 (heuristic, NOT enforced) printed-verdict sites in "
                  f"gate-reachable code: {sites}; of those, `else` branches "
                  f"that print a verdict when the `if` branch printed one too: "
                  f"{len(both_branches)}")
    report.append(f"  C4 the {len(both_branches)} flagged sites are a "
                  f"HEURISTIC, not a verdict: read each before acting. Full "
                  f"list follows, unsliced.")
    for s in both_branches:
        report.append(f"  C4 both-branch candidate: {s}")



def main():
    global LEDGER
    ap = argparse.ArgumentParser(
        description=__doc__,
        formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--build-dir", default=os.path.join(REPO, "build-rel"),
                    help="configured build dir whose ctest list is the "
                         "denominator (default <repo>/build-rel)")
    ap.add_argument("--config", default=None,
                    help="which build of a folder that has several, such as Release")
    ap.add_argument("--check", action="store_true",
                    help="enforce C1/C2a/C2b/C2c (the gate form)")
    ap.add_argument("--report", action="store_true",
                    help="also print the C3/C4 heuristic census")
    ap.add_argument("--ledger", default=LEDGER)
    ap.add_argument("--tests-json", default=None,
                    help="FIXTURES ONLY: read the registered-test list from a "
                         "ctest-shaped JSON file instead of asking ctest. The "
                         "chosen source is printed either way.")
    args = ap.parse_args()

    LEDGER = args.ledger

    report, errors = [], []
    tests = registered_tests(args.build_dir, report, args.tests_json, args.config)
    if tests is None:
        print("\n".join(report))
        print("gate census: FAILED (no denominator — see above). A census "
              "without a denominator is the defect it audits, so this is a "
              "failure and never a skip.")
        return 1

    report.insert(0, f"DENOMINATOR M = {len(tests)} registered tests, from "
                     f"`ctest --show-only=json-v1` in {args.build_dir}")

    ledger, ledger_errors = parse_ledger(report)
    if ledger_errors:
        errors.append(f"{ledger_errors} malformed ledger row(s)")

    found = {}
    for kind, rows in (("unresolvable-command", check_c1(tests, report)),
                       ("unregistered-script", check_c2a(tests, report)),
                       ("orphan-test-source", check_c2b(report)),
                       ("unreached-engine-gate", check_c2c(tests, report))):
        for name, why in rows:
            found[(kind, name)] = why

    unlicensed = sorted(k for k in found if k not in ledger)
    stale = sorted(k for k in ledger if k not in found)
    report.append(f"offenders found: {len(found)}; licensed by the ledger: "
                  f"{len(found) - len(unlicensed)}; UNLICENSED: "
                  f"{len(unlicensed)}; stale ledger rows: {len(stale)}")

    for kind, name in unlicensed:
        errors.append(f"UNLICENSED {kind}: {name} — {found[(kind, name)]}. "
                      f"Register it, or add a row to {LEDGER} saying why it "
                      f"is not registered.")
    for kind, name in stale:
        errors.append(f"STALE ledger row: {kind}\t{name} is no longer an "
                      f"offender. Remove the row — a ledger that only grows "
                      f"is a way of not measuring.")

    if args.report:
        report_c2d(tests, report)
        report_c3_c4(tests, report)

    print("\n".join(report))
    if errors:
        print("\n".join("ERROR: " + e for e in errors))
        print(f"gate census: FAILED ({len(errors)} error(s)) over M="
              f"{len(tests)} registered tests")
        return 1
    print(f"gate census: PASSED over M={len(tests)} registered tests — "
          f"0 unlicensed offenders, 0 stale ledger rows")
    return 0


if __name__ == "__main__":
    sys.exit(main())
