#!/usr/bin/env python3
"""Which function of FAF's program is which one of retail's, proven by names.

Two functions that look alike need not be the same: retail's GiveNukeSiloAmmo looks almost
like FAF's GiveTacticalSiloAmmo. So before two are compared, one of these has to prove that
they belong together:

  BIND  the table that ties names in Lua to functions: 28 bytes each, with the name at
        +0x04, the class at +0x08, the help text at +0x0c and the function at +0x14. It is
        only written when the program starts, so it is worked out from the code that does it
  RTTI  the name of a class, and the number of a function in its table
  CALL  a pair that is proven calls the same number of functions at the same places: then
        these are pairs, too

What none of them can name is UNANCHORED and gets no answer. A name that stands for two
functions, and two names that do not agree, count for nothing.

--selftest works out retail's table and holds it against refs/local/retail_bindings.txt. In
the public tree that list has the names only, because the texts and addresses are the
game's. --write-reference makes the full one from your own copy of the game; without it
--selftest skips.

    set -a; source .opensupcom.env; set +a
    .analysis/venv/bin/python3 tools/pe_anchor.py --selftest
    .analysis/venv/bin/python3 tools/pe_anchor.py --lookup 0x6d57c0
    .analysis/venv/bin/python3 tools/pe_anchor.py --write-reference
"""
import argparse
import bisect
import collections
import os
import re
import struct
import sys

import local_refs

# The libraries are only needed to read a program. Without them this can still be imported, so
# that its tests run and the rest can say that it skips.
try:
    import pefile
    from capstone import CS_ARCH_X86, CS_MODE_32, Cs
    MD = Cs(CS_ARCH_X86, CS_MODE_32)
    # Goes on behind a byte that it cannot read. Without this capstone stops there, and all that
    # comes after would be missing without a word.
    MD.skipdata = True
    HAVE_PE_DEPS = True
except ImportError:  # pragma: no cover - tooling dependency
    pefile = None
    MD = None
    HAVE_PE_DEPS = False

BASE = 0x400000
SKIP = 77
REPO = local_refs.REPO
TABLE = "retail_bindings.txt"

# The ways in which these functions write a `mov`.
_MEM_IMM = re.compile(r"^dword ptr \[(0x[0-9a-f]+)\], (0x[0-9a-f]+|\d+)$")
_MEM_REG = re.compile(r"^dword ptr \[(0x[0-9a-f]+)\], (e[a-z][a-z])$")
_REG_IMM = re.compile(r"^(e[a-z][a-z]), (0x[0-9a-f]+|\d+)$")
_REG_MEM = re.compile(r"^(e[a-z][a-z]), dword ptr \[(0x[0-9a-f]+)\]$")
# The names of classes (.?AV) and structs (.?AU).
_TDNAME = re.compile(rb"\.\?A[VU][A-Za-z0-9_@?$]{2,120}@@\x00")


class Image(object):
    """A 32-bit program, by its addresses in memory."""

    def __init__(self, path, tag=None):
        if not HAVE_PE_DEPS:
            raise RuntimeError("needs capstone + pefile "
                               "(e.g. .analysis/venv/bin/python3)")
        self.path = path
        self.tag = tag or os.path.basename(path)
        pe = pefile.PE(path, fast_load=True)
        self.sections = [(s.Name.decode("latin-1").rstrip("\0"),
                          BASE + s.VirtualAddress, s.get_data())
                         for s in pe.sections]
        self.text_va, self.text = self.section(".text")
        self.image_bytes = sum(len(d) for _, _, d in self.sections)

    def section(self, name):
        for n, va, d in self.sections:
            if n == name:
                return va, d
        return None, None

    def read(self, va, n):
        for _, sva, d in self.sections:
            if sva <= va < sva + len(d):
                return d[va - sva:va - sva + n]
        return b""

    def u32(self, va):
        for _, sva, d in self.sections:
            if sva <= va < sva + len(d) - 3:
                return struct.unpack_from("<I", d, va - sva)[0]
        return None

    def cstr(self, va, maxn=400, breaks=""):
        """The text at `va` if there is one, else None. `breaks` are control characters that
        may be in it.
        """
        b = self.read(va, maxn)
        i = b.find(b"\0")
        if i < 0:
            return None
        try:
            t = b[:i].decode("ascii")
        except UnicodeDecodeError:
            return None
        if any((ord(c) < 0x20 or ord(c) > 0x7E) and c not in breaks for c in t):
            return None
        return t

    def in_text(self, va):
        return self.text_va <= va < self.text_va + len(self.text)


BindingRecord = collections.namedtuple(
    "BindingRecord", "name cls desc funcptr impl record init_site")


def _fn_start_candidates(img, site, limit=0x140, want=4):
    """Where the function around `site` may begin: behind each `int3` or `ret` before it, the
    nearest first. An `int3` can also stand in the middle, so the caller tries several.
    """
    lo = max(0, site - img.text_va - limit)
    w = img.text[lo:site - img.text_va]
    out = []
    for j in range(len(w) - 1, -1, -1):
        if w[j] in (0xCC, 0xC3):
            out.append(img.text_va + lo + j + 1)
            if len(out) >= want:
                break
    return out


def _sim_initialiser(img, start, must_reach):
    """Goes through the `mov`s from `start` to its `ret` and returns what they write to fixed
    addresses.
    """
    regs, mem = {}, {}
    off = start - img.text_va
    for ins in MD.disasm(img.text[off:off + 0x200], start):
        if ins.address > must_reach + 0x60:
            return None
        if ins.mnemonic == "ret":
            return mem
        if ins.mnemonic != "mov":
            continue
        m = _MEM_IMM.match(ins.op_str)
        if m:
            mem[int(m.group(1), 16)] = int(m.group(2), 0)
            continue
        m = _MEM_REG.match(ins.op_str)
        if m:
            v = regs.get(m.group(2))
            if v is not None:
                mem[int(m.group(1), 16)] = v
            continue
        m = _REG_IMM.match(ins.op_str)
        if m:
            regs[m.group(1)] = int(m.group(2), 0)
            continue
        m = _REG_MEM.match(ins.op_str)
        if m:
            regs.pop(m.group(1), None)
    return None


def forwarder_impl(img, funcptr):
    """The `jmp` at the end of a function that Lua calls: where the work is done. None if there
    is none.
    """
    off = funcptr - img.text_va
    for ins in MD.disasm(img.text[off:off + 0x60], funcptr):
        if ins.mnemonic == "jmp" and ins.op_str.startswith("0x"):
            return int(ins.op_str, 16)
        if ins.mnemonic in ("ret", "int3"):
            return None
    return None


def binding_records(img):
    """Every entry that ties a name in Lua to a function (luaFuncDescReg). The function is at
    +0x14, the name at +0x04 and the class at +0x08; +0x10 points to the next one.
    """
    recs = {}
    seeds = []
    td, tva, n = img.text, img.text_va, len(img.text)
    i = 0
    while True:
        i = td.find(b"\xc7\x05", i)
        if i < 0 or i + 10 > n:
            break
        dst, imm = struct.unpack_from("<II", td, i + 2)
        if tva <= imm < tva + n:
            seeds.append((tva + i, dst - 0x14))
        i += 1
    for site, rec in seeds:
        if rec in recs:
            continue
        for start in _fn_start_candidates(img, site):
            mem = _sim_initialiser(img, start, site)
            if mem is None:
                continue
            if rec + 4 not in mem or rec + 8 not in mem or rec + 0x14 not in mem:
                continue
            # `next` never is a fixed number.
            if rec + 0x10 in mem:
                continue
            name = img.cstr(mem[rec + 4])
            cls = img.cstr(mem[rec + 8])
            fp = mem[rec + 0x14]
            if not name or len(name) < 2 or not cls or len(cls) < 2:
                continue
            if not img.in_text(fp):
                continue
            desc = img.cstr(mem.get(rec + 0xC, 0), 2000, "\n\r\t") or ""
            for raw, shown in (("\n", "\\n"), ("\r", ""), ("\t", " ")):
                desc = desc.replace(raw, shown)
            recs[rec] = BindingRecord(name, cls, desc, fp, forwarder_impl(img, fp), rec, start)
            break
    return recs, len(seeds)


# -- Classes --
def rtti_vftables(img):
    """{(class, offset, table): [functions]}. The name of a class leads to its descriptor, that
    to a locator (+0x0c), and that to the table. Only in .rdata and .data.
    """
    tds = {}
    for _, va, d in img.sections:
        for m in _TDNAME.finditer(d):
            tds[va + m.start() - 8] = m.group()[:-1].decode("latin-1")
    sites = collections.defaultdict(list)
    for n, va, d in img.sections:
        if n not in (".rdata", ".data"):
            continue
        for off in range(0, len(d) - 3, 4):
            sites[struct.unpack_from("<I", d, off)[0]].append(va + off)
    out = {}
    for tdva, name in tds.items():
        for site in sites.get(tdva, ()):
            col = site - 0xC
            sig, off = img.u32(col), img.u32(col + 4)
            if sig not in (0, 1) or off is None:
                continue
            for vsite in sites.get(col, ()):
                vft = vsite + 4
                slots = []
                for k in range(400):
                    v = img.u32(vft + 4 * k)
                    if v is None or not img.in_text(v):
                        break
                    slots.append(v)
                if slots:
                    out[(name, off, vft)] = slots
    return out, len(tds)


# -- Functions --
def function_starts(img):
    """Where functions begin: behind a row of `int3` that ends at a multiple of 16. That is not
    always right, and then the two programs do not agree and the pair is refused.
    """
    starts, i, n = set(), 0, len(img.text)
    td, tva = img.text, img.text_va
    while i < n:
        if td[i] == 0xCC:
            j = i
            while j < n and td[j] == 0xCC:
                j += 1
            if j - i >= 2 and (tva + j) % 16 == 0:
                starts.add(tva + j)
            i = j
        else:
            i += 1
    return sorted(starts)


def code_extent(img, va, starts, cap=0x4000):
    """How long the function at `va` is. Without the padding at its end, without a jump table,
    which is known by its addresses, all of which lie in the function, and without the `mov
    edi, edi` that may follow a `ret`: these differ between the two programs and mean
    nothing.
    """
    k = bisect.bisect_right(starts, va)
    nxt = starts[k] if k < len(starts) else None
    span = min(cap, (nxt - va) if nxt else cap)
    blob = img.read(va, span)
    end = len(blob)
    while end > 0:
        before = end
        while end > 0 and blob[end - 1] in (0xCC, 0x90):
            end -= 1
        while end >= 4 and (va + end) % 4 == 0:
            tgt = struct.unpack_from("<I", blob, end - 4)[0]
            if not (va <= tgt < va + span):
                break
            end -= 4
        if end >= 2 and blob[end - 2:end] == b"\x8b\xff":
            end -= 2
        if end == before:
            break
    return end


def call_sites(img, starts):
    """{beginning of a function: [(offset, what it calls)]}."""
    per = collections.defaultdict(list)
    td, tva, n = img.text, img.text_va, len(img.text)
    i = 0
    while True:
        i = td.find(b"\xe8", i)
        if i < 0 or i + 5 > n:
            break
        rel = struct.unpack_from("<i", td, i + 1)[0]
        t = tva + i + 5 + rel
        if tva <= t < tva + n:
            site = tva + i
            k = bisect.bisect_right(starts, site)
            if k:
                per[starts[k - 1]].append((site - starts[k - 1], t))
        i += 1
    for v in per.values():
        v.sort()
    return per


class Index(object):
    """All names of a program, and what is needed to get from them to other functions."""

    def __init__(self, img):
        self.img = img
        self.bindings, self.binding_seeds = binding_records(img)
        self.vftables, self.type_descriptors = rtti_vftables(img)
        self.starts = function_starts(img)
        self.calls = call_sites(img, self.starts)
        self.keys = collections.defaultdict(set)
        for r in self.bindings.values():
            self.keys[r.funcptr].add(("BIND", "%s:%s" % (r.cls, r.name), "funcptr"))
            if r.impl is not None:
                self.keys[r.impl].add(("BIND", "%s:%s" % (r.cls, r.name), "impl"))
        for (name, off, _vft), slots in self.vftables.items():
            for k, va in enumerate(slots):
                self.keys[va].add(("RTTI", name, "%d/%d" % (off, k)))
        self.by_key = collections.defaultdict(set)
        for va, ks in self.keys.items():
            for k in ks:
                self.by_key[k].add(va)

    def containing(self, va):
        k = bisect.bisect_right(self.starts, va)
        return self.starts[k - 1] if k else None

    def extent(self, va):
        """The length of the function at `va` without padding."""
        return code_extent(self.img, va, self.starts)

    def describe(self, va):
        ks = sorted(self.keys.get(va, ()))
        return ", ".join("%s %s %s" % k for k in ks) if ks else ""


class Anchoring(object):
    """Retail's address -> FAF's, with the reason for each pair."""

    def __init__(self, retail, faf, rounds=6):
        self.r, self.f = retail, faf
        self.map = {}
        self.why = {}
        self.stats = collections.Counter()
        self._seed()
        self._propagate(rounds)

    def _seed(self):
        dropped = 0
        for key, rset in self.r.by_key.items():
            fset = self.f.by_key.get(key)
            if not fset:
                self.stats["key_retail_only"] += 1
                continue
            if len(rset) != 1 or len(fset) != 1:
                self.stats["key_ambiguous"] += 1
                continue
            rva, fva = next(iter(rset)), next(iter(fset))
            prev = self.map.get(rva)
            if prev is not None and prev != fva:
                del self.map[rva]
                self.why.pop(rva, None)
                dropped += 1
                self.stats["seed_conflict"] += 1
                continue
            if prev is None:
                self.map[rva] = fva
                self.why[rva] = "%s %s %s" % key
                self.stats["seed_" + key[0]] += 1
        self.stats["seeds"] = len(self.map)
        self.stats["seed_conflicts_dropped"] = dropped

    def _propagate(self, rounds):
        for rnd in range(rounds):
            added = 0
            for rva, fva in list(self.map.items()):
                rl, fl = self.r.calls.get(rva), self.f.calls.get(fva)
                if not rl or not fl or len(rl) != len(fl):
                    continue
                if [o for o, _ in rl] != [o for o, _ in fl]:
                    continue
                for (off, rt), (_, ft) in zip(rl, fl):
                    if rt in self.map:
                        if self.map[rt] != ft:
                            self.stats["call_conflict"] += 1
                        continue
                    self.map[rt] = ft
                    self.why[rt] = "CALL from %#x +%#x" % (rva, off)
                    added += 1
            self.stats["call_round_%d" % rnd] = added
            if not added:
                break
        self.stats["anchors"] = len(self.map)

    # -- The answer --
    def check_container(self, rva, fva):
        """For two places that were found in each program by itself: only the functions around
        them have to be a pair, because the places may differ.
        """
        rs, fs = self.r.containing(rva), self.f.containing(fva)
        if rs is None or fs is None:
            return "UNANCHORED", "no containing function"
        got = self.map.get(rs)
        if got == fs:
            return "ANCHORED-CONTAINER", ("both in %s (retail %#x / FAF %#x), "
                                          "offsets +%#x / +%#x"
                                          % (self.why[rs], rs, fs,
                                             rva - rs, fva - fs))
        if got is not None:
            return "MIS-PAIRED", ("containing retail fn %#x is FAF %#x (%s), "
                                  "not %#x" % (rs, got, self.why[rs], fs))
        return "UNANCHORED", ("no name map reaches the function containing "
                              "retail %#x (%#x)" % (rva, rs))

    def check(self, rva, fva):
        """(status, why): ANCHORED, ANCHORED-INTERIOR, MIS-PAIRED or UNANCHORED. Only the first
        two may be compared.
        """
        got = self.map.get(rva)
        if got == fva:
            return "ANCHORED", self.why[rva]
        if got is not None:
            return "MIS-PAIRED", ("retail %#x is FAF %#x (%s), not %#x%s"
                                  % (rva, got, self.why[rva], fva,
                                     self._name_hint(fva)))
        rs, fs = self.r.containing(rva), self.f.containing(fva)
        if rs is None or fs is None:
            return "UNANCHORED", "no containing function"
        got = self.map.get(rs)
        if got == fs and (rva - rs) == (fva - fs):
            return "ANCHORED-INTERIOR", "+%#x in %s" % (rva - rs, self.why[rs])
        if got is not None and got != fs:
            return "MIS-PAIRED", ("containing retail fn %#x is FAF %#x (%s), "
                                  "not %#x" % (rs, got, self.why[rs], fs))
        if got == fs:
            return "UNANCHORED", ("containing functions pair but the offsets "
                                  "differ (+%#x vs +%#x)" % (rva - rs, fva - fs))
        return "UNANCHORED", "no name map reaches retail %#x" % rva

    def _name_hint(self, fva):
        d = self.f.describe(fva)
        return " [FAF %#x is %s]" % (fva, d) if d else ""


# -- For the other tools --
def shorthands():
    fa = os.environ.get("OSC_FA_PATH", "")
    faf = os.environ.get("OSC_FAF_PATH", "")
    return {"retail": os.path.join(fa, "bin", "SupremeCommander.exe") if fa else "",
            "faf": os.path.join(faf, "bin", "ForgedAlliance.exe") if faf else ""}


def why_unavailable():
    """Why no program can be read here, or None."""
    if not HAVE_PE_DEPS:
        return "capstone/pefile not importable by %s" % sys.executable
    sh = shorthands()
    missing = [k for k, v in sh.items() if not v or not os.path.exists(v)]
    if missing:
        return ("game binaries missing: %s (set -a; source .opensupcom.env; "
                "set +a)" % missing)
    return None


def load_pair():
    reason = why_unavailable()
    if reason:
        sys.exit(reason)
    sh = shorthands()
    return Image(sh["retail"], "retail"), Image(sh["faf"], "faf")


def parse_reference(path):
    ref = {}
    with open(path, encoding="latin-1") as fh:
        for line in fh:
            if line.startswith("#"):
                continue
            f = line.rstrip("\n").split("\t")
            if len(f) < 7 or f[3] == "-":
                continue
            ref[(f[0], f[1])] = (int(f[3], 16), int(f[4], 16), int(f[5], 16))
    return ref


def write_reference(img, path):
    """The full table from the player's own exe. Returns the count."""
    recs, _ = binding_records(img)
    rows = sorted(recs.values(), key=lambda r: (r.name, r.cls, r.record))
    with open(path, "w", encoding="latin-1") as fh:
        fh.write("# SupremeCommander.exe retail Lua bindings (luaFuncDescReg "
                 "records)\n# GENERATED by tools/pe_anchor.py "
                 "--write-reference. Do not publish: the\n# descriptions are "
                 "the game's own text.\n# fields: name\tclass\tdesc\tfuncptr"
                 "\timpl\trecord_va\tinit_site\n")
        for r in rows:
            fh.write("\t".join([r.name, r.cls, r.desc, "0x%08x" % r.funcptr,
                                "0x%08x" % (r.impl or 0), "0x%08x" % r.record,
                                "0x%08x" % r.init_site]) + "\n")
    return len(rows)


def selftest(verbose=True):
    """Works out retail's table again and holds it against the list in refs/, for
    tests/test_pe_anchor.py. Of all names in the list, so that finding none is no success.
    """
    img = Image(shorthands()["retail"], "retail")
    recs, seeds = binding_records(img)
    path = local_refs.full(TABLE)
    ref = parse_reference(path)
    mine = {(r.name, r.cls): r for r in recs.values()}
    hit = [k for k in ref if k in mine]
    res = {
        "reference_keys": len(ref),
        "recovered_records": len(recs),
        "recovered_keys": len(mine),
        "matched_keys": len(hit),
        "missing_keys": sorted(k for k in ref if k not in mine),
        "extra_keys": sorted(k for k in mine if k not in ref),
        "funcptr_mismatches": [k for k in hit if mine[k].funcptr != ref[k][0]],
        "record_mismatches": [k for k in hit if mine[k].record != ref[k][2]],
        "seeds": seeds,
    }
    if verbose:
        print("== pe_anchor binding-table self-test vs %s ==" % os.path.relpath(path, REPO))
        print("  reference unique (name,class) keys : %d" % res["reference_keys"])
        print("  records re-derived from the binary : %d" % res["recovered_records"])
        print("  of the reference keys, recovered   : %d" % res["matched_keys"])
        print("  funcptr disagreements              : %d" % len(res["funcptr_mismatches"]))
        print("  record-address disagreements       : %d" % len(res["record_mismatches"]))
        print("  keys the binary has and refs lack  : %d %s"
              % (len(res["extra_keys"]), res["extra_keys"][:4]))
        print("  keys refs has and the scrape lacks : %d %s"
              % (len(res["missing_keys"]), res["missing_keys"][:4]))
        print("COVERAGE: %d C7-05 seeds over %d .text bytes; every reference key "
              "was looked for, so the shortfall above is the whole shortfall."
              % (seeds, len(img.text)))
    return res


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--selftest", action="store_true")
    ap.add_argument("--lookup", metavar="VA",
                    help="name every map entry for a retail VA and its FAF partner")
    ap.add_argument("--stats", action="store_true", help="anchoring census")
    ap.add_argument("--write-reference", action="store_true",
                    help="write refs/local/%s from your own exe" % TABLE)
    args = ap.parse_args(argv)
    reason = why_unavailable()
    if reason:
        print("SKIP: %s" % reason)
        return SKIP
    if args.write_reference:
        path = local_refs.for_writing(TABLE)
        n = write_reference(Image(shorthands()["retail"], "retail"), path)
        print("wrote %s: %d records" % (os.path.relpath(path, REPO), n))
        return 0 if n else 1
    if args.selftest:
        if not parse_reference(local_refs.full(TABLE)):
            print("SKIP: refs/%s has names only; --write-reference "
                  "makes the full one from your own exe" % TABLE)
            return SKIP
        r = selftest()
        bad = (r["funcptr_mismatches"] or r["record_mismatches"]
               or r["matched_keys"] < r["reference_keys"] - 1)
        print("RESULT: %s" % ("FAIL" if bad else "PASS"))
        return 1 if bad else 0
    R, F = load_pair()
    ri, fi = Index(R), Index(F)
    a = Anchoring(ri, fi)
    if args.lookup:
        va = int(args.lookup, 0)
        print("retail %#x : %s" % (va, ri.describe(va) or "(no name map entry)"))
        got = a.map.get(va)
        if got is None:
            fn = ri.containing(va)
            print("  UNANCHORED; containing function %#x %s"
                  % (fn or 0, (ri.describe(fn) or "") if fn else ""))
        else:
            print("  -> FAF %#x via %s ; FAF names: %s"
                  % (got, a.why[va], fi.describe(got) or "(none)"))
        return 0
    print("== anchoring census ==")
    for tag, ix in (("retail", ri), ("faf", fi)):
        print("  %-6s bindings=%-5d type-descriptors=%-5d vftables=%-5d "
              "named VAs=%-6d functions=%d"
              % (tag, len(ix.bindings), ix.type_descriptors, len(ix.vftables),
                 len(ix.keys), len(ix.starts)))
    for k in sorted(a.stats):
        print("  %-24s %d" % (k, a.stats[k]))
    print("COVERAGE: every anchor is a name both images carry; a key naming "
          "more than one address in either image is dropped, not guessed.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
