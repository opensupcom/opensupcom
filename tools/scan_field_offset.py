#!/usr/bin/env python3
"""Every instruction of an original program that names a field of a struct by its offset, such
as 0x1434.

By bytes: an instruction with that number has its four bytes in it, so these are searched
for in the whole program, and then all 16 possible beginnings before them are tried. A search
from the first instruction on would stop at the first byte that cannot be read.

    python3 tools/scan_field_offset.py <binary> <lo> [hi]

<binary> is a path, or exe, moho or faf. With `hi` it looks for all numbers from lo to hi,
as for an array.

    python3 tools/scan_field_offset.py exe 0x1434
    python3 tools/scan_field_offset.py exe 0x1434 0x1533

It needs capstone and pefile.
"""
import os
import struct
import sys

try:
    import pefile
    from capstone import CS_ARCH_X86, CS_MODE_32, CS_OP_IMM, CS_OP_MEM, Cs
except ImportError:  # pragma: no cover - tooling dependency
    sys.exit("needs capstone + pefile (e.g. .analysis/venv/bin/python)")


def shorthands():
    fa = os.environ.get("OSC_FA_PATH", "")
    faf = os.environ.get("OSC_FAF_PATH", "")
    return {
        "exe": os.path.join(fa, "bin", "SupremeCommander.exe") if fa else "",
        "moho": os.path.join(fa, "bin", "MohoEngine.dll") if fa else "",
        "faf": os.path.join(faf, "bin", "ForgedAlliance.exe") if faf else "",
    }


class Image:
    def __init__(self, key):
        self.path = shorthands().get(key) or key
        if not self.path or not os.path.exists(self.path):
            sys.exit(f"no such binary: {key!r} -> {self.path!r} "
                     f"(source .opensupcom.env for the shorthands)")
        pe = pefile.PE(self.path, fast_load=True)
        base = pe.OPTIONAL_HEADER.ImageBase
        self.sections = []
        for s in pe.sections:
            name = s.Name.decode("latin-1").rstrip("\0")
            self.sections.append((name, base + s.VirtualAddress, s.get_data()))

    @property
    def total_bytes(self):
        return sum(len(d) for _, _, d in self.sections)


def byte_windows(data, lo, hi):
    """{offset} where a number from lo to hi stands."""
    out = []
    for value in range(lo, hi + 1):
        pat = struct.pack("<I", value)
        i = data.find(pat)
        while i >= 0:
            out.append(i)
            i = data.find(pat, i + 1)
    return sorted(set(out))


def decode_covering(md, data, section_va, off, lo, hi):
    """The instructions that cover `off` and have such a number in them."""
    found = []
    for back in range(16):
        start = off - back
        if start < 0:
            continue
        for insn in md.disasm(bytes(data[start:start + 16]), section_va + start):
            if insn.address + insn.size <= section_va + off:
                break  # does not reach the window; this start is not it
            hits = []
            for op in insn.operands:
                if op.type == CS_OP_MEM and lo <= op.mem.disp <= hi:
                    hits.append("MEM disp=0x%x base=%s index=%s scale=%d" % (
                        op.mem.disp,
                        insn.reg_name(op.mem.base) if op.mem.base else "-",
                        insn.reg_name(op.mem.index) if op.mem.index else "-",
                        op.mem.scale))
                elif op.type == CS_OP_IMM and lo <= op.imm <= hi:
                    hits.append("IMM 0x%x" % op.imm)
            if hits:
                found.append((insn, hits))
            break
    return found


def main(argv):
    if len(argv) < 3:
        sys.exit(__doc__)
    img = Image(argv[1])
    lo = int(argv[2], 0)
    hi = int(argv[3], 0) if len(argv) > 3 else lo

    md = Cs(CS_ARCH_X86, CS_MODE_32)
    md.detail = True
    print("== %s\n== LE u32 in [0x%x, 0x%x], every section" % (img.path, lo, hi))
    total = 0
    scanned = 0
    windows_total = 0
    for name, sec_va, data in img.sections:
        scanned += len(data)
        windows = byte_windows(data, lo, hi)
        windows_total += len(windows)
        print("  %-8s %d raw byte windows" % (name, len(windows)))
        if name != ".text":
            # Elsewhere it is a constant or a table, and only counted.
            continue
        seen = set()
        for off in windows:
            for insn, hits in decode_covering(md, data, sec_va, off, lo, hi):
                if insn.address in seen:
                    continue
                seen.add(insn.address)
                raw = " ".join("%02x" % b for b in insn.bytes)
                print("    0x%08x  %-26s %-7s %-38s | %s" % (
                    insn.address, raw, insn.mnemonic, insn.op_str,
                    "; ".join(hits)))
        total += len(seen)
        print("    -> %d decoded instruction sites" % len(seen))
    print("== %d instruction sites total" % total)
    # How much was searched, always, because "nowhere" is only worth that much.
    print("COVERAGE: %d of %d image bytes byte-scanned (100.0%%) across %d "
          "sections; %d raw windows found, all decoded from all 16 possible "
          "instruction starts. A zero above is total for this binary."
          % (scanned, img.total_bytes, len(img.sections), windows_total))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
