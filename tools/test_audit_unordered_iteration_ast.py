#!/usr/bin/env python3
"""tools/audit_unordered_iteration_ast.py on small files that are compiled here: loops that it
has to find, loops that it must not report, and files with errors, which must not count as
files without loops.
"""
from __future__ import annotations

import pathlib
import shutil
import sys
import tempfile

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))

FAILURES: list[str] = []

PRELUDE = """
#include <unordered_map>
#include <unordered_set>
#include <vector>
#include <algorithm>
#include <cstdint>
using u32 = std::uint32_t;
"""


def check(name: str, ok: bool, detail: str = ""):
    print(("ok    " if ok else "FAIL  ") + name)
    if not ok:
        if detail:
            print(f"      {detail}")
        FAILURES.append(name)


def scan_source(body: str, extra_headers: dict[str, str] | None = None):
    """What it finds in one file."""
    import audit_unordered_iteration_ast as A

    root = pathlib.Path(tempfile.mkdtemp()).resolve()
    try:
        src_dir = root / "src"
        src_dir.mkdir(parents=True)
        for rel, text in (extra_headers or {}).items():
            p = src_dir / rel
            p.parent.mkdir(parents=True, exist_ok=True)
            p.write_text(text, encoding="utf-8")
        main = src_dir / "fixture.cpp"
        main.write_text(PRELUDE + body, encoding="utf-8")

        sdk, res = A.find_toolchain()
        entry = {
            "file": str(main),
            "directory": str(root),
            "command": f"/usr/bin/c++ -std=gnu++20 -I{src_dir} -c {main}",
        }
        # It looks in REPO/src, so that is set to a folder of this test.
        original = A.REPO
        A.REPO = root
        A.resolved_rel.cache_clear()
        A._file_lines.cache_clear()
        try:
            return A.scan_tu((entry, sdk, res))
        finally:
            A.REPO = original
            A.resolved_rel.cache_clear()
            A._file_lines.cache_clear()
    finally:
        shutil.rmtree(root, ignore_errors=True)


def sites_of(result):
    return [r for r in result if not str(r[0]).startswith("!")]


def failures_of(result):
    return [r for r in result if r[0] == "!PARSE-FAILED"]



POSITIVES = {
    "range-for over a direct member": """
struct S { std::unordered_map<u32,int> m; void f(){ for (auto& [k,v] : m) (void)v; } };
""",
    "range-for through an ALIAS": """
using Set = std::unordered_set<u32>;
struct S { Set s; void f(){ for (u32 x : s) (void)x; } };
""",
    "range-for over an ACCESSOR return value": """
struct S {
  std::unordered_map<u32,int> m;
  const std::unordered_map<u32,int>& get() const { return m; }
  void f(){ for (auto& [k,v] : get()) (void)v; }
};
""",
    "range-for over a PARAMETER-held container": """
void f(const std::unordered_set<u32>& s){ for (u32 x : s) (void)x; }
""",
    "iterator loop declared in the init clause": """
struct S { std::unordered_map<u32,int> m;
  void f(){ for (auto it = m.begin(); it != m.end(); ++it) (void)it; } };
""",
    "algorithm over an unordered range": """
struct S { std::unordered_map<u32,int> m;
  void f(){ (void)std::find_if(m.begin(), m.end(),
                               [](const auto& p){ return p.second > 0; }); } };
""",
    "traversal inside a lambda": """
struct S { std::unordered_set<u32> s;
  void f(){ auto l = [this]{ for (u32 x : s) (void)x; }; l(); } };
""",
    "container declared in an INCLUDED header": """
#include "other.hpp"
void f(Holder& h){ for (auto& [k,v] : h.m) (void)v; }
""",
    "custom traversal API EntityRegistry::for_each": """
struct EntityRegistry {
  std::unordered_map<u32,int> entities_;
  template <typename F> void for_each(F&& fn) const {
      for (auto& [k,v] : entities_) fn(v);
  }
};
void f(EntityRegistry& reg){ reg.for_each([](int){}); }
""",
}

NEGATIVES = {
    "vector-backed for_each is not a hash traversal": """
struct EventRegistry {
  std::vector<int> events_;
  template <typename F> void for_each(F&& fn){ for (auto& e : events_) fn(e); }
};
void f(EventRegistry& r){ r.for_each([](int){}); }
""",
    "an index loop containing a hash LOOKUP is not a traversal": """
struct S { std::unordered_set<u32> disabled_;
  void f(int n){ for (int i = 0; i < n; ++i) {
      if (disabled_.find(u32(i)) != disabled_.end()) continue; } } };
""",
    "a range-for over a VECTOR is not reported": """
void f(std::vector<u32>& v){ for (u32 x : v) (void)x; }
""",
}


def test_positives():
    for name, body in POSITIVES.items():
        extra = None
        if "other.hpp" in body:
            extra = {"other.hpp": PRELUDE +
                     "struct Holder { std::unordered_map<u32,int> m; };\n"}
        result = scan_source(body, extra)
        bad = failures_of(result)
        if bad:
            check(name, False, f"TU failed to parse: {bad[0][3]}")
            continue
        check(name, len(sites_of(result)) >= 1,
              f"no site detected; result={result}")


def test_negatives():
    for name, body in NEGATIVES.items():
        result = scan_source(body)
        bad = failures_of(result)
        if bad:
            check(name, False, f"TU failed to parse: {bad[0][3]}")
            continue
        check(name, len(sites_of(result)) == 0,
              f"falsely reported {sites_of(result)}")


def test_multiple_constructs_one_function():
    result = scan_source("""
struct S {
  std::unordered_map<u32,int> a; std::unordered_set<u32> b;
  void f(){
    for (auto& [k,v] : a) (void)v;
    for (u32 x : b) (void)x;
  }
};
""")
    check("two traversals in one function are two distinct sites",
          len(sites_of(result)) == 2, str(sites_of(result)))


def test_distinct_fingerprints():
    result = sites_of(scan_source("""
struct S {
  std::unordered_map<u32,int> a; std::unordered_map<u32,int> b;
  void f(){
    for (auto& [k,v] : a) (void)v;
    for (auto& [k,v] : b) (void)v;
  }
};
"""))
    fps = {r[4] for r in result}
    check("different traversals get different site IDs",
          len(result) == 2 and len(fps) == 2, f"fingerprints={fps}")


# -- Files with errors --

def test_parse_error_is_a_failure_not_an_empty_inventory():
    # Such a file gives half a tree and no exception.
    result = scan_source("""
this is not valid C++ at all ;;;
struct S { std::unordered_map<u32,int> m; void f(){ for (auto& [k,v] : m) (void)v; } };
""")
    check("a TU with error diagnostics is reported FAILED, not empty",
          len(failures_of(result)) == 1 and len(sites_of(result)) == 0,
          str(result))


def test_missing_include_is_a_failure():
    result = scan_source("""
#include "does_not_exist.hpp"
void f(){}
""")
    check("a TU that cannot find an include is reported FAILED",
          len(failures_of(result)) == 1, str(result))


def test_unknown_kinds():
    import audit_unordered_iteration_ast as A
    linux, ours = "/usr/include/c++/15/bits/ios_base.h", str(A.REPO / "src" / "sim" / "unit.hpp")
    apple = A.SDK_ROOTS[1] + "CommandLineTools/SDKs/MacOSX.sdk/usr/include/objc/objc.h"
    said = "Unknown template argument kind %d"
    for kind, path, good in ((437, linux, True), (437, apple, True), (437, ours, False),
                             (420, linux, False), (420, apple, True), (155, linux, False),
                             (437, "?", False), (437, "src/sim/unit.hpp", False),
                             (437, str(A.REPO / "tools" / ".." / "src" / "sim" / "unit.hpp"), False)):
        check(f"kind {kind} in {path}: {'reviewed' if good else 'a fault'}",
              A.unknown_is_reviewed(said % kind, path) == good)


def main() -> int:
    try:
        import clang.cindex  # noqa: F401
    except ImportError:
        print("SKIPPED: libclang is not importable, so the type-aware detector "
              "fixtures did not run.")
        print("  Set up: python3 -m venv .venv-audit && "
              ".venv-audit/bin/pip install libclang")
        return 2

    import audit_unordered_iteration_ast as A
    lib = A.use_toolchain_libclang()
    print(f"library: {lib}\n")

    test_positives()
    test_negatives()
    test_multiple_constructs_one_function()
    test_distinct_fingerprints()
    test_parse_error_is_a_failure_not_an_empty_inventory()
    test_missing_include_is_a_failure()
    test_unknown_kinds()

    print()
    if FAILURES:
        print(f"{len(FAILURES)} AST detector fixture(s) FAILED")
        return 1
    print("all AST detector fixtures passed")
    return 0


if __name__ == "__main__":
    sys.exit(main())
