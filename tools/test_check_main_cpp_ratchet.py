#!/usr/bin/env python3
"""tools/check_main_cpp_ratchet.py on files made here: each of its limits can fail."""
from __future__ import annotations

import os
import re
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
TOOL = os.path.join(HERE, "check_main_cpp_ratchet.py")

CLOSER = "}"
GOOD_BODY_TAIL = [
    "    if (parse_flag(argc, argv, \"--one-test\")) {",
     "        return 0;",
     "    }"]


def synth(extra_lines: int = 0, extra_flags: int = 0) -> str:
    out = ["int main(int argc, char* argv[]) {"]
    out += [f"    // filler line {i}" for i in range(40)]
    out += [f'    if (parse_flag(argc, argv, "--extra{i}")) {{\n'
            f"        return 1;\n    }}" for i in range(extra_flags)]
    out += GOOD_BODY_TAIL
    out += ["// pad"] + ["// extra"] * extra_lines
    return "\n".join(out) + "\n" + CLOSER + "\n"


def run(path: str) -> tuple[int, str]:
    p = subprocess.run([sys.executable, TOOL, "--file", path],
                       capture_output=True, text=True)
    return p.returncode, p.stdout + p.stderr


def main() -> int:
    failures = 0
    with tempfile.TemporaryDirectory() as td:
        # The limits are those of the tool, so these files are clearly above or below.
        import importlib.util
        spec = importlib.util.spec_from_file_location("ratchet", TOOL)
        mod = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(mod)

        # 1. A small file passes.
        good = os.path.join(td, "good.cpp")
        open(good, "w", encoding="utf-8").write(synth())
        rc, out = run(good)
        ok = rc == 0 and "ratchet holds" in out
        print(f"[{'PASS' if ok else 'FAIL'}] compliant file is green")
        failures += 0 if ok else 1

        # 2. Too many lines.
        big = os.path.join(td, "big.cpp")
        open(big, "w", encoding="utf-8").write(synth(extra_lines=mod.MAIN_LINES_SEALED))
        rc, out = run(big)
        ok = rc == 1 and re.search(r"lines\s+\d+\s*/\s*\d+\s+FAIL", out) is not None
        print(f"[{'PASS' if ok else 'FAIL'}] oversize trips line seal: "
              f"rc={rc}")
        failures += 0 if ok else 1

        # 3. One option too many.
        flg = os.path.join(td, "flags.cpp")
        open(flg, "w", encoding="utf-8").write(
            synth(extra_flags=mod.MAIN_FLAG_LITERALS_SEALED))
        rc, out = run(flg)
        ok = rc == 1 and "flag literals" in out and "FAIL" in out
        print(f"[{'PASS' if ok else 'FAIL'}] extra flag dispatch trips "
              f"flag seal: rc={rc}")
        failures += 0 if ok else 1

        # 4. One block too many.
        blk = os.path.join(td, "blocks.cpp")
        body_blocks = mod.MAIN_DEPTH1_BLOCKS_SEALED + 1
        parts = ["int main(int argc, char* argv[]) {"]
        for i in range(body_blocks):
            parts.append(f"    if (argv[1]) {{ // block {i}\n        {i};\n"
                         "    }")
        open(blk, "w", encoding="utf-8").write("\n".join(parts) + "}\n")
        m = mod.measure(blk)
        ok = m["blocks"] > mod.MAIN_DEPTH1_BLOCKS_SEALED
        print(f"[{'PASS' if ok else 'FAIL'}] block counter exceeds seal on "
              f"{body_blocks} blocks (measured {m['blocks']})")
        failures += 0 if ok else 1

    print(f"\nfixtures: {4 - failures}/4 passed")
    return 1 if failures else 0

if __name__ == "__main__":
    sys.exit(main())
