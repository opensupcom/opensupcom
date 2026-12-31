#!/usr/bin/env python3
"""tools/gate_census.py on a small repository made here. Each fault is put in once, and it has
to name it:
  a script in tests/ that nothing runs
  a tests/*.cpp that is in no list of sources, or only in a comment
  a test of the program whose option no test names
  a test whose script does not exist
  a row of its list that nothing needs, and one that cannot be read
And it has to accept a repository without a fault, and one whose fault has a row. Needs no
game, no build and no graphics card.
"""
from __future__ import annotations

import json
import os
import shutil
import subprocess
import sys
import tempfile

REPO = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
CENSUS_SRC = os.path.join(REPO, "tools", "gate_census.py")

LEDGER_HEADER = "# kind\tname\treason\n"

MAIN_CPP = """\
// synthetic src/main.cpp for the gate-census fixtures
static int run_alpha_gate(const osc::BootContext& ctx) { return 0; }
static int run_beta_gate(const osc::BootContext& ctx) { return 0; }
static const Gate kGates[] = {
    {"--beta-test", run_beta_gate},
};

int main(int argc, char** argv) {
    const bool alpha_test = asked("--alpha-test");
    if (alpha_test) {
        return run_alpha_gate(boot_ctx);
    }
}
"""

CMAKELISTS = """\
add_executable(osc_tests
    test_one.cpp
    test_two.cpp
)
add_test(NAME alpha_gate COMMAND cmake -P ${CMAKE_SOURCE_DIR}/tests/check_alpha.cmake)
add_test(NAME beta_gate COMMAND cmake -P ${CMAKE_SOURCE_DIR}/tests/check_beta.cmake)
"""


def build_repo(root):
    """The smallest repository that it can look at."""
    os.makedirs(os.path.join(root, "tools"))
    os.makedirs(os.path.join(root, "tests", "data"))
    os.makedirs(os.path.join(root, "src"))
    shutil.copy(CENSUS_SRC, os.path.join(root, "tools", "gate_census.py"))
    write(os.path.join(root, "src", "main.cpp"), MAIN_CPP)
    write(os.path.join(root, "tests", "CMakeLists.txt"), CMAKELISTS)
    write(os.path.join(root, "tests", "data", "gate-census.tsv"), LEDGER_HEADER)
    for name in ("check_alpha.cmake", "check_beta.cmake"):
        write(os.path.join(root, "tests", name), "# a gate\n")
    write(os.path.join(root, "tests", "test_one.cpp"), "TEST_CASE(\"a\") {}\n")
    write(os.path.join(root, "tests", "test_two.cpp"), "TEST_CASE(\"b\") {}\n")
    tests = {"tests": [
        {"name": "alpha_gate",
         "command": [shutil.which("cmake") or "/usr/bin/cmake", "-P",
                     os.path.join(root, "tests", "check_alpha.cmake"),
                     "--alpha-test"]},
        {"name": "beta_gate",
         "command": [shutil.which("cmake") or "/usr/bin/cmake", "-P",
                     os.path.join(root, "tests", "check_beta.cmake"),
                     "--beta-test"]},
    ]}
    write(os.path.join(root, "tests.json"), json.dumps(tests))
    return os.path.join(root, "tests.json")


def write(path, text):
    with open(path, "w", encoding="utf-8") as fh:
        fh.write(text)


def run_census(root, tests_json):
    out = subprocess.run(
        [sys.executable, os.path.join(root, "tools", "gate_census.py"),
         "--check", "--tests-json", tests_json,
         "--build-dir", os.path.join(root, "no-such-build")],
        capture_output=True, text=True, timeout=300)
    return out.returncode, out.stdout + out.stderr


FAILURES = []


def expect(label, cond, detail=""):
    if cond:
        print(f"  ok   {label}")
    else:
        print(f"  FAIL {label}: {detail}")
        FAILURES.append(label)


def fixture(label, mutate, want_rc, want_text):
    """A good repository with one change, and what has to be said about it."""
    with tempfile.TemporaryDirectory() as root:
        tests_json = build_repo(root)
        tests_json = mutate(root, tests_json) or tests_json
        rc, text = run_census(root, tests_json)
        expect(f"{label}: exit {want_rc}", rc == want_rc,
               f"got {rc}\n{text}")
        for needle in want_text:
            expect(f"{label}: names {needle!r}", needle in text,
                   f"output was:\n{text}")


def main():
    print("gate-census fixtures")

    fixture("GREEN-1 clean repo", lambda root, tj: None, 0,
            ["gate census: PASSED", "DENOMINATOR SOURCE: --tests-json"])

    def plant_source_of_src(root, tj):
        """The program's own file, built into the tests as well."""
        write(os.path.join(root, "tests", "CMakeLists.txt"),
              CMAKELISTS.replace("    test_two.cpp\n",
                                 "    test_two.cpp\n    ${CMAKE_SOURCE_DIR}/src/probe.cpp\n"))
    fixture("GREEN-3 a source of src/ among the tests", plant_source_of_src, 0, ["gate census: PASSED"])

    def plant_orphan_script(root, tj):
        write(os.path.join(root, "tests", "check_orphan.cmake"), "# nobody\n")
    fixture("RED-1 unregistered gate script", plant_orphan_script, 1,
            ["UNLICENSED unregistered-script", "check_orphan.cmake"])

    def plant_orphan_source(root, tj):
        write(os.path.join(root, "tests", "test_orphan.cpp"), "TEST_CASE(){}\n")
    fixture("RED-2a orphan test source", plant_orphan_source, 1,
            ["UNLICENSED orphan-test-source", "test_orphan.cpp"])

    def plant_commented_source(root, tj):
        """Only in a comment, so it is not built."""
        write(os.path.join(root, "tests", "test_orphan.cpp"), "TEST_CASE(){}\n")
        write(os.path.join(root, "tests", "CMakeLists.txt"),
              CMAKELISTS.replace("    test_two.cpp\n",
                                 "    test_two.cpp\n    # test_orphan.cpp\n"))
    fixture("RED-2b source named only in a comment", plant_commented_source, 1,
            ["UNLICENSED orphan-test-source", "test_orphan.cpp"])

    def plant_unreached_gate(root, tj):
        write(os.path.join(root, "src", "main.cpp"), MAIN_CPP.replace(
            "static const Gate kGates[] = {\n",
            "static int run_gamma_gate(const osc::BootContext& ctx)"
            " { return 0; }\nstatic const Gate kGates[] = {\n"
            '    {"--gamma-test", run_gamma_gate},\n'))
    fixture("RED-3 unreached engine gate", plant_unreached_gate, 1,
            ["UNLICENSED unreached-engine-gate", "run_gamma_gate",
             "--gamma-test"])

    def plant_missing_script(root, tj):
        data = json.load(open(tj, encoding="utf-8"))
        data["tests"].append({
            "name": "ghost_gate",
            "command": [shutil.which("cmake") or "/usr/bin/cmake", "-P",
                        os.path.join(root, "tests", "check_deleted.cmake")]})
        write(tj, json.dumps(data))
    fixture("RED-4 registered command does not resolve", plant_missing_script,
            1, ["UNLICENSED unresolvable-command", "ghost_gate",
                "check_deleted.cmake"])

    def plant_stale_row(root, tj):
        write(os.path.join(root, "tests", "data", "gate-census.tsv"),
              LEDGER_HEADER +
              "unregistered-script\ttests/check_gone.cmake\tno longer exists\n")
    fixture("RED-5 stale ledger row", plant_stale_row, 1,
            ["STALE ledger row", "check_gone.cmake"])

    def plant_malformed_row(root, tj):
        write(os.path.join(root, "tests", "data", "gate-census.tsv"),
              LEDGER_HEADER + "unregistered-script\tonly-two-columns\n")
    fixture("RED-6 malformed ledger row", plant_malformed_row, 1,
            ["expected 'kind<TAB>name<TAB>reason'"])

    def plant_licensed_orphan(root, tj):
        write(os.path.join(root, "tests", "check_orphan.cmake"), "# nobody\n")
        write(os.path.join(root, "tests", "data", "gate-census.tsv"),
              LEDGER_HEADER +
              "unregistered-script\ttests/check_orphan.cmake\t"
              "deliberately manual, see the header\n")
    fixture("GREEN-2 licensed offender", plant_licensed_orphan, 0,
            ["gate census: PASSED", "licensed by the ledger: 1"])

    if FAILURES:
        print(f"\n{len(FAILURES)} fixture(s) FAILED: {', '.join(FAILURES)}")
        return 1
    print("\nall gate-census fixtures hold")
    return 0


if __name__ == "__main__":
    sys.exit(main())
