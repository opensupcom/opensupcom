#!/usr/bin/env python3
"""tools/audit_disasm_coverage.py: capstone stops at the first byte that it cannot read, so a
search with it may see only a part of a program and say "nowhere".
The first part has pieces of source, among them one with that fault, and needs nothing. The
second shows with the real capstone, if it is there, that it does stop, and that the three
right ways go on.
"""
import os
import subprocess
import sys
import tempfile

REPO = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
AUDIT = os.path.join(REPO, "tools", "audit_disasm_coverage.py")

FAILURES = []


def check(name, ok, detail=""):
    print("%-4s %s%s" % ("ok" if ok else "FAIL", name,
                         "" if ok else "  -- " + detail))
    if not ok:
        FAILURES.append(name)


# -- 1. Pieces of source --

# A search through a whole program that would stop somewhere.
SWEEP_UNBOUNDED = '''
from capstone import CS_ARCH_X86, CS_MODE_32, Cs
md = Cs(CS_ARCH_X86, CS_MODE_32)
md.detail = True
for insn in md.disasm(text, text_va):
    for op in insn.operands:
        if op.mem.disp == 0x1434:
            print(hex(insn.address))
'''

# The same, and it goes on.
SWEEP_SKIPDATA = '''
from capstone import CS_ARCH_X86, CS_MODE_32, Cs
md = Cs(CS_ARCH_X86, CS_MODE_32)
md.skipdata = True
for insn in md.disasm(text, text_va):
    print(insn.address)
'''

# One instruction at a time.
DECODE_ONE = '''
from capstone import CS_ARCH_X86, CS_MODE_32, Cs
md = Cs(CS_ARCH_X86, CS_MODE_32)
def decode_one(data, va, off):
    for insn in md.disasm(bytes(data[off:off + 16]), va + off, count=1):
        return insn
    return None
'''

# Only the first one.
FIRST_ONLY = '''
from capstone import CS_ARCH_X86, CS_MODE_32, Cs
md = Cs(CS_ARCH_X86, CS_MODE_32)
def head(data, va):
    for insn in md.disasm(data, va):
        print(insn.mnemonic)
        break
'''

# A `break` within an `if` does not always end the loop, so this one is not right either.
BREAK_UNDER_IF = '''
from capstone import CS_ARCH_X86, CS_MODE_32, Cs
md = Cs(CS_ARCH_X86, CS_MODE_32)
for insn in md.disasm(text, text_va):
    if insn.mnemonic == "ret":
        break
'''

WAIVED = '''
from capstone import CS_ARCH_X86, CS_MODE_32, Cs
md = Cs(CS_ARCH_X86, CS_MODE_32)
# disasm-coverage: only counts a lower bound, never reports an absence
for insn in md.disasm(text, text_va):
    print(insn.address)
'''

NO_CAPSTONE = '''
def disasm_free():
    return 1
'''


def run_audit(source):
    with tempfile.TemporaryDirectory() as tmp:
        path = os.path.join(tmp, "probe.py")
        with open(path, "w", encoding="utf-8") as fh:
            fh.write(source)
        proc = subprocess.run(
            [sys.executable, AUDIT, "--check", path],
            capture_output=True, text=True)
        return proc.returncode, proc.stdout


def part1():
    print("== PART 1: the classifier")

    rc, out = run_audit(SWEEP_UNBOUNDED)
    check("an unbounded sweep is REJECTED",
          rc == 1 and "UNBOUNDED" in out, out)

    rc, out = run_audit(SWEEP_SKIPDATA)
    check("skipdata = True is accepted as RESUMING",
          rc == 0 and "RESUMING" in out, out)

    rc, out = run_audit(DECODE_ONE)
    check("count=1 is accepted as BOUNDED",
          rc == 0 and "BOUNDED" in out, out)

    rc, out = run_audit(FIRST_ONLY)
    check("an unconditional break is accepted as FIRST-ONLY",
          rc == 0 and "FIRST-ONLY" in out, out)

    rc, out = run_audit(BREAK_UNDER_IF)
    check("a break nested under `if` is still REJECTED",
          rc == 1 and "UNBOUNDED" in out, out)

    rc, out = run_audit(WAIVED)
    check("an explicit disasm-coverage waiver is accepted",
          rc == 0 and "WAIVED" in out, out)

    rc, out = run_audit(NO_CAPSTONE)
    check("a file with no disasm call is not reported",
          rc == 0 and "call site(s)" in out and "1 capstone" not in out, out)

    rc, out = subprocess.run(
        [sys.executable, AUDIT, "--check"],
        capture_output=True, text=True, cwd=REPO).returncode, ""
    check("the repo itself is clean", rc == 0, "audit --check returned %d" % rc)


# -- 2. With capstone --
def part2():
    try:
        from capstone import CS_ARCH_X86, CS_MODE_32, Cs
    except ImportError:
        print("== PART 2: SKIPPED (capstone not importable by %s)"
              % os.path.basename(sys.executable))
        print("   the classifier fixtures above still ran; install capstone")
        print("   (or use .analysis/venv/bin/python3) to run the behavioural")
        print("   proof as well.")
        return
    print("== PART 2: the defect, against capstone itself")

    va = 0x00400000
    # A byte that it can read, one that it cannot, and then mov al, [edx+ecx+0x1434], as in exe
    # 0x0057ea19.
    target = bytes([0x8A, 0x84, 0x0A, 0x34, 0x14, 0x00, 0x00])
    hole = None
    for cand in (b"\x0f\xff", b"\xf0\xf0", b"\x0f\x0a"):
        probe = Cs(CS_ARCH_X86, CS_MODE_32)
        # disasm-coverage: asks only whether these two bytes can be read, in a buffer of ten
        if not list(probe.disasm(cand + b"\x90" * 8, va)):
            hole = cand
            break
    if hole is None:
        print("   SKIPPED: no undecodable byte sequence found for this "
              "capstone build")
        return
    blob = b"\x90" + hole + target
    target_va = va + 1 + len(hole)

    md = Cs(CS_ARCH_X86, CS_MODE_32)
    # It has to stop here.
    # disasm-coverage: this is the fault itself, on purpose
    naive = [i.address for i in md.disasm(blob, va)]
    check("a naive sweep MISSES everything after the hole",
          target_va not in naive,
          "naive sweep yielded %s, target at 0x%x" % (naive, target_va))
    check("a naive sweep does not even raise",
          True, "")

    md2 = Cs(CS_ARCH_X86, CS_MODE_32)
    md2.skipdata = True
    resumed = [i.address for i in md2.disasm(blob, va)]
    check("skipdata = True finds it", target_va in resumed, str(resumed))

    sys.path.insert(0, os.path.join(REPO, "tools"))
    try:
        import pe_probe
    except SystemExit:
        print("   pe_probe needs pefile too; skipping its half")
        return
    md3 = pe_probe.new_md()
    swept = [va + off for off, insn in pe_probe.sweep_resuming(md3, blob, va)
             if insn is not None]
    check("pe_probe.sweep_resuming finds it", target_va in swept, str(swept))

    import scan_field_offset
    windows = scan_field_offset.byte_windows(blob, 0x1434, 0x1434)
    check("scan_field_offset's byte search finds it without decoding",
          len(windows) == 1, str(windows))


def main():
    part1()
    print()
    part2()
    print()
    if FAILURES:
        print("FAILED: %s" % ", ".join(FAILURES))
        return 1
    print("all disasm-coverage fixtures pass")
    return 0


if __name__ == "__main__":
    sys.exit(main())
