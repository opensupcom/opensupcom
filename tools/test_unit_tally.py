#!/usr/bin/env python3
"""tools/unit_tally.py on made-up matches: a unit that is built and does nothing is found, and
so is a weapon whose shots go astray or that never fires; the healthy ones are left alone.
Needs no game.
"""
import contextlib
import io
import pathlib
import sys
import tempfile

sys.path.insert(0, str(pathlib.Path(__file__).parent))
import unit_tally  # noqa: E402

SHIP = "AIR GROUNDATTACK MOBILE TECH2 BUILTBYTIER2FACTORY"


def unit(name, faction, finished, categories=SHIP):
    return ["unit", name, finished, 0, finished, 0, 0, 0, 0, 0, f"{name} | <LOC {name}_desc>Gunship", faction, 200, 0, 0, 500, "RULEUMT_Air",
            categories]


def weapon(name, label="Gun", damage=10, **more):
    keys = ("category range_category damage radius pulses initial rate salvo range min_range manual on_death dummy counted "
            "nuke_inner nuke_outer projectile beam_life collision_delay enabled_by layers not_at only_at").split()
    values = {"damage": damage, "range": 20, **more}
    return ["weapon", name, label, *(values.get(k, "") for k in keys)]


def did(name, label="Gun", shots=0, off=0, ticks=0, ended="", waits="", against=""):
    row = dict.fromkeys(unit_tally.DID, 0) | {"targets": ticks and 5, "ticks": ticks, "shots": shots, "arrived": off, "land": off}
    return ["did", name, label, *(row[k] for k in unit_tally.DID), ended, waits, against]


def text(rows):
    return "\n".join("\t".join(map(str, r)) for r in rows) + "\n"


def found(rows, twin=None):
    with tempfile.TemporaryDirectory() as folder:
        games = {}
        for game, content in (("one", rows), ("other", twin or rows)):
            file = pathlib.Path(folder, game + ".tsv")
            file.write_text(text([["match", "ticks=100", "winner="], ["army", 1, "faction=1", "spent=1", "built=1", "lost=0", "killed=0"]] +
                                 content), encoding="utf-8")
            games[game] = unit_tally.read([file])
        sys.argv = ["unit_tally.py", "--game", "one", str(pathlib.Path(folder, "one.tsv"))]
        with contextlib.redirect_stdout(io.StringIO()) as page:
            unit_tally.main()
        return {(u.id, what) for _, _, g, u, _, what, _ in unit_tally.suspicions(games) if g == "one"}, page.getvalue()


HEALTHY = [row for name, faction in (("a", "UEF"), ("b", "Aeon"), ("c", "Cybran"))
           for row in (unit(name, faction, 20), weapon(name), did(name, shots=2000, off=16000, ticks=9000, ended="Unit=1600 Terrain=400"))]


def main():
    checks = []
    names, page = found(HEALTHY)
    checks.append(("healthy units are not suspected", not names))
    checks.append(("each stands in the table", all(f"`{n}`" in page for n in "abc")))

    ghost = [unit("d", "Seraphim", 20), weapon("d"), did("d", shots=2000, off=0, ticks=9000, ended="Terrain=2000")]
    names, page = found(HEALTHY + ghost)
    checks.append(("one that flies, fires and does nothing", {("d", "almost no damage"), ("d", "shoots, and little arrives")} == names))
    checks.append(("and it is the first in the list", page.index("`d`") < page.index("`a`")))

    mute = [unit("d", "Seraphim", 20), weapon("d"), did("d", ticks=5000, waits="AimNotOnTarget=5000")]
    checks.append(("one that never fires", ("d", "has targets and never fires") in found(HEALTHY + mute)[0]))

    weak = [unit("d", "Seraphim", 20), weapon("d"), did("d", shots=2000, off=2000, ticks=9000, ended="Unit=200 Terrain=1800")]
    checks.append(("one far below its like", ("d", "far below its like") in found(HEALTHY + weak)[0]))
    strong = [unit("d", "Seraphim", 20), weapon("d"), did("d", shots=2000, off=16000, ended="Unit=1600")]
    checks.append(("or below itself in the other game", ("d", "far below the other game") in found(HEALTHY + weak, HEALTHY + strong)[0]))

    drowned = [unit("d", "Seraphim", 20), weapon("d"), did("d", shots=2000, off=16000, ticks=9000, ended="Unit=1600",
                                                             against="e:Land=500/0 e:Seabed=1500/1500")]
    checks.append(("one kind of target that nobody can hit", {("d", "shoots in vain at one kind of target")} == found(HEALTHY + drowned)[0]))
    defence = [unit("d", "Seraphim", 20), weapon("d"), did("d", shots=2000, off=16000, ticks=9000, ended="Unit=1600",
                                                             against="/projectiles/m/m_proj.bp=1000/0 ground=300/0 e:Land=100/0")]
    checks.append(("shots at shots, at the ground and a few are none", not found(HEALTHY + defence)[0]))
    flak = [unit("d", "Seraphim", 20), weapon("d"), did("d", shots=2000, off=16000, ticks=9000, ended="Air=1900 UnitAir=100",
                                                          against="e:Air=2000/20")]
    checks.append(("nor is flak, which goes off beside its target", not found(HEALTHY + flak)[0]))

    shield = [unit("d", "Seraphim", 20), weapon("d", category="Defense"), did("d", shots=900, ticks=9000, ended="Projectile=800 Air=100")]
    checks.append(("what stops missiles is not asked for damage", not found(HEALTHY + shield)[0]))
    leaky = [unit("d", "Seraphim", 20), weapon("d", category="Defense"), did("d", shots=900, ticks=9000, ended="Projectile=20 Air=880")]
    checks.append(("but for what it hits", {("d", "shoots, and little arrives")} == found(HEALTHY + leaky)[0]))

    home = [unit("d", "Seraphim", 20), weapon("d"), did("d", ticks=20)]
    checks.append(("one that stayed at home is another matter", {("d", "never met an enemy")} == found(HEALTHY + home)[0]))

    few = [unit("d", "Seraphim", unit_tally.FEW - 1), weapon("d"), did("d", shots=2000, ended="Terrain=2000")]
    checks.append(("a few say nothing", not found(HEALTHY + few)[0]))
    bomb = [unit("d", "Seraphim", 20), weapon("d", on_death="1")]
    checks.append(("a weapon for its death is none", not found(HEALTHY + bomb)[0]))
    never = [unit("d", "Seraphim", 0), weapon("d")]
    checks.append(("who was never built is named", "`d`" in found(HEALTHY + never)[1].split("## Armed and never built")[1]))

    for name, ok in checks:
        print(f"[{'PASS' if ok else 'FAIL'}] {name}")
    return 0 if all(ok for _, ok in checks) else 1


if __name__ == "__main__":
    sys.exit(main())
