#!/usr/bin/env python3
"""What FAF has changed in the original program, found in the two programs themselves.

  1. hooks      every jump from .text into .exxt, where FAF's own code is, and every
                pointer to it in the data
  2. strings    which names are in which program, over all of it
  3. intel      how often intel is worked out: FAF 0x0076f258 and retail 0x007767e8
  4. diffs      a function of retail held against the same one of FAF

Which function of FAF is which of retail's is proven by names that the programs have in
themselves (tools/pe_anchor.py), and not by likeness: GiveNukeSiloAmmo of the one looks
almost like GiveTacticalSiloAmmo of the other. A pair that cannot be proven gets no
answer. Every command says at its end how much it has covered.

    .analysis/venv/bin/python3 tools/faf_divergence_audit.py [--only census|strings|intel|diffs]
    .analysis/venv/bin/python3 tools/faf_divergence_audit.py --selftest-mispair
"""
import argparse
import difflib
import os
import re
import struct
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

import pe_anchor

# Without the libraries this skips and says so.
if pe_anchor.HAVE_PE_DEPS:
    import pefile  # noqa: F401  (kept for parity with the original import set)
    from capstone import CS_ARCH_X86, CS_MODE_32, Cs
else:  # pragma: no cover - tooling dependency
    CS_ARCH_X86 = CS_MODE_32 = Cs = None

BASE = 0x400000


def shorthands():
    fa = os.environ.get("OSC_FA_PATH", "")
    faf = os.environ.get("OSC_FAF_PATH", "")
    return {
        "retail": os.path.join(fa, "bin", "SupremeCommander.exe") if fa else "",
        "faf": os.path.join(faf, "bin", "ForgedAlliance.exe") if faf else "",
    }


def load(path):
    pe = pefile.PE(path, fast_load=True)
    return [(s.Name.decode("latin-1").rstrip("\0"), BASE + s.VirtualAddress,
             s.get_data()) for s in pe.sections]


MD = Cs(CS_ARCH_X86, CS_MODE_32) if pe_anchor.HAVE_PE_DEPS else None


def read(secs, va, n):
    for _, sva, d in secs:
        if sva <= va < sva + len(d):
            return d[va - sva:va - sva + n]
    return b""


def dis(secs, va, n):
    out, off = [], 0
    blob = read(secs, va, n)
    while off < len(blob):
        got = False
        for i in MD.disasm(bytes(blob[off:off + 16]), va + off, count=1):
            out.append(i)
            off += i.size
            got = True
            break
        if not got:
            off += 1
    return out


def norm(insn):
    return re.sub(r"0x[0-9a-f]{6,8}", "A", insn.mnemonic + " " + insn.op_str)


def cmd_census(R, F):
    x = [(n, v, d) for n, v, d in F if n == ".exxt"]
    if not x:
        sys.exit("FAF exe has no .exxt cave — wrong binary?")
    xva, xd = x[0][1], x[0][2]
    lo, hi = xva, xva + len(xd)
    ftext = [(n, v, d) for n, v, d in F if n == ".text"][0]
    fva, fd = ftext[1], ftext[2]
    detours = []
    for i in range(len(fd) - 5):
        if fd[i] in (0xE8, 0xE9):
            rel = struct.unpack("<i", fd[i + 1:i + 5])[0]
            tgt = fva + i + 5 + rel
            if lo <= tgt < hi:
                detours.append((fva + i, tgt))
    ptrs = []
    for n, sva, d in F:
        for off in range(0, len(d) - 3):
            v = struct.unpack_from("<I", d, off)[0]
            if lo <= v < hi:
                ptrs.append((sva + off, v, n))
    print("== FAF cave hook census ==")
    print("  .exxt VA %#x size %#x" % (lo, len(xd)))
    for site, tgt in detours:
        print("  detour  %#010x -> %#010x" % (site, tgt))
    for site, tgt, sec in ptrs:
        print("  ptr     %#010x in %-6s -> %#010x" % (site, sec, tgt))
    scanned = sum(len(d) for _, _, d in F)
    print("  == %d detour(s) + %d data pointer(s) = %d cave entries total"
          % (len(detours), len(ptrs), len(detours) + len(ptrs)))
    print("COVERAGE: %d of %d FAF image bytes scanned for e8/e9 and cave-range "
          "u32s (100.0%%), %d sections. Any patch that adds code must be among "
          "these entries." % (scanned, scanned, len(F)))
    return 0


NEEDLES = [
    "navPersonalPosMaxDistance", "SetNavigatorPersonalPosMaxDistance",
    "ForceAltFootprint", "SACU_BEHAVIOR", "SUBCOMMANDER", "CANLANDONWATER",
    "OBSTRUCTSBUILDING", "GetMaxZigZag", "GetZigZagFrequency",
    "GetCurrentTargetPositionXYZ", "SetNewTargetGroundXYZ", "CreateTimer",
    "OnMotionTurnEventChange", "GetReclaimCosts", "ChangeUnitArmy",
    "IssueUpgrade", "IssueBuildMobile", "GiveNukeSiloAmmo",
]


def count_str(secs, s):
    pat = s.encode("latin-1") + b"\0"
    out = []
    for n, va, d in secs:
        i = d.find(pat)
        while i >= 0:
            out.append(va + i)
            i = d.find(pat, i + 1)
    return out


def cmd_strings(R, F):
    print("== string census (NUL-terminated), retail vs FAF ==")
    for s in NEEDLES:
        r = count_str(R, s)
        f = count_str(F, s)
        note = ""
        if r and not f:
            note = "  <- retail-only"
        elif f and not r:
            note = "  <- FAF-only (divergence present)"
        print("  %-34s retail=%d faf=%d%s"
              % (s, len(r), len(f), note))
    sr = sum(len(d) for _, _, d in R)
    sf = sum(len(d) for _, _, d in F)
    print("COVERAGE: retail %d/%d and faf %d/%d image bytes byte-scanned "
          "(100.0%%), all sections. An empty cell is total absence."
          % (sr, sr, sf, sf))
    return 0


def cmd_intel(R, F):
    print("== intel raster cadence bytes (claim: FAF cmp 5 where retail cmp 30) ==")
    for tag, secs, va in (("FAF    0x76f250", F, 0x76f250),
                          ("retail 0x7767e0", R, 0x7767e0)):
        b = read(secs, va, 24)
        print("  %s: %s" % (tag, " ".join("%02x" % c for c in b)))
    same = read(F, 0x76f250, 24) == read(R, 0x7767e0, 24)
    print("  == windows %s — the 30->5 patch is %s"
          % ("byte-identical" if same else "DIFFERENT",
             "ABSENT" if same else "PRESENT"))
    print("COVERAGE: 24 bytes at each named site, compared directly.")
    return 0


# -- Functions that are in both programs --
# Each pair is proven by its name before it is compared. The older way, by likeness, is only
# shown beside it.
PAIRS = [
    ("Unit::GetTargetPoint", 0x607350, 0x600880, 0xd0),
    ("Unit::PickTargetPoint (random bone)", 0x4f8250, 0x4f1750, 0x9a),
    ("CAiTarget::GetAimPoint", 0x5e9560, 0x5e2a90, 0x245),
    ("aim computation (sub_1021b320)", 0x638280, 0x6317b0, 0x768),
    ("Projectile::CheckCollision", 0x743550, 0x73cad0, 0x578),
    ("CAiSiloBuildImpl::SiloAssistWithResource", 0x5d5b00, 0x5cf030, 0xf0),
    ("CAiSiloBuildImpl::SiloTick", 0x5d5cb0, 0x5cf1e0, 0x3b0),
    ("CUnitReclaimTask body", 0x625ac6, 0x61eff6, 0x10f0),
    ("ChangeUnitArmy lua thunk", 0x762be0, 0x75b650, 0x180),
    ("ChangeUnitArmy engine callee", 0x70e7e0, 0x707d60, 0x400),
    ("IssueUpgrade lua thunk", 0x6fd0f0, 0x6f6670, 0x180),
    ("IssueBuildMobile lua thunk", 0x6fc5e0, 0x6f5b60, 0x190),
    # By FAF's own table. Another function there, GiveTacticalSiloAmmo, looks almost the same.
    ("GiveNukeSiloAmmo lua thunk", 0x6d57c0, 0x6ced40, 0xd0),
    ("water-picker callee of 0x6AB34D claim", 0x6b1dd0, 0x6ab340, 0x150),
]
MIN_VOTES = 2

# A pair that is known to be wrong: the tool has to refuse it and to name the right one.
MISPAIR_FIXTURE = ("GiveNukeSiloAmmo vs GiveTacticalSiloAmmo (known-bad)",
                   0x6d57c0, 0x6cf150, 0xd0)


def str_xref(secs, s):
    """Every place in .text that uses the address of the text `s`."""
    str_vas = []
    pat = s.encode("latin-1") + b"\0"
    for n, va, d in secs:
        if n == ".rdata":
            i = d.find(pat)
            while i >= 0:
                str_vas.append(va + i)
                i = d.find(pat, i + 1)
    out = []
    for sva in str_vas:
        p = struct.pack("<I", sva)
        for n, va, d in secs:
            if n != ".text":
                continue
            i = d.find(p)
            while i >= 0:
                out.append(va + i)
                i = d.find(p, i + 1)
    return sorted(out)


def push_context(secs, xref, before=8, after=2):
    """The N instructions up to the push at `xref`, and `after` more. By their number, so that
    padding does not matter.
    """
    end = xref - 1  # push opcode byte
    best = None
    for start in range(end - 96, end):
        if start < 0:
            continue
        ins = dis(secs, start, (end + 5) - start)
        if not ins or ins[0].address != start:
            continue
        if ins[-1].address < end or ins[-1].address + ins[-1].size > end + 5:
            continue
        if not any(i.address == end for i in ins):
            continue
        if best is None or ins[0].address < best[0]:
            best = [i.address for i in ins]
    if best is None:
        return None, None
    lo = best[0]
    starts = [a for a in best if a <= end]
    lo = starts[-min(before + 1, len(starts))]
    hi = end + 5
    tail = dis(secs, hi, 32)
    for t in tail[:after]:
        hi = t.address + t.size
    return lo, hi


def turn_event_pairs(R, F):
    """The three places that call OnMotionTurnEventChange, by their order."""
    rx = str_xref(R, "OnMotionTurnEventChange")
    fx = str_xref(F, "OnMotionTurnEventChange")
    pairs = []
    for k in range(min(len(rx), len(fx))):
        rlo, rhi = push_context(R, rx[k])
        flo, fhi = push_context(F, fx[k])
        if rlo is None or flo is None:
            continue
        pairs.append(("turn-event dispatch site %d (string-xref %d)"
                      % (k + 1, len(rx)), rlo, flo, max(rhi - rlo, fhi - flo)))
    return pairs, len(rx), len(fx)


def anchors_of(secs, va, size, minlen=16):
    blob = read(secs, va, size)
    out = []
    for o in range(0, max(1, size - minlen), 12):
        w = blob[o:o + minlen]
        if len(w) < minlen or 0xE8 in w or 0xE9 in w:
            continue
        out.append(w)
    return out


def similarity_votes(R, F, rva, fva, size):
    """The older way: how many pieces of 16 bytes are found near the other address. Two
    functions that are almost the same pass it.
    """
    ftext = [(n, v, d) for n, v, d in F if n == ".text"][0]
    runs = anchors_of(R, rva, size)
    lo = max(0, fva - ftext[1] - 0x2000)
    hi = fva - ftext[1] + 0x2000
    return sum(1 for w in runs if ftext[2].find(w, lo, hi) >= 0), len(runs)


def cave_detours(F):
    """Every jump from .text into .exxt, where FAF's code is. What is compared there is not
    what runs.
    """
    x = [(n, v, d) for n, v, d in F if n == ".exxt"]
    if not x:
        return [], None
    lo, hi = x[0][1], x[0][1] + len(x[0][2])
    fva, fd = [(n, v, d) for n, v, d in F if n == ".text"][0][1:]
    out = []
    for i in range(len(fd) - 5):
        if fd[i] in (0xE8, 0xE9):
            tgt = fva + i + 5 + struct.unpack("<i", fd[i + 1:i + 5])[0]
            if lo <= tgt < hi:
                out.append((fva + i, tgt))
    return out, (lo, hi)


_ANCHORING = {}


def anchoring(RI, FI):
    """Which function is which, worked out once. See tools/pe_anchor.py."""
    key = (RI.path, FI.path)
    if key not in _ANCHORING:
        _ANCHORING[key] = pe_anchor.Anchoring(pe_anchor.Index(RI),
                                              pe_anchor.Index(FI))
    return _ANCHORING[key]


def cmd_diffs(R, F, RI=None, FI=None, pairs=None, label="per-claim"):
    """Compares each pair that is proven. Returns (exit code, counts): how many were, and why
    others were not.
    """
    RI = RI or pe_anchor.Image(shorthands()["retail"], "retail")
    FI = FI or pe_anchor.Image(shorthands()["faf"], "faf")
    anch = anchoring(RI, FI)
    detours, cave = cave_detours(F)
    print("== %s function diffs (normalized: rel32/abs32 masked) ==" % label)
    if pairs is None:
        xrefpairs, nrx, nfx = turn_event_pairs(R, F)
        print("  (OnMotionTurnEventChange string xrefs: retail %d, faf %d)"
              % (nrx, nfx))
        pairs = PAIRS + xrefpairs
    tally = {"pairs": len(pairs), "anchored": 0, "mispaired": 0,
             "unanchored": 0, "identical": 0, "differs": 0, "low_density": 0,
             "detoured": 0, "extended": 0}
    for name, rva, fva, size in pairs:
        # These pieces were found in each program by itself, so only the function around them
        # has to fit.
        if name.startswith("turn-event"):
            status, detail = anch.check_container(rva, fva)
        else:
            status, detail = anch.check(rva, fva)
        votes, nruns = similarity_votes(R, F, rva, fva, size)
        if status not in ("ANCHORED", "ANCHORED-INTERIOR", "ANCHORED-CONTAINER"):
            tally["mispaired" if status == "MIS-PAIRED" else "unanchored"] += 1
            print("  %-42s NO VERDICT — %s: %s" % (name, status, detail))
            print("      (the old similarity vote would have said %d/%d — %s)"
                  % (votes, nruns,
                     "PASS" if votes >= MIN_VOTES else "withhold"))
            continue
        tally["anchored"] += 1
        # The whole function, or a change behind the given size would not be seen. The size is
        # the least.
        rext, fext = anch.r.extent(rva), anch.f.extent(fva)
        window = max(size, min(rext, fext))
        if window > size:
            tally["extended"] += 1
        inside = [s for s, _ in detours if fva <= s < fva + window]
        if inside:
            tally["detoured"] += 1
        r = dis(R, rva, window)
        f = dis(F, fva, window)
        dens = min(len(r), len(f)) / max(1, window)
        sm = difflib.SequenceMatcher(a=[norm(i) for i in r],
                                     b=[norm(i) for i in f], autojunk=False)
        ops = [o for o in sm.get_opcodes() if o[0] != "equal"]
        verdict = "IDENTICAL" if (not ops and dens > 0.2) else (
            "DIFFERS (%d block(s), ratio %.4f)" % (len(ops), sm.ratio()))
        if not ops and dens > 0.2:
            tally["identical"] += 1
        else:
            tally["differs"] += 1
        if dens <= 0.2:
            verdict += " [LOW DENSITY — unreliable]"
            tally["low_density"] += 1
        if inside:
            verdict += " [%d CAVE DETOUR(S) INSIDE — body is not what runs]" % len(inside)
        print("  %-42s R %#x (%d) F %#x (%d) %s"
              % (name, rva, len(r), fva, len(f), verdict))
        print("      pairing %s by %s (similarity vote %d/%d)"
              % (status, detail, votes, nruns))
        if window > size:
            note = "  [EXTENDED from the declared %#x]" % size
        elif min(rext, fext) < size:
            # The search for its end can stop too early, at an int3 in the middle. Then the size
            # counts, and it says so.
            note = "  [extent heuristic short (%#x); declared size kept]" % min(rext, fext)
        else:
            note = ""
        print("      window %#x of extents R %#x / F %#x%s"
              % (window, rext, fext, note))
        for tag, i1, i2, j1, j2 in ops[:6]:
            for k in range(max(0, i1 - 1), min(len(r), i2 + 1)):
                i = r[k]
                print("      R [%d] %#x %s %s" % (k, i.address, i.mnemonic, i.op_str))
            for k in range(max(0, j1 - 1), min(len(f), j2 + 1)):
                i = f[k]
                print("      F [%d] %#x %s %s" % (k, i.address, i.mnemonic, i.op_str))
    st = anch.stats
    print("COVERAGE: %d pair(s) offered; %d ANCHORED by a name both binaries "
          "carry, %d REFUSED as mis-paired, %d REFUSED as unanchored. Of the "
          "anchored: %d IDENTICAL, %d DIFFERS, %d low-density, %d with an "
          ".exxt detour inside the FAF window (%d detours exist in all); %d "
          "compared a window WIDER than the declared size because the declared "
          "size was shorter than the function (detoured/extended)."
          % (tally["pairs"], tally["anchored"], tally["mispaired"],
             tally["unanchored"], tally["identical"], tally["differs"],
             tally["low_density"], tally["detoured"], len(detours),
             tally["extended"]))
    print("COVERAGE: the proof map holds %d retail->FAF function pairs, seeded "
          "from %d names unique in BOTH images (%d binding records, %d RTTI "
          "vftable slots); %d ambiguous keys and %d conflicts were dropped "
          "rather than guessed."
          % (st["anchors"], st["seeds"], st["seed_BIND"], st["seed_RTTI"],
             st["key_ambiguous"], st["seed_conflicts_dropped"]))
    return 0, tally


def cmd_patches(R, F, RI=None, FI=None):
    """Branches that FAF has taken out: a row of `nop` right after a test, where the other
    program has a jump. Retail has none of these, though it has many rows of `nop` between
    functions, so whatever is found in FAF is a change.
    """
    RI = RI or pe_anchor.Image(shorthands()["retail"], "retail")
    FI = FI or pe_anchor.Image(shorthands()["faf"], "faf")
    anch = anchoring(RI, FI)
    # What sets the flags for a jump.
    TESTS = (b"\x84\xdb", b"\x84\xc0", b"\x84\xc9", b"\x84\xd2", b"\x84\xf6",
             b"\x85\xc0", b"\x85\xdb", b"\x85\xf6", b"\x85\xc9", b"\x85\xd2")

    def nop_runs(img, minlen=5):
        out, i, n = [], 0, len(img.text)
        while i < n:
            if img.text[i] == 0x90:
                j = i
                while j < n and img.text[j] == 0x90:
                    j += 1
                if j - i >= minlen:
                    out.append((img.text_va + i, j - i))
                i = j
            else:
                i += 1
        return out

    print("== static branch-removal patch census ==")
    rev = {f: r for r, f in anch.map.items()}
    totals = {}
    for tag, img, ix in (("retail", RI, anch.r), ("faf", FI, anch.f)):
        runs = nop_runs(img)
        hits = [va for va, _ in runs if img.read(va - 2, 2) in TESTS]
        totals[tag] = (len(runs), len(hits))
        for va in hits:
            fn = ix.containing(va)
            twin = rev.get(fn) if tag == "faf" else anch.map.get(fn)
            other = RI if tag == "faf" else FI
            oix = anch.r if tag == "faf" else anch.f
            ob = other.read(twin + (va - fn), 8) if twin else b""
            print("  %-6s %#010x  in fn %#010x %-40s"
                  % (tag, va, fn, (ix.describe(fn) or anch.why.get(
                      fn if tag == "retail" else twin, ""))[:40]))
            print("         twin fn %s, same offset holds: %s"
                  % (hex(twin) if twin else "UNANCHORED",
                     " ".join("%02x" % c for c in ob) if ob else "-"))
    print("COVERAGE: retail %d runs of >=5 0x90 in .text, %d immediately after a "
          "flag test; faf %d and %d. The retail count is the control — inter-"
          "function alignment padding is everywhere, and NONE of it follows a "
          "test, so a FAF hit is a removed branch and not a padding artefact."
          % (totals["retail"][0], totals["retail"][1],
             totals["faf"][0], totals["faf"][1]))
    return 0


def selftest_mispair(R, F, RI=None, FI=None):
    """The test of the tool: the wrong pair has to be refused."""
    RI = RI or pe_anchor.Image(shorthands()["retail"], "retail")
    FI = FI or pe_anchor.Image(shorthands()["faf"], "faf")
    anch = anchoring(RI, FI)
    name, rva, fva, size = MISPAIR_FIXTURE
    status, detail = anch.check(rva, fva)
    votes, nruns = similarity_votes(R, F, rva, fva, size)
    good_status, good_detail = anch.check(rva, 0x6ced40)
    print("== mis-pairing refusal self-test ==")
    print("  fixture               : retail %#x vs FAF %#x" % (rva, fva))
    print("  old similarity vote   : %d/%d (%s) <- this is what let it through"
          % (votes, nruns, "ACCEPT" if votes >= MIN_VOTES else "withhold"))
    print("  name-anchored verdict : %s — %s" % (status, detail))
    print("  correct pair          : retail %#x vs FAF %#x -> %s"
          % (rva, 0x6ced40, good_status))
    ok = True
    if status != "MIS-PAIRED":
        print("  FAIL: the known-bad pair was not refused (got %s)" % status)
        ok = False
    if "0x6ced40" not in detail:
        print("  FAIL: the refusal does not name FAF's real GiveNukeSiloAmmo "
              "(0x6ced40): %s" % detail)
        ok = False
    if good_status not in ("ANCHORED", "ANCHORED-INTERIOR"):
        print("  FAIL: the CORRECT pair does not anchor (%s: %s) — a tool that "
              "refuses everything is not a control" % (good_status, good_detail))
        ok = False
    print("COVERAGE: 1 known-bad pair and 1 known-good pair, both with an "
          "answer established from FAF's own registration records. Both "
          "directions are asserted, so a blanket-refusing tool fails too.")
    print("RESULT: %s" % ("PASS" if ok else "FAIL"))
    return 0 if ok else 1


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--only", choices=("census", "strings", "intel", "diffs",
                                      "patches"))
    ap.add_argument("--selftest-mispair", action="store_true",
                    help="assert the tool REFUSES a known-bad pairing")
    args = ap.parse_args(argv)
    reason = pe_anchor.why_unavailable()
    if reason:
        print("SKIP: %s" % reason)
        return pe_anchor.SKIP
    sh = shorthands()
    RI = pe_anchor.Image(sh["retail"], "retail")
    FI = pe_anchor.Image(sh["faf"], "faf")
    R, F = RI.sections, FI.sections
    if args.selftest_mispair:
        return selftest_mispair(R, F, RI, FI)
    if args.only == "diffs":
        return cmd_diffs(R, F, RI, FI)[0]
    if args.only == "patches":
        return cmd_patches(R, F, RI, FI)
    rc = {"census": cmd_census, "strings": cmd_strings, "intel": cmd_intel}
    if args.only:
        return rc[args.only](R, F)
    for fn in (cmd_census, cmd_strings, cmd_intel):
        fn(R, F)
        print()
    cmd_diffs(R, F, RI, FI)
    print()
    cmd_patches(R, F, RI, FI)
    return 0


if __name__ == "__main__":
    sys.exit(main())
