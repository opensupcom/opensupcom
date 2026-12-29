#!/usr/bin/env python3
"""Searches the scripts of the games, in their archives and byte by byte.

Half of vanilla's scripts are no valid UTF-8, because of a copyright sign in their head, and
some versions of grep pass over such files without a word. This passes over nothing, and it
always says how many files it has searched, so that "nowhere" means something.

    python3 tools/search_corpus.py TERM [--corpus vanilla|faf|both]
            [--archive units] [--lines] [--count]

    python3 tools/search_corpus.py AddBuildRestriction
    python3 tools/search_corpus.py OnAttachedToTransport --corpus vanilla

From OSC_FA_PATH and OSC_FAF_PATH. If one is missing it says so.
"""
import argparse
import os
import pathlib
import sys
import zipfile

VANILLA_ARCHIVES = ("lua.scd", "units.scd", "projectiles.scd",
                    "effects.scd", "env.scd", "schook.scd", "mods.scd",
                    "textures.scd", "mohodata.scd")
FAF_ARCHIVES = ("lua.nx2", "units.nx2", "projectiles.nx2",
                "effects.nx2", "env.nx2", "schook.nx2", "mods.nx2",
                "textures.nx2")


def scan_archive(archive_path, label, needle, want_lines, want_count):
    scanned = 0
    hits = 0
    hit_entries = 0
    with zipfile.ZipFile(archive_path) as z:
        for entry in sorted(z.namelist()):
            if not entry.endswith(".lua"):
                continue
            scanned += 1
            data = z.read(entry)
            n = data.count(needle)
            if n == 0:
                continue
            hit_entries += 1
            hits += n
            if want_count:
                continue
            if want_lines:
                for lineno, line in enumerate(
                        data.decode("utf-8", errors="replace").split("\n")):
                    if needle in line.encode("utf-8", errors="replace"):
                        print(f"{label}/{entry}:{lineno + 1}: {line.rstrip()[:160]}")
            else:
                print(f"{label}/{entry}: {n}")
    return scanned, hits, hit_entries


def main():
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("term", help="literal byte term to search for")
    ap.add_argument("--corpus", choices=("vanilla", "faf", "both"),
                    default="both")
    ap.add_argument("--archive", help="only archives whose name contains this "
                    "(e.g. 'units' or 'lua')")
    ap.add_argument("--lines", action="store_true",
                    help="print matching lines with file:line instead of per-file counts")
    ap.add_argument("--count", action="store_true",
                    help="print only the census line")
    args = ap.parse_args()

    needle = args.term.encode("utf-8")
    jobs = []
    if args.corpus in ("vanilla", "both"):
        root = os.environ.get("OSC_FA_PATH")
        if root:
            jobs.append(("van", pathlib.Path(root), VANILLA_ARCHIVES))
        else:
            print("vanilla side SKIPPED: OSC_FA_PATH unset")
    if args.corpus in ("faf", "both"):
        root = os.environ.get("OSC_FAF_PATH")
        if root:
            jobs.append(("faf", pathlib.Path(root), FAF_ARCHIVES))
        else:
            print("faf side SKIPPED: OSC_FAF_PATH unset")

    total_scanned = 0
    total_hits = 0
    total_entries = 0
    for label, root, archives in jobs:
        for arch in archives:
            if args.archive and args.archive not in arch:
                continue
            p = root / "gamedata" / arch
            if not p.exists():
                continue
            scanned, hits, entries = scan_archive(
                p, label, needle, args.lines, args.count)
            total_scanned += scanned
            total_hits += hits
            total_entries += entries
    print(f"CENSUS: {needle.decode('utf-8', errors='replace')!r} in "
          f"{total_entries} of {total_scanned} .lua entries, "
          f"{total_hits} total matches")
    return 0


if __name__ == "__main__":
    sys.exit(main())
