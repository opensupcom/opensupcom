#!/usr/bin/env python3
"""No script of the games reads Defense.ThreatLevel, so the engine need not provide it. In
MohoEngine.dll the field exists (0x1010e300), but in the program whose tables the scripts
see it does not (exe 0x00514a90), so a script would read nil. If one ever asks for it, this
fails.
The names that scripts do read are SurfaceThreatLevel, AirThreatLevel, SubThreatLevel and
EconomyThreatLevel.
    python3 tools/check_threatlevel_absence.py [--self-test]
With OSC_FA_PATH and OSC_FAF_PATH; exit code 77 without either.
"""
import glob
import os
import re
import sys
import zipfile

_EXACT = re.compile(r"(?<![\w])ThreatLevel(?![\w])")

# Examples, to see that it finds the one and not the others.
_SELF_TEST_SAMPLES = [
    ("reads the key", "local t = u:GetBlueprint().Defense.ThreatLevel\n", 1),
    ("writes the key", "bp.Defense.ThreatLevel = 5\n", 1),
    ("family name only", "x = bp.Defense.SurfaceThreatLevel or 0\n", 0),
    ("plain comment", "-- ThreatLevel is seeded by retail's ctor\n", 1),
]


def scan_corpus(root):
    """(files, hits) of every .lua in every archive below root."""
    entries = 0
    hits = []
    for p in sorted(glob.glob(os.path.join(root, "gamedata", "*"))):
        if not p.lower().endswith((".scd", ".nx2", ".nmd", ".faf")):
            continue
        try:
            z = zipfile.ZipFile(p)
        except (zipfile.BadZipFile, OSError):
            continue
        for name in z.namelist():
            if not name.lower().endswith(".lua"):
                continue
            entries += 1
            try:
                data = z.read(name)
            except (zipfile.BadZipFile, RuntimeError, OSError):
                continue
            for i, line in enumerate(data.split(b"\n")):
                for m in _EXACT.finditer(line.decode("latin1", "replace")):
                    hits.append((name, i + 1,
                                 line.decode("latin1", "replace").strip()[:80]))
    return entries, hits


def main():
    if "--self-test" in sys.argv:
        for label, text, want in _SELF_TEST_SAMPLES:
            got = sum(1 for _ in _EXACT.finditer(text))
            if got != want:
                print("FAIL self-test: %r expected %d hits, got %d"
                      % (label, want, got))
                return 1
        print("PASS self-test: detector finds the exact key, ignores the "
              "family names (4 samples)")
        return 0

    fa = os.environ.get("OSC_FA_PATH", "")
    faf = os.environ.get("OSC_FAF_PATH", "")
    roots = [("vanilla", fa), ("faf", faf)]
    available = [label for label, r in roots if os.path.isdir(
        os.path.join(r, "gamedata"))]
    if not available:
        print("SKIP: no game corpus mounted (OSC_FA_PATH/OSC_FAF_PATH)")
        return 77

    failures = 0
    for label, root in roots:
        if not os.path.isdir(os.path.join(root, "gamedata")):
            print("SKIP %s: not mounted" % label)
            continue
        entries, hits = scan_corpus(root)
        print("%s: exact 'ThreatLevel' in %d of %d .lua entries, %d total "
              "matches" % (label, len(hits), entries, len(hits)))
        if hits:
            failures += 1
            for name, line, text in hits[:10]:
                print("  %s:%d  %s" % (name, line, text))
    if failures:
        print("FAIL: a shipped .lua reads/writes the exact `ThreatLevel` key, "
              "and the engine does not provide it.")
        return 1
    print("PASS: no shipped Lua touches the exact `ThreatLevel` key; the "
          "engine's threat surface stays the four family fields.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
