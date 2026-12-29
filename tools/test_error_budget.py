#!/usr/bin/env python3
"""tools/error_budget.py on logs made here: those that it has to accept, and those that it has
to refuse. Above all a run that ended too early, because that has fewer errors. Needs
neither a game nor a build.
    python3 tools/test_error_budget.py
"""
from __future__ import annotations

import pathlib
import subprocess
import sys
import tempfile

TOOL = pathlib.Path(__file__).resolve().parent / "error_budget.py"
TS = "[2026-08-03 12:00:00.000]"

FAILURES: list[str] = []


def write_log(path: pathlib.Path, spec: dict[str, str], ticks: int = 0,
              severity: str = "error") -> None:
    """A log with these messages, each as often as said, and with the line for every 100 ticks
    up to `ticks`, which comes first.
    """
    out = []
    for t in range(100, ticks + 1, 100):
        out.append(f"{TS} [info]   Tick {t}: {t / 10:.1f}s | 1 units alive")
    for msg, n in spec.items():
        for _ in range(n):
            out.append(f"{TS} [{severity}] {msg}")
    # Lines that must not count.
    out.append(f"{TS} [info] a perfectly ordinary informational line")
    out.append("not a log line at all")
    path.write_text("\n".join(out) + "\n", encoding="utf-8")


def call(*args: str) -> subprocess.CompletedProcess:
    return subprocess.run([sys.executable, str(TOOL), *args],
                          capture_output=True, text=True)


def check(name: str, cond: bool, detail: str = "") -> None:
    print(f"  {'PASS' if cond else 'FAIL'}  {name}"
          + (f"   {detail}" if detail and not cond else ""))
    if not cond:
        FAILURES.append(name)


CLEAN = {
    "Shield collision projectile checking collision! Fix me!": 10,
    "[stub] shipped Lua called UNIMPLEMENTED 'Foo' from /lua/sim/unit.lua:41": 1,
    "Transport: refusing to attach #1234 to #99 — cycle": 4,
}
# A thread that ends with an error, in any script but the one below.
DEATH = ("Forked-thread error: /lua/sim/Unit.lua:1443: attempt to index a "
         "nil value [forked at @/lua/aibrain.lua:1129]")
# The one that has a test of its own.
GRID_DEATH = ("Forked-thread error: /lua/ai/gridpresence.lua:168: attempt to "
              "perform arithmetic on field `?' (a nil value) [forked at "
              "@/lua/ai/gridpresence.lua:97]")
CRITICAL = "CRASH: code=0x5 addr=0x0"


def main() -> int:
    with tempfile.TemporaryDirectory(prefix="error-budget-fixtures-") as td:
        tmp = pathlib.Path(td)

        clean = tmp / "clean.log"
        write_log(clean, CLEAN, ticks=1000)
        common = ["--profile", "fixture", "--min-ticks", "1000"]

        # 0. Nothing wrong: both hold.
        r = call(*common, "--check", str(clean))
        check("clean complete run passes", r.returncode == 0, r.stdout[-400:])
        check("both verdicts printed as PASS",
              r.stdout.count("PASS") >= 2, r.stdout[-500:])
        check("verdict line derived from the check",
              "verdict: PASS" in r.stdout, r.stdout[-300:])

        # 1. One such thread is enough for the first to fail.
        dead = tmp / "dead.log"
        write_log(dead, {**CLEAN, DEATH: 1}, ticks=1000)
        r = call(*common, "--check", "--invariant", "threads", str(dead))
        check("one dead forked thread fails the threads gate",
              r.returncode == 1, f"rc={r.returncode}")
        check("the death count is named in the output",
              "forked-thread deaths" in r.stdout and "1" in r.stdout,
              r.stdout[-400:])
        check("verdict names the death",
              "verdict: FAIL — 1 forked sim thread(s) died" in r.stdout,
              r.stdout[-300:])
        # The other one holds with the same log.
        r = call(*common, "--check", "--invariant", "critical", str(dead))
        check("a dead thread does not fail the critical gate",
              r.returncode == 0, f"rc={r.returncode} {r.stdout[-400:]}")
        check("the non-enforced death count is printed WITHOUT a verdict",
              "forked-thread deaths" in r.stdout and "verdict: FAIL"
              not in r.stdout, r.stdout[-400:])

        # 2. And the other way round.
        crit = tmp / "crit.log"
        write_log(crit, {**CLEAN, CRITICAL: 1}, ticks=1000, severity="critical")
        r = call(*common, "--check", "--invariant", "critical", str(crit))
        check("a [critical] raise fails the critical gate",
              r.returncode == 1 and "[critical] raises" in r.stdout
              and "verdict: FAIL" in r.stdout, f"rc={r.returncode} "
              f"{r.stdout[-400:]}")
        r = call(*common, "--check", "--invariant", "threads", str(crit))
        check("a [critical] raise does not fail the threads gate",
              r.returncode == 0, f"rc={r.returncode} {r.stdout[-400:]}")

        # 3. Every line counts, also when two are alike.
        twice = tmp / "twice.log"
        write_log(twice, {**CLEAN, DEATH: 2}, ticks=1000)
        r = call(*common, "--check", "--invariant", "threads", str(twice))
        check("two identical deaths read as 2, not 1",
              r.returncode == 1 and
              "verdict: FAIL — 2 forked sim thread(s) died" in r.stdout,
              r.stdout[-400:])

        # 4. The program's own summary has the same words in it and does not count.
        summary = tmp / "summary.log"
        write_log(summary, {**CLEAN,
                            "[FAIL] ai-skirmish: 2 forked sim thread(s) died "
                            "with a Lua error (see 'Forked-thread error' logs "
                            "above)": 1}, ticks=1000)
        r = call(*common, "--check", "--invariant", "threads", str(summary))
        check("the B11 summary line is NOT a death",
              r.returncode == 0, f"rc={r.returncode} {r.stdout[-400:]}")
        reworded = tmp / "reworded.log"
        write_log(reworded, {**CLEAN, "Forked-thread error": 1}, ticks=1000)
        r = call(*common, "--check", "--invariant", "threads", str(reworded))
        check("the death prefix is matched verbatim — a prefix variant "
              "does NOT count (the colon is part of the contract)",
              r.returncode == 0 and "forked-thread deaths         0" in
              r.stdout, f"rc={r.returncode} {r.stdout[-400:]}")

        # 4b. The one with a test of its own does not count, but any other beside it does.
        grid = tmp / "grid.log"
        write_log(grid, {**CLEAN, GRID_DEATH: 2}, ticks=1000)
        r = call(*common, "--check", "--invariant", "threads", str(grid))
        check("gridpresence-only deaths pass the threads gate, "
              "which leaves them out", r.returncode == 0,
              f"rc={r.returncode} {r.stdout[-400:]}")
        check("the exclusion is announced, not silent",
              "excluded: gridpresence" in r.stdout and "gridpresence.lua excluded"
              in r.stdout, r.stdout[-500:])

        mixed = tmp / "mixed.log"
        write_log(mixed, {**CLEAN, GRID_DEATH: 2, DEATH: 1}, ticks=1000)
        r = call(*common, "--check", "--invariant", "threads", str(mixed))
        check("the exclusion cannot swallow a death the gate owns",
              r.returncode == 1 and
              "verdict: FAIL — 1 forked sim thread(s) died" in r.stdout,
              f"rc={r.returncode} {r.stdout[-500:]}")
        check("the excluded count is still reported alongside the failure",
              "excluded: gridpresence" in r.stdout, r.stdout[-500:])

        # 4c. The scripts' own faults. A death on the register passes and is printed; one that
        # differs from its row in anything fails; and a row fails when its line has gone from
        # the scripts.
        scripts = tmp / "scripts"
        (scripts / "lua" / "AI").mkdir(parents=True)
        shipped = scripts / "lua" / "AI" / "Haul.lua"
        shipped.write_bytes("-- \u00a9 as in the shipped ones\n\tfind(p.Name)\n"
                            "find(p.Other)\nunit:ForkThread(p.Build)\nend\n"
                            "unit:ForkThread(p.Watch)\n".encode("latin-1"))
        register = tmp / "faults.tsv"
        columns = ("game\tfile\tchecksum\tmessage\tthread\tmost\tlog\twhy\t"
                   "evidence\n")
        r = call("--profile", "fixture", "--scripts", str(scripts),
                 "--line-sum", "/lua/ai/haul.lua:2")
        checksum = r.stdout.split(" ")[0]
        check("the checksum of a line can be asked for",
              r.returncode == 0 and len(checksum) == 16 and "find(p.Name)" in r.stdout,
              f"rc={r.returncode} {r.stdout[-200:]}{r.stderr[-300:]}")
        listed = (f"fixture\t/lua/ai/haul.lua\t{checksum}\tgot nil\tBuild\t2\t-\t"
                  "why\tseen\n")
        register.write_text("# a remark\n" + columns + listed, encoding="utf-8")
        with_faults = [*common, "--check", "--invariant", "threads",
                       "--faults", str(register), "--scripts", str(scripts)]

        def death(line: int = 2, message: str = "got nil", fork: int = 4) -> str:
            return (f"Forked-thread error: /lua/ai/haul.lua:{line}: {message} "
                    f"[forked at @/lua/ai/haul.lua:{fork}] (stack unwound)")

        def with_log(name: str, *messages: str) -> subprocess.CompletedProcess:
            log = tmp / f"{name}.log"
            write_log(log, {**CLEAN, **{m: 1 for m in messages}}, ticks=1000)
            return call(*with_faults, str(log))

        r = with_log("listed", death())
        check("a listed death is the scripts' own and passes",
              r.returncode == 0 and "the scripts own" in r.stdout
              and "haul.lua:2: got nil" in r.stdout,
              f"rc={r.returncode} {r.stdout[-500:]}{r.stderr[-300:]}")
        r = with_log("listed-after", death(fork=5))
        check("the line after the call names the thread as well",
              r.returncode == 0, f"rc={r.returncode} {r.stdout[-500:]}")
        r = with_log("both", death(), DEATH)
        check("a listed death does not cover for another one",
              r.returncode == 1 and
              "verdict: FAIL — 1 forked sim thread(s) died" in r.stdout,
              f"rc={r.returncode} {r.stdout[-500:]}")
        for what, m in (("line", death(line=3)), ("message", death(message="got 1")),
                        ("thread", death(fork=6))):
            r = with_log(f"other-{what}", m)
            check(f"with another {what} than listed it is a death like any",
                  r.returncode == 1 and
                  "verdict: FAIL — 1 forked sim thread(s) died" in r.stdout,
                  f"rc={r.returncode} {r.stdout[-500:]}")

        # ...a ceiling: what the scripts do once or twice is a fault of ours when it happens all
        # the time.
        for n, code in ((2, 0), (3, 1)):
            log = tmp / f"often-{n}.log"
            write_log(log, {**CLEAN, death(): n}, ticks=1000)
            r = call(*with_faults, str(log))
            check(f"{n} listed deaths where 2 are allowed: exit {code}",
                  r.returncode == code and
                  ("allows a run 2" in r.stdout) == bool(code),
                  f"rc={r.returncode} {r.stdout[-500:]}")

        # ...and the log must bear it out where a row says so: for the same army, and not long
        # ago.
        asks = listed.replace("\t2\t-\t", "\t2\tcart of army (\\d+) lost.*army=\\1 "
                              "left(?!.*left)\t")
        register.write_text(columns + asks, encoding="utf-8")
        lost, left = "cart of army 1 lost", "army=1 left"
        for name, before, code in (
                ("borne-out", [lost, left], 0), ("nothing-lost", [left], 1),
                ("the-other-lost", ["cart of army 0 lost", left], 1)):
            r = with_log(name, *before, death())
            check(f"the log is asked ({name}): exit {code}",
                  r.returncode == code and
                  ("the log does not show" in r.stdout) == bool(code),
                  f"rc={r.returncode} {r.stdout[-600:]}")
        old = tmp / "long-ago.log"
        old.write_text("\n".join(
            [f"{TS} [info] {lost}"]
            + [f"{TS} [info]   Tick {t}: 1s | 1 units alive" for t in range(700, 1001, 100)]
            + [f"{TS} [info] {left}", f"{TS} [error] {death()}"]) + "\n", encoding="utf-8")
        r = call(*with_faults, str(old))
        check("what was lost long ago bears nothing out",
              r.returncode == 1 and "the log does not show" in r.stdout,
              f"rc={r.returncode} {r.stdout[-500:]}")
        register.write_text(columns + listed, encoding="utf-8")

        r = call(*common, "--check", "--invariant", "threads",
                 "--faults", str(register), str(tmp / "listed.log"))
        check("without the scripts to read no death is excused",
              r.returncode == 1 and "not there to be read" in r.stdout,
              f"rc={r.returncode} {r.stdout[-500:]}")
        shipped.write_text("\n\n\n  unit:ForkThread(p.Build)\n \t find(p.Name)  \n",
                           encoding="utf-8")
        r = with_log("moved", death(line=5))
        check("a line that has moved and is indented anew is the same line",
              r.returncode == 0, f"rc={r.returncode} {r.stdout[-500:]}")
        shipped.write_text("\n\n" + "find(p.Name or '')\n", encoding="utf-8")
        r = with_log("stale")
        check("a row whose line has gone fails, with nobody dead",
              r.returncode == 1 and "take the row out" in r.stdout,
              f"rc={r.returncode} {r.stdout[-500:]}")
        r = call(*[a if a != "threads" else "critical" for a in with_faults],
                 str(tmp / "stale.log"))
        check("the critical gate does not ask about rows",
              r.returncode == 0, f"rc={r.returncode} {r.stdout[-300:]}")
        register.write_text(columns + listed.replace("\tseen", "\t"),
                            encoding="utf-8")
        r = with_log("bare")
        check("a row without its evidence is refused",
              r.returncode != 0 and "filled columns" in r.stderr,
              f"rc={r.returncode} {r.stderr[-300:]}")

        # 5. A run that ended too early has fewer errors and fails all the same.
        short = tmp / "short.log"
        write_log(short, {k: 1 for k in CLEAN}, ticks=400)
        r = call(*common, "--check", str(short))
        check("short run FAILS against the tick floor", r.returncode == 1,
              f"rc={r.returncode} {r.stdout[-300:]}")
        check("short run says how far it got",
              "reached tick 400 of 1000" in r.stdout, r.stdout[-400:])
        r = call("--profile", "fixture", "--check", str(short))
        check("short run passes when nobody asked for a tick floor",
              r.returncode == 0, f"rc={r.returncode} {r.stdout[-300:]}")

        # 5b. An empty log passes only if no number of ticks was asked for.
        empty = tmp / "empty.log"
        empty.write_text(f"{TS} [info] booting\n", encoding="utf-8")
        r = call("--profile", "fixture", "--check", str(empty))
        check("an empty log passes when no floor is asked",
              r.returncode == 0, f"rc={r.returncode}")

        # 6. A match that was over may be shorter.
        won = tmp / "won.log"
        write_log(won, CLEAN, ticks=400)
        won.write_text(
            won.read_text(encoding="utf-8") + f"{TS} [info] Game over: one "
            "team remains — victory declared\n", encoding="utf-8")
        r = call(*common, "--check", str(won))
        check("a self-ended game at tick 400 passes the 1000 floor",
              r.returncode == 0, f"rc={r.returncode} {r.stdout[-400:]}")

        # 7. The list, with its totals.
        r = call(*common, str(clean))
        check("inventory exits 0", r.returncode == 0, f"rc={r.returncode}")
        check("inventory prints totals first",
              "lines scanned:" in r.stdout and "buckets:" in r.stdout,
              r.stdout[:400])
        check("inventory ranks by count with the top-bucket share",
              "top bucket:" in r.stdout and
              "Shield collision projectile checking collision! Fix me!" in
              r.stdout, r.stdout[:600])
        check("inventory reports the invariants as samples, not verdicts",
              "forked-thread deaths: 0" in r.stdout and
              "[critical] raises:     0" in r.stdout and
              "not a gate" in r.stdout, r.stdout[:600])
        # Also without --min-ticks.
        r = call("--profile", "fixture", str(clean))
        check("inventory works with no --min-ticks",
              r.returncode == 0 and "--min-ticks N" in r.stdout,
              f"rc={r.returncode} {r.stdout[-300:]}")

        # 7b. Errors that differ only in the unit or in the way are one: see KEY_REWRITES.
        sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
        import error_budget as eb  # noqa: E402
        variants = [
            "[ai-fac] factory #12 LOST queued build 'uel0001' (source=platoon:Stop)",
            "[ai-fac] factory #7 LOST queued build 'ues0103' (source=platoon:Stop)",
            "[ai-fac] factory #3 LOST queued build 'uea0102' (source=platoon:Stop)",
            "[ai-fac] factory #9 LOST queued build 'dea0202' (source=platoon:Stop)",
        ]
        collapsed = {eb.bucket_key(v) for v in variants}
        check("blueprint variants collapse to ONE [ai-fac] key",
              len(collapsed) == 1, f"got {len(collapsed)}: {sorted(collapsed)}")
        sources = ["platoon:Stop", "IssueStop", "IssueClearCommands",
                   "unit:Stop", "route_command:Stop", "scheduled:Stop"]
        src_keys = {eb.bucket_key(
            f"[ai-fac] factory #4 LOST queued build 'uel0001' (source={s})")
            for s in sources}
        check(f"{len(sources)} source= call paths collapse to ONE key",
              len(src_keys) == 1 and src_keys <= collapsed,
              f"got {len(src_keys)}: {sorted(src_keys)}")
        elsewhere = {eb.bucket_key(f"[whatever] something failed (source={s})")
                     for s in ("IssueStop", "platoon:Stop")}
        check("source= outside the [ai-fac] key is NOT rewritten",
              len(elsewhere) == 2, f"got {sorted(elsewhere)}")
        pairs = [("ueb0101", "uel0201"), ("ueb0102", "uea0103"),
                 ("ueb0103", "ues0103"), ("ueb0103", "ues0203"),
                 ("ueb0101", "uel0107")]
        lobby = {eb.bucket_key(
            f"[ai-fac] lobby rules blocked factory #{i} '{f}' building "
            f"'{t}' — order dropped") for i, (f, t) in enumerate(pairs)}
        check("lobby-rules blueprint pairs collapse to ONE key",
              len(lobby) == 1, f"got {len(lobby)}: {sorted(lobby)}")
        stub = eb.bucket_key(
            "[stub] shipped Lua called UNIMPLEMENTED 'FlattenMapRect' "
            "from /lua/defaultunits.lua:176")
        check("load-bearing quoted names are NOT normalized",
              "FlattenMapRect" in stub, stub)

        # 8. Without the program: 77.
        r = call("--profile", "faf", "--run", "--check",
                 "--engine", str(tmp / "no-such-engine"))
        check("--run without an engine SKIPs with 77", r.returncode == 77,
              f"rc={r.returncode} {r.stderr[-200:]}")

    print()
    if FAILURES:
        print(f"error_budget fixtures: {len(FAILURES)} FAILED")
        for f in FAILURES:
            print(f"  - {f}")
        return 1
    print("error_budget fixtures: all cases pass")
    return 0


if __name__ == "__main__":
    sys.exit(main())
