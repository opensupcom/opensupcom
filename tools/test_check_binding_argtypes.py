#!/usr/bin/env python3
"""tools/check_binding_argtypes.py on calls made here, without a game: what it has to find, and
what it must leave alone.
"""
import sys
import pathlib

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
import check_binding_argtypes as g


def site(name, raw, receiver="colon"):
    return (name, "faf", receiver, 1, 1, 0, "synthetic.lua:1", raw)


def main():
    fails = []

    # 1. Two arguments that have changed places.
    sites = {"Swap": [site("Swap", "('tag', 42)"),
                      site("Swap", "(42, 'tag')")]}
    cpp = {"Swap": [{"style": "global", "fn": "synthetic",
                     "reads": {"1": ["num"], "2": ["str"]}, "gettop": False}]}
    flags = g.compare(sites, cpp)
    if not any(f[0] == "TRANSPOSED" for f in flags):
        fails.append("TRANSPOSED detector did not fire on a transposed pair")

    # 2. Another kind than any call has.
    sites = {"SetControl": [site("SetControl", "('Right')")]}
    cpp = {"SetControl": [{"style": "method", "fn": "synthetic",
                           "reads": {"2": ["bool"]}, "gettop": False}]}
    flags = g.compare(sites, cpp)
    if not any(f[0].startswith("POSITION") for f in flags):
        fails.append("POSITION detector did not fire on a boolean-vs-string read")

    # 3. Several kinds are accepted: no fault.
    cpp = {"SetControl": [{"style": "method", "fn": "synthetic",
                           "reads": {"2": ["any"]}, "gettop": False}]}
    flags = g.compare(sites, cpp)
    if any(f[0].startswith("POSITION") for f in flags):
        fails.append("guarded (polymorphic) read was flagged")

    # A colour is read as a string, whichever reader takes it; a number there is flagged.
    reads = g.reads_of("{ const auto c = check_color_components(L, 3); }")
    if reads != g.reads_of("{ const auto c = check_color(L, 3); }") or reads != {3: ["str"]}:
        fails.append(f"a colour is not read as a string: {reads}")
    cpp = {"Line": [{"style": "global", "fn": "synthetic", "reads": reads, "gettop": False}]}
    for raw, wrong in (("(a, b, 'ffffff')", False), ("(a, b, 5)", True)):
        flags = g.compare({"Line": [site("Line", raw)]}, cpp)
        if any(f[0].startswith("POSITION") for f in flags) != wrong:
            fails.append(f"a colour given as {raw}: flagged {not wrong}")

    # 4. Arguments at the end that are not read: no fault here.
    sites = {"SetScale": [site("SetScale", "(1.05, 0.2, 1.05)"),
                          site("SetScale", "(2.0, 3.0, 4.0)")]}
    cpp = {"SetScale": [{"style": "method", "fn": "synthetic",
                         "reads": {"2": ["num"]}, "gettop": False}]}
    flags = g.compare(sites, cpp)
    if any(f[0].startswith(("POSITION", "TRANSPOSED")) for f in flags):
        fails.append("dropped-trailing-arg shape was flagged (not a type defect)")

    # 5. A function without a name is read as well, and only its own body.
    lambda_cpp = (
        '    state.register_function("LambdaNum", [](lua_State* L) -> int {\n'
        '        double t = luaL_checknumber(L, 1);\n'
        '        return 1;\n'
        '    });\n'
        '    // the next registration must not leak into the previous body\n'
        '    state.register_function("LambdaStub", [](lua_State* L) -> int {\n'
        '        lua_pushnil(L);\n'
        '        return 1;\n'
        '    });\n')
    parsed = {}
    for m in g.REG.finditer(lambda_cpp):
        name, fn = m.group(1), m.group(2)
        if not fn:
            depth = 1
            for j in range(m.end(), min(len(lambda_cpp), m.end() + 40000)):
                if lambda_cpp[j] == "{":
                    depth += 1
                elif lambda_cpp[j] == "}":
                    depth -= 1
                    if depth == 0:
                        body = lambda_cpp[m.end():j + 1]
                        break
        else:
            body = g.body_of(fn, lambda_cpp)
        parsed[name] = g.reads_of(body) if body else {}
    if parsed.get("LambdaNum") != {1: ["num"]}:
        fails.append(f"lambda reads not parsed: {parsed.get('LambdaNum')}")
    if "LambdaStub" not in parsed or parsed["LambdaStub"] != {}:
        fails.append(f"lambda stub leaked a body: {parsed.get('LambdaStub')}")

    if fails:
        print("FIXTURE FAILURES:")
        for f in fails:
            print("  -", f)
        return 1
    print("OK: all 6 sweep-3 detector fixtures hold")
    return 0


if __name__ == "__main__":
    sys.exit(main())
