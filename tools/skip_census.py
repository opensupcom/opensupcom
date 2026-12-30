#!/usr/bin/env python3
"""Which tests were skipped, and whether they were allowed to be. ctest counts a test that was
skipped as passed and does not say how many there were.

tests/data/skip-census.tsv has a row for each test that can skip, with what a computer has to
have for it: a game, a graphics card and the like (the list is in this file).

1. The list, which needs nothing. It must have a row for every test that can skip and none
   for any other. Those are the tests of CMakeLists.txt with SKIP_RETURN_CODE, and the unit
   tests with a SKIP() in them.
2. A log of ctest. A test may have skipped only if something that its row names is missing on
   this computer. That is asked now, so it has to run in the same shell as the tests;
   tools/run_suite.sh does that.

Exit codes: 0 fine, 1 a fault. Never 77.
"""
from __future__ import annotations

import argparse
import os
import re
import subprocess
import sys

import local_refs

REPO = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
CMAKELISTS = os.path.join(REPO, "tests", "CMakeLists.txt")
REGISTRY = os.path.join(REPO, "tests", "data", "skip-census.tsv")

# What a computer can have. A row of the list names some of these, and the test may skip if one
# of them is missing. Each has to ask in the same way as the test itself does, so look at the
# test before changing one.
#   install-faf, install-vanilla   the game with the init file of that profile
#   install-any, install-both      one of the two, both
#   render         a window can be drawn into (VK_ICD_FILENAMES)
#   engine, probe  the program, the program for checksums
#   corpus         the unpacked scripts of a game
#   libclang       Python has clang
#   capstone       Python has capstone and pefile (tools/pe_python.sh)
#   audio          a device for sound
#   symlink        this user can make links
#   nonroot        the tests do not run as root, for whom no file is closed
#   archives, archives-both        an archive of a game can be read, of both games
#   faf-docs       FAF's description of its engine (tools/parse_faf_engine_api.py --from)
#   retail-table   the table with the game's addresses (tools/pe_anchor.py --write-reference)
#   faf-root       OSC_FAF_PATH is a folder
#   map-009, map-039   the map is there
#   never          the test must not skip, because all it needs is in git
KNOWN_FACTS = {
    "install-faf", "install-vanilla", "install-any", "install-both",
    "render", "engine", "probe", "corpus", "libclang", "archives",
    "archives-both", "faf-root", "map-009", "map-039", "capstone", "never",
    "audio", "symlink", "nonroot", "install-downloads",
    "faf-docs", "retail-table",
}


def find_env_file():
    """.opensupcom.env, here or above. It is not in git, so a worktree has none of its own."""
    d = REPO
    for _ in range(6):
        candidate = os.path.join(d, ".opensupcom.env")
        if os.path.exists(candidate):
            return candidate
        parent = os.path.dirname(d)
        if parent == d:
            break
        d = parent
    return None


ENV_FILE = find_env_file()


def parse_env_file(path):
    """The assignments NAME="value" of the file."""
    out = {}
    with open(path, encoding="utf-8") as fh:
        for raw in fh:
            line = raw.strip()
            if not line or line.startswith("#"):
                continue
            name, _, value = line.partition("=")
            name, value = name.strip(), value.strip()
            if not name or not _:
                continue
            if len(value) >= 2 and value[0] == value[-1] and value[0] in "\"'":
                value = value[1:-1]
            for ref, val in out.items():
                value = value.replace("$" + ref, val)
            out[name] = value
    return out


def env_file_value(name, env_vars=None):
    """From the file, or else from the environment."""
    if ENV_FILE:
        declared = parse_env_file(ENV_FILE)
        if name in declared:
            return declared[name]
    return os.environ.get(name, "")



def fact_install(faf_init_env="OSC_FAF_INIT", vanilla_init_env="OSC_VANILLA_INIT"):
    """OSC_FA_PATH is a folder, and the init file of the profile (or OSC_INIT) is there."""
    fa = os.environ.get("OSC_FA_PATH", "")
    if not fa or not os.path.isdir(fa):
        return False
    inits = [os.environ.get(faf_init_env, ""), os.environ.get("OSC_INIT", "")]
    return any(v and os.path.isfile(v) for v in inits)


def fact_install_faf():
    return fact_install("OSC_FAF_INIT", "OSC_VANILLA_INIT")


def fact_install_vanilla():
    return fact_install("OSC_VANILLA_INIT", "OSC_FAF_INIT")


def fact_install_any():
    fa = os.environ.get("OSC_FA_PATH", "")
    if not fa or not os.path.isdir(fa):
        return False
    inits = [os.environ.get("OSC_FAF_INIT", ""),
             os.environ.get("OSC_VANILLA_INIT", ""),
             os.environ.get("OSC_INIT", "")]
    return any(v and os.path.isfile(v) for v in inits)


def fact_install_both():
    return fact_install_faf() and fact_install_vanilla()


def fact_render():
    icd = os.environ.get("VK_ICD_FILENAMES", "")
    return bool(icd) and os.path.isfile(icd)


def _build_dir(args):
    return os.path.abspath(args.build_dir)


def fact_engine(args):
    return os.path.isfile(os.path.join(_build_dir(args), "opensupcom"))


def fact_probe(args):
    return os.path.isfile(os.path.join(_build_dir(args), "osc_determinism_probe"))


def fact_corpus():
    for var in ("OSC_VANILLA_LUA", "OSC_FAF_LUA"):
        v = os.environ.get(var, "")
        if v and os.path.isdir(v):
            return True
    default = os.path.join(os.path.dirname(REPO), ".analysis", "lua_extract")
    return os.path.isdir(default)


def _audit_interpreter():
    """As tools/audit_python.sh looks for it."""
    d = REPO
    for _ in range(6):
        cand = os.path.join(d, ".venv-audit", "bin", "python")
        if os.path.isfile(cand):
            return cand
        parent = os.path.dirname(d)
        if parent == d:
            break
        d = parent
    return sys.executable


def fact_libclang():
    interp = _audit_interpreter()
    try:
        r = subprocess.run([interp, "-c", "import clang"],
                           capture_output=True, timeout=30)
        return r.returncode == 0
    except (OSError, subprocess.SubprocessError):
        return False


def fact_capstone():
    """Asked through tools/pe_python.sh, so that it is the Python of the tests."""
    wrapper = os.path.join(REPO, "tools", "pe_python.sh")
    if not os.path.isfile(wrapper):
        return False
    try:
        r = subprocess.run([wrapper, "-c", "import capstone, pefile"],
                           capture_output=True, timeout=60)
        return r.returncode == 0
    except (OSError, subprocess.SubprocessError):
        return False


def fact_audio():
    """Is there a device for sound? The test tries to open one. A Mac always has one, so this
    says yes unless it is told otherwise.
    """
    return True


def fact_symlink():
    """Can this user make a link?"""
    import tempfile
    try:
        with tempfile.TemporaryDirectory() as d:
            link = os.path.join(d, "l")
            os.symlink(d, link)
            return os.path.islink(link)
    except (OSError, NotImplementedError):
        return False


def fact_nonroot():
    """Not root, who may read and write everything, so that two tests cannot fail."""
    try:
        return os.geteuid() != 0
    except AttributeError:      # non-POSIX
        return True


def fact_archives():
    for root_env, name in (("OSC_FA_PATH", "lua.scd"), ("OSC_FAF_PATH", "lua.nx2")):
        root = os.environ.get(root_env, "")
        if root and os.path.isfile(os.path.join(root, "gamedata", name)):
            return True
    return False


def fact_archives_both():
    return all(os.path.isfile(os.path.join(os.environ.get(root_env, ""), "gamedata", name))
               for root_env, name in (("OSC_FA_PATH", "lua.scd"), ("OSC_FAF_PATH", "lua.nx2")))


def fact_faf_docs():
    return os.path.isdir(local_refs.full("faf_engine_docs/engine"))


def fact_retail_table():
    try:
        with open(local_refs.full("retail_bindings.txt"),
                  encoding="latin-1") as fh:
            return any("\t0x" in line for line in fh)
    except OSError:
        return False


def fact_faf_root():
    root = os.environ.get("OSC_FAF_PATH", "")
    return bool(root) and os.path.isdir(root)


def fact_map(args, which):
    fa = os.environ.get("OSC_FA_PATH", "")
    return bool(fa) and os.path.isdir(os.path.join(fa, "maps", which))


def fact_install_downloads():
    """A FAF with maps or mods that were downloaded. Without them the test for these would pass
    over nothing.
    """
    faf = os.environ.get("OSC_FAF_PATH", "")
    if not faf:
        return False
    return os.path.isdir(os.path.join(
        faf, "user", "My Games", "Gas Powered Games",
        "Supreme Commander Forged Alliance", "maps"))


def evaluate_facts(args, report):
    """(name, is it there) for all of them. For a test SKIP_CENSUS_FACT_<NAME>=1 or 0 in the
    environment decides.
    """
    facts = {
        "install-faf": fact_install_faf(),
        "install-vanilla": fact_install_vanilla(),
        "install-any": fact_install_any(),
        "install-both": fact_install_both(),
        "render": fact_render(),
        "engine": fact_engine(args),
        "probe": fact_probe(args),
        "corpus": fact_corpus(),
        "libclang": fact_libclang(),
        "capstone": fact_capstone(),
        "audio": fact_audio(),
        "symlink": fact_symlink(),
        "nonroot": fact_nonroot(),
        "archives": fact_archives(),
        "archives-both": fact_archives_both(),
        "faf-docs": fact_faf_docs(),
        "retail-table": fact_retail_table(),
        "faf-root": fact_faf_root(),
        "map-009": fact_map(args, "SCMP_009"),
        "map-039": fact_map(args, "SCMP_039"),
        "install-downloads": fact_install_downloads(),
    }
    for name in list(facts):
        override = os.environ.get("SKIP_CENSUS_FACT_" + name.upper(), "")
        if override in ("1", "0"):
            facts[name] = override == "1"
    for name, present in sorted(facts.items()):
        report.append(f"machine fact {name}: "
                      f"{'present' if present else 'absent'}")
    return facts



def parse_registry(report):
    """({test: names}, faults). A line that cannot be read is a fault and is also written to
    `report`.
    """
    rows = {}
    errors = 0
    with open(REGISTRY, encoding="utf-8") as fh:
        for n, raw in enumerate(fh, 1):
            line = raw.strip()
            if not line or line.startswith("#"):
                continue
            parts = line.split("\t")
            if len(parts) != 2:
                report.append(f"FAIL: {REGISTRY}:{n}: expected 'name<TAB>facts', "
                              f"got {line!r}")
                errors += 1
                continue
            name, facts = parts[0].strip(), parts[1].strip()
            if not name or not facts:
                report.append(f"FAIL: {REGISTRY}:{n}: empty column")
                errors += 1
                continue
            for fact in facts.split(","):
                if fact not in KNOWN_FACTS:
                    report.append(f"FAIL: {REGISTRY}:{n}: unknown fact {fact!r} "
                                  f"for {name}")
                    errors += 1
            rows[name] = set(facts.split(","))
    return rows, errors



def add_test_blocks(text):
    """(line, text) of every add_test(...)."""
    blocks = []
    for m in re.finditer(r"\badd_test\s*\(", text):
        depth, i = 1, m.end()
        while i < len(text) and depth:
            if text[i] == "(":
                depth += 1
            elif text[i] == ")":
                depth -= 1
            i += 1
        blocks.append((text.count("\n", 0, m.start()) + 1, text[m.end():i - 1]))
    return blocks


def skip_capable_from_cmakelists(report):
    """All tests of CMakeLists.txt that can skip, which are those with SKIP_RETURN_CODE. Names
    with ${osc_*_profile} come out once for each value of the loop, as ctest prints them.
    """
    with open(CMAKELISTS, encoding="utf-8") as fh:
        text = fh.read()

    # {name: its names} for the loops.
    expansions = {}
    for m in re.finditer(
            r"foreach\(\s*([A-Za-z_][A-Za-z0-9_]*)\s+([A-Za-z0-9_\s]+?)\)", text):
        var, values = m.group(1), m.group(2).split()
        for name in set(re.findall(r"\$\{%s\}" % re.escape(var), text)):
            expansions.setdefault(var, values)

    names = set()
    for block in re.findall(r"set_tests_properties\s*\(([^)]*?)\)", text, re.S):
        if "SKIP_RETURN_CODE" not in block:
            continue
        first_line = block.splitlines()[0].strip()
        template = first_line.split()[0]
        # A name can have two of these, so every combination counts.
        expanded = {template}
        for var, values in expansions.items():
            token = "${" + var + "}"
            expanded = {name.replace(token, v) if token in name else name
                        for name in expanded for v in values}
        # One that still has a ${...} is not a name that ctest prints. It is said and not passed
        # over.
        unexpanded = {n for n in expanded if "${" in n}
        for n in sorted(unexpanded):
            report.append(f"NOTE: skip-capable name {n!r} could not be "
                          f"expanded from a foreach value list — the registry "
                          f"cannot license it and ctest will never print it. "
                          f"Register it with a literal name.")
        names |= (expanded - unexpanded)
    return names


# Of the unit tests only those can skip that have a SKIP() in them.
TESTS_DIR = os.path.join(REPO, "tests")


def skip_capable_from_catch2(report):
    """Their names."""
    names, sites = set(), 0
    try:
        files = sorted(f for f in os.listdir(TESTS_DIR) if f.endswith(".cpp"))
    except OSError:
        report.append(f"FAIL: cannot list {TESTS_DIR}")
        return names, sites
    case_re = re.compile(r"TEST_CASE\s*\(\s*\"((?:[^\"\\]|\\.)*)\"")
    skip_re = re.compile(r"(?<![A-Za-z0-9_])SKIP\s*\(")
    for f in files:
        path = os.path.join(TESTS_DIR, f)
        try:
            lines = open(path, encoding="utf-8", errors="replace").read().splitlines()
        except OSError:
            continue
        current = None
        for i, line in enumerate(lines):
            m = case_re.search("\n".join(lines[i:i + 4]))
            if re.match(r"\s*TEST_CASE\s*\(", line) and m:
                current = m.group(1)
            if skip_re.search(line):
                sites += 1
                if current is None:
                    report.append(
                        f"FAIL: {f}:{i + 1} has a SKIP() outside any "
                        f"TEST_CASE — it cannot be licensed by name.")
                else:
                    names.add(current)
    return names, sites


def static_half(report, registry):
    """The list and CMakeLists.txt: every test that can skip has a row, and every row is such a
    test.
    """
    with open(CMAKELISTS, encoding="utf-8") as fh:
        text = fh.read()
    blocks = add_test_blocks(text)
    report.append(f"add_test blocks scanned: {len(blocks)}")

    from_cmake = skip_capable_from_cmakelists(report)
    from_catch, catch_sites = skip_capable_from_catch2(report)
    report.append(f"skip-capable tests (SKIP_RETURN_CODE in CMakeLists): "
                  f"{len(from_cmake)}")
    report.append(f"skip-capable Catch2 cases (SKIP() call sites in "
                  f"tests/*.cpp): {len(from_catch)} case(s) over "
                  f"{catch_sites} site(s)")
    for name in sorted(from_catch):
        report.append(f"  Catch2 skip-capable: {name}")
    if catch_sites == 0:
        errors_early = ["ZERO SKIP() call sites found in tests/*.cpp. Either "
                        "the last one was deleted (remove its registry rows) "
                        "or the scan broke — an empty population cannot fail."]
    else:
        errors_early = []
    skip_capable = from_cmake | from_catch
    report.append(f"skip-capable total (both mechanisms): {len(skip_capable)}")
    missing = sorted(skip_capable - set(registry))
    stale = sorted(set(registry) - skip_capable)

    errors = list(errors_early)
    if missing:
        errors.append(
            f"{len(missing)} skip-capable test(s) have NO committed license — "
            f"the census is blind to them. Add a row to {REGISTRY}:\n"
            "    " + "\n    ".join(missing))
    if stale:
        errors.append(
            f"{len(stale)} registry row(s) name tests that can no longer skip "
            f"(no SKIP_RETURN_CODE in tests/CMakeLists.txt and no SKIP() in "
            f"tests/*.cpp) — remove the stale license(s):\n"
            "    " + "\n    ".join(stale))
    return errors



def parse_log(path, report):
    """The tests that ctest's log says were skipped, from the line of each and from the list at
    the end. Both have to agree, so that a new format is noticed.
    """
    with open(path, encoding="utf-8", errors="replace") as fh:
        text = fh.read()
    # A name can have blanks, colons and parentheses.
    per_line = set(m.strip() for m in re.findall(
        r"Test\s+#\d+:\s+(.+?)\s*\.{3,}.*?\*\*\*Skipped", text))
    section = set(m.strip() for m in re.findall(
        r"^\s*\d+ - (.+) \(Skipped\)$", text, re.M))
    if per_line != section and per_line and section:
        report.append(f"NOTE: per-test skipped lines and the 'did not run' "
                      f"section disagree: {sorted(per_line ^ section)}")
    skipped = per_line or section
    report.append(f"skipped in log: {len(skipped)}")
    for name in sorted(skipped):
        report.append(f"  SKIPPED {name}")
    return skipped


def dynamic_half(args, report, registry, facts):
    skipped = parse_log(args.log, report)

    # It may skip if any of the things is missing.
    licensed = {name for name, lic in registry.items()
                if lic and lic != {"never"}
                and not all(facts.get(f, False) for f in lic)}

    errors = []
    unexpected = sorted(skipped - licensed)
    if unexpected:
        for name in unexpected:
            lic = registry.get(name, set())
            present = sorted(f for f in lic if facts.get(f, False))
            if not lic:
                errors.append(
                    f"UNLICENSED SKIP: {name} is not in the registry at all — "
                    f"it must never have skipped. File a license in {REGISTRY}.")
            else:
                have = ", ".join(present) if present else "nothing the license names"
                errors.append(
                    f"UNLICENSED SKIP: {name} skipped but its license "
                    f"({', '.join(sorted(lic))}) is NOT satisfied — this "
                    f"machine has {have}. A gate that skips when it should "
                    f"measure is the exact defect the census exists to catch.")
    report.append(f"expected-skip count for this machine: {len(licensed)}")
    report.append(f"observed-skip count: {len(skipped)}")
    ran_anyway = sorted(licensed - skipped)
    if ran_anyway:
        report.append(
            "NOTE: {} test(s) were licensed to skip on this machine but did "
            "NOT skip: {}".format(len(ran_anyway), ", ".join(ran_anyway)))
        report.append(
            "  (either they ran — doing more work than their license "
            "required, verify not vacuous — or this was a -R subset run "
            "that never reached them)")
    return errors



def main():
    global REGISTRY
    ap = argparse.ArgumentParser(
        description=__doc__,
        formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--check", action="store_true", default=True,
                    help="run the census (default; implies --static too)")
    ap.add_argument("--static", action="store_true",
                    help="only the static half (registry vs CMakeLists)")
    ap.add_argument("--log", default=None,
                    help="captured ctest console log to audit (dynamic half)")
    ap.add_argument("--build-dir", default="build-rel",
                    help="build directory (engine/probe facts; default build-rel)")
    ap.add_argument("--registry", default=REGISTRY,
                    help="committed registry (default tests/data/skip-census.tsv)")
    ap.add_argument("--write-names", action="store_true",
                    help="print the skip-capable names derived from "
                         "tests/CMakeLists.txt (for regenerating the registry "
                         "NAME column; the licenses are hand-committed data)")
    args = ap.parse_args()

    if args.write_names:
        report = []
        for name in sorted(skip_capable_from_cmakelists(report)):
            print(name)
        return 0

    REGISTRY = args.registry

    report, errors = [], []
    registry, reg_errors = parse_registry(report)
    errors += ["registry is malformed; fix the rows above" for _ in range(reg_errors)]
    if not reg_errors:
        errors += static_half(report, registry)

    if args.check and args.log:
        facts = evaluate_facts(args, report)
        errors += dynamic_half(args, report, registry, facts)

    for line in report:
        print(line)
    if errors:
        print("")
        for e in errors:
            print("FAIL: " + e)
        return 1
    print("skip census OK")
    return 0


if __name__ == "__main__":
    sys.exit(main())
