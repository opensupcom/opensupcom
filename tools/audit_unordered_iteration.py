#!/usr/bin/env python3
"""Every loop over a hash table in the source, held against
tests/data/unordered-iteration-audit.tsv, where a person has written down for each why its
order does not matter. In a network match an order that differs between two computers would
let them run apart.
This reads text and not C++, so it reports too much rather than too little, and it does not
find everything. It knows:
  for (x : name) for a name that is declared as an unordered container anywhere in src/, by an alias too
  loops with X.begin() and X.end()
  algorithms of the standard library with X.begin(), X.end()
  .for_each( on something that goes through a hash table
  for (i = a; i < b; ++i) that takes elements of such a container by an accessor
  a list that is made from one and not sorted right after
It does not see a container behind a function or a parameter of another name, containers of
our own, element types from a template, and whatever else needs the real types.
audit_unordered_iteration_ast.py asks clang. The four columns of the table are explained in
the table.
"""
from __future__ import annotations

import argparse
import hashlib
import pathlib
import re
import sys

REPO = pathlib.Path(__file__).resolve().parent.parent
AUDIT = REPO / "tests" / "data" / "unordered-iteration-audit.tsv"

# A declaration. It never goes past a `;` or a brace, or it would take the name of another
# variable.
DECL_RE = re.compile(
    r"std::unordered_(?:map|set)\s*<[^;{}]*?>\s*(\w+)\s*[;={,)]", re.S)
# An alias for one.
ALIAS_RE = re.compile(
    r"using\s+(\w+)\s*=\s*std::unordered_(?:map|set)\s*<|"
    r"typedef\s+std::unordered_(?:map|set)\s*<.*?>\s*(\w+)\s*;", re.S)

RANGE_FOR_RE = re.compile(
    r"\bfor\s*\(\s*[^;()]*?[:]\s*([\w.\->()]+)\s*\)", re.S)
ITER_FOR_RE = re.compile(
    r"\bfor\s*\(\s*[^;]*?=\s*([\w.\->]+)\.(?:begin|cbegin)\s*\(\s*\)\s*;", re.S)
ALGO_RE = re.compile(
    r"\b(?:std::)?(?:find_if|for_each|count_if|any_of|all_of|none_of|"
    r"accumulate|transform|copy_if)\s*\(\s*([\w.\->]+)\.(?:begin|cbegin)\s*\(",
    re.S)
FOR_EACH_RE = re.compile(r"([\w.\->()]+)\.for_each\s*\(")
COPY_RE = re.compile(
    r"std::(?:vector|deque|list)\s*<[^;{}()]*>\s*(\w+)\s*[({]\s*"
    r"([\w.\->]+(?:\(\s*\))?)\s*\.\s*c?begin\s*\(")

# A loop by index. Which container it is, only its body says.
INDEX_FOR_RE = re.compile(
    r"\bfor\s*\(\s*(?:std::)?(?:size_t|int|unsigned(?:\s+int)?|u32|u64|auto)\s+"
    r"(\w+)\s*=\s*[^;]*;\s*\1\s*(?:<|<=|!=)\s*[^;]*;"
    r"\s*(?:\+\+\1|\1\+\+|\1\s*\+=\s*1)\s*\)", re.S)
# A name for what an accessor returns.
BIND_RE = re.compile(
    r"\b(?:const\s+)?auto\s*&?\s*(\w+)\s*=\s*([\w.\->()]+)\s*;")

FUNC_RE = re.compile(
    r"^(?:static\s+)?[\w:<>,&*\s~]*?\b(~?\w+)\s*\([^;]*\)\s*(?:const\s*)?\{?\s*$")
# The beginning of a function whose parameters go on in the next line. With two words before the
# parenthesis, or a call would look the same.
FUNC_OPEN_RE = re.compile(
    r"^(?:static\s+)?[\w:<>,&*~]+\s+[\w:<>,&*~\s]*?\b(~?\w+)\s*\([^)]*$")

# Those whose for_each goes through a hash table. Any other is reported as a kind of its own.
UNORDERED_FOR_EACH_RECEIVERS = ("entity_registry", "entity_registry_", "registry",
                                "reg")


def enclosing_function(lines: list[str], idx: int) -> str:
    """The nearest line above that looks like the beginning of a function, also within a class."""
    for i in range(idx, max(-1, idx - 400), -1):
        raw = lines[i]
        if not raw.strip() or raw.lstrip()[0] in "#/":
            continue
        line = raw.strip()
        if line.startswith(("return", "if", "for", "while", "switch", "else",
                            "case", "}", "{", "//")):
            continue
        if line.endswith(";"):
            continue          # a declaration or a call, not a definition
        m = FUNC_RE.match(line) or FUNC_OPEN_RE.match(line)
        if m and m.group(1) not in ("if", "for", "while", "switch", "return"):
            return m.group(1)
    return "?"


def collect_unordered_names() -> set[str]:
    """Every name that is declared as an unordered container anywhere in src/, for all files
    together, because the loop can be in another file than the declaration. A name too many
    costs a row, one too few would hide a fault.
    """
    names: set[str] = set()
    aliases: set[str] = set()
    for path in (REPO / "src").rglob("*"):
        if path.suffix not in (".cpp", ".hpp") or not path.is_file():
            continue
        text = path.read_text(errors="ignore", encoding="utf-8")
        for m in DECL_RE.finditer(text):
            names.add(m.group(1))
        for m in ALIAS_RE.finditer(text):
            aliases.add(m.group(1) or m.group(2))
    # And those that were declared by an alias.
    if aliases:
        alias_decl = re.compile(
            r"\b(?:" + "|".join(re.escape(a) for a in aliases) + r")\s+(\w+)\s*[;={,)]")
        for path in (REPO / "src").rglob("*"):
            if path.suffix not in (".cpp", ".hpp") or not path.is_file():
                continue
            for m in alias_decl.finditer(path.read_text(errors="ignore", encoding="utf-8")):
                names.add(m.group(1))
    names.discard("")
    return names


def base_name(subject: str) -> str:
    """`this->cache_` / `obj.cache_` / `cache_()` -> `cache_`."""
    s = subject.split("->")[-1].split(".")[-1]
    return s.rstrip("()")


def body_lines(lines: list[str], start: int) -> list[str]:
    """The lines of the loop that begins at `start`."""
    depth = 0
    started = False
    chunk: list[str] = []
    for i in range(start, min(start + 400, len(lines))):
        line = lines[i]
        chunk.append(line)
        for c in line:
            if c in "{(":
                depth += 1
                started = True
            elif c in ")}":
                depth -= 1
        if started and depth <= 0:
            break
    return chunk


def body_fingerprint(lines: list[str], start: int) -> str:
    """A checksum of the whole loop and not of its first line, so that any change in it asks
    for a new look.
    """
    text = " ".join(" ".join(line.split()) for line in body_lines(lines, start))
    return hashlib.sha1(text.encode()).hexdigest()[:12]


def indexed_subject(lines: list[str], start: int, idx: str,
                    names: set[str]) -> str | None:
    """Which hash table a loop by index goes through, if any: when it takes elements of what an
    accessor returns, directly or by a name for it up to 400 lines above. A container that
    only has the same name does not count, because an index goes in order.
    """
    # It may end in () but must not begin with another call.
    subscript = re.compile(r"([\w.\->]+(?:\(\s*\))?)\s*\[\s*" + re.escape(idx) +
                           r"\s*\]")
    for m in subscript.finditer("\n".join(body_lines(lines, start))):
        subj = m.group(1)
        base = base_name(subj)
        if "(" in subj:
            if base in names:
                return base
            continue
        for j in range(start - 1, max(-1, start - 400), -1):
            b = BIND_RE.search(lines[j])
            if (b and b.group(1) == base and "(" in b.group(2)
                    and base_name(b.group(2)) in names):
                return base_name(b.group(2))
    return None


def copied_subject(lines: list[str], start: int, names: set[str]) -> str | None:
    """Which hash table a list is made from, if it is not sorted afterwards."""
    m = COPY_RE.search(" ".join(lines[start:start + 3]))
    if not m or m.start() >= len(lines[start]):
        return None
    subject = base_name(m.group(2))
    if subject not in names and not (m.group(2).endswith(")") and
                                     subject + "_" in names):
        return None
    after = " ".join(lines[start:start + 8])
    if re.search(r"\bsort\s*\(\s*" + m.group(1) + r"\s*\.\s*begin", after):
        return None
    return subject


def scan() -> tuple[list[tuple], int]:
    names = collect_unordered_names()
    sites: list[tuple] = []
    unsupported = 0

    for path in sorted((REPO / "src").rglob("*")):
        if path.suffix not in (".cpp", ".hpp") or not path.is_file():
            continue
        rel = path.relative_to(REPO).as_posix()
        lines = path.read_text(errors="ignore", encoding="utf-8").splitlines()

        for i, line in enumerate(lines):
            # Some lines together, because a loop can be spread over them.
            window = " ".join(lines[i:i + 3])
            kind = None

            m = FOR_EACH_RE.search(line)
            if m:
                recv = base_name(m.group(1))
                kind = ("for_each" if recv in UNORDERED_FOR_EACH_RECEIVERS
                        else f"for_each-other:{recv}")
            if kind is None:
                m = ITER_FOR_RE.search(window)
                if m and base_name(m.group(1)) in names and "for" in line:
                    kind = f"iterator:{base_name(m.group(1))}"
            if kind is None:
                m = ALGO_RE.search(window)
                if m and base_name(m.group(1)) in names:
                    # it has to begin here
                    if ALGO_RE.search(" ".join(lines[i:i + 3])) and (
                            "(" in line):
                        kind = f"algorithm:{base_name(m.group(1))}"
            if kind is None:
                m = RANGE_FOR_RE.search(window)
                if m and base_name(m.group(1)) in names:
                    # only where the `for` is
                    if "for" not in line:
                        continue
                    kind = f"range-for:{base_name(m.group(1))}"
            if kind is None:
                m = INDEX_FOR_RE.search(window)
                if m and "for" in line:
                    subject = indexed_subject(lines, i, m.group(1), names)
                    if subject:
                        kind = f"indexed:{subject}"
            if kind is None:
                subject = copied_subject(lines, i, names)
                if subject:
                    kind = f"copy:{subject}"

            if kind:
                sites.append((rel, i + 1, kind, enclosing_function(lines, i),
                              body_fingerprint(lines, i)))

    # The same loop is found from several lines; the first one counts.
    deduped: list[tuple] = []
    seen: set[tuple[str, str]] = set()
    for s in sorted(sites, key=lambda s: (s[0], s[1])):
        k = (s[0], s[4])
        if k in seen:
            continue
        seen.add(k)
        deduped.append(s)
    return deduped, unsupported


def load_audit() -> dict[tuple[str, str], list[str]]:
    """By file and checksum. Not by line, which changes all the time, and not by function,
    whose name is only guessed.
    """
    rows: dict[tuple[str, str, str], list[str]] = {}
    if not AUDIT.exists():
        return rows
    for raw in AUDIT.read_text(encoding="utf-8").splitlines():
        if not raw.strip() or raw.startswith("#"):
            continue
        cols = raw.split("\t")
        if len(cols) >= 7:
            rows[(cols[0], cols[2])] = cols[3:]
    return rows


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--check", action="store_true")
    args = ap.parse_args()

    sites, _ = scan()
    audit = load_audit()

    def key(s):
        return (s[0], s[4])

    unclassified = [s for s in sites if key(s) not in audit]

    if not args.check:
        print("file\tfunction\tfingerprint\torder_source\tdomain\teffect\t"
              "disposition\tnote")
        for s in sites:
            rel, line, kind, fn, fp = s
            cols = audit.get(key(s), ["?", "?", "?", "open", "UNCLASSIFIED"])
            print("\t".join([rel, fn, fp] + cols))
        print(f"\n# {len(sites)} detected, {len(unclassified)} unclassified",
              file=sys.stderr)
        return 0

    if unclassified:
        print("UNORDERED ITERATION AUDIT: sites with no classification.")
        print("Add a row to tests/data/unordered-iteration-audit.tsv giving this "
              "loop's order source, domain, effect and disposition.")
        for rel, line, kind, fn, fp in unclassified:
            print(f"  {rel}:{line}  {fn}()  [{kind}]  fingerprint={fp}")
        return 1

    # Rows that say AST-ONLY are of the other tool and cannot be found here.
    ast_only = {k for k, cols in audit.items()
                if cols and cols[-1].startswith("AST-ONLY")}
    stale = [k for k in audit
             if k not in {key(s) for s in sites} and k not in ast_only]
    if stale:
        print("UNORDERED ITERATION AUDIT: classified rows matching no site.")
        print("Either the loop was removed, or its BODY changed and the human "
              "proof must be re-made rather than inherited.")
        for rel, fp in stale:
            print(f"  {rel}  fingerprint={fp}")
        return 1

    # It says what it cannot see, because a plain "all well" would promise too much.
    print(f"unordered iteration audit: {len(sites)} DETECTED candidates, "
          f"{len(sites)} ledger-matched.")
    print("  Inventory coverage is INCOMPLETE by construction: this is a text "
          "scanner, not a translation-unit-aware one.")
    print("  Unseen shapes include accessor-returned containers, custom hash "
          "wrappers, and template-spelled element types.")
    print("  This gate covers the recognized subset only; "
          "audit_unordered_iteration_ast.py reads the rest with Clang.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
