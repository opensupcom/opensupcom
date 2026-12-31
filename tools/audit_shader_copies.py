#!/usr/bin/env python3
"""Our shaders are written anew. They calculate what the game's calculate, but none is a copy of one.

    python3 tools/audit_shader_copies.py --fa-path <the game> [--faf-path <FAF's data>]

HLSL and GLSL have other words for the same things, so both are brought to one vocabulary first. Then the longest runs of
equal tokens are looked for, once with the names of variables as they are and once without. A few equal tokens in a row
say nothing (a loop over seven samples), so red begins above LONGEST. Without the game: exit code 77.
"""
import argparse
import os
import pathlib
import re
import sys
import zipfile

ROOT = pathlib.Path(__file__).resolve().parent.parent
LONGEST = {"with names": 24, "without names": 45}  # in tokens; the longest there are have 18 and 32

SAME = {"half": "float", "fixed": "float", "lerp": "mix", "frac": "fract", "rsqrt": "inversesqrt", "ddx": "dFdx",
        "ddy": "dFdy", "atan2": "atan"}
SAME |= {f"{t}{n}": f"vec{n}" for t in ("float", "half", "fixed") for n in (2, 3, 4)}
SAME |= {f"{t}{n}x{n}": f"mat{n}" for t in ("float", "half") for n in (2, 3, 4)}
SAME |= {n: "texture" for n in ("tex2D", "tex2Dlod", "tex2Dbias", "tex2Dproj", "texCUBE", "texCUBElod", "textureLod")}
WORDS = set("""vec2 vec3 vec4 float int uint bool mat2 mat3 mat4 texture mix fract pow dot cross normalize reflect max min
abs clamp saturate sin cos exp sqrt length return if else for while discard clip step smoothstep floor inversesqrt mul x y z w
r g b a xy xz yz zw xyz rgb xyzw rgba""".split())
GLSL = re.compile(r"#version|\bgl_Position\b")
COMMENT = re.compile(r"//[^\n]*|/\*.*?\*/", re.S)
TOKEN = re.compile(r"[A-Za-z_]\w*|(?:\d+\.?\d*|\.\d+)(?:[eE][-+]?\d+)?[fFhHuU]?|[^\s\w]")


def tokens(text, names):
    """The words of a shader in one vocabulary; without `names` every name of its own is an N."""
    out = []
    for t in TOKEN.findall(COMMENT.sub(" ", text)):
        t = SAME.get(t, t)
        if t[0].isdigit() or t[0] == "." and len(t) > 1:
            t = f"{float(t.rstrip('fFhHuU')):g}"
        elif not names and (t[0].isalpha() or t[0] == "_") and t not in WORDS:
            t = "N"
        out.append(t)
    return out


def index(theirs, names, shortest):
    found = {}
    for file, text in theirs:
        t = tokens(text, names)
        for i in range(len(t) - shortest + 1):
            found.setdefault(tuple(t[i:i + shortest]), file)
    return found


def runs(text, found, names, shortest):
    """(length, whose, the words) of each run of `shortest` equal tokens or more."""
    t, i = tokens(text, names), 0
    while i <= len(t) - shortest:
        whose, j = found.get(tuple(t[i:i + shortest])), i
        if whose is None:
            i += 1
            continue
        while j <= len(t) - shortest and tuple(t[j:j + shortest]) in found:
            j += 1
        i, j = j + shortest - 1, i
        yield i - j, whose, " ".join(t[j:i])


def copies(ours, theirs):
    """What is too long to be chance: (file, how, length, whose, the words)."""
    for how, longest in LONGEST.items():
        names = how == "with names"
        found = index(theirs, names, longest + 1)
        for file, text in ours:
            for length, whose, words in runs(text, found, names, longest + 1):
                yield file, how, length, whose, words


def shaders_of(folder, pattern):
    """The .fx files in the archives of a game."""
    for archive in sorted(pathlib.Path(folder, "gamedata").glob(pattern)):
        if not zipfile.is_zipfile(archive):
            continue
        with zipfile.ZipFile(archive) as z:
            for name in z.namelist():
                if name.lower().endswith((".fx", ".fxh")):
                    yield f"{archive.name}:{name}", z.read(name).decode("latin-1")


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("--fa-path", default=os.environ.get("OSC_FA_PATH", ""))
    p.add_argument("--faf-path", default=os.environ.get("OSC_FAF_PATH", ""))
    a = p.parse_args()
    theirs = [s for folder, pattern in ((a.fa_path, "*.scd"), (a.faf_path, "*.nx2")) if folder
              for s in shaders_of(folder, pattern)]
    if not theirs:
        print("SKIP: no shaders of the game found, set OSC_FA_PATH")
        return 77
    ours = [(f.relative_to(ROOT).as_posix(), text) for f in sorted((ROOT / "src").rglob("*"))
            if f.suffix in (".cpp", ".hpp", ".glsl", ".inc") and GLSL.search(text := f.read_text(encoding="utf-8"))]
    if not ours:
        sys.exit("FAIL: no shaders of ours found")
    # Would a copy be found? The middle of each of theirs, as if it were ours.
    for file, text in theirs:
        t = tokens(text, True)
        if len(t) > 400 and not list(copies([("control", text[len(text) // 3:len(text) * 2 // 3])], [(file, text)])):
            sys.exit(f"FAIL: a piece of {file} itself is not found, so this check says nothing")
    wrong = list(copies(ours, theirs))
    for file, how, length, whose, words in wrong:
        print(f"{file}: {length} tokens in a row as in {whose} ({how}): {words[:160]}")
    count = sum(len(tokens(text, True)) for _, text in ours)
    print(f"{'FAIL' if wrong else 'PASS'}: {len(wrong)} copied piece(s) in {len(ours)} files with {count} tokens, "
          f"against {len(theirs)} shader files of the game")
    return 1 if wrong else 0


if __name__ == "__main__":
    sys.exit(main())
