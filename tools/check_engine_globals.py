#!/usr/bin/env python3
"""Global values, not functions, that the game's scripts read and expect from the engine, such
as __EngineStats. Reading a global that does not exist is an error there, so one that is
missing can stop a whole interface. All other tools of this kind only look at functions.
The names come from FAF's descriptions of its engine (tools/local_refs.py says where) and
are held against what our two Lua states have and what the scripts do with each:
  defined there           not ours
  read, never defined     the engine has to have it
  never mentioned         does not matter
    python3 tools/check_engine_globals.py --engine build-rel/opensupcom
A name that is not in those descriptions is not found. And one that is may still be in
retail, too.
"""
import argparse
import collections
import glob
import os
import re
import subprocess
import sys
import zipfile

import local_refs

REPO = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))

# Read and not there, on purpose, each with a reason. A global is only added when a script that
# we load reads it, because an empty one would promise something that is not there.
KNOWN_DEFERRED = {
    "serialize": "only read by lua/system/saveload.lua, which our engine never "
                 "loads (we load a curated /lua/system set and save/load is not "
                 "implemented). Provide it WITH a real serializer when save/load "
                 "lands, not before. Its other 'mentions' are the words "
                 "'can't serialize' in a WeaponPriorities.lua comment.",
    "io": "as os below: for the init file only. Read by shipped developer "
          "scripts alone, lua/tests/* and lua/web/unit_bps_to_xml.lua, which no "
          "game code loads.",
    "os": "retail opens io and os for the init file only (LuaState ctor "
          "0x00976220), so map and mod scripts must not have it. Three "
          "shipped developer scripts call os.date (DumpProperties.lua, "
          "DumpQAVChecklist.lua, ExtractMPBlueprints.lua) and no game code loads "
          "them. The other 'mentions' are the word in the Spanish and Polish "
          "string tables and sprite names such as 'back_brd_b-os'.",
}
STUBS = local_refs.full("faf_engine_docs/engine")
FA = os.environ.get("OSC_FA_PATH", "OSC_FA_PATH-is-not-set")
FAF = os.environ.get("OSC_FAF_PATH", "OSC_FAF_PATH-is-not-set")

# `Name = ...` at the beginning of a line, without a function.
_ASSIGN = re.compile(r"^([A-Za-z_]\w*)\s*=\s*(.+?)\s*$", re.M)


def declared_globals():
    out = {}
    for f in sorted(os.listdir(STUBS)):
        if not f.endswith(".lua"):
            continue
        for m in _ASSIGN.finditer(
                open(os.path.join(STUBS, f), encoding="utf-8",
                     errors="replace").read()):
            name, val = m.group(1), m.group(2)
            if val.startswith("function"):
                continue
            out.setdefault(name, (f, val[:40]))
    return out


def archives():
    return sorted(glob.glob(os.path.join(FA, "gamedata", "*.scd"))
                  + sum([glob.glob(os.path.join(FAF, "gamedata", e))
                         for e in ("*.nx2", "*.nmd", "*.faf")], []))


def corpus_usage(names):
    """{name: (how often defined, how often mentioned, the first place)}."""
    stats = {n: [0, 0, "-"] for n in names}
    pat = {n: (re.compile(r"^\s*%s\s*=" % re.escape(n), re.M),
               re.compile(r"(?<![\w.:])%s(?![\w])" % re.escape(n)))
           for n in names}
    for p in archives():
        try:
            z = zipfile.ZipFile(p)
        except (zipfile.BadZipFile, OSError):
            continue
        for e in z.namelist():
            if not e.lower().endswith(".lua"):
                continue
            try:
                d = z.read(e).decode("latin1")
            except (zipfile.BadZipFile, OSError, RuntimeError):
                continue
            for n in names:
                if pat[n][0].search(d):
                    stats[n][0] += 1
                c = len(pat[n][1].findall(d))
                if c:
                    stats[n][1] += c
                    if stats[n][2] == "-":
                        stats[n][2] = "%s:%s" % (os.path.basename(p), e)
    return stats


def ours(engine):
    have = collections.defaultdict(dict)
    out = subprocess.run([engine, "--dump-bindings"], capture_output=True,
                         text=True, timeout=300)
    if out.returncode != 0:
        sys.exit("--dump-bindings failed (exit %d)" % out.returncode)
    for line in out.stdout.splitlines():
        p = line.split("\t")
        # Four columns or more, because there may be further ones.
        if len(p) >= 4 and p[1] == "global":
            have[p[2]][p[0]] = p[3]
    return have


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--engine", required=True)
    args = ap.parse_args()

    # Without the names or without the scripts there would be nothing to find.
    if not os.path.isdir(STUBS):
        print("SKIP: no copy of FAF's engine stubs; "
              "tools/parse_faf_engine_api.py --from makes it")
        return 77
    if not archives():
        print("SKIP: no game archives under OSC_FA_PATH or OSC_FAF_PATH")
        return 77

    decl = declared_globals()
    use = corpus_usage(list(decl))
    have = ours(args.engine)

    gaps = []
    print("%-26s %-10s %-10s %-8s %-8s %s"
          % ("global", "sim", "user", "defined", "mentions", "declared in"))
    for n in sorted(decl):
        d, mentions, site = use[n]
        sim = have.get(n, {}).get("sim", "-")
        user = have.get(n, {}).get("user", "-")
        print("%-26s %-10s %-10s %-8d %-8d %s"
              % (n, sim, user, d, mentions, decl[n][0]))
        # Read, defined by nobody, and in neither state.
        if mentions and not d and sim == "-" and user == "-":
            gaps.append((n, mentions, site))

    deferred = [g for g in gaps if g[0] in KNOWN_DEFERRED]
    real = [g for g in gaps if g[0] not in KNOWN_DEFERRED]

    if deferred:
        print("\nknown-deferred (read but not provided, on purpose):")
        for n, c, _site in deferred:
            print("  %-22s %s" % (n, KNOWN_DEFERRED[n]))

    if not real:
        print("\nNo NEW engine global is read-but-unprovided. Bounded by what "
              "FAF's stubs declare, and `mentions` is a regex count that\n"
              "includes comments — treat it as a signal, not a census.")
        return 0
    print("\n%d engine global(s) the shipped Lua READS, nothing DEFINES, and we "
          "do not provide:" % len(real))
    for n, c, site in real:
        print("  %-22s %3d mentions, first at %s" % (n, c, site))
    print("\nEach raises 'access to nonexistent global variable' the moment the "
          "script that reads it loads — the __EngineStats failure exactly.")
    return 1


if __name__ == "__main__":
    sys.exit(main() or 0)
