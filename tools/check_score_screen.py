#!/usr/bin/env python3
"""After a match, the score screen says how it went.

One run of each game goes the way of a player: from the main menu into a match of four,
which its own script of victory ends, by a click on "Score" to the screen, over its pages,
by "Continue" back to the menu, and into a second match. The sim side writes down how
matters stand, and what the screen shows is held against that:

  * one row for each player, with the numbers of its army in it, and the time;
  * whoever has beaten the others has the highest score, and nobody's is 0;
  * in FAF the graph has a line in each player's colour, that of the winner goes up, and
    behind them stands what share each has;
  * in FAF the chart has a field for each player, and columns in it;
  * an amount of ten million is written in digits;
  * the interface knows the map by its name, and in FAF the small list in the match has that
    name in it and beside each player the rating that came from the lobby.

The texts and rectangles are those that are drawn, see OSC_STAGE_UI_LUA.
"""
from __future__ import annotations

import argparse
import json
import os
import pathlib
import re
import subprocess
import sys

import capture_dirs
from check_water_surface_capture import read_rgba8_png

SKIP = 77
MAP = "/maps/SCMP_009/SCMP_009_scenario.lua"
NAMES = ["Ada", "Bo", "Cy", "Di"]
RATINGS = [1500, 200, 300, 450]  # as FAF's lobby gives them along
WIDTH = 1600
GIFT = 12_345_678  # of energy, to the last one

LAUNCH = """
local players = {}
-- Far apart in the table that is mounted: FAF's first four are two reds, orange and brown.
local colors = table.getn(import('/lua/gameColors.lua').GameColors.PlayerColors)
for i, name in { %s } do
    local color = 1 + math.floor((i - 1) * colors / 4)
    players[i] = { Human = i == 1, PlayerName = name, AIPersonality = i > 1 and 'easy' or '',
        Faction = i, Team = 1, StartSpot = i, PlayerColor = color, ArmyColor = color }
end
LaunchSinglePlayerSession({ ScenarioFile = '%s', PlayerOptions = players, GameOptions = {
    ScenarioFile = '%s', Score = 'yes', Victory = 'demoralization', FogOfWar = 'explored',
    UnitCap = '1000', GameSpeed = 'normal', CheatsEnabled = 'false', CivilianAlliance = 'enemy',
    TeamLock = 'locked', TeamSpawn = 'fixed', NoRushOption = 'Off', PrebuiltUnits = 'Off',
    Share = 'FullShare', Timeouts = '3', ClanTags = {}, Ratings = { %s } } })
""" % (", ".join(f"'{n}'" for n in NAMES), MAP, MAP, ", ".join(f"{n} = {r}" for n, r in zip(NAMES, RATINGS)))

# A fight, the end of three commanders at the hands of the first army, and once a second
# how matters stand.
STAGE = """
if rawget(_G, 'osc_score_gate') then return end
rawset(_G, 'osc_score_gate', true)
ForkThread(function()
    WaitSeconds(3)
    local mine = ArmyBrains[1]
    local x, z = mine:GetArmyStartPos()
    local function put(id, army, dx, dz)
        return CreateUnitHPR(id, 'ARMY_' .. army, x + dx, GetSurfaceHeight(x + dx, z + dz), z + dz, 0, 0, 0)
    end
    local hunter = put('uel0303', 1, 10, 30)
    for army = 2, 4 do
        for n = 1, army do
            local tank, mouse = put('ual0201', army, 24 + 4 * army, 20 + 4 * n), put('uel0101', 1, 40 + 4 * army, 20 + 4 * n)
            tank:SetFireState(1) mouse:SetFireState(1)
            tank:Kill(hunter, 'Normal', 0)
            mouse:Kill(ArmyBrains[army]:GetListOfUnits(categories.COMMAND, false)[1], 'Normal', 0)
        end
    end
    ArmyBrains[4]:GiveResource('Energy', %d)
    WaitSeconds(32)
    for army = 2, 4 do ArmyBrains[army]:GetListOfUnits(categories.COMMAND, false)[1]:Kill(hunter, 'Normal', 0) end
end)
ForkThread(function()
    while true do
        for i = 1, 4 do
            local function stat(name) return ArmyBrains[i]:GetArmyStat(name, 0).Value end
            LOG(string.format('[score-gate] army %%d kills %%d built %%d lost %%d mass %%d energy %%d', i, stat('Enemies_Killed'),
                stat('Units_History'), stat('Units_Killed'), stat('Economy_TotalProduced_Mass'), stat('Economy_TotalProduced_Energy')))
        end
        WaitSeconds(1)
    end
end)
""" % GIFT

ACCOUNT = re.compile(r"\[score-gate\] army (\d) kills (\d+) built (\d+) lost (\d+) mass (\d+) energy (\d+)")
TEXT = re.compile(r"\[stage-ui\] (\w+) text ([-\d]+),([-\d]+),([-\d]+),([-\d]+) (\w{8}) '(.*)'$", re.M)
FILL = re.compile(r"\[stage-ui\] (\w+) fill ([-\d]+),([-\d]+),([-\d]+),([-\d]+) (\w{8}) x(\d+)$", re.M)
OVER = re.compile(r"Session ended by the shipped victory condition \((\w+)\)")


def plan(game: str) -> list[tuple[int, str, str]]:
    """What is done at which frame, and what the picture of that is called."""
    steps = [(300, LAUNCH, "")]
    frame = 4000

    def say(name: str) -> None:
        steps.append((frame, f"osc_stage_texts = '{name}'", name))

    def click(what: str, name: str, wait: int) -> None:
        nonlocal frame
        steps.append((frame + 20, f"osc_stage_click = {json.dumps(what)}", ""))
        frame += 20 + wait
        say(name)

    steps.append((3500, "local s = SessionGetScenarioInfo() LOG('[score-gate] scenario ' .. s.name .. ' of ' .. s.map)", ""))
    say("over")
    if game == "faf":
        click("Score", "ask", 60)
        click("Yes", "graph", 500)
        click("Energy in", "energy", 500)
        click("Chart", "chart", 120)
        click("Standard", "general", 120)
    else:
        click("Score", "general", 300)
    click("Units", "units", 120)
    click("Resources", "resources", 120)
    click("Continue", "menu", 600)
    steps.append((frame + 60, LAUNCH, ""))
    frame += 1500
    say("second")
    return steps


class Screen:
    """One page: the texts on it, and the plain rectangles by colour."""

    def __init__(self, log: str, name: str):
        self.name = name
        self.texts = [(int(l), int(t), int(r), int(b), colour, text)
                      for n, l, t, r, b, colour, text in TEXT.findall(log) if n == name]
        self.fills = {colour: (int(n_), int(l), int(t), int(r), int(b))
                      for n, l, t, r, b, colour, n_ in FILL.findall(log) if n == name}

    def has(self, text: str) -> bool:
        return any(text == t[5] for t in self.texts)

    def row(self, name: str) -> list[str]:
        """The texts to the right of a name, on its line."""
        for left, top, right, bottom, _, text in self.texts:
            if text != name:
                continue
            middle = (top + bottom) / 2
            line = [(t[0], t[5]) for t in self.texts
                    if t[1] < middle < t[3] and t[0] > left and t[5] != name]
            if len(line) >= 6:
                return [text for _, text in sorted(line)]
        return []


def shares(picture: pathlib.Path, area: tuple[int, int, int, int]) -> tuple[list[int], list[int]]:
    """What stands behind the lines at the left of the graph: high up and low down."""
    width, _, rgba = read_rgba8_png(picture)
    left, top, right, bottom = (int(edge * width / WIDTH) for edge in area)
    x = left + (right - left) * 3 // 10
    return tuple(list(rgba[(y * width + x) * 4:(y * width + x) * 4 + 3])
                 for y in (top + (bottom - top) * 3 // 10, bottom - (bottom - top) * 15 // 100))


def name_of_map() -> str:
    text = (pathlib.Path(os.environ["OSC_FA_PATH"]) / MAP[1:]).read_text(encoding="utf-8", errors="replace")
    return re.search(r"""\bname\s*=\s*(["'])(.*?)\1""", text)[2]


def check(game: str, log: str, out: pathlib.Path) -> list[str]:
    wrong: list[str] = []

    def must(good: bool, text: str) -> None:
        if not good:
            wrong.append(text)

    ended = OVER.search(log)
    if not ended or ended.group(1) != "victory":
        return ["its scripts did not end the match in victory"]
    account = {int(m[1]): [int(v) for v in m.groups()[1:]] for m in ACCOUNT.finditer(log[:ended.start()])}
    if len(account) != 4 or account[1][0] < 12:
        return [f"nobody fought: {account}"]
    pages = {step[2]: Screen(log, step[2]) for step in plan(game) if step[2]}

    name = name_of_map()
    must(re.search(rf"\[score-gate\] scenario {re.escape(name)} of \S+\.scmap", log) is not None,
         f"the interface does not know that it plays on {name}")
    if game == "faf":
        over = pages["over"]
        must(any(name in t[5] for t in over.texts), f"the small list does not name the map, {name}")
        for player, rating in zip(NAMES, RATINGS):
            must(over.has(f"{player} [{rating}]"), f"the small list has {player} as "
                 f"{[t[5] for t in over.texts if t[5].startswith(player + ' ')]}, the rating is {rating}")

    general = pages["general"]
    scores = {}
    for i, name in enumerate(NAMES, 1):
        row = general.row(name)
        if len(row) != 6 or not all(re.fullmatch(r"\d+", v) for v in row):
            wrong.append(f"general: {name} has {row} beside its name, and not six numbers")
            continue
        score, kills, built, lost, mass, energy = map(int, row)
        scores[name] = score
        print(f"  {name}: score {score} kills {kills} built {built} lost {lost} mass {mass} energy {energy}, "
              f"and by the match {account[i]}")
        must([kills, built, lost] == account[i][:3], f"general: {name} {row[1:4]}, and it was {account[i][:3]}")
        for shown, was, what in ((mass, account[i][3], "mass"), (energy, account[i][4], "energy")):
            must(was > 0 and abs(shown - was) <= 5 + 0.03 * was, f"general: {name} made {shown} {what}, and it was {was}")
        must(score > 0, f"general: the score of {name} is {score}")
    must(len(scores) == 4 and max(scores, key=scores.get) == NAMES[0], f"general: {NAMES[0]} beat the others: {scores}")
    line = next((t for t in general.texts if t[5] == "Game Time:"), None)
    must(line is not None and any(t[0] >= line[2] and t[1] == line[1] and re.fullmatch(r"\d\d:[0-5]\d", t[5])
                                  for t in general.texts), "general: there is no time")
    units = [pages["units"].row(name) for name in NAMES]
    must(all(len(row) == 6 for row in units) and units[0][0] == "3", f"units: commanders killed by the first: {units}")
    resources = [pages["resources"].row(name) for name in NAMES]
    must(all(len(row) == 6 for row in resources) and int(resources[3][3]) > GIFT, f"resources: {resources}")

    if game == "faf":
        for page in ("graph", "energy"):
            screen = pages[page]
            area = screen.fills.get("ff4f4f4f")
            if not area:
                return wrong + [f"{page}: there is no ground for the lines"]
            for i, name in enumerate(NAMES, 1):
                colour = next((t[4] for t in screen.texts if t[5] == name and t[4] != "ff000000"), None)
                count, _, top, _, bottom = screen.fills.get(colour, (0, 0, 0, 0, 0))
                must(count > 50, f"{page}: the line of {name} has {count} pieces")
                if count and i == (1 if page == "graph" else 4):
                    must(bottom - top > 0.6 * (area[4] - area[2]), f"{page}: the line of {name} is {bottom - top} high of "
                                                                  f"{area[4] - area[2]}")
        must(any(re.fullmatch(r"1[2-4],\d{3},\d{3}", t[5]) for t in pages["energy"].texts),
             "energy: what the last one got is not written in digits")
        # Behind the lines each player has a field in its colour, as high as its share.
        frame = next(step[0] for step in plan(game) if step[2] == "graph") + 1
        high, low = shares(out / f"frame_{frame}.png", pages["graph"].fills["ff4f4f4f"][1:])
        must(max(abs(a - b) for a, b in zip(high, low)) > 20, f"graph: no shares behind the lines, {high} and {low}")
        chart = pages["chart"]
        must(all(chart.has(name) for name in NAMES), "chart: not every player has a name")
        for colour, what in (("ff008000", "mass"), ("ffffa500", "energy")):
            must(chart.fills.get(colour, (0,))[0] >= 4, f"chart: the columns of {what}: {chart.fills.get(colour)}")
    must(pages["menu"].has("Skirmish"), "Continue does not lead to the menu")
    must(log.count("Session started.") == 2 and any(NAMES[0] in t[5] for t in pages["second"].texts),
         "there is no second match")
    return wrong


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--engine", required=True, type=pathlib.Path)
    parser.add_argument("--game", required=True, choices=("faf", "vanilla"))
    parser.add_argument("--output", required=True, type=pathlib.Path)
    args = parser.parse_args()
    fa = os.environ.get("OSC_FA_PATH", "")
    init = os.environ.get("OSC_FAF_INIT" if args.game == "faf" else "OSC_VANILLA_INIT", "")
    if not os.path.isdir(fa) or not os.path.isfile(init) or not os.environ.get("VK_ICD_FILENAMES"):
        print("score screen: no game install or Vulkan driver; source .opensupcom.env: SKIPPED, not passed")
        return SKIP
    steps = plan(args.game)
    out = capture_dirs.new_dir(f"score-{args.game}-", args.output)
    chunk = "".join(f"if osc_stage_run == {i} then {lua} end\n" for i, (_, lua, _) in enumerate(steps, 1))
    env = os.environ | {"OSC_MUTE_AUDIO": "1", "OSC_STAGE_LUA": STAGE, "OSC_STAGE_UI_LUA": chunk,
                        "OSC_STAGE_UI_FRAME": ",".join(str(step[0]) for step in steps)}
    with (out / "run.log").open("w", encoding="utf-8") as log:
        done = subprocess.run(
            [str(args.engine), "--init", init, "--fa-path", fa, "--width", str(WIDTH), "--height", "900", "--capture-frames",
             ",".join(str(frame + 1) for frame, _, name in steps if name), "--capture-dir", str(out)],
            env=env, stdin=subprocess.DEVNULL, stdout=log, stderr=subprocess.STDOUT, timeout=600)
    text = (out / "run.log").read_text(errors="replace", encoding="utf-8")
    if "windowing_extensions_not_present" in text or "Failed to create Vulkan instance" in text:
        print("score screen: no Vulkan surface: SKIPPED, not passed")
        return SKIP
    if done.returncode:
        raise RuntimeError(f"the engine exited {done.returncode}: {out}/run.log")
    print(f"{args.game}:")
    wrong = check(args.game, text, out)
    for line in wrong:
        print(f"  FAIL: {line}")
    if wrong:
        print(f"  see {out}")
    return 1 if wrong else 0


if __name__ == "__main__":
    try:
        sys.exit(capture_dirs.run(main))
    except (RuntimeError, subprocess.TimeoutExpired) as error:
        print(f"FAIL: {error}")
        sys.exit(1)
