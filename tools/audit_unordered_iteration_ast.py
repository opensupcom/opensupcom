#!/usr/bin/env python3
"""The same question as audit_unordered_iteration.py, asked of clang: which loops go through a
hash table. It reads the compile database of a build and knows the real types, so it also
finds what a search in the text cannot: containers behind functions, aliases and templates.
It reports every loop that is missing in tests/data/unordered-iteration-audit.tsv.
It needs libclang and a configured build. Without them --check exits with 2, which counts as
skipped and never as passed.
    python3 -m venv .venv-audit && .venv-audit/bin/pip install libclang
    .venv-audit/bin/python tools/audit_unordered_iteration_ast.py --check
It finds range loops over std::unordered_map and std::unordered_set, loops that begin with
begin() or cbegin() of one, the algorithms in RANGE_ALGORITHMS, and
EntityRegistry::for_each. It does not find containers of our own, other algorithms, `while`
loops, ranges, and code that this build leaves out.
"""
from __future__ import annotations

import argparse
import functools
import hashlib
import json
import multiprocessing
import pathlib
import re
import shlex
import shutil
import subprocess
import sys

REPO = pathlib.Path(__file__).resolve().parent.parent
AUDIT = REPO / "tests" / "data" / "unordered-iteration-audit.tsv"

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
import audit_unordered_iteration as text_scanner  # noqa: E402

# Algorithms that go through a range from begin to end.
RANGE_ALGORITHMS = {
    "find_if", "find_if_not", "for_each", "count_if", "any_of", "all_of",
    "none_of", "accumulate", "transform", "copy", "copy_if", "min_element",
    "max_element", "partition_copy", "remove_copy_if", "reduce",
}

# The classes whose for_each goes through a hash table.
UNORDERED_FOR_EACH_CLASSES = ("EntityRegistry",)

SDK_ROOTS = (
    "/Applications/Xcode.app/",
    "/Library/Developer/",
)

# Kinds that this version of the bindings has no name for, and where they may stand: only in
# headers of Apple's SDK, because a loop is only reported from src/. Any other one is a fault.
REVIEWED_UNKNOWN_KINDS = {
    "Unknown template argument kind 437": SDK_ROOTS,
    "Unknown template argument kind 436": SDK_ROOTS,
    "Unknown template argument kind 420": SDK_ROOTS,
}

# The attributes of Objective-C, 420 to 437, for which the bindings have no names. An attribute
# cannot hold a loop. Again only in Apple's SDK.
OBJC_ATTRIBUTE_KINDS = range(420, 438)

# The last of them is no Objective-C: `flag_enum`, a mark on an enum, which the C++ headers on Linux
# have as well (bits/ios_base.h). It is all right everywhere but in our own source.
FLAG_ENUM_KIND = 437


# The number after the word "kind", because the name of the file follows it.
_UNKNOWN_KIND_RE = re.compile(r"\bkind (\d+)\b")


def unknown_kind_id(detail: str):
    """The number in libclang's message, or None."""
    found = _UNKNOWN_KIND_RE.search(detail)
    return int(found.group(1)) if found else None


def unknown_is_reviewed(detail: str, path: str) -> bool:
    if unknown_kind_id(detail) == FLAG_ENUM_KIND:
        # A place that is not known, or not in full, could be in our source.
        place = pathlib.Path(path)
        return place.is_absolute() and not place.resolve().is_relative_to((REPO / "src").resolve())

    if not any(path.startswith(r) for r in SDK_ROOTS):
        # Elsewhere nobody has looked at it.
        return False

    kind = unknown_kind_id(detail)
    if kind is not None and kind in OBJC_ATTRIBUTE_KINDS:
        return True

    for known, roots in REVIEWED_UNKNOWN_KINDS.items():
        if known in detail and any(path.startswith(r) for r in roots):
            return True
    return False


def use_toolchain_libclang() -> str:
    """The libclang of the compiler that builds the project, because the one from pip is older
    and cannot read this computer's headers: it gives half a tree without saying so. Outside
    macOS there is no xcrun, and pip's own library fits its bindings.
    """
    import clang.cindex as C
    cand = _run_quiet(["xcrun", "--find", "clang"])
    if cand:
        lib = pathlib.Path(cand).parent.parent / "lib" / "libclang.dylib"
        if lib.exists():
            try:
                C.Config.set_library_file(str(lib))
                return str(lib)
            except Exception:  # noqa: BLE001 - already initialised
                return f"{lib} (could not rebind; already initialised)"
    # On a Mac this means that the compiler's library could not be loaded, which is worth a
    # warning.
    if shutil.which("xcrun") is None:
        return "bundled (pip libclang) — no xcrun, so wheel-consistent"
    return "bundled (pip libclang) — VERSION SKEW LIKELY"


def _run_quiet(args: list[str]) -> str:
    """What a program prints, or '' if it is not there."""
    if shutil.which(args[0]) is None:
        return ""
    try:
        return subprocess.run(args, capture_output=True, text=True).stdout.strip()
    except OSError:
        return ""


def find_toolchain() -> tuple[str, str]:
    """The SDK and the compiler's own folder."""
    sdk = _run_quiet(["xcrun", "--show-sdk-path"])
    res = _run_quiet(["clang", "-print-resource-dir"])
    return sdk, res


def tu_args(entry: dict, sdk: str, res: str) -> list[str]:
    args, skip = [], False
    for a in shlex.split(entry["command"])[1:]:
        if skip:
            skip = False
            continue
        if a == "-o":
            skip = True
            continue
        if a == "-c" or a == entry["file"]:
            continue
        args.append(a)
    if sdk:
        args += ["-isysroot", sdk]
    if res:
        args += ["-resource-dir", res]
    return args


@functools.lru_cache(maxsize=8192)
def resolved_rel(name: str) -> str | None:
    """The path from the repository on, or None outside of src/. Kept, because it is asked for
    every node.
    """
    p = pathlib.Path(name).resolve()
    # On macOS /var is really /private/var.
    repo = REPO.resolve()
    root = str(repo / "src") + "/"
    if not str(p).startswith(root):
        return None
    return p.relative_to(repo).as_posix()


def clang_version_string() -> str:
    """The first line of `clang --version`."""
    try:
        out = subprocess.run(["clang", "--version"], capture_output=True,
                             text=True).stdout.splitlines()
        return out[0] if out else "?"
    except Exception:  # noqa: BLE001
        return "?"


def binding_version() -> str:
    """The version of the Python bindings."""
    try:
        from importlib import metadata
        return metadata.version("libclang")
    except Exception:  # noqa: BLE001
        pass
    try:
        import clang
        return getattr(clang, "__version__", "?")
    except Exception:  # noqa: BLE001
        return "?"


def clang_versions() -> tuple[str, str]:
    """Both versions, for the report, because the result depends on both."""
    import clang.cindex as C
    try:
        lib = C.conf.lib.clang_getClangVersion()
        lib = lib.decode() if isinstance(lib, bytes) else str(lib)
    except Exception:  # noqa: BLE001
        lib = "?"
    try:
        import clang
        binding = getattr(clang, "__version__", "?")
    except Exception:  # noqa: BLE001
        binding = "?"
    return lib, binding


@functools.lru_cache(maxsize=512)
def _file_lines(name: str) -> tuple[str, ...]:
    try:
        return tuple(pathlib.Path(name).read_text(errors="ignore", encoding="utf-8").splitlines())
    except OSError:
        return ()


def body_hash(cur) -> str:
    """The same checksum as the other tool's, from the line where clang says that the loop
    begins, so that both can use one table.
    """
    f = cur.extent.start.file
    if not f:
        return "?"
    lines = _file_lines(f.name)
    if not lines:
        return "?"
    return text_scanner.body_fingerprint(list(lines), cur.extent.start.line - 1)


def is_unordered(t) -> bool:
    try:
        s = t.get_canonical().spelling
    except Exception:
        return False
    return "unordered_map" in s or "unordered_set" in s


def function_kinds():
    import clang.cindex as C
    return (C.CursorKind.FUNCTION_DECL, C.CursorKind.CXX_METHOD,
            C.CursorKind.CONSTRUCTOR, C.CursorKind.DESTRUCTOR,
            C.CursorKind.FUNCTION_TEMPLATE, C.CursorKind.CONVERSION_FUNCTION)


def scan_tu(payload) -> list[tuple[str, int, str, str]]:
    entry, sdk, res = payload
    import clang.cindex as C
    use_toolchain_libclang()   # each worker process binds its own library

    try:
        tu = C.Index.create().parse(entry["file"], args=tu_args(entry, sdk, res))
    except Exception as exc:  # noqa: BLE001 - report, never silently drop a TU
        return [("!PARSE-FAILED", 0, entry["file"], str(exc)[:120])]

    # A file with errors gives only a part of its tree, and no exception.
    diags = [d for d in tu.diagnostics if d.severity >= 3]
    if diags:
        return [("!PARSE-FAILED", 0, entry["file"],
                 f"{len(diags)} error/fatal diagnostic(s): "
                 f"{diags[0].spelling}"[:160])]

    src_root = str(REPO / "src") + "/"
    sites: list[tuple[str, int, str, str]] = []
    FUNCS = function_kinds()
    TRAVERSAL_KINDS = (C.CursorKind.CXX_FOR_RANGE_STMT, C.CursorKind.FOR_STMT,
                       C.CursorKind.CALL_EXPR)

    def add(cur, kind, fn):  # noqa: ANN001
        f = cur.location.file
        if not f:
            return
        # The same header by two paths is one file.
        rel = resolved_rel(f.name)
        if rel:
            sites.append((rel, cur.location.line, kind, fn, body_hash(cur)))

    unknown_kinds: list = []

    def cursor_kind(c):
        """The kind of a node, or None if the bindings have no name for it. It is counted, and
        what lies below it is looked at all the same.
        """
        try:
            return c.kind
        except ValueError as exc:
            # Which one, where, and in which file.
            loc = c.location
            unknown_kinds.append({
                "detail": str(exc),
                "file": loc.file.name if loc.file else "?",
                "line": loc.line,
                "spelling": (c.spelling or "")[:60],
                "tu": entry["file"],
            })
            return None

    def visit(root, root_fn):
        """Goes down without recursion, because templates are nested too deeply for Python, and
        takes the name of the function along, because a loop cannot be asked for it.
        """
        stack = [(root, root_fn)]
        while stack:
            c, fn = stack.pop()
            kind = cursor_kind(c)
            if kind is not None:
                if kind in FUNCS and c.spelling:
                    fn = c.spelling
                classify_cursor(c, kind, fn)
            try:
                kids = list(c.get_children())
            except ValueError as exc:
                # What lies below cannot be seen, so this is an error.
                raise RuntimeError(
                    f"could not enumerate children at "
                    f"{c.location.file}:{c.location.line}: {exc}") from exc
            for k in kids:
                stack.append((k, fn))

    def classify_cursor(c, kind, fn):
        # Only three kinds can be a loop, and this is quick to ask.
        if kind not in TRAVERSAL_KINDS:
            return
        f = c.location.file
        if not f or resolved_rel(f.name) is None:
            return

        if kind == C.CursorKind.CXX_FOR_RANGE_STMT:
            if any(is_unordered(k.type) for k in c.get_children()):
                add(c, "range-for", fn)

        elif kind == C.CursorKind.FOR_STMT:
            # Only how the loop begins. A find() in its body is no loop over the table.
            kids = list(c.get_children())
            init_kids = kids[:-1] if len(kids) > 1 else []
            found = False
            for init in init_kids:
                for k in init.walk_preorder():
                    if (cursor_kind(k) == C.CursorKind.MEMBER_REF_EXPR
                            and k.spelling in ("begin", "cbegin")):
                        if any(is_unordered(kk.type) for kk in k.get_children()):
                            add(c, "iterator", fn)
                            found = True
                            break
                if found:
                    break

        elif kind == C.CursorKind.CALL_EXPR:
            name = c.spelling or ""
            if name in RANGE_ALGORITHMS:
                for k in c.walk_preorder():
                    if (cursor_kind(k) == C.CursorKind.MEMBER_REF_EXPR
                            and k.spelling in ("begin", "cbegin")):
                        if any(is_unordered(kk.type) for kk in k.get_children()):
                            add(c, f"algorithm:{name}", fn)
                            break
            elif name == "for_each":
                for k in c.get_children():
                    t = k.type.get_canonical().spelling if k.type else ""
                    if any(cls in t for cls in UNORDERED_FOR_EACH_CLASSES):
                        add(c, "for_each", fn)
                        break

    try:
        visit(tu.cursor, "?")
    except Exception as exc:  # noqa: BLE001
        # Half a list would look like a whole one.
        return [("!PARSE-FAILED", 0, entry["file"], f"walk failed: {exc}"[:120])]
    for u in unknown_kinds:
        sites.append(("!UNKNOWN-KIND", u["line"], u["file"],
                      f'{u["detail"]} | tu={pathlib.Path(u["tu"]).name}'))
    return sites


def ledger_sites() -> set[tuple[str, str]]:
    """The loops of the table, by file and checksum. By numbers of loops alone one could stand
    in for another.
    """
    out: set[tuple[str, str]] = set()
    if not AUDIT.exists():
        return out
    for raw in AUDIT.read_text(encoding="utf-8").splitlines():
        if not raw.strip() or raw.startswith("#"):
            continue
        cols = raw.split("\t")
        if len(cols) >= 3:
            out.add((cols[0], cols[2]))
    return out


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--check", action="store_true")
    ap.add_argument("--db", default=str(REPO / "build-rel" / "compile_commands.json"))
    ap.add_argument("--jobs", type=int, default=max(1, multiprocessing.cpu_count() - 2))
    ap.add_argument("--manifest",
                    help="write the translation-unit manifest as JSON")
    ap.add_argument("--require", action="store_true",
                    help="for the CI coverage lane: a missing dependency or "
                         "compile database is a FAILURE, not a skip. Without "
                         "this a green run can mean the check never executed.")
    args = ap.parse_args()

    try:
        import clang.cindex  # noqa: F401
    except ImportError:
        print("SKIPPED: libclang is not importable, so the type-aware inventory "
              "did not run.")
        print("  Coverage therefore rests on the TEXT scanner alone, which is "
              "known incomplete.")
        print("  Set up: python3 -m venv .venv-audit && .venv-audit/bin/pip "
              "install -r tools/requirements-audit.txt")
        if args.require:
            print("  --require was given: a skipped coverage check is a "
                  "FAILURE in the lane that claims to gate it.")
            return 1
        return 2 if args.check else 0

    db_path = pathlib.Path(args.db)
    if not db_path.exists():
        print(f"SKIPPED: no compile database at {db_path}.")
        print("  Configure with -DCMAKE_EXPORT_COMPILE_COMMANDS=ON.")
        if args.require:
            return 1
        return 2 if args.check else 0

    libpath = use_toolchain_libclang()
    db = json.loads(db_path.read_text(encoding="utf-8"))
    src_root = str(REPO / "src") + "/"
    entries = [e for e in db if e["file"].startswith(src_root)]
    sdk, res = find_toolchain()

    print(f"parsing {len(entries)} translation units with {args.jobs} jobs...",
          file=sys.stderr)
    with multiprocessing.Pool(args.jobs) as pool:
        results = pool.map(scan_tu, [(e, sdk, res) for e in entries])

    failed = [r for batch in results for r in batch if r[0] == "!PARSE-FAILED"]
    unknown = [r for batch in results for r in batch if r[0] == "!UNKNOWN-KIND"]
    sites = {(r[0], r[1], r[2], r[3], r[4])
             for batch in results for r in batch
             if not r[0].startswith("!")}

    ledger = ledger_sites()
    ast_ids = {(f, fp) for f, ln, k, fn, fp in sites}
    text_ids = {(f, fp) for f, fp in ledger}

    both = ast_ids & text_ids
    ast_only = ast_ids - text_ids
    text_only = text_ids - ast_ids

    lib = clang_version_string()
    binding = binding_version()

    # Those that somebody has looked at, see REVIEWED_UNKNOWN_KINDS.
    unknown_reviewed = [u for u in unknown if unknown_is_reviewed(u[3], str(u[2]))]
    unknown_unreviewed = [u for u in unknown if u not in unknown_reviewed]

    if not args.check:
        for f, ln, k, fn, fp in sorted(sites):
            print(f"{f}\t{ln}\t{k}\t{fn}\t{fp}")
        return 0

    print(f"type-aware inventory: {len(sites)} sites across {len(entries)} "
          f"translation units")
    print(f"  libclang: {lib}")
    print(f"  library:  {libpath}")
    print(f"  bindings: {binding}")
    print(f"  AST n text: {len(both)}   AST-only: {len(ast_only)}   "
          f"text-only: {len(text_only)}")

    if failed:
        # A file that could not be read has no loops to show, which must not look like none.
        print(f"  {len(failed)} translation unit(s) FAILED to parse or walk — "
              "their contents were NOT inventoried:")
        for _, _, f, why in failed[:8]:
            print(f"    {pathlib.Path(f).name}: {why}")
        return 1

    if unknown_reviewed:
        print(f"  {len(unknown_reviewed)} unnameable cursor(s) matched the "
              "REVIEWED allowlist (specific raw kind, specific SDK root). "
              "Sites are only ever reported from src/, so a construct inside a "
              "system header cannot hide one of our traversals.")

    if unknown_unreviewed:
        # What nobody has looked at could hide something.
        print(f"  {len(unknown_unreviewed)} cursor kind(s) NOT on the reviewed "
              "allowlist. The inventory cannot claim coverage:")
        for _, line, f, detail in unknown_unreviewed[:8]:
            print(f"    {f}:{line}  {detail}")
        print("    Either match the binding version to the library, or add the "
              "specific (raw kind, permitted path root) to "
              "REVIEWED_UNKNOWN_KINDS after looking at it.")
        return 1

    if ast_only:
        print(f"  {len(ast_only)} AST-only site(s) — clang found a traversal "
              "with no ledger row. Each needs its own row:")
        for f, fp in sorted(ast_only):
            line = next((ln for ff, ln, k, fn, pp in sites
                         if ff == f and pp == fp), 0)
            print(f"    {f}:{line}  fingerprint={fp}")
        return 1

    if args.manifest:
        # What was read: one build, for one system.
        manifest = {
            "libclang": lib,
            "library_path": libpath,
            "bindings": binding,
            "sdk": sdk,
            "resource_dir": res,
            "compile_db": str(db_path),
            "compile_db_sha1": hashlib.sha1(db_path.read_bytes()).hexdigest(),
            "translation_units_parsed": len(entries),
            "translation_units_failed": len(failed),
            "files_with_sites": sorted({f for f, _l, _k, _fn, _fp in sites}),
            "unknown_cursor_kinds_total": len(unknown),
            "unknown_cursor_kinds_reviewed": len(unknown_reviewed),
            "unknown_cursor_kinds_unreviewed": len(unknown_unreviewed),
            "per_tu": [{"file": e["file"], "status": "parsed"} for e in entries],
            "sites_ast": len(ast_ids),
            "sites_ledger": len(text_ids),
            "ast_only": sorted(ast_only),
            "text_only": sorted(text_only),
            "caveat": ("covers this build configuration only; code excluded by "
                       "these flags or this target is NOT inventoried"),
        }
        pathlib.Path(args.manifest).write_text(json.dumps(manifest, indent=1), encoding="utf-8")
        print(f"  manifest written to {args.manifest}")

    print("  every type-resolved site has its own ledger row")
    if text_only:
        # No fault: the other tool reports too much on purpose, and code of other systems is not
        # in this build.
        print(f"  note: {len(text_only)} ledger row(s) have no AST counterpart "
              "(conservative text candidates, custom traversal APIs, or code "
              "outside this compile configuration)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
