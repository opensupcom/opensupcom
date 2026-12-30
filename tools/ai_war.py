#!/usr/bin/env python3
"""Runs a long match of AIs against each other and says whether they really play.

    python3 tools/ai_war.py                       # Seton's Clutch, 72,000 ticks
    python3 tools/ai_war.py --ticks 30000 --map /maps/SCMP_039/SCMP_039_scenario.lua
    python3 tools/ai_war.py --json /tmp/war.json  # also as a file for programs

The number of units says little: two armies that never fight look healthy, too. So
it reports

  * who has won, and when
  * how many units have died, and from when on
  * when each army had its first unit of each tech level, and its first experimental
  * whether anything stands still, the match or an army
  * what the scripts complained about, with numbers

Exit codes: 0 somebody has won, 1 nobody within these ticks, 2 it stood still or
crashed.
"""

import argparse
import collections
import json
import os
import re
import signal
import subprocess
import sys
import time

REPO = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
DEFAULT_FA = os.environ.get("OSC_FA_PATH", "OSC_FA_PATH-is-not-set")
DEFAULT_INIT = os.environ.get("OSC_FAF_INIT", "OSC_FAF_INIT-is-not-set")
# Large enough that the AI has to go through the tech levels.
DEFAULT_MAP = "/maps/SCMP_009/SCMP_009_scenario.lua"

TICKS_PER_SECOND = 10

RE_TICK = re.compile(
    r"Tick (\d+): ([\d.]+)s \| (\d+) units alive")
RE_ARMY = re.compile(
    r"army (\d+): units=(\d+) idle=(\d+) building=(\d+) platoons=(\d+) "
    r"pool=(\d+)(?: \(live=\d+ dead=\d+ foreign=\d+\))? "
    r"\| mass ([-\d.]+)/([-+\d.]+) energy ([-\d.]+)/([-+\d.]+)")
RE_TECH = re.compile(
    r"army (\d+) tech: T1=(\d+) T2=(\d+) T3=(\d+) XP=(\d+) ACU=(\d+) "
    r"other=(\d+)")
RE_CMDS = re.compile(
    r"army (\d+) cmds: total=(\d+) last='([^']*)'@tick(\d+)")
RE_SCORE = re.compile(
    r"army (\d+) score: built=(\d+) killed=(\d+) lost=(\d+)")
RE_OVER = re.compile(r"Game Over at tick (\d+) \(([\d.]+)s\): (.+?) ===")
RE_SURVIVING = re.compile(r"Army (\d+) \((\w+)\): (\d+) units surviving")
RE_LEVEL = re.compile(r"^\[[^\]]*\] \[(\w+)\] (.*)$")

TIERS = ["T1", "T2", "T3", "XP", "ACU"]


def normalise(msg):
    """A line of the log without its numbers, to count equal ones."""
    msg = re.sub(r"#?\b\d+(\.\d+)?\b", "N", msg)
    return msg[:160]


class War:
    def __init__(self):
        self.ticks = 0
        self.game_seconds = 0.0
        self.units_alive = 0
        self.peak_units = 0
        self.winner = None
        self.win_tick = None
        self.no_winner = False
        # per army
        self.armies = collections.defaultdict(dict)
        self.score = collections.defaultdict(dict)      # army -> built/killed/lost
        self.peak_building = collections.defaultdict(int)
        self.first_kill_tick = {}
        self.last_acu = {}           # army -> living commanders, last sample
        self.cmds = {}               # army -> (total, last_kind, last_tick)
        self.cmd_silent_since = {}   # army -> tick its command total froze
        self.tech_first_seen = collections.defaultdict(dict)  # army -> tier -> tick
        self.tech_peak = collections.defaultdict(
            lambda: collections.defaultdict(int))
        self.history = []           # (tick, {army: units})
        self.surviving = {}
        # health
        self.messages = collections.Counter()
        self.runaway = []
        self.off_map = 0
        self.stalled_at = None
        self.ai_stalled_at = None    # AI stopped playing, sim still ticking
        self._quiet_since = None     # tick at which built/killed last moved
        self._last_progress = None

    def feed(self, line):
        m = RE_TICK.search(line)
        if m:
            self.ticks = int(m.group(1))
            self.game_seconds = float(m.group(2))
            self.units_alive = int(m.group(3))
            self.peak_units = max(self.peak_units, self.units_alive)
            self.history.append((self.ticks, {}))
            return

        m = RE_ARMY.search(line)
        if m:
            a = int(m.group(1))
            self.armies[a] = {
                "units": int(m.group(2)), "idle": int(m.group(3)),
                "building": int(m.group(4)), "platoons": int(m.group(5)),
                "pool": int(m.group(6)),
                "mass": float(m.group(7)), "mass_trend": float(m.group(8)),
                "energy": float(m.group(9)), "energy_trend": float(m.group(10)),
            }
            self.peak_building[a] = max(self.peak_building[a],
                                        int(m.group(4)))
            if self.history:
                self.history[-1][1][a] = int(m.group(2))
            return

        m = RE_CMDS.search(line)
        if m:
            a = int(m.group(1))
            total = int(m.group(2))
            prev = self.cmds.get(a)
            if prev and prev[0] == total:
                self.cmd_silent_since.setdefault(a, prev[2])
            else:
                self.cmd_silent_since.pop(a, None)
            self.cmds[a] = (total, m.group(3), int(m.group(4)))
            return

        m = RE_SCORE.search(line)
        if m:
            a = int(m.group(1))
            killed = int(m.group(3))
            if killed > 0 and a not in self.first_kill_tick:
                self.first_kill_tick[a] = self.ticks
            self.score[a] = {"built": int(m.group(2)), "killed": killed,
                             "lost": int(m.group(4))}
            # Was anything built or killed? An AI that has stopped lets the ticks go on.
            sig = tuple(sorted(
                (k, v["built"], v["killed"]) for k, v in self.score.items()))
            if sig != self._last_progress:
                self._last_progress = sig
                self._quiet_since = self.ticks
            return

        m = RE_TECH.search(line)
        if m:
            a = int(m.group(1))
            for tier, val in zip(TIERS, (int(m.group(i)) for i in (2, 3, 4, 5, 6))):
                if val > 0 and tier not in self.tech_first_seen[a]:
                    self.tech_first_seen[a][tier] = self.ticks
                self.tech_peak[a][tier] = max(self.tech_peak[a][tier], val)
            self.last_acu[a] = int(m.group(6))
            return

        m = RE_OVER.search(line)
        if m:
            self.win_tick = int(m.group(1))
            self.winner = m.group(3).strip()
            return

        if "tick limit reached, no winner" in line:
            self.no_winner = True
            return

        m = RE_SURVIVING.search(line)
        if m:
            self.surviving[int(m.group(1))] = int(m.group(3))
            return

        if "[runaway-thread]" in line:
            self.runaway.append(line.strip())
            return
        if "[off-map]" in line:
            self.off_map += 1

        m = RE_LEVEL.match(line.rstrip())
        if m and m.group(1) in ("warning", "error", "critical"):
            self.messages[(m.group(1), normalise(m.group(2)))] += 1


def run(args):
    binary = os.path.join(REPO, args.binary)
    if not os.path.exists(binary):
        sys.exit(f"binary not found: {binary} (build it first)")

    cmd = [binary,
           "--init", args.init,
           "--fa-path", args.fa_path,
           "--map", args.map,
           "--ai-skirmish",
           "--ticks", str(args.ticks),
           "--ai-personality", args.ai,
           "--log-level", args.log_level]

    # --profile runs no Lua and does not disturb the match, unlike --probes.
    if args.profile:
        cmd.append("--profile")

    env = dict(os.environ)
    env.setdefault("OSC_RUNAWAY_WATCHDOG", "10000000")

    # They run Lua, take time and spoil a Lua profile. Nothing here reads them.
    if args.probes:
        env["OSC_AI_PROBES"] = "1"
        print("  deep Lua probes: ON — do not quote tick rates from this run")
    else:
        env.pop("OSC_AI_PROBES", None)

    war = War()
    started = time.time()
    last_tick_at = started
    last_tick = 0

    print(f"$ {' '.join(cmd)}")
    print(f"  log: {args.log}")
    print()

    proc = subprocess.Popen(cmd, stdout=subprocess.PIPE,
                            stderr=subprocess.STDOUT, text=True,
                            bufsize=1, env=env)
    killed = False
    with open(args.log, "w", encoding="utf-8") as logf:
        try:
            for line in proc.stdout:
                logf.write(line)
                war.feed(line)

                if war.ticks > last_tick:
                    last_tick, last_tick_at = war.ticks, time.time()
                    if args.progress:
                        per = "  ".join(
                            f"A{a}:{d['units']}" for a, d in
                            sorted(war.armies.items()))
                        tech = "  ".join(
                            f"A{a}:" + "/".join(
                                str(war.tech_peak[a][t]) for t in TIERS)
                            for a in sorted(war.tech_peak))
                        bld = "  ".join(
                            f"A{a}:{d['building']}" for a, d in
                            sorted(war.armies.items()))
                        kills = "  ".join(
                            f"A{a}:{s['killed']}/{s['lost']}" for a, s in
                            sorted(war.score.items()))
                        print(f"  tick {war.ticks:>6}  "
                              f"{war.game_seconds/60:5.1f} min  "
                              f"units {war.units_alive:>4}  {per}   "
                              f"building {bld}   "
                              f"kills/losses {kills}   "
                              f"tech(T1/T2/T3/XP) {tech}", flush=True)

                # Nothing happens any more, so there is no need to wait for the end.
                if (args.ai_stall_ticks and war._quiet_since is not None
                        and war.ticks - war._quiet_since >= args.ai_stall_ticks):
                    war.ai_stalled_at = war._quiet_since
                    print(f"\n  !! AI STALLED: nothing built or killed by "
                          f"anyone for {args.ai_stall_ticks:,} ticks "
                          f"(since tick {war._quiet_since:,})", flush=True)
                    proc.send_signal(signal.SIGKILL)
                    killed = True
                    break

                # No line for so long: the simulation stands still.
                if time.time() - last_tick_at > args.stall_seconds:
                    war.stalled_at = last_tick
                    print(f"\n  !! STALLED: no tick progress for "
                          f"{args.stall_seconds}s (last tick {last_tick})",
                          flush=True)
                    proc.send_signal(signal.SIGKILL)
                    killed = True
                    break
        except KeyboardInterrupt:
            proc.send_signal(signal.SIGKILL)
            killed = True

    proc.wait()
    war.wall_seconds = time.time() - started
    war.killed = killed
    return war


def report(war, args):
    def hr(t=""):
        print(f"\n{'=' * 72}\n{t}" if t else "=" * 72)

    hr("AI WAR REPORT")
    print(f"  map              {args.map}")
    print(f"  AI personality   {args.ai} (both armies)")
    print(f"  ticks run        {war.ticks:,} of {args.ticks:,}"
          f"   ({war.game_seconds/60:.1f} min of game time)")
    print(f"  wall clock       {war.wall_seconds/60:.1f} min"
          f"   ({war.ticks/max(war.wall_seconds,1e-9):.0f} ticks/s)")

    if war.stalled_at is not None:
        outcome, code = f"SIM STALLED at tick {war.stalled_at}", 2
    elif war.ai_stalled_at is not None:
        outcome, code = (f"AI STOPPED PLAYING at tick {war.ai_stalled_at:,} "
                         f"(nothing built or killed after that)"), 2
    elif war.winner:
        outcome, code = f"{war.winner} at tick {war.win_tick}", 0
    elif war.killed:
        outcome, code = "killed before finishing", 2
    else:
        outcome, code = "no winner within the tick limit", 1
    print(f"  outcome          {outcome}")

    hr("DID THEY FIGHT?")
    if war.history:
        peak = max(u for _, d in war.history for u in d.values()) if any(
            d for _, d in war.history) else 0
        print(f"  peak units (either army)   {peak}")
    print(f"  peak units (both armies)   {war.peak_units}")
    if war.surviving:
        for a, n in sorted(war.surviving.items()):
            print(f"  army {a} surviving          {n}")
    # The program's own totals, because two armies of the same size may have lost very different
    # numbers.
    total_kills = sum(s.get("killed", 0) for s in war.score.values())
    for a in sorted(war.score):
        s_ = war.score[a]
        first = war.first_kill_tick.get(a)
        when = f"first kill at tick {first:,}" if first else "NEVER KILLED ANYTHING"
        print(f"  army {a}: built {s_['built']:<6} killed {s_['killed']:<6} "
              f"lost {s_['lost']:<6} peak-building {war.peak_building[a]:<4} "
              f"({when})")
    if total_kills == 0:
        print("  >> NO UNIT WAS KILLED BY ANYONE. The armies never fought.")
    # With nothing being built for the whole match production has stopped.
    idle_armies = [a for a in war.peak_building if war.peak_building[a] == 0]
    if idle_armies:
        print(f"  >> army/armies {idle_armies} NEVER had a unit under "
              f"construction")

    if war.cmds:
        print("\n  AI ACTIVITY — orders accepted by each army")
        for a in sorted(war.cmds):
            total, kind, tick = war.cmds[a]
            quiet = war.cmd_silent_since.get(a)
            note = (f"NO ORDER SINCE tick {tick:,}" if quiet is not None
                    else "still issuing")
            print(f"  army {a}: {total:,} orders, last '{kind}' at "
                  f"tick {tick:,} — {note}")

    hr("TECH TREE")
    print("  first tick each tier was fielded, and the peak count held")
    for a in sorted(set(war.tech_first_seen) | set(war.tech_peak)):
        first = war.tech_first_seen[a]
        parts = []
        for t in TIERS:
            if t in first:
                parts.append(f"{t}@{first[t]:,}(max {war.tech_peak[a][t]})")
            else:
                parts.append(f"{t}:never")
        print(f"  army {a}   " + "  ".join(parts))
    dead_cdr = [a for a in war.tech_peak
                if war.tech_peak[a]["ACU"] > 0 and war.armies.get(a)
                and war.last_acu.get(a) == 0]
    if dead_cdr:
        print(f"  >> army/armies {dead_cdr} ended with NO LIVING COMMANDER "
              f"while the run continued — the default victory mode is "
              f"Demoralization, so that game was already over and victory "
              f"detection did not fire")
    reached_xp = [a for a in war.tech_peak if war.tech_peak[a]["XP"] > 0]
    if reached_xp:
        print(f"  experimentals fielded by army(s): "
              f"{', '.join(map(str, sorted(reached_xp)))}")
    else:
        print("  NO EXPERIMENTALS were fielded by anyone")

    hr("ECONOMY (last sample)")
    for a, d in sorted(war.armies.items()):
        print(f"  army {a}   units={d['units']:<5} idle={d['idle']:<5} "
              f"building={d['building']:<4} platoons={d['platoons']:<4} "
              f"pool={d['pool']:<5} "
              f"mass {d['mass']:.0f}/{d['mass_trend']:+.1f}  "
              f"energy {d['energy']:.0f}/{d['energy_trend']:+.1f}")

    hr("HEALTH")
    print(f"  runaway threads  {len(war.runaway)}")
    for r in war.runaway[:5]:
        print(f"    {r[:150]}")
    print(f"  off-map units    {war.off_map}")
    if war.messages:
        print(f"  distinct warning/error shapes: {len(war.messages)}")
        for (lvl, msg), n in war.messages.most_common(args.top):
            print(f"    {n:>6}  [{lvl}] {msg}")
    else:
        print("  no warnings or errors")

    hr()
    if args.json:
        with open(args.json, "w", encoding="utf-8") as f:
            json.dump({
                "map": args.map, "ai_personality": args.ai,
                "ticks_run": war.ticks,
                "ticks_requested": args.ticks,
                "game_minutes": round(war.game_seconds / 60, 1),
                "wall_minutes": round(war.wall_seconds / 60, 1),
                "winner": war.winner, "win_tick": war.win_tick,
                "stalled_at": war.stalled_at,
                "ai_stalled_at": war.ai_stalled_at,
                "peak_units": war.peak_units,
                "surviving": war.surviving,
                "tech_first_seen": {str(a): v for a, v in
                                    war.tech_first_seen.items()},
                "tech_peak": {str(a): dict(v) for a, v in
                              war.tech_peak.items()},
                "last_acu": {str(a): v for a, v in war.last_acu.items()},
                "commands": {str(a): {"total": v[0], "last_kind": v[1],
                                      "last_tick": v[2]}
                             for a, v in war.cmds.items()},
                "armies": {str(a): d for a, d in war.armies.items()},
                "score": {str(a): d for a, d in war.score.items()},
                "peak_building": {str(a): v for a, v in
                                  war.peak_building.items()},
                "first_kill_tick": {str(a): v for a, v in
                                    war.first_kill_tick.items()},
                "runaway_threads": war.runaway,
                "off_map": war.off_map,
                "messages": [{"level": l, "message": m, "count": n}
                             for (l, m), n in war.messages.most_common()],
                "exit_code": code,
            }, f, indent=2)
        print(f"wrote {args.json}")
    return code


def _suffixed(path, tag):
    """foo.log -> foo.tech.log, one for each run."""
    if not path:
        return path
    root, dot, ext = path.rpartition(".")
    return f"{root}.{tag}.{ext}" if dot else f"{path}.{tag}"


def sweep_table(results):
    """Compares the personalities. First when each had its first experimental, beside its first
    of TECH3: one that has the one and never the other lacks something else than an economy.
    """
    print(f"\n{'=' * 72}\nSWEEP COMPARISON\n{'=' * 72}")
    print(f"  {'AI':<16} {'ticks':>7} {'t/s':>5} {'winner':>8} {'peak':>5} "
          f"{'T3@':>8} {'XP@':>8} {'XPmax':>5}")
    for ai, war in results:
        rate = war.ticks / war.wall_seconds if war.wall_seconds else 0
        def earliest(tier):
            seen = [f[tier] for f in war.tech_first_seen.values() if tier in f]
            return f"{min(seen):,}" if seen else "never"
        xp_max = max([p["XP"] for p in war.tech_peak.values()] or [0])
        print(f"  {ai:<16} {war.ticks:>7,} {rate:>5.0f} "
              f"{str(war.winner or '-'):>8} {war.peak_units:>5} "
              f"{earliest('T3'):>8} {earliest('XP'):>8} {xp_max:>5}")
    if all(max([p["XP"] for p in w.tech_peak.values()] or [0]) == 0
           for _, w in results):
        print("\n  NO personality fielded an experimental. That is now a "
              "property of the ENGINE or the map/tick budget, not of one AI.")


def main():
    ap = argparse.ArgumentParser(
        description=__doc__,
        formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--map", default=DEFAULT_MAP,
                    help="scenario path inside the VFS (default: Seton's Clutch)")
    ap.add_argument("--ticks", type=int, default=72000,
                    help="tick cap; 72000 = 2 hours of game time (default)")
    ap.add_argument("--ai", default="adaptive",
                    help="AI personality for BOTH armies. Accepts a "
                         "COMMA-SEPARATED LIST (e.g. --ai tech,turtle) to run "
                         "each in turn and print a comparison table at the "
                         "end — that is how to ask 'which personality actually "
                         "fields experimentals?'. FAF ships easy, "
                         "medium, adaptive, rush, turtle, tech, random, plus "
                         "sorian/sorianrush/sorianair/sorianwater/"
                         "sorianturtle/sorianadaptive; a 'cheat' suffix "
                         "(e.g. adaptivecheat) turns on AIUtils.SetupCheat. "
                         "There is no 'hard': Difficulty is campaign-only and "
                         "no skirmish AI code reads it.")
    ap.add_argument("--probes", action="store_true",
                    help="enable the deep per-army Lua diagnostics "
                         "(OSC_AI_PROBES=1). Off by default: they execute Lua "
                         "via do_string, cost ~4%% of wall clock, and dominate "
                         "any Lua profile. Nothing this script parses comes "
                         "from them.")
    ap.add_argument("--init", default=DEFAULT_INIT)
    ap.add_argument("--fa-path", default=DEFAULT_FA)
    ap.add_argument("--binary", default="build-rel/opensupcom",
                    help="relative to the repo root")
    ap.add_argument("--log", default="/tmp/ai_war.log")
    ap.add_argument("--json", default="")
    ap.add_argument("--log-level", default="info",
                    help="engine log level; debug writes tens of MB on a long "
                         "run and the report needs only info")
    ap.add_argument("--ai-stall-ticks", type=int, default=6000,
                    help="abort once nothing has been built or killed by "
                         "anyone for this many ticks (0 disables). The sim "
                         "keeps ticking when the AI gives up, so this is the "
                         "only way to notice without waiting out the cap.")
    ap.add_argument("--stall-seconds", type=int, default=300,
                    help="wall seconds with no tick progress before calling it "
                         "a stall and killing the run")
    ap.add_argument("--profile", action="store_true",
                    help="pass --profile to the engine for the per-zone frame "
                         "breakdown (Sim::threads / Sim::entities / ...). "
                         "Cheap; unlike --probes it does NOT invalidate tick "
                         "rates. OSC_LUA_PROFILE=<start>,<ticks> is inherited "
                         "from the environment and adds the per-function Lua "
                         "profile over that window.")
    ap.add_argument("--top", type=int, default=15,
                    help="how many distinct message shapes to list")
    ap.add_argument("--no-progress", dest="progress", action="store_false",
                    help="suppress the per-interval progress lines")
    args = ap.parse_args()

    # Each personality is a run of its own, as if it had been asked for alone, and then there is
    # a table.
    personalities = [a.strip() for a in args.ai.split(",") if a.strip()]
    if len(personalities) == 1:
        war = run(args)
        sys.exit(report(war, args))

    results = []
    base_log, base_json = args.log, args.json
    worst = 0
    for i, ai in enumerate(personalities):
        args.ai = ai
        # With files of its own.
        args.log = _suffixed(base_log, ai)
        args.json = _suffixed(base_json, ai) if base_json else ""
        print(f"\n{'#' * 72}\n# SWEEP {i + 1}/{len(personalities)}: --ai {ai}\n{'#' * 72}")
        war = run(args)
        rc = report(war, args)
        worst = max(worst, rc)
        results.append((ai, war))

    sweep_table(results)
    sys.exit(worst)


if __name__ == "__main__":
    main()
