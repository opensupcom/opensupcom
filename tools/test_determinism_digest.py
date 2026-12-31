#!/usr/bin/env python3
"""tools/determinism_digest.py with a small script instead of the program, which prints what
the test wants.
"""
from __future__ import annotations

import os
import pathlib
import subprocess
import sys
import tempfile

TOOL = pathlib.Path(__file__).resolve().parent / "determinism_digest.py"

STREAM = """\
SYNC tick=0 total=1111111111111111 clock_rng_ids=2222222222222222 \
armies=3333333333333333 scheduler=4444444444444444 entities=5555555555555555 \
unit_orders=6666666666666666 weapons=7777777777777777 \
economy_events=8888888888888888 lua_state=9999999999999999
SYNC tick=10 total=aaaaaaaaaaaaaaaa clock_rng_ids=bbbbbbbbbbbbbbbb \
armies=cccccccccccccccc scheduler=dddddddddddddddd entities=eeeeeeeeeeeeeeee \
unit_orders=ffffffffffffffff weapons=0123456789abcdef \
economy_events=fedcba9876543210 lua_state=0f0f0f0f0f0f0f0f
"""

FAILURES: list[str] = []


def fake_probe(directory: pathlib.Path, text: str) -> pathlib.Path:
    path = directory / "fake_probe.py"
    path.write_text("#!/usr/bin/env python3\nimport sys\n"
                    f"sys.stdout.write({text!r})\n", encoding="utf-8")
    path.chmod(0o755)
    if os.name == "nt":  # which starts no script by its first line
        starter = path.with_suffix(".cmd")
        starter.write_text(f'@"{sys.executable}" "%~dp0{path.name}"\n', encoding="utf-8")
        return starter
    return path


def run_direct(probe: pathlib.Path, pin: pathlib.Path, mode: str):
    # --probe takes one path, so the script can be run by itself.
    return subprocess.run(
        [sys.executable, str(TOOL), "--probe", str(probe), mode,
         "--pin", str(pin)],
        capture_output=True, text=True)


def expect(name: str, condition: bool, detail: str = "") -> None:
    if condition:
        print(f"  ok   {name}")
    else:
        print(f"  FAIL {name}{': ' + detail if detail else ''}")
        FAILURES.append(name)


def main() -> int:
    with tempfile.TemporaryDirectory() as td:
        d = pathlib.Path(td)
        pin = d / "pin.tsv"

        # 1. Written, and compared with the same: fine.
        probe = fake_probe(d, STREAM)
        r = run_direct(probe, pin, "--write")
        expect("write seals a pin", r.returncode == 0 and pin.exists(),
               r.stderr)
        r = run_direct(probe, pin, "--check")
        expect("check passes on an unchanged stream", r.returncode == 0,
               r.stderr)

        # 2. One part differs: a fault, with its name.
        moved = STREAM.replace("entities=eeeeeeeeeeeeeeee",
                               "entities=eeeeeeeeeeeeeeef")
        (d / "b").mkdir(exist_ok=True)
        r = run_direct(fake_probe(d / "b", moved), pin, "--check")
        expect("check FAILS when one component moves", r.returncode == 1,
               r.stderr)
        expect("the failure names the component and the tick",
               "entities" in r.stderr and "tick 10" in r.stderr, r.stderr)

        # 3. Less than before is a fault.
        short = STREAM.splitlines(keepends=True)[0]
        (d / "c").mkdir(exist_ok=True)
        r = run_direct(fake_probe(d / "c", short), pin, "--check")
        expect("check FAILS on a truncated stream", r.returncode == 1,
               r.stderr)

        # 4. Nothing at all is refused, also when it is to be written, because that would always
        # fit later.
        (d / "e").mkdir(exist_ok=True)
        empty = fake_probe(d / "e", "")
        r = run_direct(empty, d / "empty.tsv", "--write")
        expect("write REFUSES an empty stream",
               r.returncode == 1 and not (d / "empty.tsv").exists(), r.stderr)
        r = run_direct(empty, pin, "--check")
        expect("check REFUSES an empty stream", r.returncode == 1, r.stderr)

        # 5. Without numbers to compare with: 2.
        r = run_direct(probe, d / "absent.tsv", "--check")
        expect("a missing pin exits 2, not 0", r.returncode == 2, r.stderr)

        # 6. Without the program: 77.
        r = run_direct(d / "nope", pin, "--check")
        expect("a missing probe exits 77 (SKIP)", r.returncode == 77,
               r.stderr)

    print(f"\n{len(FAILURES)} failure(s)")
    return 1 if FAILURES else 0


if __name__ == "__main__":
    sys.exit(main())
