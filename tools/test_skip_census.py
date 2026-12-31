#!/usr/bin/env python3
"""tools/skip_census.py on logs made here, in ctest's own format, and with SKIP_CENSUS_FACT_*
in place of what this computer has:
  a test that skips without a reason is named
  so is one that must never skip
  a row that is missing in the list is a fault
  a test that skips for its reason is fine, and so is a log without any
  the list in git fits CMakeLists.txt
"""
from __future__ import annotations

import os
import pathlib
import shutil
import subprocess
import sys
import tempfile

REPO = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
CENSUS = os.path.join(REPO, "tools", "skip_census.py")
REGISTRY = os.path.join(REPO, "tests", "data", "skip-census.tsv")
CMAKELISTS = os.path.join(REPO, "tests", "CMakeLists.txt")

# As ctest 4.4 prints it.
LOG_ZERO_SKIPS = """\
Test project /tmp/fake/build
    Start 1: aa_gate_faf
1/2 Test #1: aa_gate_faf ......................   Passed    0.00 sec
    Start 2: keymap_vocabulary_audit
2/2 Test #2: keymap_vocabulary_audit ...........   Passed    0.00 sec

100% tests passed out of 2

Total Test time (real) =   0.01 sec
"""

LOG_ONE_SKIP = """\
Test project /tmp/fake/build
    Start 1: aa_gate_faf
1/2 Test #1: aa_gate_faf ......................   Passed    0.00 sec
    Start 2: keymap_vocabulary_audit
2/2 Test #2: keymap_vocabulary_audit ..........***Skipped   0.00 sec

100% tests passed out of 2

Total Test time (real) =   0.01 sec

The following tests did not run:
\t  2 - keymap_vocabulary_audit (Skipped)
"""

LOG_NEVER_SKIP = """\
Test project /tmp/fake/build
    Start 1: state_placement_gate
1/1 Test #1: state_placement_gate ............***Skipped   0.00 sec

100% tests passed out of 1

Total Test time (real) =   0.01 sec

The following tests did not run:
\t  1 - state_placement_gate (Skipped)
"""


def run_census(log_text: str, facts: dict | None = None,
               registry: str | None = None) -> tuple[int, str]:
    """--check with one log."""
    env = dict(os.environ)
    for name, present in (facts or {}).items():
        env[f"SKIP_CENSUS_FACT_{name.upper()}"] = "1" if present else "0"
    with tempfile.NamedTemporaryFile("w", suffix=".log", delete=False) as fh:
        fh.write(log_text)
        log = fh.name
    cmd = [sys.executable, CENSUS, "--check", "--log", log,
           "--build-dir", "/tmp/fake/build"]
    if registry:
        cmd += ["--registry", registry]
    r = subprocess.run(cmd, capture_output=True, text=True, env=env)
    os.unlink(log)
    return r.returncode, r.stdout + r.stderr


def run_static(registry: str | None = None) -> tuple[int, str]:
    cmd = [sys.executable, CENSUS, "--static"]
    if registry:
        cmd += ["--registry", registry]
    r = subprocess.run(cmd, capture_output=True, text=True)
    return r.returncode, r.stdout + r.stderr


def main() -> int:
    failures = []
    # A computer that has everything: nothing may skip.
    all_present = {f: True for f in (
        "install-faf", "install-vanilla", "install-any", "install-both",
        "render", "engine", "probe", "corpus", "libclang", "archives",
        "archives-both", "faf-root", "map-009", "map-039")}

    rc, out = run_census(LOG_ZERO_SKIPS, all_present)
    if rc != 0:
        failures.append(f"GREEN-2 zero skips must pass, got rc {rc}:\n{out}")

    rc, out = run_census(LOG_ONE_SKIP, all_present)
    if rc != 1 or "keymap_vocabulary_audit" not in out:
        failures.append(f"RED-1 unlicensed skip must fail naming the test, "
                        f"got rc {rc}:\n{out}")

    # One without a game: that test may.
    licensed = dict(all_present, archives=False)
    rc, out = run_census(LOG_ONE_SKIP, licensed)
    if rc != 0:
        failures.append(f"GREEN-1 licensed skip must pass, got rc {rc}:\n{out}")

    rc, out = run_census(LOG_NEVER_SKIP, all_present)
    if rc != 1 or "state_placement_gate" not in out:
        failures.append(f"RED-2 never-licensed skip must fail, got rc {rc}:\n{out}")

    # The list without one of its rows.
    with tempfile.TemporaryDirectory() as td:
        reg = pathlib.Path(td) / "skip-census.tsv"
        lines = [l for l in pathlib.Path(REGISTRY).read_text(encoding="utf-8").splitlines(True)
                 if not l.startswith("aa_gate_faf\t")]
        reg.write_text("".join(lines), encoding="utf-8")
        rc, out = run_static(str(reg))
        if rc != 1 or "aa_gate_faf" not in out:
            failures.append(f"RED-3 static half must fail on a deleted row, "
                            f"got rc {rc}:\n{out}")

    rc, out = run_static()
    if rc != 0:
        failures.append(f"GREEN-3 committed registry vs real CMakeLists must "
                        f"pass, got rc {rc}:\n{out}")

    for f in failures:
        print("FAIL: " + f, file=sys.stderr)
    if failures:
        print(f"{len(failures)} fixture(s) failed", file=sys.stderr)
        return 1
    print("skip_census fixtures OK (6 assertions)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
