#!/usr/bin/env python3
"""How tools/pe_anchor.py decides which function of one program is which of the other. On names
made here, without a program, so that it runs everywhere:
  1. a pair whose names differ is refused
  2. one whose names agree is accepted
  3. a name that stands for two functions counts for nothing
  4. calls are only followed if both functions have the same number at the same places
    python3 tools/test_pe_anchor.py
"""
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

import pe_anchor  # noqa: E402  (after sys.path)


class FakeIndex(object):
    """Names, beginnings of functions and their calls."""

    def __init__(self, keys, starts=(), calls=None):
        self.keys = {va: set(ks) for va, ks in keys.items()}
        self.starts = sorted(starts)
        self.calls = calls or {}
        self.by_key = {}
        for va, ks in self.keys.items():
            for k in ks:
                self.by_key.setdefault(k, set()).add(va)

    def containing(self, va):
        import bisect
        i = bisect.bisect_right(self.starts, va)
        return self.starts[i - 1] if i else None

    def describe(self, va):
        return ", ".join("%s %s %s" % k for k in sorted(self.keys.get(va, ())))


FAILURES = []
ASSERTIONS = []


def check(label, got, want):
    ok = got == want
    ASSERTIONS.append(label)
    print("  %-58s %s" % (label, "ok" if ok else "FAIL got %r want %r"
                          % (got, want)))
    if not ok:
        FAILURES.append(label)


NUKE = ("BIND", "Unit:GiveNukeSiloAmmo", "impl")
TAC = ("BIND", "Unit:GiveTacticalSiloAmmo", "impl")
SLOT9 = ("RTTI", ".?AVCAiSiloBuildImpl@Moho@@", "0/9")


def test_mispairing_is_refused():
    """1 and 2, with the real addresses of GiveNukeSiloAmmo and GiveTacticalSiloAmmo, which
    look almost the same.
    """
    r = FakeIndex({0x6D57C0: [NUKE], 0x6D5BD0: [TAC]})
    f = FakeIndex({0x6CED40: [NUKE], 0x6CF150: [TAC]})
    a = pe_anchor.Anchoring(r, f)
    st, detail = a.check(0x6D57C0, 0x6CF150)
    check("known-bad pair is refused", st, "MIS-PAIRED")
    check("refusal names FAF's real GiveNukeSiloAmmo", "0x6ced40" in detail, True)
    check("known-good pair is admitted", a.check(0x6D57C0, 0x6CED40)[0], "ANCHORED")
    check("the other known-good pair too", a.check(0x6D5BD0, 0x6CF150)[0], "ANCHORED")


def test_ambiguous_key_is_dropped():
    """3. A name for two functions."""
    r = FakeIndex({0x1000: [SLOT9], 0x2000: [SLOT9]})
    f = FakeIndex({0x9000: [SLOT9]})
    a = pe_anchor.Anchoring(r, f)
    check("ambiguous-in-retail key seeds nothing", a.stats["seeds"], 0)
    check("...and the pair it would have made is refused",
          a.check(0x1000, 0x9000)[0], "UNANCHORED")
    r2 = FakeIndex({0x1000: [SLOT9]})
    f2 = FakeIndex({0x9000: [SLOT9], 0xA000: [SLOT9]})
    check("ambiguous-in-FAF key seeds nothing",
          pe_anchor.Anchoring(r2, f2).stats["seeds"], 0)


def test_call_propagation_requires_matching_offsets():
    """4. Calls at the same places, and calls that are not."""
    caller = ("BIND", "<global>:Anchored", "impl")
    r = FakeIndex({0x1000: [caller]}, starts=[0x1000, 0x5000],
                  calls={0x1000: [(0x10, 0x5000), (0x20, 0x6000)]})
    f = FakeIndex({0x8000: [caller]}, starts=[0x8000, 0xC000],
                  calls={0x8000: [(0x10, 0xC000), (0x20, 0xD000)]})
    a = pe_anchor.Anchoring(r, f)
    check("callee 1 propagates", a.check(0x5000, 0xC000)[0], "ANCHORED")
    check("callee 2 propagates", a.check(0x6000, 0xD000)[0], "ANCHORED")
    check("a wrong callee pairing is caught", a.check(0x5000, 0xD000)[0],
          "MIS-PAIRED")

    shifted = FakeIndex({0x8000: [caller]}, starts=[0x8000],
                        calls={0x8000: [(0x14, 0xC000), (0x20, 0xD000)]})
    b = pe_anchor.Anchoring(r, shifted)
    check("a shifted call offset refuses propagation",
          b.check(0x5000, 0xC000)[0], "UNANCHORED")
    fewer = FakeIndex({0x8000: [caller]}, starts=[0x8000],
                      calls={0x8000: [(0x10, 0xC000)]})
    c = pe_anchor.Anchoring(r, fewer)
    check("a different call COUNT refuses propagation",
          c.check(0x5000, 0xC000)[0], "UNANCHORED")


def test_interior_and_container():
    """A place within a function: the same distance from its beginning, or, for places that
    were found in each program by itself, only the same function.
    """
    caller = ("BIND", "<global>:Anchored", "impl")
    r = FakeIndex({0x1000: [caller]}, starts=[0x1000, 0x5000],
                  calls={0x1000: [(0x10, 0x5000)]})
    f = FakeIndex({0x8000: [caller]}, starts=[0x8000, 0xC000],
                  calls={0x8000: [(0x10, 0xC000)]})
    a = pe_anchor.Anchoring(r, f)
    check("same delta into an anchored function", a.check(0x5040, 0xC040)[0],
          "ANCHORED-INTERIOR")
    check("a different delta is NOT anchored", a.check(0x5040, 0xC050)[0],
          "UNANCHORED")
    check("...but the container form admits it",
          a.check_container(0x5040, 0xC050)[0], "ANCHORED-CONTAINER")
    check("the container form still catches a wrong function",
          a.check_container(0x5040, 0x8050)[0], "MIS-PAIRED")


def test_soft_import():
    """It can be imported without the libraries."""
    check("HAVE_PE_DEPS is a bool", isinstance(pe_anchor.HAVE_PE_DEPS, bool), True)
    # And says so, also where they are there.
    available = pe_anchor.HAVE_PE_DEPS
    try:
        pe_anchor.HAVE_PE_DEPS = False
        check("why_unavailable() explains itself",
              bool(pe_anchor.why_unavailable()), True)
    finally:
        pe_anchor.HAVE_PE_DEPS = available


MIN_ASSERTIONS = 18   # raise this with the fixtures; it is the population guard


def main():
    print("== pe_anchor decision-logic fixtures ==")
    fns = (test_mispairing_is_refused, test_ambiguous_key_is_dropped,
           test_call_propagation_requires_matching_offsets,
           test_interior_and_container, test_soft_import)
    for fn in fns:
        print(" %s" % fn.__name__)
        fn()
    # As many checks as there have to be, or one that is never made would not be missed.
    if len(ASSERTIONS) < MIN_ASSERTIONS:
        FAILURES.append("only %d assertions ran, expected >= %d — a fixture "
                        "measured nothing" % (len(ASSERTIONS), MIN_ASSERTIONS))
        print("  POPULATION FAILURE: %s" % FAILURES[-1])
    print("COVERAGE: %d fixtures, %d assertions (floor %d), no binary and no "
          "capstone needed — this half of the gate can never skip."
          % (len(fns), len(ASSERTIONS), MIN_ASSERTIONS))
    print("RESULT: %s" % ("PASS" if not FAILURES else
                          "FAIL (%d): %s" % (len(FAILURES), FAILURES)))
    return 1 if FAILURES else 0


if __name__ == "__main__":
    sys.exit(main())
