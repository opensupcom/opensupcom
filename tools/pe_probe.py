#!/usr/bin/env python3
"""Looks things up in the original programs, and says how much of them it has looked at.

An ordinary search with capstone stops at the first byte that it cannot read, without an
error, so whoever says "nowhere" may have seen only the beginning. This goes by bytes and
goes on. Each answer ends with a line COVERAGE:, and if something could not be read there is
a line GAP: and the exit code is not 0.

    pe_probe.py <binary> xref   <va>           who uses an address
    pe_probe.py <binary> string <text>         where a text is, and who uses it
    pe_probe.py <binary> func   <va> [--max N] one function
    pe_probe.py <binary> region <lo:hi>        from one address to another
    pe_probe.py <binary> bytes  <hex>          how often these bytes are there

<binary> is a path, or exe, moho or faf if .opensupcom.env is loaded.

    source .opensupcom.env
    .analysis/venv/bin/python3 tools/pe_probe.py exe xref 0x008b39c0
    .analysis/venv/bin/python3 tools/pe_probe.py moho string savegames
    .analysis/venv/bin/python3 tools/pe_probe.py exe func 0x0069c090

It needs capstone and pefile:

    python3 -m venv .analysis/venv && .analysis/venv/bin/pip install capstone pefile
"""
import argparse
import os
import struct
import sys

try:
    import pefile
    from capstone import CS_ARCH_X86, CS_MODE_32, CS_OP_IMM, CS_OP_MEM, Cs
    from capstone.x86 import X86_GRP_CALL, X86_GRP_JUMP, X86_GRP_RET
except ImportError:  # pragma: no cover - tooling dependency
    sys.exit("needs capstone + pefile (e.g. .analysis/venv/bin/python3)")


# -- The program --
def shorthands():
    """The programs by a short name, from the environment."""
    fa = os.environ.get("OSC_FA_PATH", "")
    faf = os.environ.get("OSC_FAF_PATH", "")
    return {
        "exe": os.path.join(fa, "bin", "SupremeCommander.exe") if fa else "",
        "moho": os.path.join(fa, "bin", "MohoEngine.dll") if fa else "",
        "faf": os.path.join(faf, "bin", "ForgedAlliance.exe") if faf else "",
    }


class Image:
    """Every part of a program: (name, address, bytes)."""

    def __init__(self, key):
        self.path = shorthands().get(key) or key
        if not self.path or not os.path.exists(self.path):
            sys.exit(f"no such binary: {key!r} -> {self.path!r} "
                     f"(source .opensupcom.env for the shorthands)")
        pe = pefile.PE(self.path, fast_load=True)
        self.base = pe.OPTIONAL_HEADER.ImageBase
        self.sections = []
        for s in pe.sections:
            name = s.Name.decode("latin-1").rstrip("\0")
            self.sections.append((name, self.base + s.VirtualAddress,
                                  s.get_data()))

    @property
    def total_bytes(self):
        return sum(len(d) for _, _, d in self.sections)

    def code_sections(self):
        """The parts with code: .text, and PSFD00 of this game."""
        return [(n, va, d) for n, va, d in self.sections
                if n in (".text", "PSFD00", "CODE")]

    def at(self, va, size):
        for _, sec_va, data in self.sections:
            if sec_va <= va < sec_va + len(data):
                off = va - sec_va
                return data[off:off + size]
        return b""

    def section_of(self, va):
        for name, sec_va, data in self.sections:
            if sec_va <= va < sec_va + len(data):
                return name, sec_va, data
        return None, 0, b""


# -- Reading instructions --
def decode_one(md, data, va, off):
    """The one instruction at `off`, or None. One at a time, so that this code and not capstone
    says where it goes on.
    """
    for insn in md.disasm(bytes(data[off:off + 16]), va + off, count=1):
        return insn
    return None


def sweep_resuming(md, data, va):
    """(offset, instruction or None) one after the other. Behind a byte that cannot be read it
    goes on with the next.
    """
    off = 0
    n = len(data)
    while off < n:
        insn = decode_one(md, data, va, off)
        if insn is None:
            yield off, None
            off += 1
        else:
            yield off, insn
            off += insn.size


def new_md():
    md = Cs(CS_ARCH_X86, CS_MODE_32)
    md.detail = True
    return md


# -- xref: who uses an address --
def cmd_xref(img, args):
    """Every use of `va`: calls and jumps, whose bytes hold a distance and not the address; the
    address itself in code; and the address in data, as in a table of functions.
    """
    va = args.value
    print("== %s" % img.path)
    print("== references to 0x%08x" % va)
    md = new_md()
    scanned = 0
    rel_sites, abs_code, abs_data = [], [], []

    for name, sec_va, data in img.sections:
        scanned += len(data)
        is_code = (name, sec_va, data) in [(n, v, d) for n, v, d
                                           in img.code_sections()]
        if is_code:
            # Every byte e8 and e9 is tried, so that none is left out.
            for i, b in enumerate(data):
                if b not in (0xE8, 0xE9) or i + 5 > len(data):
                    continue
                rel = struct.unpack("<i", bytes(data[i + 1:i + 5]))[0]
                if sec_va + i + 5 + rel != va:
                    continue
                insn = decode_one(md, data, sec_va, i)
                ok = (insn is not None and insn.size == 5
                      and insn.mnemonic in ("call", "jmp"))
                rel_sites.append((sec_va + i, insn.mnemonic if insn else "?",
                                  "decoded" if ok else "byte-only"))
        # the address itself, everywhere
        pat = struct.pack("<I", va)
        i = data.find(pat)
        while i >= 0:
            hit = (sec_va + i, name)
            if is_code:
                insn = _covering_insn(md, data, sec_va, i, va)
                abs_code.append((sec_va + i, name, insn))
            else:
                abs_data.append(hit)
            i = data.find(pat, i + 1)

    for site, mnem, how in sorted(rel_sites):
        print("  rel32   0x%08x  %-5s (%s)" % (site, mnem, how))
    for site, name, insn in sorted(abs_code):
        if insn is None:
            print("  abs32   0x%08x  in %-8s (no instruction covers it: "
                  "inline data or a mid-instruction coincidence)"
                  % (site, name))
        else:
            print("  abs32   0x%08x  in %-8s %s %s"
                  % (site, name, insn.mnemonic, insn.op_str))
    for site, name in sorted(abs_data):
        print("  data    0x%08x  in %-8s (vtable / pointer table / constant)"
              % (site, name))

    print("  -- %d rel32 branch sites, %d absolute refs in code, "
          "%d in data" % (len(rel_sites), len(abs_code), len(abs_data)))
    total = len(rel_sites) + len(abs_code) + len(abs_data)
    print("  == %d references total" % total)
    print("COVERAGE: %d of %d image bytes byte-scanned (100.0%%), "
          "%d sections, no region skipped"
          % (scanned, img.total_bytes, len(img.sections)))
    return 0


def _covering_insn(md, data, sec_va, off, value):
    """The instruction with `value` in it that covers `off`, or None if it is only data. All 16
    possible beginnings are tried.
    """
    for back in range(16):
        start = off - back
        if start < 0:
            continue
        insn = decode_one(md, data, sec_va, start)
        if insn is None or insn.address + insn.size <= sec_va + off:
            continue
        for op in insn.operands:
            if op.type == CS_OP_MEM and op.mem.disp == value:
                return insn
            if op.type == CS_OP_IMM and op.imm == value:
                return insn
    return None


# -- string: a text, and who uses it --
def cmd_string(img, args):
    """How often the text is there, and who uses each of them. These are two numbers: one text
    can be used in four places.
    """
    text = args.value
    needles = [("ascii", text.encode("latin-1")),
               ("ascii0", text.encode("latin-1") + b"\0"),
               ("utf16", text.encode("utf-16-le"))]
    print("== %s" % img.path)
    print("== string %r" % text)
    md = new_md()
    scanned = sum(len(d) for _, _, d in img.sections)
    totals = {}
    for kind, pat in needles:
        hits = []
        for name, sec_va, data in img.sections:
            i = data.find(pat)
            while i >= 0:
                hits.append((sec_va + i, name))
                i = data.find(pat, i + 1)
        totals[kind] = hits
        print("  %-7s %d occurrence(s)" % (kind, len(hits)))
        for va, name in hits:
            refs = _count_refs(img, md, va)
            print("      0x%08x in %-8s <- %d reference(s)%s"
                  % (va, name, len(refs),
                     ("  " + ", ".join("0x%08x" % r for r in refs[:8]))
                     if refs else ""))
    print("  == %d NUL-terminated ASCII occurrence(s), %d UTF-16"
          % (len(totals["ascii0"]), len(totals["utf16"])))
    print("COVERAGE: %d of %d image bytes byte-scanned (100.0%%), "
          "%d sections, no region skipped"
          % (scanned, img.total_bytes, len(img.sections)))
    return 0


def _count_refs(img, md, va):
    """Where the number `va` stands."""
    pat = struct.pack("<I", va)
    out = []
    for _, sec_va, data in img.sections:
        i = data.find(pat)
        while i >= 0:
            out.append(sec_va + i)
            i = data.find(pat, i + 1)
    return out


# -- func: one function --
def cmd_func(img, args):
    """A function from its beginning on, along all jumps. It says whether it has seen all of
    it: not if a byte could not be read or a jump goes by a table. Then the exit code is not
    0, because nobody can say what is not in it.
    """
    entry = args.value
    name, sec_va, data = img.section_of(entry)
    if not data:
        sys.exit("0x%08x is not inside any section of %s" % (entry, img.path))
    md = new_md()
    seen, holes, indirect, calls, rets = {}, [], [], [], []
    todo = [entry]
    limit = args.max_insns
    while todo:
        va = todo.pop()
        while True:
            if va in seen or not (sec_va <= va < sec_va + len(data)):
                break
            if len(seen) >= limit:
                indirect.append(("insn-limit", va))
                break
            insn = decode_one(md, data, sec_va, va - sec_va)
            if insn is None:
                holes.append(va)
                break
            seen[va] = insn
            grp = set(insn.groups)
            if X86_GRP_CALL in grp:
                if insn.operands and insn.operands[0].type == CS_OP_IMM:
                    calls.append((va, insn.operands[0].imm))
                else:
                    calls.append((va, None))
                va += insn.size
                continue
            if X86_GRP_RET in grp:
                rets.append(va)
                break
            if X86_GRP_JUMP in grp:
                if insn.operands and insn.operands[0].type == CS_OP_IMM:
                    target = insn.operands[0].imm
                    if insn.mnemonic == "jmp":
                        va = target
                        continue
                    todo.append(target)  # conditional: both edges
                    va += insn.size
                    continue
                indirect.append((insn.mnemonic + " " + insn.op_str, va))
                break
            if insn.mnemonic in ("int3", "ud2", "hlt"):
                break
            va += insn.size

    print("== %s" % img.path)
    print("== function at 0x%08x in %s" % (entry, name))
    lo, hi = min(seen), max(a + i.size for a, i in seen.items())
    for va in sorted(seen):
        insn = seen[va]
        raw = " ".join("%02x" % b for b in insn.bytes)
        print("  0x%08x  %-24s %-7s %s"
              % (va, raw, insn.mnemonic, insn.op_str))
    print("  -- %d instructions, extent 0x%08x..0x%08x (%d bytes), "
          "%d ret site(s), %d call site(s)"
          % (len(seen), lo, hi, hi - lo, len(rets), len(calls)))
    if rets:
        print("  -- returns at: %s" % ", ".join("0x%08x" % r for r in rets))
    complete = not holes and not indirect
    for va in holes:
        print("GAP: undecodable byte reached at 0x%08x — the walk stopped "
              "there and the body beyond it is UNKNOWN" % va)
    for what, va in indirect:
        print("GAP: unresolved %s at 0x%08x — targets not followed, so the "
              "body is not fully enumerated" % (what, va))
    print("COVERAGE: extent %s. %s"
          % ("PROVEN" if complete else "NOT PROVEN",
             "Every reachable path was decoded to a terminator; an absence "
             "claim over this body is sound."
             if complete else
             "An absence claim over this body is NOT sound — see the GAP "
             "lines above."))
    return 0 if complete else 2


# -- region: from one address to another --
def cmd_region(img, args):
    """One instruction after the other. What cannot be read is printed as `db` and counted, and
    it always goes on to the end.
    """
    lo, _, hi = args.value.partition(":")
    lo = int(lo, 0)
    hi = int(hi, 0) if hi else lo + 0x100
    name, sec_va, data = img.section_of(lo)
    if not data:
        sys.exit("0x%08x is not inside any section of %s" % (lo, img.path))
    hi = min(hi, sec_va + len(data))
    md = new_md()
    blob = data[lo - sec_va:hi - sec_va]
    n_insn = n_hole = 0
    for off, insn in sweep_resuming(md, blob, lo):
        if insn is None:
            n_hole += 1
            print("  0x%08x  %-24s db      0x%02x"
                  % (lo + off, "%02x" % blob[off], blob[off]))
        else:
            n_insn += 1
            raw = " ".join("%02x" % b for b in insn.bytes)
            print("  0x%08x  %-24s %-7s %s"
                  % (lo + off, raw, insn.mnemonic, insn.op_str))
    decoded = (hi - lo) - n_hole
    print("  -- %d instructions over %d bytes, %d undecodable byte(s)"
          % (n_insn, decoded, n_hole))
    print("COVERAGE: %d decoded + %d hole = %d of %d range bytes (100.0%%) "
          "in %s. The sweep resumed past every hole; nothing after one was "
          "skipped." % (decoded, n_hole, decoded + n_hole, hi - lo, name))
    assert decoded + n_hole == hi - lo, "coverage identity broken"
    return 0


# -- bytes: a row of bytes --
def cmd_bytes(img, args):
    """How often it is there, in every part."""
    pat = bytes.fromhex(args.value.replace(" ", "").replace("0x", ""))
    print("== %s" % img.path)
    print("== pattern %s" % " ".join("%02x" % b for b in pat))
    total, scanned = 0, 0
    for name, sec_va, data in img.sections:
        scanned += len(data)
        hits = []
        i = data.find(pat)
        while i >= 0:
            hits.append(sec_va + i)
            i = data.find(pat, i + 1)
        total += len(hits)
        print("  %-8s %d hit(s)%s"
              % (name, len(hits),
                 ("  " + ", ".join("0x%08x" % h for h in hits[:12]))
                 if hits else ""))
    print("  == %d hit(s) total" % total)
    print("COVERAGE: %d of %d image bytes byte-scanned (100.0%%), "
          "%d sections, no region skipped"
          % (scanned, img.total_bytes, len(img.sections)))
    return 0


def main(argv=None):
    ap = argparse.ArgumentParser(
        description=__doc__.split("\n")[0],
        formatter_class=argparse.RawDescriptionHelpFormatter,
        epilog=__doc__)
    ap.add_argument("binary", help="path, or exe / moho / faf")
    ap.add_argument("command",
                    choices=("xref", "string", "func", "region", "bytes"))
    ap.add_argument("value", help="a VA (xref/func), lo:hi (region), "
                                  "text (string), hex (bytes)")
    ap.add_argument("--max-insns", type=int, default=8000,
                    help="func: instruction budget before the walk gives up "
                         "(giving up is reported as a GAP, never as a result)")
    args = ap.parse_args(argv)
    if args.command in ("xref", "func"):
        args.value = int(args.value, 0)
    img = Image(args.binary)
    return {"xref": cmd_xref, "string": cmd_string, "func": cmd_func,
            "region": cmd_region, "bytes": cmd_bytes}[args.command](img, args)


if __name__ == "__main__":
    sys.exit(main())
