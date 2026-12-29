#!/usr/bin/env python3
"""Finds searches through a program that may see only its beginning.

capstone's Cs.disasm() stops at the first byte that it cannot read, without an error.
So this sees only a part of a program and says nothing of the rest:

    for insn in Cs(CS_ARCH_X86, CS_MODE_32).disasm(text, text_va):
        ...

Whoever then says that something is "nowhere" in the program may be wrong.

A call of .disasm() is fine if it is one of these:

  BOUNDED     `count=<number>`: the caller says where it goes on
  FIRST-ONLY  a `for` that always ends in its first round
  RESUMING    `skipdata = True` was set, so capstone goes on behind such a byte
  WAIVED      a `# disasm-coverage: <why>` comment on the call or in the line above

    python3 tools/audit_disasm_coverage.py --check          # all of ours
    python3 tools/audit_disasm_coverage.py path/to/adhoc.py # a script of your own
"""
import argparse
import ast
import os
import sys

REPO = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
WAIVER = "disasm-coverage:"

BOUNDED, FIRST_ONLY, RESUMING, WAIVED, UNBOUNDED = (
    "BOUNDED", "FIRST-ONLY", "RESUMING", "WAIVED", "UNBOUNDED")


def _receiver(node):
    """The name before .disasm, or None."""
    parts = []
    cur = node
    while isinstance(cur, ast.Attribute):
        parts.append(cur.attr)
        cur = cur.value
    if isinstance(cur, ast.Name):
        parts.append(cur.id)
        return ".".join(reversed(parts))
    return None


class Scan(ast.NodeVisitor):
    """The Cs objects of a file, whether they have skipdata, and where they are used."""

    def __init__(self, src):
        self.lines = src.splitlines()
        self.skipdata = set()   # receiver names known to have skipdata = True
        self.cs_objects = set()  # receiver names bound to a Cs(...) result
        self.calls = []          # (node, receiver, in_for_with_break)
        self._for_stack = []

    # -- collecting --
    def visit_Assign(self, node):
        # md.skipdata = True
        for tgt in node.targets:
            if (isinstance(tgt, ast.Attribute) and tgt.attr == "skipdata"
                    and isinstance(node.value, ast.Constant)
                    and node.value.value is True):
                name = _receiver(tgt)
                if name:
                    # `md` of md.skipdata
                    self.skipdata.add(name.rsplit(".", 1)[0]
                                      if "." in name else name)
            # md = Cs(...)
            if (isinstance(tgt, (ast.Name, ast.Attribute))
                    and isinstance(node.value, ast.Call)):
                fn = node.value.func
                fname = fn.attr if isinstance(fn, ast.Attribute) else (
                    fn.id if isinstance(fn, ast.Name) else "")
                if fname == "Cs":
                    nm = tgt.id if isinstance(tgt, ast.Name) else _receiver(tgt)
                    if nm:
                        self.cs_objects.add(nm)
        self.generic_visit(node)

    def visit_For(self, node):
        self._for_stack.append(node)
        self.generic_visit(node)
        self._for_stack.pop()

    def visit_Call(self, node):
        fn = node.func
        if isinstance(fn, ast.Attribute) and fn.attr == "disasm":
            enclosing = None
            for f in self._for_stack:
                if f.iter is node:
                    enclosing = f
            self.calls.append((node, _receiver(fn), enclosing))
        self.generic_visit(node)

    # -- judging --
    def classify(self, node, receiver, enclosing_for):
        for kw in node.keywords:
            if kw.arg == "count" and isinstance(kw.value, ast.Constant) \
                    and isinstance(kw.value.value, int):
                return BOUNDED, "count=%d" % kw.value.value
        if enclosing_for is not None and _breaks_unconditionally(enclosing_for):
            return FIRST_ONLY, "loop body breaks unconditionally"
        base = receiver.rsplit(".", 1)[0] if receiver and "." in receiver \
            else receiver
        if receiver in self.skipdata or base in self.skipdata:
            return RESUMING, "skipdata = True"
        reason = self._waiver(node.lineno)
        if reason:
            return WAIVED, reason
        return UNBOUNDED, (
            "unbounded sweep: this generator ENDS at the first undecodable "
            "byte, so its coverage is a prefix nobody can state")

    def _waiver(self, lineno):
        for ln in (lineno - 1, lineno - 2):
            if 0 <= ln < len(self.lines) and WAIVER in self.lines[ln]:
                return self.lines[ln].split(WAIVER, 1)[1].strip()
        return None


def _breaks_unconditionally(for_node):
    """Does the loop always end in its first round? Only a `break` that is in no `if` counts."""
    return any(isinstance(st, ast.Break) for st in for_node.body)


def scan_file(path):
    with open(path, "r", encoding="utf-8") as fh:
        src = fh.read()
    if ".disasm(" not in src:
        return []
    try:
        tree = ast.parse(src, filename=path)
    except SyntaxError as exc:
        return [(path, 0, UNBOUNDED, "does not parse: %s" % exc)]
    scan = Scan(src)
    scan.visit(tree)
    out = []
    for node, receiver, enclosing in scan.calls:
        verdict, why = scan.classify(node, receiver, enclosing)
        out.append((path, node.lineno, verdict, why))
    return out


def python_files(roots):
    for root in roots:
        if os.path.isfile(root):
            yield root
            continue
        for dirpath, dirnames, filenames in os.walk(root):
            dirnames[:] = [d for d in dirnames
                           if d not in (".git", "third_party", "build",
                                        "build-rel", "__pycache__", "venv",
                                        ".analysis")]
            for name in filenames:
                if name.endswith(".py"):
                    yield os.path.join(dirpath, name)


def main(argv=None):
    ap = argparse.ArgumentParser(
        description=__doc__.split("\n")[0],
        formatter_class=argparse.RawDescriptionHelpFormatter, epilog=__doc__)
    ap.add_argument("paths", nargs="*",
                    help="files or directories (default: tools/ and tests/)")
    ap.add_argument("--check", action="store_true",
                    help="exit 1 on any unbounded sweep (the gate)")
    args = ap.parse_args(argv)
    roots = args.paths or [os.path.join(REPO, "tools"),
                           os.path.join(REPO, "tests")]

    rows = []
    for path in sorted(python_files(roots)):
        rows.extend(scan_file(path))

    bad = [r for r in rows if r[2] == UNBOUNDED]
    for path, lineno, verdict, why in rows:
        rel = os.path.relpath(path, REPO)
        print("%-10s %s:%d  %s" % (verdict, rel, lineno, why))
    print("-- %d capstone disasm call site(s), %d unbounded"
          % (len(rows), len(bad)))
    if bad:
        print()
        print("An unbounded Cs.disasm() sweep cannot support an absence claim.")
        print("Fix it one of four ways, cheapest first:")
        print("  md.skipdata = True                 resume past holes")
        print("  md.disasm(buf, va, count=1)        decode exactly one")
        print("  break at the top of the loop body  consume only the first")
        print("  # disasm-coverage: <why it does not need coverage>")
        print("See tools/pe_probe.py for the byte-first alternative, and")
        print("the head of this file for why.")
    if args.check and bad:
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
