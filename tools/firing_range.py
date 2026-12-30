#!/usr/bin/env python3
"""The firing range (tests/sim_scripts/firing_range.lua): run it, and rank what came of it.

  firing_range.py run <binary> <faf|vanilla> <folder> [--shard I/N] [--only id,id] [--seconds S] [--alone] [--trace] [--steady]
                                                                  [--at 0.65] [--crosses] [--drives] [--slope 0.3]
  firing_range.py rank <folder of faf logs> <folder of vanilla logs> [--steady <faf>,<vanilla>] [--all]

`run` needs OSC_FA_PATH with OSC_FAF_INIT or OSC_VANILLA_INIT. It writes one log a shard.

Of every weapon and target: `arrived`, the health that its shots took for what the blueprint
says they carry; `pace`, its shots for what the blueprint promises in that time. An aircraft
comes and goes, so only `arrived` counts for it.
"""
import argparse, collections, glob, os, re, statistics, subprocess, sys

HERE = os.path.dirname(os.path.abspath(__file__))
FIELDS = ("id arm category frm layer motion state radius far shots due casts hits damage one span off high ends kind "
          "loose speed first random velocity splash busy says").split()
NUMBERS = set("radius far shots due casts hits damage one span off high loose speed first random velocity splash busy".split())


def run(a):
    shard, of = map(int, a.shard.split("/"))
    only = "nil" if not a.only else "{ %s }" % ", ".join("%s = true" % i for i in a.only.split(","))
    flags = "".join(", %s = true" % n for n in ("alone", "trace", "steady", "drives", "crosses") if getattr(a, n))
    head = "RANGE = { shard = %d, of = %d, only = %s, ticks = %d, at = %g, slope = %g%s }\n" % (
        shard, of, only, round(a.seconds * 10), a.at, a.slope, flags)
    os.makedirs(a.folder, exist_ok=True)
    name = os.path.join(a.folder, "range_%s" % (("only_" + a.only.replace(",", "_"))[:60] if a.only else str(shard)))
    with open(name + ".lua", "w", encoding="utf-8") as f:
        f.write(head + open(os.path.join(HERE, "..", "tests", "sim_scripts", "firing_range.lua"), encoding="utf-8").read())
    env = dict(os.environ, OSC_SIM_SCRIPT=name + ".lua", OSC_NO_WINDOW="1")
    init = env["OSC_FAF_INIT" if a.game == "faf" else "OSC_VANILLA_INIT"]
    with open(name + ".log", "w", encoding="utf-8") as log:
        r = subprocess.run([a.binary, "--init", init, "--fa-path", env["OSC_FA_PATH"],
                            "--map", "/maps/SCMP_009/SCMP_009_scenario.lua", "--path-test"], env=env, stdout=log, stderr=log)
    text = open(name + ".log", errors="replace", encoding="utf-8").read()
    print(name, "rc", r.returncode, "rows", text.count("RANGE row|"), "ended", "RANGE finished|" in text)


def read(folder):
    rows, skipped = [], {}
    for path in sorted(glob.glob(os.path.join(folder, "range_*.log"))):
        for line in open(path, errors="replace", encoding="utf-8"):
            m = re.search(r"RANGE (row|not)\|(.*)", line)
            if not m:
                continue
            parts = m.group(2).strip().split("|")
            if m.group(1) == "not":
                skipped[(parts[0], parts[1])] = parts[3]
                continue
            r = dict(zip(FIELDS, parts))
            for k in NUMBERS:
                r[k] = float(r[k])
            rows.append(r)
    for r in rows:
        r["air"] = r["frm"] == "Air"
        fired = r["casts"] if r["kind"] == "endless" else r["shots"]
        r["fired"] = fired
        r["arrived"] = r["damage"] / (fired * r["one"]) if fired and r["one"] else 0.0
        r["pace"] = fired / r["due"] if r["due"] else 0.0
        r["share"] = r["arrived"] * (1 if r["air"] else min(r["pace"], 1))
    return rows, skipped


def role(r):
    return (r["category"], "air" if r["air"] else r["frm"], r["layer"], r["motion"])


def key(r):
    return r["id"], r["arm"], r["frm"], r["layer"], r["motion"], r["state"]


def best(rows):
    """One weapon may have been looked at in several scenes: the one of its own, the first."""
    out = {}
    for r in rows:
        out.setdefault(key(r), r)
    return out


def by_design(r, steady):
    """What of the blueprint says so, where something does."""
    enough = 0.5 if r["motion"] == "stands" else 1 / 3
    if steady is not None and steady >= max(enough, 1.5 * r["share"]):
        return "FiringRandomness %g" % r["random"]
    if r["fired"] and r["arrived"] >= enough and r["pace"] < 0.9 and r["busy"] > 0.2:
        return "its unit is Busy %d %% of the time" % (100 * r["busy"])
    if r["motion"] == "crosses" and r["velocity"] and r["share"] < 0.5 and "TrackTargetGround" not in r["says"]:
        return "%.1f s in the air; %s" % (r["far"] / r["velocity"], r["says"])
    return r["says"] if r["share"] < enough else ""


def judge(a):
    """Every row with what there is to say about it, and the games as they were read."""
    games = {}
    calm = {}
    for game, folder in zip(("faf", "vanilla"), (a.steady or "").split(",")):
        if folder:
            calm[game] = best(read(folder)[0])
    for game, folder in (("faf", a.faf), ("vanilla", a.vanilla)):
        if folder and folder != "-":
            games[game] = read(folder)
    out = []
    for game, (rows, _) in games.items():
        rows = list(best(rows).values())
        by_role = collections.defaultdict(list)
        for r in rows:
            by_role[role(r)].append(r["share"])
        other = {}
        for g2, (rows2, _) in games.items():
            if g2 != game:
                other = {(r["id"], r["arm"], r["layer"], r["motion"], r["state"]): r["share"] for r in rows2}
        for r in rows:
            r["game"] = game
            r["peers"] = statistics.median(by_role[role(r)])
            r["other"] = other.get((r["id"], r["arm"], r["layer"], r["motion"], r["state"]))
            low = 0.5 if r["motion"] == "stands" else 1 / 3
            still = calm.get(game, {}).get(key(r))
            r["steady"] = still["share"] if still else None
            r["design"] = by_design(r, r["steady"])
            r["why"] = ("silent" if not r["fired"] else "" if r["share"] >= low else "low") or (
                "slow" if not r["air"] and r["pace"] < 0.7 and r["motion"] == "stands" else
                "peers" if r["share"] < 0.5 * r["peers"] else
                "other game" if r["other"] is not None and r["share"] < 0.5 * r["other"] else "")
            if r["why"] or a.all:
                out.append(r)
    out.sort(key=lambda r: (bool(r["design"]), r["share"], r["id"], r["arm"]))
    return out, games


def rank(a):
    out, games = judge(a)
    print("%-7s %-8s %-22s %-22s %-6s %-6s %-7s %5s %5s %6s %6s %6s %7s %7s %6s %6s %6s %6s %5s  %-10s %-28s %s" % tuple(
        "game unit weapon category from at target reach far shots due hits arrived pace share peers other steady off why field ends".split()))
    for r in out:
        print("%-7s %-8s %-22s %-22s %-6s %-6s %-7s %5.0f %5.0f %6d %6.0f %6d %7.2f %7.2f %6.2f %6.2f %6s %6s %5.1f  %-10s %-28s %s %s" % (
            r["game"], r["id"], r["arm"][:22], r["category"][:22], r["frm"], r["layer"], r["motion"], r["radius"], r["far"],
            r["fired"], r["due"], r["hits"], r["arrived"], r["pace"], r["share"], r["peers"],
            "-" if r["other"] is None else "%.2f" % r["other"],
            "-" if r["steady"] is None else "%.2f" % r["steady"], r["off"], r["why"], r["design"], r["ends"],
            r["state"] + (" loose %.0f" % r["loose"] if r["loose"] else "") + (" speed %.1f" % r["speed"] if r["speed"] > 0.2 else "")))
    for game, (rows, skipped) in games.items():
        arms = {(r["id"], r["arm"]) for r in rows}
        fired = {(r["id"], r["arm"]) for r in rows if r["fired"]}
        print("%s: %d rows of %d weapons on %d units, %d of them fired; not asked: %s" % (
            game, len(rows), len(arms), len({i for i, _ in arms}), len(fired),
            dict(collections.Counter(skipped.values()))))
        never = sorted("%s:%s" % k for k in arms - fired)
        if never:
            print("  never fired:", " ".join(never))


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    s = p.add_subparsers(dest="what", required=True)
    q = s.add_parser("run")
    for n in ("binary", "game", "folder"):
        q.add_argument(n)
    q.add_argument("--shard", default="0/1")
    q.add_argument("--only")
    q.add_argument("--seconds", type=float, default=60)
    q.add_argument("--alone", action="store_true", help="only the weapon that is asked is switched on")
    q.add_argument("--trace", action="store_true", help="every shot and where it ends")
    q.add_argument("--steady", action="store_true", help="without FiringRandomness")
    q.add_argument("--at", type=float, default=0.65, help="how much of its reach a weapon has to the target")
    q.add_argument("--drives", action="store_true", help="the shooter goes to and fro as well")
    q.add_argument("--crosses", action="store_true", help="at targets that cross as well")
    q.add_argument("--slope", type=float, default=0, help="the land rises that much with every ogrid from the shooter on")
    q = s.add_parser("rank")
    q.add_argument("faf")
    q.add_argument("vanilla", nargs="?")
    q.add_argument("--steady", help="folders of runs with --steady, to tell what is scatter")
    q.add_argument("--all", action="store_true")
    a = p.parse_args()
    run(a) if a.what == "run" else rank(a)


if __name__ == "__main__":
    main()
