#!/usr/bin/env python3
"""Do our functions read the kinds of values that the scripts give them? For each function that
we register, the kind that it reads at each place is held against every call in the scripts
of both games, as far as the argument is written out there: a text, a number, a table, true,
nil. It fails if
  TRANSPOSED  the kinds are the same in another order
  POSITION    we read a kind that no call has at that place
What it does not see: arguments that are variables, functions that no script calls (both are
counted, and the second go to .tmp/binding_argtypes_unchecked.tsv), and arguments at the end
that we do not read. Names are compared without their class, so a hit is a reason to look
and no proof.
Exit codes: 0 fine, 1 something found, 77 without the games.
"""
import csv
import os
import pathlib
import re
import sys
import zipfile

SRC = pathlib.Path(__file__).resolve().parent.parent
REF_SURFACE = SRC / "refs" / "lua_surface.tsv"
UNCHECKED = SRC / ".tmp" / "binding_argtypes_unchecked.tsv"
VANILLA_ARCHIVES = ("lua.scd", "units.scd", "projectiles.scd",
                    "effects.scd", "env.scd", "schook.scd")
FAF_ARCHIVES = ("lua.nx2", "units.nx2", "projectiles.nx2",
                "effects.nx2", "env.nx2", "schook.nx2")
LOOKAHEAD = 4000

REG = re.compile(r'register_function\(\s*"([^"]+)"\s*,\s*'
                 r'(?:([A-Za-z_][A-Za-z0-9_]*)|'
                 r'\[\s*\]\s*\(lua_State\*?\s*L\)\s*->\s*int\s*\{)')
METHOD_TABLE = re.compile(r'MethodEntry\s+\w+\s*\[\]\s*=\s*\{')
METHOD_ENTRY = re.compile(r'\{?\s*"([^"]+)"\s*,\s*([A-Za-z_][A-Za-z0-9_]*)\s*\}?,?')
TOFNS = {
    "lua_tostring": "str", "luaL_checkstring": "str", "luaL_optstring": "str",
    "lua_tonumber": "num", "luaL_checknumber": "num", "luaL_optnumber": "num",
    "lua_tointeger": "num", "luaL_checkinteger": "num", "luaL_optinteger": "num",
    "lua_toboolean": "bool", "luaL_checkboolean": "bool", "luaL_optboolean": "bool",
    "lua_touserdata": "userdata", "luaL_checkuserdata": "userdata",
    "lua_tothread": "thread",
}
TYPE_CHECK = re.compile(
    r"lua(L?_check|L?_opt|_to)[A-Za-z]+\(L\s*,\s*([^,)]+)\)")
TYPE_EQ = re.compile(r"lua_type\(L\s*,\s*([^,)]+)\)\s*==\s*(LUA_T[A-Za-z]+)")
CHECKTYPE = re.compile(
    r'luaL_checktype\(L\s*,\s*([^,]+),\s*LUA_T([A-Za-z]+)\)')
CTYPE = re.compile(r"check_([a-z_]+)\(L\s*,\s*([^,)]+)\)")
# What the readers of a colour take (string_bindings.cpp, check_color): a string. Every other
# name is the class of the object that is read.
CTYPE_OF = {"color": "str", "color_components": "str"}
FIELDS = re.compile(r"lua_(?:getfield|rawget)\(L\s*,\s*([^,)]+)")
ISFNS = re.compile(
    r"lua_(?:isstring|isnumber|isboolean|istable|isnil|isuserdata|isfunction|isthread)"
    r"\(L\s*,\s*([^,)]+)\)")
LIT_TYPES = [
    ("str", re.compile(r"^\s*(?:'[^']*'|\"[^\"]*\")")),
    ("bool", re.compile(r"^\s*(?:true|false)\b")),
    ("nil", re.compile(r"^\s*nil\b")),
    ("table", re.compile(r"^\s*\{")),
    ("num", re.compile(r"^\s*-?(\d+\.?\d*|\.\d+)([eE][+-]?\d+)?\b")),
]
ASSIGN = re.compile(r"(?:local\s+)?([A-Za-z0-9_.\[\]'\" ,]+?)\s*=\s*$")


# -- Reading --

def read_archives():
    """({game: {path: text}}, None), or (None, why not). A later archive replaces a file of an
    earlier one, as unpacking them one over the other did.
    """
    van_root = os.environ.get("OSC_FA_PATH")
    faf_root = os.environ.get("OSC_FAF_PATH")
    if not van_root or not faf_root:
        return None, ("OSC_FA_PATH/OSC_FAF_PATH unset: no installs, "
                      "sweep-3 ratchet SKIPPED (exit 77)")
    corpora = {}
    for label, root, names in (("van", van_root, VANILLA_ARCHIVES),
                               ("faf", faf_root, FAF_ARCHIVES)):
        files = corpora.setdefault(label, {})
        for arch in names:
            path = pathlib.Path(root) / "gamedata" / arch
            if not path.exists():
                return None, f"{path} missing; cannot read the corpus"
            with zipfile.ZipFile(path) as archive:
                for name in archive.namelist():
                    if name.lower().endswith(".lua"):
                        files[name] = archive.read(name).decode(errors="replace")
    return corpora, None


def split_args(text, start):
    depth = 0
    i = start
    args = []
    cur = []
    quote = None
    limit = min(len(text), start + LOOKAHEAD)
    while i < limit:
        c = text[i]
        if quote:
            if c == quote and text[i - 1] != "\\":
                quote = None
            cur.append(c)
        elif c in "\"'":
            quote = c
            cur.append(c)
        elif c in "([{":
            depth += 1
            if depth > 1:
                cur.append(c)
            i += 1
            continue
        elif c in ")]}":
            depth -= 1
            if depth == 0:
                if "".join(cur).strip():
                    args.append("".join(cur))
                return len(args), text[start:i + 1], i
            cur.append(c)
        elif c == "," and depth == 1:
            args.append("".join(cur))
            cur = []
        else:
            cur.append(c)
        i += 1
    return None, text[start:start + 120], -1


# Any call; the name is looked up afterwards. With one alternative per name in the pattern the
# same answer takes ten times as long.
CALL = re.compile(r"(?P<sep>[:.]?)\b(?P<name>[A-Za-z_][A-Za-z0-9_]*)\s*\(")


def scan(files, label, names):
    out = []
    for path, text in sorted(files.items()):
        text = text.replace("\r\n", "\n").replace("\r", "\n")
        lines = text.split("\n")
        offsets, pos = [], 0
        for ln in lines:
            offsets.append(pos)
            pos += len(ln) + 1
        for m in CALL.finditer(text):
            name = m.group("name")
            if name not in names:
                continue
            sep = m.group("sep")
            pre = text[max(0, m.start() - 40):m.start()]
            if re.search(r"function\s*$", pre):
                continue
            paren = text.index("(", m.end() - 1)
            argc, raw, _ = split_args(text, paren)
            lo, hi = 0, len(offsets) - 1
            while lo < hi:
                mid = (lo + hi + 1) // 2
                if offsets[mid] <= m.start():
                    lo = mid
                else:
                    hi = mid - 1
            lineno = lo + 1
            line = lines[lo]
            style = {":": "colon", ".": "dot"}.get(sep, "global")
            explicit = argc if argc is not None else -1
            total = explicit + 1 if (style == "colon" and explicit >= 0) else explicit
            out.append((name, label, style,
                        explicit if explicit >= 0 else "?",
                        total if total >= 0 else "?",
                        m.start() - offsets[lo],
                        f"{path}:{lineno}",
                        " ".join(raw.split())[:160]))
    return out


def stack_idx(expr):
    expr = expr.strip()
    if re.fullmatch(r"-?\d+", expr):
        return int(expr)
    return None


def body_of(fn, text):
    m = re.search(r"(?:static\s+)?int\s+" + re.escape(fn) + r"\s*\(lua_State\*?\s*L\)\s*\{", text)
    if not m:
        return None
    i = text.index("{", m.start())
    depth = 0
    for j in range(i, len(text)):
        if text[j] == "{":
            depth += 1
        elif text[j] == "}":
            depth -= 1
            if depth == 0:
                return text[i:j + 1]
    return None


def reads_of(body):
    guarded = set()
    for m in TYPE_EQ.finditer(body):
        idx = stack_idx(m.group(1))
        if idx:
            guarded.add(idx)
    reads = {}
    for m in TYPE_CHECK.finditer(body):
        name = m.group(0)[:m.group(0).index("(")].split("(")[0]
        t = TOFNS.get(name)
        idx = stack_idx(m.group(2))
        if idx and t:
            reads.setdefault(idx, set()).add("any" if idx in guarded else t)
    for m in ISFNS.finditer(body):
        idx = stack_idx(m.group(1))
        if idx:
            reads.setdefault(idx, set()).add("?any" if idx in guarded else "?any")
    for m in CHECKTYPE.finditer(body):
        idx = stack_idx(m.group(1))
        if idx:
            reads.setdefault(idx, set()).add("LUA_T" + m.group(2))
    for m in CTYPE.finditer(body):
        idx = stack_idx(m.group(2))
        if idx:
            reads.setdefault(idx, set()).add(
                "any" if idx in guarded else CTYPE_OF.get(m.group(1), m.group(1)))
    for m in FIELDS.finditer(body):
        idx = stack_idx(m.group(1))
        if idx:
            reads.setdefault(idx, set()).add("field")
    return {k: sorted(v) for k, v in reads.items()}


def extract_cpp():
    result = {}
    for path in sorted(list((SRC / "src" / "lua").rglob("*.cpp"))
                       + [SRC / "src" / "main.cpp"]):
        try:
            text = path.read_text(errors="replace", encoding="utf-8")
        except OSError:
            continue
        for tm in METHOD_TABLE.finditer(text):
            close = text.find("};", tm.end(), tm.end() + 8000)
            if close < 0:
                continue
            for em in METHOD_ENTRY.finditer(text[tm.end():close]):
                name, fn = em.group(1), em.group(2)
                if fn.startswith("lua_"):
                    continue
                body = body_of(fn, text)
                result.setdefault(name, []).append(
                    {"style": "method", "fn": fn,
                     "reads": reads_of(body) if body else {},
                     "gettop": bool(body and "lua_gettop" in body)})
        for m in REG.finditer(text):
            name, fn = m.group(1), m.group(2)
            if fn:
                body = body_of(fn, text)
            else:
                # A lambda: its first brace is part of the match already.
                body = None
                depth = 1
                for j in range(m.end(), min(len(text), m.end() + 40000)):
                    if text[j] == "{":
                        depth += 1
                    elif text[j] == "}":
                        depth -= 1
                        if depth == 0:
                            body = text[m.end():j + 1]
                            break
            result.setdefault(name, []).append(
                {"style": "global", "fn": fn or "(lambda)",
                 "reads": reads_of(body) if body else {},
                 "gettop": bool(body and "lua_gettop" in body)})
    return result


# -- Comparing --

def arg_types(raw_call):
    text = raw_call.strip()
    if text.startswith("("):
        text = text[1:]
    if text.endswith(")"):
        text = text[:-1]
    depth = 0
    args = []
    cur = []
    quote = None
    for i, c in enumerate(text):
        if quote:
            if c == quote and text[i - 1] != "\\":
                quote = None
            cur.append(c)
        elif c in "\"'":
            quote = c
            cur.append(c)
        elif c in "({[":
            depth += 1
            cur.append(c)
        elif c in ")}]":
            depth -= 1
            cur.append(c)
        elif c == "," and depth == 0:
            args.append("".join(cur))
            cur = []
        else:
            cur.append(c)
    if "".join(cur).strip():
        args.append("".join(cur))
    types = []
    for a in args:
        s = a.strip()
        if not s:
            continue
        t = "expr"
        for name, rx in LIT_TYPES:
            if rx.match(s):
                t = name
                break
        types.append(t)
    return types


def compare(sites, cpp):
    flags = []
    for name, impls in cpp.items():
        if name not in sites:
            continue
        seqs = {}
        for (n, _, _, _, _, _, _, raw) in sites[name]:
            t = tuple(arg_types(raw))
            seqs.setdefault(len(t), set()).add(t)
        for arity, st in seqs.items():
            seq_list = list(st)
            for i in range(len(seq_list)):
                for j in range(i + 1, len(seq_list)):
                    a, b = seq_list[i], seq_list[j]
                    if sorted(a) == sorted(b) and a != b \
                            and "expr" not in a and "expr" not in b:
                        flags.append(("TRANSPOSED", name, f"arity {arity}: "
                                      f"{a} vs {b}", []))
        for impl in impls:
            for idx, need in impl["reads"].items():
                idx = int(idx)
                if idx < 1:
                    continue
                lua_pos = idx - 1 if impl["style"] == "method" else idx
                if lua_pos < 1:
                    continue
                demanded = set()
                for t in need:
                    if t.startswith("?"):
                        demanded.add(t[1:])
                    elif t == "field":
                        demanded.add("table")
                    elif t.startswith("LUA_T"):
                        demanded.add(t[5:].lower())
                    else:
                        demanded.add(t)
                if "any" in demanded:
                    continue
                observed = {}
                n = 0
                for (_, _, _, _, _, _, site, raw) in sites[name]:
                    types = arg_types(raw)
                    if len(types) < lua_pos:
                        continue
                    n += 1
                    observed[types[lua_pos - 1]] = observed.get(
                        types[lua_pos - 1], 0) + 1
                if n == 0:
                    continue
                observed_clean = {t for t in observed if t != "expr"}
                if not observed_clean:
                    continue
                if not observed_clean & demanded:
                    flags.append((
                        "POSITION" + ("" if n >= 2 else "-1"),
                        name,
                        f"{impl['fn']}: stack {idx} read as {sorted(demanded)}, "
                        f"every observed Lua type at position {lua_pos} is "
                        f"{sorted(observed)} (n={n})",
                        [(site, raw) for (_, _, _, _, _, _, site, raw)
                         in sites[name]
                         if len(arg_types(raw)) >= lua_pos][:5]))
    return flags


def build_corpus(corpora, names):
    """{name: its calls}"""
    sites = {}
    for label, files in corpora.items():
        for row in scan(files, label, names):
            sites.setdefault(row[0], []).append(row)
    return sites


def coverage_report(sites, cpp, names):
    """How much was looked at: how many functions have a call, how many have none, and how many
    have a call with a variable in it, of which only a part can be checked.
    """
    checked = [n for n in cpp if n in sites]
    unchecked = [n for n in cpp if n not in sites]
    n_sites = sum(len(v) for v in sites.values())
    with_expr = [n for n in checked
                 if any("expr" in arg_types(raw)
                        for (_, _, _, _, _, _, _, raw) in sites[n])]
    expr_sites = [raw for n in checked
                  for (_, _, _, _, _, _, _, raw) in sites[n]
                  if "expr" in arg_types(raw)]
    all_checked_sites = [raw for n in checked
                         for (_, _, _, _, _, _, _, raw) in sites[n]]
    report = [f"coverage: {len(checked)} of {len(cpp)} registered names have "
              f"call sites (checked); {len(unchecked)} have none (unchecked, "
              f"listed in .tmp/binding_argtypes_unchecked.tsv)",
              f"of the {len(checked)} checked, {len(with_expr)} carry >=1 "
              f"expr-typed argument and are only partially covered",
              f"{len(expr_sites)} of {len(all_checked_sites)} call sites of "
              f"checked bindings have >=1 expr-typed argument"]
    try:
        UNCHECKED.parent.mkdir(exist_ok=True)
        UNCHECKED.write_text("".join(f"{n}\n" for n in sorted(unchecked)), encoding="utf-8")
    except OSError:
        report.append("could not write the unchecked list")
    for line in report:
        print(line)
    return len(checked), len(with_expr)


def main():
    corpora, reason = read_archives()
    if corpora is None:
        print(reason)
        return 77
    names = set()
    with open(REF_SURFACE, encoding="utf-8", errors="replace") as fh:
        for row in csv.DictReader(
                (l for l in fh if not l.startswith("#")), delimiter="\t"):
            if (row.get("lua_defines") or "").strip() != "-":
                continue
            called = 0
            for c in ("retail_global", "retail_method",
                      "faf_global", "faf_method"):
                try:
                    called += int((row.get(c) or "0").strip() or 0)
                except ValueError:
                    pass
            n = (row.get("name") or "").strip()
            if called and n and re.fullmatch(r"[A-Za-z_][A-Za-z0-9_]*", n):
                names.add(n)
    print(f"{len(names)} engine-owned surface names")
    cpp = extract_cpp()
    print(f"{len(cpp)} registered names parsed from src/lua + main.cpp")
    sites = build_corpus(corpora, names)
    print(f"{sum(len(v) for v in sites.values())} call sites in "
          f"{len(sites)} named bindings")
    checked, with_expr = coverage_report(sites, cpp, names)
    flags = compare(sites, cpp)
    if not flags:
        checked_sites = sum(len(sites[n]) for n in cpp if n in sites)
        expr_checked_sites = sum(
            1 for n in cpp if n in sites
            for (_, _, _, _, _, _, _, raw) in sites[n]
            if "expr" in arg_types(raw))
        print("OK: no transposed pair and no wrong-type-at-position across "
              f"{checked} checked names / {checked_sites} sites "
              f"(of which {with_expr} names and {expr_checked_sites} sites "
              f"carry expr args and are not fully covered)")
        return 0
    for kind, name, detail, evidence in flags:
        print(f"FAIL {kind} {name}: {detail}")
        for site, raw in evidence:
            print(f"    {site}: {raw}")
    print()
    print("VERIFY each flag against refs/retail_bindings.txt and the call "
          "site before acting: bare-name matching collides same-named "
          "globals/classes. If a flag is legitimate polymorphism, the binding "
          "must guard or accept the observed type.")
    return 1


if __name__ == "__main__":
    sys.exit(main())
