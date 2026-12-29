#!/usr/bin/env python3
"""Loads every map of the game and checks that all of it was read. A limit in the reader that
is too low would leave out things without an error.
For each folder in <FA>/maps/ the program runs for a few ticks:
  it ends well, and no warning begins with "SCMAP:"
  no byte is left over behind the props, which are the last part of the file
  if there are props in the file there are props in the match
  the map's _save.lua has markers, and if it has deposits the engine knows some of them
A map may have no props at all: SCMP_037 has none. The numbers go to
tests/data/map-sweep.tsv, and none may get smaller.
  python3 tools/sweep_maps.py --update            write the numbers
  python3 tools/sweep_maps.py                     check them
  python3 tools/sweep_maps.py --map SCMP_005      one map
  python3 tools/sweep_maps.py --skip X1CA_TUT     without this one
From the environment: OSC_ENGINE, OSC_INIT, OSC_FA_PATH.
Exit codes: 0 fine, 1 a fault, 2 without the program or the numbers, 77 without a game.
"""
from __future__ import annotations

import argparse
import concurrent.futures
import os
import pathlib
import re
import subprocess
import sys
import tempfile

REPO = pathlib.Path(__file__).resolve().parent.parent
RATCHET = REPO / "tests" / "data" / "map-sweep.tsv"

DEFAULT_ENGINE = REPO / "build-rel" / "opensupcom"
DEFAULT_INIT = "OSC_INIT-is-not-set"
DEFAULT_FA_PATH = "OSC_FA_PATH-is-not-set"

# Enough, because this is about loading.
TICKS = 60

# As src/map/scmap_parser.cpp and src/lua/session_manager.cpp write them.
PROPS_PARSED_RE = re.compile(r"SCMAP: parsed (\d+) props")
# In the same line: "SCMAP: parsed N props (M trailing bytes)".
TRAILING_RE = re.compile(r"SCMAP: parsed \d+ props \((-?\d+) trailing bytes\)")
PROPS_CREATED_RE = re.compile(r"Map props: (\d+) created")
DEPOSIT_LINE_RE = re.compile(r"\[deposit\] #")
# Every warning of the reader begins so, but one ordinary line does as well, so the level
# counts.
SCMAP_WARN = "SCMAP:"

SAVE_FIELD_RE = re.compile(r"""\bsave\s*=\s*['"]([^'"]+)['"]""")
# ['Markers'] = { or Markers = {.
MARKERS_TABLE_RE = re.compile(r"""Markers\s*['"]?\]?\s*=\s*\{""")
# ['type'] = STRING( 'Mass' ), or without the STRING( ).
DEPOSIT_TYPE_RE = re.compile(
    r"""['"]?type['"]?\]?\s*=\s*(?:STRING\s*\(\s*)?['"]"""
    r"""(Mass|Hydrocarbon)['"]""")

RATCHET_COLUMNS = (
    "map", "props_parsed", "props_created", "deposits_registered",
    "deposits_declared", "markers_declared", "scmap_warnings")


def _skip_string(text: str, i: int, n: int) -> int:
    """Behind the text that begins at i."""
    q = text[i]
    i += 1
    while i < n:
        if text[i] == "\\":
            i += 2
            continue
        if text[i] == q:
            return i + 1
        i += 1
    return n


def _brace_end(text: str, start: int, n: int) -> int | None:
    """The } for the { at start, or None."""
    depth = 1
    i = start + 1
    while i < n:
        c = text[i]
        if c in ("'", '"'):
            i = _skip_string(text, i, n)
        elif c == "{":
            depth += 1
            i += 1
        elif c == "}":
            depth -= 1
            if depth == 0:
                return i
            i += 1
        else:
            i += 1
    return None


def markers_in_save(text: str) -> tuple[int, int] | None:
    """(markers, deposits) of a _save.lua, or None if the table is not found. It is
    Scenario.MasterChain._MASTERCHAIN_.Markers, one table for each marker.
    """
    m = MARKERS_TABLE_RE.search(text)
    if not m:
        return None
    n = len(text)
    end = _brace_end(text, m.end() - 1, n)
    if end is None:
        return None
    total = 0
    deposits = 0
    i = m.end()
    while i < end:
        c = text[i]
        if c in ("'", '"'):
            i = _skip_string(text, i, n)
        elif c == "{":
            body_end = _brace_end(text, i, end)
            if body_end is None:
                break
            total += 1
            if DEPOSIT_TYPE_RE.search(text, i, body_end):
                deposits += 1
            i = body_end + 1
        else:
            i += 1
    return total, deposits


def read_text(path: pathlib.Path) -> str | None:
    """As ISO-8859, in which every byte is a letter."""
    try:
        return path.read_text(encoding="latin-1")
    except OSError:
        return None


def analyze_save(map_dir: pathlib.Path, scenario: pathlib.Path,
                 fa_path: pathlib.Path) -> tuple[int, int] | None:
    """The same for a map: the file that its scenario names, or else <dir>_save.lua."""
    scenario_text = read_text(scenario)
    if scenario_text is not None:
        m = SAVE_FIELD_RE.search(scenario_text)
        if m:
            cand = fa_path / m.group(1).lstrip("/")
            if cand.is_file():
                text = read_text(cand)
                if text is not None:
                    return markers_in_save(text)
    saves = [f for f in map_dir.iterdir()
             if f.is_file() and f.name.lower().endswith("_save.lua")]
    if len(saves) == 1:
        text = read_text(saves[0])
        if text is not None:
            return markers_in_save(text)
    return None


def parse_log(log: str) -> dict:
    lines = log.splitlines()
    props_parsed = -1
    m = PROPS_PARSED_RE.search(log)
    if m:
        props_parsed = int(m.group(1))
    props_created = -1
    m = PROPS_CREATED_RE.search(log)
    if m:
        props_created = int(m.group(1))
    # None if the program has not said it, which is a fault as well.
    trailing = None
    m = TRAILING_RE.search(log)
    if m:
        trailing = int(m.group(1))
    scmap_warns = [l for l in lines if "[warn]" in l and SCMAP_WARN in l]
    return {
        "scmap_trailing": trailing,
        "props_parsed": props_parsed,
        "props_created": props_created,
        "deposits_registered": len(DEPOSIT_LINE_RE.findall(log)),
        "scmap_warns": scmap_warns,
    }


def sweep_map(engine: pathlib.Path, init: pathlib.Path, fa_path: pathlib.Path,
              map_dir: pathlib.Path, ticks: int, timeout: int,
              scratch: pathlib.Path) -> dict:
    result = {"map": map_dir.name}

    scenarios = [f for f in map_dir.iterdir()
                 if f.is_file() and f.name.lower().endswith("_scenario.lua")]
    if len(scenarios) != 1:
        result["failures"] = [
            f"expected exactly one *_scenario.lua in the map dir, found "
            f"{len(scenarios)}"]
        result.update(props_parsed=-1, props_created=-1,
                      deposits_registered=-1, deposits_declared=-1,
                      markers_declared=-1, scmap_warns=[])
        return result

    scenario = scenarios[0]
    vfs_path = f"/maps/{map_dir.name}/{scenario.name}"

    work = scratch / map_dir.name
    work.mkdir(parents=True, exist_ok=True)
    try:
        # With settings of its own, and with --log-level debug, because the lines about deposits
        # are only written then.
        proc = subprocess.run(
            [str(engine), "--init", str(init), "--fa-path", str(fa_path),
             "--config", str(work / "config.json"),
             "--map", vfs_path, "--ticks", str(ticks),
             "--log-level", "debug"],
            capture_output=True, text=True, encoding="latin-1",
            errors="replace", timeout=timeout, cwd=work)
    except subprocess.TimeoutExpired:
        result["failures"] = [f"engine did not finish within {timeout}s"]
        result.update(props_parsed=-1, props_created=-1,
                      deposits_registered=-1, deposits_declared=-1,
                      markers_declared=-1, scmap_warns=[])
        return result

    log = proc.stdout + proc.stderr
    counts = parse_log(log)

    save_counts = analyze_save(map_dir, scenario, fa_path)
    markers_declared = deposits_declared = -1
    if save_counts is not None:
        markers_declared, deposits_declared = save_counts

    failures = []
    if proc.returncode != 0:
        failures.append(f"exit code {proc.returncode}"
                        f"{' (signal)' if proc.returncode < 0 else ''}")
    for w in counts["scmap_warns"]:
        failures.append(f"SCMAP warning: {w.strip()}")
    if counts["props_parsed"] < 0:
        failures.append(
            "no 'SCMAP: parsed N props' line — the parse never reached the "
            "prop section")
    # Nothing may be left over, see above.
    elif counts["scmap_trailing"] is None:
        failures.append(
            "engine printed no trailing-byte count — the build is an old "
            "one, or the parse aborted before the prop section")
    elif counts["scmap_trailing"] != 0:
        failures.append(
            f"parse incomplete: {counts['scmap_trailing']} bytes unread "
            f"after {counts['props_parsed']} props — the section walk is "
            f"misaligned (all 61 shipped maps end on their last prop record)")
    # First: are there any in the file?
    if counts["props_parsed"] > 0 and counts["props_created"] <= 0:
        failures.append(
            f"0 of {counts['props_parsed']} parsed props became entities "
            f"(no 'Map props: N created' line)")
    if markers_declared < 0:
        failures.append(
            f"markers unmeasurable — save file has no readable Markers table")
    elif markers_declared == 0:
        failures.append(f"save file declares 0 markers")
    if deposits_declared > 0 and counts["deposits_registered"] == 0:
        failures.append(
            f"save declares {deposits_declared} deposit markers but the "
            f"engine registered 0 deposits — the deposit path is broken")
    elif save_counts is None:
        failures.append(
            f"deposits unmeasurable — save file has no readable Markers table")

    result["failures"] = failures
    result["scmap_trailing"] = counts["scmap_trailing"]
    result["props_parsed"] = counts["props_parsed"]
    result["props_created"] = counts["props_created"]
    result["deposits_registered"] = counts["deposits_registered"]
    result["deposits_declared"] = deposits_declared
    result["markers_declared"] = markers_declared
    result["scmap_warns"] = counts["scmap_warns"]
    if markers_declared > 0 and deposits_declared > 0 and \
            counts["deposits_registered"] != deposits_declared:
        result["partial_deposits"] = True
    return result


# -- The numbers --

def read_ratchet() -> dict:
    rows: dict[str, dict] = {}
    with open(RATCHET, encoding="utf-8") as f:
        for line in f:
            if not line.strip() or line.startswith("#"):
                continue
            cells = line.rstrip("\n").split("\t")
            if len(cells) != len(RATCHET_COLUMNS):
                continue
            row = {c: cells[i] for i, c in enumerate(RATCHET_COLUMNS)}
            rows[row["map"]] = row
    return rows


def write_ratchet(results: list[dict]) -> None:
    header = "\t".join(RATCHET_COLUMNS)
    body = []
    for r in results:
        body.append("\t".join([
            r["map"], str(r["props_parsed"]), str(r["props_created"]),
            str(r["deposits_registered"]), str(r["deposits_declared"]),
            str(r["markers_declared"]), str(len(r["scmap_warns"]))]))
    content = (
        "# Map sweep ratchet — per-map parse counts from a headless\n"
        "# boot (--map <scenario> --ticks 60). Generated by tools/sweep_maps.py\n"
        "# --update; --check fails when a count drops below the recorded value,\n"
        "# which is how a parser change that starts truncating a map fails\n"
        "# loudly. -1 = unmeasurable.\n"
        "# Columns: " + header + "\n"
        + header + "\n"
        + "\n".join(body) + "\n")
    tmp_fd, tmp_path = tempfile.mkstemp(
        dir=RATCHET.parent, prefix=".map-sweep-", suffix=".tsv")
    with open(tmp_fd, "w", encoding="utf-8") as f:
        f.write(content)
    pathlib.Path(tmp_path).replace(RATCHET)


def ratchet_failures(results: list[dict], baseline: dict) -> list[str]:
    problems = []
    for r in results:
        prev = baseline.get(r["map"])
        if prev is None:
            problems.append(
                f"{r['map']}: not in the ratchet baseline — re-run "
                f"--update (a new map dir, or a map that could not be "
                f"recorded before)")
            continue
        for col in ("props_parsed", "props_created",
                    "deposits_registered", "markers_declared"):
            try:
                old = int(prev[col])
            except ValueError:
                problems.append(
                    f"{r['map']}: ratchet cell {col!r} is not a number "
                    f"({prev[col]!r}) — baseline is corrupt, re-run --update")
                continue
            cur = r[col]
            if cur < 0 or old < 0:
                continue
            if cur < old:
                problems.append(
                    f"{r['map']}: {col} dropped {old} -> {cur} — a change is "
                    f"truncating or suppressing this map")
    return problems


# -- The program --

def arg_parser() -> argparse.ArgumentParser:
    p = argparse.ArgumentParser(
        description="Sweep every shipped map: boot it headless and assert the "
                    "parser loaded it completely (see module docstring).")
    p.add_argument("--engine", default=os_env_or(DEFAULT_ENGINE, "OSC_ENGINE"),
                   help="engine binary (default: build-rel/opensupcom)")
    p.add_argument("--init", default=os_env_or(DEFAULT_INIT, "OSC_INIT"),
                   help="init.lua (default: FAF init, or OSC_INIT)")
    p.add_argument("--fa-path", default=os_env_or(DEFAULT_FA_PATH, "OSC_FA_PATH"),
                   help="FA install root (default: OSC_FA_PATH or the "
                        "usual local path)")
    p.add_argument("--ticks", type=int, default=TICKS,
                   help="sim ticks per map (default: %(default)s)")
    p.add_argument("--timeout", type=int, default=300,
                   help="per-map engine timeout in seconds (default: %(default)s)")
    p.add_argument("--jobs", type=int, default=1,
                   help="maps in parallel (default: %(default)s; keep low, "
                        "boots are CPU-bound)")
    p.add_argument("--map", action="append", default=[],
                   help="sweep only these map dirs (repeatable, "
                        "case-insensitive)")
    p.add_argument("--skip", action="append", default=[],
                   help="skip these map dirs (repeatable, case-insensitive; "
                        "for maps proven unbootable)")

    mode = p.add_mutually_exclusive_group()
    mode.add_argument("--update", action="store_true",
                      help="record the current counts as the ratchet baseline")
    mode.add_argument("--check", action="store_true",
                      help="sweep and compare against the ratchet "
                           "(the default)")
    return p


def os_env_or(default, name):
    v = os.environ.get(name)
    return pathlib.Path(v) if v else pathlib.Path(default)


def main(argv: list[str]) -> int:
    args = arg_parser().parse_args(argv)

    # The whole path, because the program runs in another folder.
    engine = pathlib.Path(args.engine).resolve()
    if not engine.is_file() or not os.access(engine, os.X_OK):
        print(f"error: engine binary not found at {engine}", file=sys.stderr)
        print("       build it first (cmake --build build-rel) or pass "
              "--engine", file=sys.stderr)
        return 2

    fa_path = pathlib.Path(args.fa_path).resolve()
    init = pathlib.Path(args.init).resolve()
    maps_root = fa_path / "maps"
    if not maps_root.is_dir():
        print(f"SKIP: no maps dir at {maps_root} — the FA install is not "
              f"here", file=sys.stderr)
        return 77
    if not init.is_file():
        print(f"SKIP: init file not found at {init} — pass --init or set "
              f"OSC_INIT", file=sys.stderr)
        return 77

    map_dirs = sorted(
        d for d in maps_root.iterdir()
        if d.is_dir() and not d.name.startswith("."))
    want = {m.lower() for m in args.map}
    skip = {s.lower() for s in args.skip}
    if want:
        map_dirs = [d for d in map_dirs if d.name.lower() in want]
        missing = sorted(want - {d.name.lower() for d in map_dirs})
        if missing:
            print(f"error: --map names not found under {maps_root}: "
                  f"{', '.join(missing)}", file=sys.stderr)
            return 2
    map_dirs = [d for d in map_dirs if d.name.lower() not in skip]

    if not map_dirs:
        print("error: no map directories to sweep (the maps dir is empty or "
              "every map was skipped)", file=sys.stderr)
        return 2

    if not args.update and not RATCHET.is_file():
        print("error: ratchet baseline missing at " + str(RATCHET), file=sys.stderr)
        print("       run `python3 tools/sweep_maps.py --update` once and "
              "commit the result", file=sys.stderr)
        return 2

    scratch = REPO / ".tmp" / "map-sweep"
    scratch.mkdir(parents=True, exist_ok=True)

    total = len(map_dirs)
    results: list[dict] = []
    if args.jobs > 1:
        with concurrent.futures.ThreadPoolExecutor(
                max_workers=min(args.jobs, total)) as pool:
            futures = {pool.submit(sweep_map, engine, init, fa_path, d,
                                   args.ticks, args.timeout, scratch): d
                       for d in map_dirs}
            for fut, d in futures.items():
                results.append(fut.result())
    else:
        for i, d in enumerate(map_dirs, 1):
            print(f"[{i:3d}/{total}] {d.name:<10} ...", flush=True)
            results.append(sweep_map(engine, init, fa_path, d, args.ticks,
                                     args.timeout, scratch))
    for r in results:
        report_row(r)

    clean = [r for r in results if not r["failures"]]
    failed = [r for r in results if r["failures"]]
    with_warns = [r for r in results if r["scmap_warns"]]
    partial = [r for r in results
               if not r["failures"] and r.get("partial_deposits")]

    print(f"\nSwept {total} maps: {len(clean)} clean, "
          f"{len(with_warns)} with SCMAP warnings, {len(failed)} failed.")
    if partial:
        print(f"Note: {len(partial)} clean map(s) registered fewer deposits "
              f"than their save declares (recorded; investigate if it grows):")
        for r in partial:
            print(f"  {r['map']}: declared {r['deposits_declared']}, "
                  f"registered {r['deposits_registered']}")
    for r in failed:
        print(f"FAIL {r['map']}:")
        for f in r["failures"]:
            print(f"  - {f}")

    if failed:
        print(f"\nFAIL: {len(failed)} of {total} maps failed the sweep "
              f"assertions.")
        return 1

    if args.update:
        write_ratchet(results)
        print(f"\nRatchet written to {RATCHET} ({len(results)} maps). "
              f"Commit it.")
        return 0

    problems = ratchet_failures(results, read_ratchet())
    if problems:
        bad_maps = len({p.split(":")[0] for p in problems})
        print(f"\nFAIL: ratchet — {bad_maps} of {total} maps dropped below "
              f"baseline ({len(problems)} problems):")
        for p in problems:
            print(f"  - {p}")
        return 1
    print(f"\nRatchet held for all {total} maps.")
    return 0


def report_row(r: dict) -> None:
    status = "OK" if not r["failures"] else "FAIL"
    print(f"  {status} {r['map']}: props={r['props_parsed']} "
          f"trailing={r.get('scmap_trailing')} "
          f"created={r['props_created']} "
          f"deposits={r['deposits_registered']}/{r['deposits_declared']} "
          f"markers={r['markers_declared']} "
          f"warns={len(r['scmap_warns'])}")


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
