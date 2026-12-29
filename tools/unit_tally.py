#!/usr/bin/env python3
r"""What every type of unit did in computer matches, and which of them look broken.

First play matches with the tally on (sim/combat_tally.hpp), one file a match:

    OSC_COMBAT_TALLY=/tmp/faf_1.tsv opensupcom --init <init> --map <map> --ai-skirmish \
        --ai-armies 8 --army-factions 1,1,2,2,3,3,4,4 --army-teams 2,3,2,3,2,3,2,3 --ticks 36000

then hand them over by game:

    python3 tools/unit_tally.py --game faf /tmp/faf_*.tsv --game vanilla /tmp/van_*.tsv

It prints the suspicions first, then every armed unit and every weapon that did something,
then who was never built. A suspicion is a question, not a verdict: the computer may not know
how to use the unit, and a unit may be meant to be weak.
"""
import argparse
import collections
import re
import statistics
import sys

FEW = 10  # fewer units than this say nothing
MET = 20  # ticks with a target for each unit; with fewer it has not met an enemy

DID = ("targets ticks shots children casts arrived arrived_shields kills kill_mass land seabed sub water "
       "air buildings shields things friendly").split()
LIVES = "finished alive lost unfinished otherwise looks idle forward".split()
LAYERS = "land seabed sub water air".split()
VAIN = 200  # shots at one kind of target that say something when none of them hits
SHOTS = ("Projectile", "ProjectileUnderwater")  # what a defence against missiles or torpedoes is to hit


def number(text):
    try:
        return float(text)
    except ValueError:
        return 0.0


def pairs(text):
    return {k: float(v) for k, _, v in (p.partition("=") for p in text.split())}


class Unit:
    def __init__(self, cells):
        (self.id, _, _, _, _, _, _, _, _, name, self.faction, mass, _, _, health, self.motion, categories) = cells
        self.name = re.sub(r"<LOC [^>]*>", "", name).strip(" |") or self.id
        self.mass, self.health = number(mass), number(health)
        self.categories = set(categories.split())
        for key in LIVES:
            setattr(self, key, 0.0)
        self.weapons = {}  # label -> Weapon
        self.other = {}  # what its death or its script did

    def tier(self):
        for word, short in (("EXPERIMENTAL", "XP"), ("TECH3", "T3"), ("TECH2", "T2"), ("TECH1", "T1")):
            if word in self.categories:
                return short
        return "ACU" if "COMMAND" in self.categories else "-"

    def role(self):
        """What it is for, to compare it with its like in the other factions."""
        c = self.categories
        if c & {"COMMAND", "SUBCOMMANDER"}:
            return "commander"
        if "STRUCTURE" in c:
            words = ("NUKE nuke", "ANTIMISSILE antimissile", "SILO missile", "ARTILLERY artillery", "ANTIAIR anti-air",
                     "ANTINAVY anti-navy", "DIRECTFIRE direct fire")
            where = "building"
        elif "AIR" in c:
            words = ("GROUNDATTACK gunship", "ANTINAVY torpedo bomber", "BOMBER bomber", "TRANSPORTATION transport",
                     "ANTIAIR fighter", "SCOUT scout")
            where = "air"
        elif "NAVAL" in c:
            words = ("NUKE nuke", "BATTLESHIP battleship", "CARRIER carrier", "CRUISER cruiser", "DESTROYER destroyer",
                     "FRIGATE frigate", "SUBMERSIBLE submarine")
            where = "naval"
        else:
            words = ("ENGINEER engineer", "SCOUT scout", "SILO missile", "ARTILLERY artillery", "DIRECTFIRE direct fire",
                     "ANTIAIR anti-air", "INDIRECTFIRE indirect fire")
            where = "land"
        return where + " " + next((w.partition(" ")[2] for w in words if w.partition(" ")[0] in c), "other")

    def off(self):
        return sum(w.off() for w in self.weapons.values())

    def met(self):
        """It had somebody to shoot at, for long enough to do something."""
        ticks = max((w.did["ticks"] for w in self.weapons.values() if w.real()), default=0)
        return ticks >= MET * self.finished

    def per_mass(self):
        return self.off() / (self.finished * self.mass) if self.finished and self.mass else 0.0


class Weapon:
    def __init__(self, label, cells=None):
        self.label = label
        c = dict(zip(("category range_category damage radius pulses initial rate salvo range min_range manual on_death dummy "
                      "counted nuke_inner nuke_outer projectile beam_life collision_delay enabled_by layers not_at only_at").split(),
                     cells or []))
        self.bp = c
        self.promise = (number(c.get("damage", "")) * max(1.0, number(c.get("pulses", ""))) + number(c.get("initial", "")) +
                        number(c.get("nuke_inner", "")))
        self.did = dict.fromkeys(DID, 0.0)
        self.ended = collections.Counter()
        self.waits = collections.Counter()
        self.against = collections.defaultdict(lambda: [0.0, 0.0])  # "whom:layer" -> shots, and those that hit it

    def in_vain(self):
        """The kinds of target it shot at many times and practically never hit, the worst
        first. A shot at a shot does not count: what a defence hit stands in how its own
        ended. Nor does a shell with a fuse, which goes off beside its target.
        """
        if self.ended["Air"] > sum(self.ended.values()) / 2:
            return []
        return sorted(((n, hit, whom) for whom, (n, hit) in self.against.items()
                       if n >= VAIN and hit < 0.02 * n and whom and "_proj" not in whom and whom != "ground"), reverse=True)

    def at(self):
        """Whom it shot at most, for the text."""
        most = sorted(((n, hit, whom) for whom, (n, hit) in self.against.items()), reverse=True)[:3]
        return "; at " + ", ".join(f"{whom.rsplit('/', 1)[-1]} {n:.0f} ({hit:.0f} hit)" for n, hit, whom in most) if most else ""

    def real(self):
        """Something that is meant to hurt, and that the unit has without an upgrade or an
        order.
        """
        b = self.bp
        return bool(b) and self.promise > 0 and not any(b.get(k) for k in ("on_death", "dummy", "enabled_by", "manual"))

    def fired(self):
        return self.did["shots"] + self.did["casts"]

    def promised(self):
        return self.fired() * self.promise

    def off(self):
        return sum(self.did[k] for k in LAYERS) + self.did["shields"]

    def arrived(self):
        return self.did["arrived"] + self.did["arrived_shields"]

    def defence(self):
        """It shoots at missiles or torpedoes, not at units."""
        return "Countermeasure" in self.bp.get("range_category", "") or self.bp.get("category") == "Defense"

    def success(self):
        """The share of what it promised that arrived; for a defence against shots, of its
        shots that hit one.
        """
        if self.defence():
            ends = sum(self.ended.values())
            return sum(self.ended[k] for k in SHOTS) / ends if ends else 0.0
        return self.arrived() / self.promised() if self.promised() else 0.0


def read(files):
    units, matches = {}, []
    for file in files:
        rows = [line.rstrip("\n").split("\t") for line in open(file, encoding="utf-8", errors="replace")]
        match = {"file": file, "armies": []}
        seen = set()
        for kind, *cells in rows:
            if kind == "match":
                match.update(c.partition("=")[::2] for c in cells)
            elif kind == "army":
                match["armies"].append(dict(c.partition("=")[::2] for c in cells[1:]))
            elif kind == "unit":
                if cells[0] not in units:
                    units[cells[0]] = Unit(cells)
                unit = units[cells[0]]
                for k, v in zip(LIVES, cells[1:]):
                    setattr(unit, k, getattr(unit, k) + number(v))
            elif kind == "weapon":
                label = cells[1] or "?"
                old = units[cells[0]].weapons.get(label)
                # Several of one name are one row; the strongest speaks for them.
                new = Weapon(label, cells[2:])
                if old is None or ((cells[0], label) in seen and new.promise > old.promise):
                    if old:
                        new.did, new.ended, new.waits, new.against = old.did, old.ended, old.waits, old.against
                    units[cells[0]].weapons[label] = new
                seen.add((cells[0], label))
            elif kind == "did":
                unit = units.get(cells[0])
                if not unit:
                    continue
                where = unit.other if cells[1].startswith("(") else unit.weapons
                weapon = where.setdefault(cells[1], Weapon(cells[1]))
                for k, v in zip(DID, cells[2:]):
                    weapon.did[k] += number(v)
                weapon.ended.update(pairs(cells[2 + len(DID)]))
                weapon.waits.update(pairs(cells[3 + len(DID)]))
                for part in cells[4 + len(DID)].split() if len(cells) > 4 + len(DID) else ():
                    whom, _, counts = part.rpartition("=")
                    n, _, hit = counts.partition("/")
                    weapon.against[whom][0] += number(n)
                    weapon.against[whom][1] += number(hit)
        matches.append(match)
    return units, matches


def buildable(u):
    return any(c.startswith("BUILTBY") for c in u.categories) or "COMMAND" in u.categories


def armed(u):
    return any(w.real() for w in u.weapons.values())


def hurts(u):
    """It is there to hurt units; what only stops missiles or torpedoes is judged by its shots
    alone.
    """
    return any(w.real() and not w.defence() for w in u.weapons.values())


def share(a, b):
    return f"{100 * a / b:.0f} %" if b else "-"


def big(n):
    return f"{n:,.0f}"


def table(head, rows):
    print("| " + " | ".join(head) + " |")
    print("|" + "---|" * len(head))
    for r in rows:
        print("| " + " | ".join(str(c) for c in r) + " |")
    print()


def suspicions(games):
    """(rank, game, unit, weapon, what, numbers); the higher the rank, the worse."""
    found = []
    for game, (units, _) in games.items():
        others = [(g, us) for g, (us, _) in games.items() if g != game]
        roles = collections.defaultdict(list)
        for u in units.values():
            if hurts(u) and u.finished >= FEW and u.mass:
                roles[u.tier(), u.role()].append(u)
        for u in units.values():
            if not armed(u) or u.finished < FEW:
                continue
            n = (f"{u.finished:.0f} built, {u.lost:.0f} lost; idle {share(u.idle, u.looks)} of their time, "
                 f"on the enemy's half {share(u.forward, u.looks)}")
            peers = [p.per_mass() for p in roles[u.tier(), u.role()] if p.faction != u.faction]
            usual = statistics.median(peers) if peers else 0
            twin = next((us[u.id] for _, us in others if u.id in us and us[u.id].finished >= FEW), None)
            weight = u.finished * u.mass
            if not hurts(u):
                twin = None
            elif not u.met():
                if u.off() < 0.02 * u.finished * u.health:
                    found.append((0, weight, game, u, None, "never met an enemy", n))
            elif u.off() < 0.02 * u.finished * u.health:
                found.append((4, weight, game, u, None, "almost no damage",
                              f"{n}; {big(u.off())} damage in all, {u.per_mass():.2f} per mass, its like {usual:.2f}"))
            elif usual and u.per_mass() < usual / 4:
                found.append((2, weight, game, u, None, "far below its like",
                              f"{n}; {u.per_mass():.2f} damage per mass, the median of {len(peers)} others {usual:.2f}"))
            if twin and u.per_mass() < twin.per_mass() / 4:
                found.append((2, weight, game, u, None, "far below the other game",
                              f"{n}; {u.per_mass():.2f} damage per mass, there {twin.per_mass():.2f}"))
            for w in u.weapons.values():
                if not w.real():
                    continue
                ends = ", ".join(f"{k} {share(v, sum(w.ended.values()))}" for k, v in w.ended.most_common(4))
                if w.fired() >= 20 and w.success() < 0.1:
                    found.append((3, weight, game, u, w, "shoots, and little arrives",
                                  f"{big(w.fired())} shots, {share(w.success(), 1)} arrives; they end: {ends}{w.at()}"))
                elif w.in_vain():
                    found.append((3, weight, game, u, w, "shoots in vain at one kind of target",
                                  ", ".join(f"{big(n)} shots at {whom}, {big(hit)} hit" for n, hit, whom in w.in_vain()[:3]) +
                                  f"; of all its {big(w.fired())} shots {share(w.success(), 1)} arrives"))
                if w.did["ticks"] >= 200 and not w.fired():
                    waits = ", ".join(f"{k} {share(v, w.did['ticks'])}" for k, v in w.waits.most_common(3))
                    found.append((3, weight, game, u, w, "has targets and never fires",
                                  f"{big(w.did['targets'])} targets, {big(w.did['ticks'])} ticks; waits: {waits}"))
                if w.did["friendly"] > w.off() and w.did["friendly"] > 1000:
                    found.append((1, weight, game, u, w, "hits its own more than the enemy",
                                  f"{big(w.did['friendly'])} to its own, {big(w.off())} to the enemy"))
    return sorted(found, key=lambda f: (-f[0], -f[1]))


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--game", nargs="+", action="append", required=True, metavar=("NAME", "FILE"))
    args = parser.parse_args()
    games = {name: read(files) for name, *files in args.game}
    if not all(units for units, _ in games.values()):
        sys.exit("a game without a unit: the files are no tallies")

    print("## The matches\n")
    table(("game", "match", "ticks", "mass spent", "built", "lost", "won by"),
          [(g, re.sub(r".*/|\.tsv$", "", m["file"]), m["ticks"], big(sum(number(a["spent"]) for a in m["armies"])),
            big(sum(number(a["built"]) for a in m["armies"])), big(sum(number(a["lost"]) for a in m["armies"])), m.get("winner") or "-")
           for g, (_, ms) in games.items() for m in ms])

    print("## Suspicions\n")
    table(("game", "unit", "weapon", "what", "numbers"),
          [(g, f"`{u.id}` {u.faction} {u.tier()} {u.name}", w.label if w else "", what, text)
           for _, _, g, u, w, what, text in suspicions(games)])

    print("## Every armed unit\n\nDamage is what came off health and shields of the enemy.\n")
    rows = []
    for g, (units, _) in games.items():
        for u in sorted(units.values(), key=lambda u: (u.role(), u.tier(), u.faction, u.id)):
            if armed(u) and u.finished:
                off = {k: sum(w.did[k] for w in u.weapons.values()) for k in LAYERS + ["shields", "buildings", "friendly", "kills"]}
                death = sum(w.off() for w in u.other.values())
                rows.append((g, u.role(), u.tier(), u.faction, f"`{u.id}` {u.name}", f"{u.finished:.0f}", f"{u.lost:.0f}", f"{u.alive:.0f}",
                             share(u.idle, u.looks), share(u.forward, u.looks), big(u.finished * u.mass), big(u.off()), f"{u.per_mass():.2f}",
                             " ".join(f"{k} {share(off[k], u.off())}" for k in LAYERS + ["shields"] if off[k] > 0.005 * max(1, u.off())),
                             big(off["friendly"]), f"{off['kills']:.0f}", big(death)))
    table(("game", "role", "tier", "faction", "unit", "finished", "lost", "alive", "idle", "forward", "mass", "damage", "per mass", "to", "to its own",
           "kills", "by death or script"), rows)

    print("## Every weapon that had a target or shot\n")
    rows = []
    for g, (units, _) in games.items():
        for u in sorted(units.values(), key=lambda u: u.id):
            for w in u.weapons.values():
                if w.did["targets"] or w.fired():
                    rows.append((g, f"`{u.id}`", w.label, big(w.did["targets"]), big(w.did["ticks"]), big(w.fired()), f"{w.promise:g}",
                                 big(w.promised()), share(w.arrived(), w.promised()), share(w.off(), w.promised()),
                                 " ".join(f"{k} {share(v, sum(w.ended.values()))}" for k, v in w.ended.most_common(4))))
    table(("game", "unit", "weapon", "targets", "ticks with one", "shots or casts", "promised each", "promised", "arrived", "came off",
           "they end"), rows)

    print("## Armed and never built\n")
    for g, (units, _) in games.items():
        never = [u for u in units.values() if armed(u) and buildable(u) and not u.finished]
        print(f"**{g}** ({len(never)}): " + ", ".join(f"`{u.id}` {u.faction} {u.tier()} {u.name}" for u in sorted(never, key=lambda u: (u.faction, u.tier(), u.id))) + "\n")


if __name__ == "__main__":
    main()
