#!/usr/bin/env python3
"""A match has to come out the same on every computer, so nothing in it may calculate with what differs between them.

    python3 tools/audit_system_maths.py            what there is
    python3 tools/audit_system_maths.py --check    red if there is any

In the folders of the simulation, and in our Lua:

  std::sin, atan2f, std::hypot ...   each system's library rounds them in its own way: src/core/maths.h has ours
  std::uniform_int_distribution ...  each C++ library makes another number of the same draw: src/sim/sim_random.hpp
  rand, std::random_device           another row of numbers on each system: the same
  std::lerp, std::reduce             each C++ library has its own order for the sum: write it out

sqrt, floor, ceil, fmod, remainder, nearbyint, ldexp and fma are exact by definition and may stay.
"""
import pathlib
import re
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent
FOLDERS = ("src/sim", "src/map", "src/lua", "src/blueprints", "third_party/lua-5.0")
LEFT_OUT = {"third_party/lua-5.0/ltests.c"}  # not built

MATHS = "a?(?:sin|cos|tan)h?|atan2|sincos|exp(?:2|10|m1)?|log(?:2|10|1p)?|pow|hypot|cbrt|erfc?|[tl]gamma"
FREE = r"(?<![\w:.>])"  # not a member, and not in a namespace of ours
WHY = (
    (rf"(?:\bstd::|(?<![\w:])::|{FREE})(?:__builtin_)?(?:{MATHS})[fl]?\s*\(",
     "rounded in its own way on each system: take maths:: from core/maths.h"),
    (r"\bstd::(?:\w+_distribution|generate_canonical|shuffle|sample)\b",
     "another number of the same draw in each C++ library: take SimRandom"),
    (rf"\bstd::(?:random_device|default_random_engine|s?rand)\b|{FREE}s?rand\s*\(",
     "another row of numbers on each system: take SimRandom"),
    (r"\bstd::(?:lerp|reduce|transform_reduce)\b",
     "an order of its own for the sum in each C++ library: write it out"),
)
# Random() of the interface, whose numbers never reach a match.
ALLOWED = {("src/lua/engine_bindings.cpp", what) for what in
           ("std::uniform_real_distribution", "std::uniform_int_distribution", "std::random_device")}
WORDS = re.compile(r'//[^\n]*|/\*.*?\*/|"(?:\\.|[^"\\\n])*"', re.S)


def findings(name, text):
    """(line, what stands there, why it may not), comments and strings left out."""
    code = WORDS.sub(lambda m: re.sub(r"[^\n]", " ", m[0]), text)
    for pattern, why in WHY:
        for m in re.finditer(pattern, code):
            what = m[0].rstrip("( \t\n")
            if (name, what) not in ALLOWED:
                yield code.count("\n", 0, m.start()) + 1, what, why


def main():
    files = count = 0
    for folder in FOLDERS:
        sources = [p for p in sorted((ROOT / folder).rglob("*")) if p.suffix in (".cpp", ".hpp", ".c", ".h")]
        if not sources:
            sys.exit(f"FAIL: nothing in {folder}")
        for path in sources:
            name = path.relative_to(ROOT).as_posix()
            if name in LEFT_OUT:
                continue
            files += 1
            for line, what, why in sorted(findings(name, path.read_text(encoding="utf-8", errors="replace"))):
                count += 1
                print(f"{name}:{line}: {what}: {why}")
    print(f"{'FAIL' if count else 'PASS'}: {count} place(s) in {files} files calculate with what differs between systems")
    if count:
        print("The rules, and what to write instead: docs/same-on-every-system.md")
    return 1 if count and "--check" in sys.argv else 0


if __name__ == "__main__":
    sys.exit(main())
