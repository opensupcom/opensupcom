#!/usr/bin/env python3
"""The performance overlay is in the picture when it is asked for, and only then.

One skirmish, four pictures: before, after `ShowStats`, after `ShowStats frame`, and after
that once more, which closes it. The panel is looked for: the one wide piece at the top that
is darker than in the picture before. Its writing is light, and the bars of the chart, one a
frame, have a colour side by side. That the keys lead to these commands is in hudui_gate.

What its lines say goes to the log as well when it closes, and is compared there with the
map's own file, the pictures and what the system says of the computer. Of its owner there
must be nothing.
"""
import argparse
import getpass
import os
from pathlib import Path
import platform
import re
import socket
import subprocess

import capture_dirs
from check_water_surface_capture import read_rgba8_png

BEFORE, FIGURES, CHART, AFTER = 890, 940, 990, 1040
STAGE = ("ForkThread(function() ConExecute('ShowStats') WaitFrames(50) "
         "ConExecute('ShowStats frame') WaitFrames(50) ConExecute('ShowStats frame') end)")


def capture(engine, output, game):
    folder = capture_dirs.new_dir(f"{game}-", output)
    env = dict(os.environ, OSC_MUTE_AUDIO="1", OSC_STAGE_UI_FRAME="900",
               OSC_STAGE_UI_LUA=STAGE)
    init = env["OSC_FAF_INIT" if game == "faf" else "OSC_VANILLA_INIT"]
    command = [str(engine), "--init", init, "--fa-path", env["OSC_FA_PATH"]]
    if game == "faf":
        command += ["--faf-data", env["OSC_FAF_PATH"]]
    command += ["--auto-skirmish", "--capture-frames",
                ",".join(map(str, (BEFORE, FIGURES, CHART, AFTER))),
                "--capture-dir", str(folder)]
    result = subprocess.run(command, env=env, capture_output=True, timeout=240)
    log = (result.stdout + result.stderr).decode("utf-8", errors="replace")
    (folder / "run.log").write_text(log, encoding="utf-8")
    assert result.returncode == 0, f"engine failed: {folder}/run.log"
    assert "OSC_STAGE_UI_LUA ran" in log, f"the commands were never given: {folder}/run.log"
    return folder


class Picture:
    def __init__(self, folder, frame):
        self.w, self.h, self.pixels = read_rgba8_png(folder / f"frame_{frame}.png")

    def at(self, x, y):
        i = (y * self.w + x) * 4
        return self.pixels[i:i + 3]


def panel(before, now):
    """(left, right, bottom) of what has gone dark from the top of the picture down."""
    def dark(x, y):
        was = sum(before.at(x, y))
        return was > 90 and sum(now.at(x, y)) < was * 0.6

    # Eight rows at the height of the panel's upper margin, where nothing is written.
    y0 = now.h // 100
    columns = [x for x in range(now.w // 2)
               if sum(dark(x, y0 + dy) for dy in range(4)) >= 3]
    if len(columns) < now.w // 10:
        return None
    left, right = columns[0], columns[-1]
    # Down along its left margin, where nothing is written either.
    bottom = y0
    for y in range(y0, now.h // 2):
        margin = [x for x in range(left + 1, left + 7) if sum(before.at(x, y)) > 90]
        if margin and not any(dark(x, y) for x in margin):
            break
        bottom = y
    return left, right, bottom


def writing(picture, box):
    left, right, bottom = box
    return sum(min(picture.at(x, y)) > 200
               for y in range(bottom + 1) for x in range(left, right + 1))


def bars(picture, box):
    """How many pixels wide the bars stand side by side: the longest row of coloured ones.
    The scene shines through, but faintly, and the words that have a colour are letters."""
    left, right, bottom = box
    longest = 0
    for y in range(bottom // 2, bottom + 1):
        run = 0
        for x in range(left, right + 1):
            pixel = picture.at(x, y)
            run = run + 1 if max(pixel) - min(pixel) > 75 else 0
            longest = max(longest, run)
    return longest


def check(folder, game):
    before, figures, chart, after = (Picture(folder, n)
                                     for n in (BEFORE, FIGURES, CHART, AFTER))
    boxes = [panel(before, picture) for picture in (figures, chart, after)]
    print(f"{game}: figures {boxes[0]}, chart {boxes[1]}, closed {boxes[2]} in {folder}")
    assert boxes[0] and boxes[1], "the overlay is not in the picture"
    assert boxes[2] is None, "the overlay is still there after the second time"
    assert boxes[1][2] > boxes[0][2], "the panel with the chart is no taller"
    text = [writing(p, boxes[0]) for p in (before, figures, chart, after)]
    drawn = [bars(figures, boxes[0]), bars(chart, boxes[1])]
    print(f"{game}: light pixels {text}, bars side by side {drawn}")
    assert min(text[1:3]) > 20 * max(text[0], text[3], 10), "nothing is written in it"
    # It has measured since the first command, and each frame is a point wide or more.
    assert drawn[0] < CHART - FIGURES, "there are bars among the figures"
    assert drawn[1] > CHART - FIGURES, "the chart has too few bars"
    check_lines(folder, game, chart)


def check_lines(folder, game, picture):
    said = re.findall(r"\[speed\] (.*)", (folder / "run.log").read_text(encoding="utf-8"))
    said = said[max(i for i, line in enumerate(said) if "is closed" in line):]
    print(f"{game}: " + "\n    ".join(said))
    maps = Path(os.environ["OSC_FA_PATH"]) / "maps"
    scenario = (maps / "SCMP_009/SCMP_009_scenario.lua").read_text(errors="replace", encoding="utf-8")
    name = re.search(r"\bname\s*=\s*([\"'])(.*?)\1", scenario).group(2)
    size = [int(n) // 50 for n in re.search(r"\bsize\s*=\s*{(\d+),\s*(\d+)", scenario).groups()]
    match, armies, computer, shown, program = said[1:6]
    assert match.startswith(f"{name}, {size[0]} x {size[1]} km, 0:"), match
    # --auto-skirmish is a player against one AI.
    assert armies.startswith("2 armies, 1 AI (adaptive), unit cap "), armies
    assert shown.startswith(f"{picture.w} x {picture.h}, "), shown
    assert ("FAF " if game == "faf" else "Forged Alliance ") in program, program
    if platform.system() == "Darwin":
        def ask(key):
            return subprocess.run(["sysctl", "-n", key], capture_output=True,
                                  text=True).stdout.strip()
        assert f"{int(ask('hw.memsize')) >> 30} GB" in computer, computer
        assert ask("machdep.cpu.brand_string") in computer, computer
        assert f"macOS {ask('kern.osproductversion')}" in program, program
    everything = "\n".join(said)
    if platform.system() == "Linux":
        # Some accounts are called like the system, which the overlay does name.
        everything = everything.replace(platform.freedesktop_os_release()["PRETTY_NAME"], "")
    everything = everything.lower()
    for secret in (getpass.getuser(), socket.gethostname().split(".")[0], str(Path.home())):
        assert len(secret) < 4 or secret.lower() not in everything, "it names the owner"


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--engine", required=True, type=Path)
    parser.add_argument("--output", required=True, type=Path)
    parser.add_argument("--game", required=True, choices=("faf", "vanilla"))
    args = parser.parse_args()
    needed = ["OSC_FA_PATH"] + (["OSC_FAF_INIT", "OSC_FAF_PATH"] if args.game == "faf"
                                else ["OSC_VANILLA_INIT"])
    for variable in needed:
        if not os.environ.get(variable):
            print(f"{variable} absent: performance overlay capture SKIPPED")
            return 77
    args.output.mkdir(parents=True, exist_ok=True)
    check(capture(args.engine.resolve(), args.output, args.game), args.game)
    return 0


if __name__ == "__main__":
    raise SystemExit(capture_dirs.run(main))
