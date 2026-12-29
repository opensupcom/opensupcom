#!/usr/bin/env python3
"""Counts the errors in the logs of a match, and is a test for two of them.
By itself it makes a list: errors that are the same but for their numbers are counted as
one, by the place in the script (`/lua/defaultunits.lua:2143`) if they name it, and the most
frequent come first. That is for people, to see what to look at next.
With --check it is a test, and asks two things that do not depend on the version of the
game's files:
  threads    no thread of the simulation has ended with an error ("Forked-thread error:")
  criticals  no [critical]
A run that ended too early has fewer errors, so it also has to have reached a number of
ticks, unless the match was over ("Game over:"). The program's exit code is not looked at,
because it says the same as the first. The test takes 6,000 ticks, some seconds, and the
list 24,000, some minutes, because more errors turn up late in a match.
  the list, with a match:       python3 tools/error_budget.py --profile faf --run
  the list, from logs:          python3 tools/error_budget.py --profile faf LOG...
  the test:                     python3 tools/error_budget.py --profile faf --run --check
  one question to a log:        python3 tools/error_budget.py --profile faf --check --invariant threads --min-ticks 6000 LOG
  the same with other seeds:    python3 tools/error_budget_seeds.py --profile faf [--seeds 8]
Exit codes: 0 fine, or the list is printed; 1 one of the two, or too short a run; 77 without
a program or a game.
"""
from __future__ import annotations

import argparse
import collections
import hashlib
import os
import pathlib
import re
import subprocess
import sys
import tempfile
import zipfile

REPO = pathlib.Path(__file__).resolve().parent.parent

# As src/core/log.cpp writes it.
DIAG_RE = re.compile(
    r"^\[(\d{4}-\d{2}-\d{2} \d{2}:\d{2}:\d{2}\.\d{3})\] "
    r"\[(warning|error|critical)\] (.*)$")

# A place in a script.
ANCHOR_RE = re.compile(r"([A-Za-z0-9_./-]+\.lua):(\d+)")

# Numbers, with their sign. Those within a place in a script stay.
VARIABLE_RE = re.compile(r"-?\d+(?:\.\d+)?")

SEVERITY_RANK = {"critical": 3, "error": 2, "warning": 1}

# The line that comes every 100 ticks.
TICK_RE = re.compile(r"^\s*Tick (\d+):")

# The two that are looked for. The line has to begin so, because the program's summary has the
# same words in it.
FORKED_RE = re.compile(r"Forked-thread error:")
# One kind has a test of its own (tools/check_gridpresence_signatures.py) and is not counted here: an
# error of FAF's gridpresence script, in which the engine has no part.
try:
    from check_gridpresence_signatures import TOLERATED_RE as TOLERATED_GRID_RE
except ImportError:                    # running from outside tools/
    sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
    from check_gridpresence_signatures import TOLERATED_RE as TOLERATED_GRID_RE
from search_corpus import FAF_ARCHIVES, VANILLA_ARCHIVES  # noqa: E402
# The scripts' own faults: deaths that are proven to be the shipped scripts' doing, one row each
# in tests/data/shipped-script-faults.tsv. A row knows its line by a checksum: it holds for as
# long as the line stands, whatever its number and however far it is indented, and it quotes
# nobody's script.
FAULTS = REPO / "tests" / "data" / "shipped-script-faults.tsv"
DEATH_RE = re.compile(r"Forked-thread error: ([^\s:]+):(\d+): (.*?)"
                      r"(?: \[forked at @([^\s:\]]+):(\d+)\].*)?$")
# Written when the program crashes, and with OSC_STRICT_THREADS.

# -- The match --
# SCMP_039 with two AIs. 24,000 ticks, because some errors only come late: at 2,000 there are 16
# kinds, at 12,000 27, at 24,000 34, and the number still grows. So the list never has all of
# them. The same seed gives the same errors.
CANONICAL_RUN = {
    "faf": {
        "init_env": "OSC_FAF_INIT",
        "faf_data_env": "OSC_FAF_PATH",
        "map": "/maps/scmp_039/scmp_039_scenario.lua",
        "ticks": 24000,
        "ai_armies": 2,
    },
    "vanilla": {
        "init_env": "OSC_VANILLA_INIT",
        "faf_data_env": None,
        "map": "/maps/scmp_039/scmp_039_scenario.lua",
        "ticks": 24000,
        "ai_armies": 2,
    },
    # With ships, which the AI does not build on the other map: its patrols by sea are only
    # found here. The first errors of that kind came between 9,000 and 12,000 ticks, so this one
    # runs longer.
    "faf-naval": {
        "init_env": "OSC_FAF_INIT",
        "faf_data_env": "OSC_FAF_PATH",
        "map": "/maps/scmp_020/scmp_020_scenario.lua",
        "ticks": 24000,
        "ai_armies": 2,
        "gate_ticks": 12000,
    },
}

# For the test; it has to be reached.
GATE_TICKS = 6000

# So that a run that hangs is a fault. The long one takes about three minutes.
RUN_TIMEOUT_S = 900


# -- Texts that need more than their numbers taken out --
# Only for what is known to be chance, because two different errors would become one. The first:
# a platoon that stops clears the list of its factory, as in retail (exe 0x00736440). Which unit
# was in it, and by which way it was stopped, does not matter.
KEY_REWRITES = [
    (re.compile(r"(\[ai-fac\] factory #N LOST queued build ')[^']*(')"),
     r"\1<bp>\2"),
    # The way it was stopped.
    (re.compile(r"(\[ai-fac\] factory #N LOST queued build '[^']*' "
                r"\(source=)[^)]*(\))"),
     r"\1<src>\2"),
    # A factory that may not build because the army has its 1,000 units. Which factory and which
    # unit does not matter.
    (re.compile(r"(\[ai-fac\] lobby rules blocked factory #N ')[^']*"
                r"(' building ')[^']*(')"),
     r"\1<bp>\2<bp>\3"),
]


def apply_rewrites(key: str) -> str:
    """These rules on a text whose numbers are out already."""
    for pattern, replacement in KEY_REWRITES:
        key = pattern.sub(replacement, key)
    return key


def bucket_key(message: str) -> str:
    """What an error is known by: the first place in a script as it is, and all else without
    its numbers. Of a second place only the file stays.
    """
    parts = ANCHOR_RE.split(message, maxsplit=1)
    if len(parts) == 4:  # before, path, line, after
        _, path, line, after = parts
        key = (VARIABLE_RE.sub("N", parts[0]) + path + ":" + line +
               VARIABLE_RE.sub("N", after))
    else:
        key = VARIABLE_RE.sub("N", message)
    # Last, because they are written for texts without numbers.
    key = apply_rewrites(key)
    return key


def scan(paths: list[str]) -> tuple[dict, int, int]:
    """(errors, lines read, lines passed over). Each error has "count", "severity" (the
    highest) and "example", the first line as it was.
    """
    buckets: dict[str, dict] = {}
    total = 0
    skipped = 0
    for p in paths:
        try:
            f = open(p, encoding="utf-8", errors="replace")
        except OSError as e:
            sys.exit(f"error_budget: cannot read {p}: {e}")
        with f:
            for raw in f:
                total += 1
                m = DIAG_RE.match(raw.rstrip("\n"))
                if not m:
                    skipped += 1
                    continue
                _, severity, message = m.groups()
                key = bucket_key(message)
                b = buckets.setdefault(key, {
                    "count": 0,
                    "severity": "warning",
                    "example": raw.rstrip("\n"),
                })
                b["count"] += 1
                if SEVERITY_RANK[severity] > SEVERITY_RANK[b["severity"]]:
                    b["severity"] = severity
    return buckets, total, skipped


def line_sum(line: bytes) -> str:
    """What the register knows a line by: its checksum, with white space folded."""
    return hashlib.sha256(b" ".join(line.split())).hexdigest()[:16]


class ScriptFaults:
    """The rows of the register for one game, held against the mounted scripts."""

    def __init__(self, game: str, register: pathlib.Path = FAULTS,
                 roots: list[pathlib.Path] | None = None) -> None:
        self.roots = roots or []        # folders of scripts, or archives of them
        self.files: dict[str, list[bytes] | None] = {}
        self.rows: list[dict[str, str]] = []
        lines = [x for x in register.read_text(encoding="utf-8").splitlines()
                 if x and not x.startswith("#")]
        names = lines[0].split("\t")
        for x in lines[1:]:
            cells = x.split("\t")
            if len(cells) != len(names) or not all(cells):
                sys.exit(f"error_budget: {register}: a row needs "
                         f"{len(names)} filled columns: {x[:120]}")
            row = dict(zip(names, cells))
            if not row["most"].isdigit():
                sys.exit(f"error_budget: {register}: the most deaths a run may have "
                         f"is a number: {x[:120]}")
            if row["game"] == game:
                self.rows.append(row)

    def lines_of(self, file: str) -> list[bytes] | None:
        """The lines of a mounted script, None when it is not there."""
        want = file.lstrip("@/").lower()
        if want not in self.files:
            self.files[want] = None
            for root in self.roots:
                if root.is_dir():
                    data = next((p.read_bytes() for p in root.rglob("*.lua")
                                 if p.relative_to(root).as_posix().lower() == want), None)
                else:
                    with zipfile.ZipFile(root) as z:
                        data = next((z.read(n) for n in z.namelist()
                                     if n.lower() == want), None)
                if data is not None:
                    self.files[want] = data.split(b"\n")
                    break
        return self.files[want]

    def stale(self) -> list[dict[str, str]]:
        """Rows whose line no longer stands. Nothing can be said without scripts."""
        return [row for row in self.rows if self.roots and row["checksum"] not in
                map(line_sum, self.lines_of(row["file"]) or [])]

    def row_of(self, message: str) -> dict[str, str] | None:
        """The row a death fits, whatever the log says besides."""
        m = DEATH_RE.match(message)
        if not m:
            return None
        file, at, what, starter, started = m.groups()

        def line(name: str | None, number: int) -> bytes:
            lines = self.lines_of(name) if name else None
            return lines[number - 1] if lines and 0 < number <= len(lines) else b""

        # Lua may name the line after the call.
        near = [line(starter, int(started) - n) for n in (0, 1)] if started else []

        for row in self.rows:
            if (file.lower() == row["file"].lower() and what == row["message"]
                    and line_sum(line(file, int(at))) == row["checksum"]
                    and (row["thread"] == "-"
                         or any(row["thread"].encode() in x for x in near))):
                return row
        return None


def script_roots(args, game: str) -> list[pathlib.Path]:
    """Where the scripts of this run lie: --scripts, or the archives of the game."""
    if args.scripts:
        return [pathlib.Path(args.scripts)]
    base, names = {
        "faf": (args.faf_data or os.environ.get("OSC_FAF_PATH"), FAF_ARCHIVES),
        "vanilla": (args.fa_path or os.environ.get("OSC_FA_PATH"), VANILLA_ARCHIVES),
    }.get(game, (None, ()))
    if not base:
        return []
    return [p for p in (pathlib.Path(base).expanduser() / "gamedata" / n for n in names)
            if p.is_file()]


class Judged:
    """The deaths that fit a row: the scripts' own, and those the log speaks against."""

    def __init__(self) -> None:
        self.own: list[tuple[dict[str, str], str]] = []
        self.unproven: list[tuple[dict[str, str], str]] = []

    def too_many(self) -> list[tuple[dict[str, str], int]]:
        """Rows with more deaths than they allow a run, and how many."""
        rows = {id(row): row for row, _ in self.own}
        counts = collections.Counter(id(row) for row, _ in self.own)
        return [(rows[k], n) for k, n in counts.items() if n > int(rows[k]["most"])]


def invariant_counts(paths: list[str], faults: ScriptFaults | None = None,
                     judged: Judged | None = None) -> tuple[int, int, int]:
    """(threads that ended with an error, those with a test of their own, criticals), line by
    line, because one error that comes at every tick must count. Those that fit a row of
    `faults` are among the first number, and go into `judged` as well.
    """
    forked = 0
    tolerated = 0
    critical = 0
    for p in paths:
        try:
            f = open(p, encoding="utf-8", errors="replace")
        except OSError as e:
            sys.exit(f"error_budget: cannot read {p}: {e}")
        # What was logged since the heartbeat but two before, 200 to 300 ticks.
        recent: collections.deque[list[str]] = collections.deque([[]], maxlen=3)
        with f:
            for raw in f:
                if judged is not None:
                    said = raw.rstrip("\n").split("] ", 2)[-1]
                    if TICK_RE.match(said):
                        recent.append([])
                    recent[-1].append(said)
                m = DIAG_RE.match(raw.rstrip("\n"))
                if not m:
                    continue
                _, severity, message = m.groups()
                if severity == "critical":
                    critical += 1
                elif FORKED_RE.match(message):
                    forked += 1
                    if TOLERATED_GRID_RE.search(message):
                        tolerated += 1
                    elif faults and judged is not None and (
                            row := faults.row_of(message)):
                        before = "\n".join(x for part in recent for x in part)
                        proven = row["log"] == "-" or re.search(row["log"], before, re.S)
                        (judged.own if proven else judged.unproven).append((row, message))
    return forked, tolerated, critical


def last_tick(path: str) -> int:
    """The highest tick in the log. 0 means that no match began."""
    high = 0
    with open(path, encoding="utf-8", errors="replace") as f:
        for raw in f:
            # Without the time and the level.
            body = raw.split("] ", 2)[-1]
            m = TICK_RE.match(body)
            if m:
                high = max(high, int(m.group(1)))
    return high


def game_completed(path: str) -> bool:
    """Has the match ended by itself ("Game over:")? Then it may be shorter."""
    with open(path, encoding="utf-8", errors="replace") as f:
        for raw in f:
            body = raw.split("] ", 2)[-1]
            if body.startswith("Game over:"):
                return True
    return False


def canonical_run(profile: str, engine: pathlib.Path, fa_path: pathlib.Path,
                  init: pathlib.Path, faf_data: pathlib.Path | None,
                  out: pathlib.Path,
                  seed: int | None = None,
                  ticks: int | None = None) -> tuple[int, int, bool]:
    """Runs the match into `out`. Returns (exit code, ticks). Without `seed` it is the usual
    one; `ticks` replaces the profile's length.
    """
    spec = CANONICAL_RUN[profile]
    cmd = [str(engine),
           "--fa-path", str(fa_path),
           "--init", str(init),
           "--ai-skirmish",
           "--ai-armies", str(spec["ai_armies"]),
           "--map", spec["map"],
           "--ticks", str(ticks if ticks is not None else spec["ticks"]),
           # The proof that a death is the scripts' own (ScriptFaults, column `log`) is in lines
           # about transports and platoons, which are not in a player's log.
           "--log-level", "debug"]
    if seed is not None:
        cmd += ["--seed", str(seed)]
    if faf_data is not None:
        cmd[5:5] = ["--faf-data", str(faf_data)]

    env = dict(os.environ)
    # No graphics and no sound.
    env.pop("VK_ICD_FILENAMES", None)
    env["OSC_MUTE_AUDIO"] = "1"

    print(f"canonical run [{profile}]: {' '.join(cmd)}", flush=True)
    with open(out, "wb") as fh:
        try:
            rc = subprocess.call(cmd, stdout=fh, stderr=subprocess.STDOUT,
                                 env=env, timeout=RUN_TIMEOUT_S)
        except subprocess.TimeoutExpired:
            print(f"error_budget: run exceeded {RUN_TIMEOUT_S}s and was "
                  "killed", file=sys.stderr)
            rc = -1
    reached = last_tick(str(out))
    completed = game_completed(str(out))
    # Only how far it got counts, see above.
    print(f"canonical run [{profile}]: exit={rc} reached tick {reached} "
          f"of {ticks if ticks is not None else spec['ticks']}"
          f"{' (game ended — victory declared)' if completed else ''}",
          flush=True)
    return rc, reached, completed


def print_report(buckets: dict, total: int, skipped: int) -> None:
    rows = sorted(buckets.items(),
                  key=lambda kv: (-kv[1]["count"],
                                  -SEVERITY_RANK[kv[1]["severity"]], kv[0]))
    top = rows[0] if rows else None
    print(f"lines scanned:  {total}")
    print(f"lines bucketed: {total - skipped}")
    print(f"lines skipped:  {skipped}")
    print(f"buckets:        {len(rows)}")
    if top:
        top_share = 100.0 * top[1]["count"] / total if total else 0.0
        print(f"top bucket:     {top[1]['count']:>6}  "
              f"({top_share:.2f}% of {total})")
    print()
    width = max(len(k) for k, _ in rows) if rows else 1
    print(f"{'count':>6}  {'severity':<8}  key")
    print(f"{'-----':>6}  {'--------':<8}  " + "-" * width)
    for key, b in rows:
        print(f"{b['count']:>6}  {b['severity']:<8}  {key}")
        print(f"{'':>6}  {'':<8}  example: {b['example']}")
    print()


def main() -> int:
    ap = argparse.ArgumentParser(
        description="Bucket a diagnostic log slice into a ranked error "
                    "inventory, and/or check two rules: zero "
                    "forked sim threads dead, zero [critical] raised.")
    ap.add_argument("--profile", required=True,
                    help="game profile (e.g. 'faf', 'vanilla'); names the "
                         "canonical run")
    ap.add_argument("--check", action="store_true",
                    help="gate mode: fail on a forked sim thread death, a "
                         "[critical] raise, or a short run; never writes "
                         "anything")
    ap.add_argument("--invariant", choices=("threads", "critical", "all"),
                    default="all",
                    help="which invariant(s) to enforce in --check mode: "
                         "'threads' = zero forked sim thread deaths, "
                         "'critical' = zero [critical] raises (default: "
                         "both). The non-enforced count is still printed, "
                         "without a verdict.")
    ap.add_argument("--run", action="store_true",
                    help="boot the CANONICAL_RUN for this profile and use its "
                         "log (instead of taking LOG paths). With --check the "
                         "run is GATE_TICKS long; without, the full "
                         "canonical length.")
    ap.add_argument("--engine", default=None,
                    help="engine binary for --run (default: OSC_ENGINE, else "
                         "build-rel/opensupcom)")
    ap.add_argument("--fa-path", default=None,
                    help="FA install root for --run (default: OSC_FA_PATH)")
    ap.add_argument("--init", default=None,
                    help="init.lua for --run (default: the profile's "
                         "CANONICAL_RUN init env var)")
    ap.add_argument("--faf-data", default=None,
                    help="FAF data dir for --run (default: OSC_FAF_PATH; "
                         "unused by the vanilla profile)")
    ap.add_argument("--keep-log", default=None, metavar="PATH",
                    help="with --run, write the log here instead of a temp "
                         "file (and keep it)")
    ap.add_argument("--min-ticks", type=int, default=None, metavar="N",
                    help="assert the log's own tick heartbeat reached N. "
                         "--run --check sets this from GATE_TICKS; pass it by "
                         "hand when checking a log captured elsewhere")
    ap.add_argument("--faults", default=str(FAULTS), metavar="TSV",
                    help="the register of the shipped scripts' own faults")
    ap.add_argument("--scripts", default=None, metavar="DIR",
                    help="a folder of the mounted scripts (default: the "
                         "archives of the game)")
    ap.add_argument("--line-sum", default=None, metavar="FILE:LINE",
                    help="print the checksum of a line of the mounted scripts, for "
                         "a row of the register, and the line itself")
    ap.add_argument("logs", nargs="*", metavar="LOG",
                    help="one or more diagnostic log slices (omit with --run)")
    args = ap.parse_args()

    if args.line_sum:
        file, _, number = args.line_sum.rpartition(":")
        game = args.profile.split("-")[0]
        lines = ScriptFaults(game, pathlib.Path(args.faults),
                             script_roots(args, game)).lines_of(file)
        if not lines or not number.isdigit() or not 0 < int(number) <= len(lines):
            sys.exit(f"error_budget: no such line in the mounted scripts: {args.line_sum}")
        text = lines[int(number) - 1]
        print(line_sum(text), text.decode("latin-1").strip())
        return 0

    if not args.run and not args.logs:
        ap.error("give one or more LOG paths, or --run to boot the "
                 "canonical run")
    if args.run and args.logs:
        ap.error("--run boots its own log; do not also pass LOG paths")

    tmpdir = None
    ticks = None                       # (reached, required), --run only
    completed = False                  # the sim declared game over itself
    if args.run:
        rc = resolve_and_run(args)
        if isinstance(rc, int):        # 77 SKIP
            return rc
        args.logs, ticks, tmpdir, completed = rc
    elif args.min_ticks is not None:
        ticks = (max(last_tick(p) for p in args.logs), args.min_ticks)
        completed = any(game_completed(p) for p in args.logs)

    try:
        buckets, total, skipped = scan(args.logs)
        game = args.profile.split("-")[0]
        faults = ScriptFaults(game, pathlib.Path(args.faults), script_roots(args, game))
        judged = Judged()
        forked, tolerated, critical = invariant_counts(args.logs, faults, judged)
        return finish(args, buckets, total, skipped, ticks, completed,
                      forked, tolerated, critical, faults, judged)
    finally:
        if tmpdir is not None:
            tmpdir.cleanup()


def resolve_run_env(args):
    """(program, game, init file, FAF's files or None), or an exit code if one is missing: 77,
    or 2 for an unknown profile. For both tools.
    """
    if args.profile not in CANONICAL_RUN:
        print(f"error_budget: --run has no canonical run defined for profile "
              f"{args.profile!r} (have: {', '.join(sorted(CANONICAL_RUN))})",
              file=sys.stderr)
        return 2
    spec = CANONICAL_RUN[args.profile]

    engine = pathlib.Path(
        args.engine or os.environ.get("OSC_ENGINE")
        or (REPO / "build-rel" / "opensupcom")).expanduser()
    fa_path = args.fa_path or os.environ.get("OSC_FA_PATH")
    init = args.init or os.environ.get(spec["init_env"])
    faf_data = None
    if spec["faf_data_env"]:
        faf_data = args.faf_data or os.environ.get(spec["faf_data_env"])

    if not engine.is_file() or not os.access(engine, os.X_OK):
        print(f"SKIP: no engine binary at {engine} — build it or pass "
              f"--engine/OSC_ENGINE", file=sys.stderr)
        return 77
    if not fa_path or not (pathlib.Path(fa_path) / "maps").is_dir():
        print(f"SKIP: no FA install at {fa_path!r} — pass --fa-path or set "
              f"OSC_FA_PATH", file=sys.stderr)
        return 77
    if not init or not pathlib.Path(init).is_file():
        print(f"SKIP: no init file at {init!r} — pass --init or set "
              f"{spec['init_env']}", file=sys.stderr)
        return 77
    if spec["faf_data_env"] and (not faf_data
                                 or not pathlib.Path(faf_data).is_dir()):
        print(f"SKIP: no FAF data dir at {faf_data!r} — pass --faf-data or "
              f"set {spec['faf_data_env']}", file=sys.stderr)
        return 77
    return (engine.resolve(), pathlib.Path(fa_path).resolve(),
            pathlib.Path(init).resolve(),
            pathlib.Path(faf_data).resolve() if faf_data else None)


def resolve_and_run(args):
    """(logs, (reached, needed), folder), or an exit code if something is missing. That is
    another code than a fault, so that nobody takes a test for passed that never ran.
    """
    env = resolve_run_env(args)
    if isinstance(env, int):
        return env
    engine, fa_path, init, faf_data = env

    tmpdir = tempfile.TemporaryDirectory(prefix="error-budget-")
    if args.keep_log:
        log = pathlib.Path(args.keep_log).expanduser().resolve()
        log.parent.mkdir(parents=True, exist_ok=True)
    else:
        log = pathlib.Path(tmpdir.name) / f"{args.profile}-canonical.log"

    run_ticks = (CANONICAL_RUN[args.profile].get("gate_ticks", GATE_TICKS)
                 if args.check else None)  # None = canonical length
    _rc, reached, completed = canonical_run(
        args.profile, engine, fa_path, init, faf_data, log, ticks=run_ticks)
    required = run_ticks if run_ticks is not None else spec_ticks(args.profile)
    return [str(log)], (reached, required), tmpdir, completed


def spec_ticks(profile: str) -> int:
    return CANONICAL_RUN[profile]["ticks"]


def print_check(ticks: tuple[int, int] | None, completed: bool,
                forked: int, tolerated: int, critical: int,
                invariant: str, faults: ScriptFaults, judged: Judged) -> int:
    """The test: prints how far it got and the two results. 0 if both hold."""
    failures = 0

    short = False
    if ticks is not None:
        reached, required = ticks
        short = reached < required and not completed
        print(f"run reached tick {reached} of {required} required"
              + (" — game ENDED by the sim, complete"
                 if completed and reached < required else ""))
        if short:
            print(f"error_budget: SHORT RUN — reached tick {reached} of "
                  f"{required}. A crashed or timed-out run has FEWER "
                  f"diagnostics, and fewer is what a green gate means, so a "
                  f"short run is a failure by construction.", file=sys.stderr)
            failures += 1

    def row(label: str, count: int, enforced: bool, want: int) -> None:
        nonlocal failures
        ok = count <= want
        verdict = "PASS" if ok else "FAIL"
        tag = verdict if enforced else "--"
        print(f"{label:<24} {count:>5}   {tag}")
        if enforced and not ok:
            failures += 1

    own = judged.own
    unexplained = forked - tolerated - len(own)
    threads = invariant in ("threads", "all")
    stale = faults.stale() if threads else []
    too_many = judged.too_many() if threads else []

    print(f"{'':<24} {'count':>5}   verdict")
    row("forked-thread deaths", unexplained, invariant in ("threads", "all"),
        0)
    if tolerated:
        # It says what it does not count.
        print(f"{'  (excluded: gridpresence)':<24} {tolerated:>5}   --")
    if own:
        print(f"{'  (the scripts own)':<24} {len(own):>5}   --")
    for x, n in too_many:
        row(f"  of {pathlib.PurePosixPath(x['file']).name[:19]}", n, True, int(x["most"]))
    if stale:
        row("rows without their line", len(stale), True, 0)
    row("[critical] raises", critical, invariant in ("critical", "all"), 0)

    if invariant in ("threads", "all") and unexplained > 0:
        print(f"verdict: FAIL — {unexplained} forked sim thread(s) died with "
              f"a Lua error; a dead thread is sim work that silently stops "
              "happening")
    if tolerated:
        print(f"note: {tolerated} further death(s) in FAF's own "
              f"gridpresence.lua excluded — "
              f"check_gridpresence_tolerance looks at those. If FAF "
              f"fixes it upstream this count falls to 0 and nothing here "
              f"changes.")
    for message, n in collections.Counter(m for _, m in own).items():
        print(f"note: {n} death(s) of the scripts' own, listed in "
              f"shipped-script-faults.tsv: {message[:200]}")
    for x, message in judged.unproven:
        print(f"note: listed in shipped-script-faults.tsv, but the log does not show "
              f"what makes it the scripts' own, so it may be ours: {message[:160]} "
              f"({x['why']})")
    for x, n in too_many:
        print(f"verdict: FAIL — {n} deaths in {x['file']} where shipped-script-faults.tsv "
              f"allows a run {x['most']}: so many are no longer the scripts' alone")
    if threads and faults.rows and not faults.roots:
        print("note: the scripts are not there to be read, so no death counts as "
              "their own and no row was held against them")
    for x in stale:
        print(f"verdict: FAIL — shipped-script-faults.tsv: {x['file']} has no line "
              f"of the checksum {x['checksum']} any more; take the row out ({x['why']})")
    if invariant in ("critical", "all") and critical > 0:
        print(f"verdict: FAIL — {critical} [critical] raise(s); the engine "
              f"must not raise critical during a canonical run")
    if failures == 0:
        print("verdict: PASS — the selected invariants hold for this run.")
    return 1 if failures else 0


def finish(args, buckets, total, skipped, ticks, completed, forked,
           tolerated, critical, faults, judged) -> int:
    if args.check:
        return print_check(ticks, completed, forked, tolerated, critical,
                           args.invariant, faults, judged)

    # The list. The two are printed there as well, without a judgement.
    print_report(buckets, total, skipped)
    print(f"forked-thread deaths: {forked}"
          + (f" ({tolerated} excluded, FAF's gridpresence.lua)"
             if tolerated else "")
          + (f" ({len(judged.own)} the scripts' own)" if judged.own else ""))
    print(f"[critical] raises:     {critical}")
    if ticks is not None:
        reached, required = ticks
        print(f"run reached tick {reached} of {required}"
              + (" — game ENDED by the sim, complete"
                 if completed and reached < required else "")
              + ("  [SHORT]" if reached < required and not completed else ""))
    print()
    print("on-demand diagnostic only — not a gate. To gate this run:")
    print(f"  python3 tools/error_budget.py --profile {args.profile} "
          f"--check --invariant threads --min-ticks {ticks[1] if ticks else 'N'} "
          f"{' '.join(args.logs)}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
