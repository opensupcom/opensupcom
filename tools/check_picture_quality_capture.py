#!/usr/bin/env python3
"""The options for the quality of the picture do what their names say.

One match, stopped, seen from close by. An option is set through the `set` of the options screen,
from one of its steps to the next and back again. What is compared are the pictures with each
other: which one has more, not how much of it.
"""
from __future__ import annotations

import argparse
import os
from pathlib import Path
import subprocess

import capture_dirs
from check_water_surface_capture import read_rgba8_png

SKIP = 77
FIRST, STEP, LATER = 90, 12, 9  # the frame of the first step, frames between two, and a step's picture


class Match:
    """Runs the steps one after the other, and has a picture of each."""

    def __init__(self, args: argparse.Namespace, steps: list[str], view: list[str], **variables: str):
        init = "OSC_FAF_INIT" if args.game == "faf" else "OSC_VANILLA_INIT"
        runs = [FIRST + STEP * n for n in range(len(steps))]
        frames = [run + LATER for run in runs]
        stage = ("local logic = import('/lua/options/optionslogic.lua') "
                 "local function set(key, value) logic.FindOptionItem(key).set(key, value, false) end "
                 "if osc_stage_run == 1 then SessionRequestPause() end "
                 + " ".join(f"if osc_stage_run == {n} then {step} end" for n, step in enumerate(steps, 1)))
        env = dict(os.environ, OSC_MUTE_AUDIO="1", OSC_STAGE_UI_LUA=stage,
                   OSC_STAGE_UI_FRAME=",".join(map(str, runs)), **variables)
        folder = capture_dirs.new_dir(f"{args.option}-", args.output)
        command = [str(args.engine.resolve()), "--init", env[init], "--fa-path", env["OSC_FA_PATH"],
                   "--map", "/maps/SCMP_009/SCMP_009_scenario.lua", "--no-fow", *view,
                   "--capture-frames", ",".join(map(str, frames)), "--capture-dir", str(folder)]
        with (folder / "run.log").open("w", encoding="utf-8") as log_file:
            code = subprocess.run(command, env=env, stdin=subprocess.DEVNULL, stdout=log_file,
                                  stderr=subprocess.STDOUT, timeout=300).returncode
        self.log = (folder / "run.log").read_text(errors="replace", encoding="utf-8")
        if "windowing_extensions_not_present" in self.log or "Failed to create Vulkan instance" in self.log:
            print("picture-quality: no Vulkan surface, SKIPPED, not passed")
            raise SystemExit(SKIP)
        assert code == 0, f"engine exit {code}"
        assert "OSC_STAGE_UI_LUA raised" not in self.log, "the stage raised; see run.log"
        self.pictures = [Picture(folder / f"frame_{frame}.png") for frame in frames]


class Picture:
    """The brightness of the middle of a picture."""

    def __init__(self, path: Path):
        width, height, pixels = read_rgba8_png(path)
        self.width, self.height = width // 3, height // 3
        self.rows = []
        for y in range(self.height, 2 * self.height):
            row = pixels[(y * width + self.width) * 4:(y * width + 2 * self.width) * 4]
            self.rows.append([r + g + b for r, g, b in zip(row[0::4], row[1::4], row[2::4])])

    def changed(self, other: Picture, least: int = 0) -> list[tuple[int, int]]:
        """Where two pictures differ by more than that, without the outermost pixels."""
        return [(x, y) for y in range(1, self.height - 1) for x in range(1, self.width - 1)
                if abs(self.rows[y][x] - other.rows[y][x]) > least]

    def steepness(self, places: list[tuple[int, int]]) -> float:
        """How much a pixel differs from its neighbours, squared, so that few large steps count
        for more than many small ones."""
        total = 0
        for x, y in places:
            row, here = self.rows[y], self.rows[y][x]
            total += ((here - row[x - 1]) ** 2 + (here - row[x + 1]) ** 2 +
                      (here - self.rows[y - 1][x]) ** 2 + (here - self.rows[y + 1][x]) ** 2)
        return total / max(1, len(places))


def antialiasing(args: argparse.Namespace) -> None:
    """More samples a pixel, softer edges, and nothing else."""
    pick = "local all = GetAntiAliasingOptions() set('antialiasing', all[{}] or all[table.getn(all)])"
    off, two, four, again = Match(args, [pick.format(n) for n in (1, 2, 3, 1)],
                                  ["--capture-unit", "ueb0101", "--camera-dist", "40",
                                   "--camera-pitch", "0.9"]).pictures
    edges = off.changed(four, 12)
    share = len(edges) / (off.width * off.height)
    steep = [picture.steepness(edges) for picture in (off, two, four)]
    print(f"picture-quality: {share:.2%} of the pixels are edges, their steepness without, with two and "
          f"with four samples: {steep[0]:.0f}, {steep[1]:.0f}, {steep[2]:.0f}")
    assert edges, "the samples change nothing"
    assert share < 0.2, "the samples change more than edges"
    assert steep[0] > steep[1] > steep[2], "more samples do not make the edges softer"
    assert not off.changed(again), "switched off again, something is left"


def shadows(args: argparse.Namespace) -> None:
    """The finer the shadow map, the sharper a shadow on the ground. Only High has soft edges on the
    building itself, and Off has no shadow at all."""
    sizes = [f"set('shadow_quality', 3) set('shadow_resolution', {side})" for side in (4096, 1024, 512)]
    # With a coarse map, where the soft edge is as wide as several pixels.
    steps = [f"set('shadow_quality', {n})" for n in (2, 1, 0, 3)]
    fine, coarse, high, medium, low, none, again = Match(
        args, sizes + steps, ["--capture-unit", "ueb1301", "--camera-dist", "30",
                              "--camera-pitch", "0.9"]).pictures
    places = fine.changed(high, 12)
    sharp = [picture.steepness(places) for picture in (fine, coarse, high)]
    print(f"picture-quality: edges of shadows with 4096, 1024 and 512 to a side: "
          f"{sharp[0]:.0f}, {sharp[1]:.0f}, {sharp[2]:.0f}")
    assert places and sharp[0] > sharp[1] > sharp[2], "a coarser map does not make coarser shadows"
    # Medium reads the map once: a place on the building is in the sun or it is not.
    shade = none.changed(medium, 40)
    partly = [sum(medium.rows[y][x] + 8 < picture.rows[y][x] < none.rows[y][x] - 8 for x, y in shade)
              for picture in (high, low)]
    print(f"picture-quality: of {len(shade)} pixels in the shade at Medium {partly[0]} are half in the "
          f"sun at High, {partly[1]} at Low")
    assert partly[0] > 5 * partly[1], "High has no softer edges than the others"
    dark = [sum(map(sum, picture.rows)) for picture in (none, high)]
    assert dark[0] > dark[1], "without shadows it is no brighter"
    assert not high.changed(again), "set back, something is left"


def textures(args: argparse.Namespace) -> None:
    """Each step down takes the finest detail that is left out of the textures. They are read again
    while the match runs, and going back brings all of it back."""
    high, medium, low, again = Match(args, [f"set('texture_level', {n})" for n in (0, 1, 2, 0)],
                                     ["--capture-unit", "ueb1301", "--camera-dist", "14",
                                      "--camera-pitch", "0.9"]).pictures
    everywhere = [(x, y) for y in range(1, high.height - 1) for x in range(1, high.width - 1)]
    fine = [picture.steepness(everywhere) for picture in (high, medium, low)]
    print(f"picture-quality: detail at High, Medium and Low: {fine[0]:.0f}, {fine[1]:.0f}, {fine[2]:.0f}")
    assert fine[0] > fine[1] > fine[2], "less texture detail does not make the picture softer"
    bright = [sum(map(sum, picture.rows)) for picture in (high, low)]
    print(f"picture-quality: Low is {bright[1] / bright[0]:.3f} times as bright as High")
    assert 0.75 < bright[1] / bright[0] < 1.33, "with other levels it is another picture"
    assert not high.changed(again), "set back, something is left"


def ground(args: argparse.Namespace) -> None:
    """Our own setting: the higher the detail, the nearer the ground is to one that is drawn from
    every one of its heights."""
    away = []
    for detail in ("low", "normal", "high"):
        drawn, exact = Match(args, ["", "ConExecute('ren_ViewError 0')"],
                             ["--camera-x", "160", "--camera-z", "580", "--camera-dist", "220",
                              "--camera-pitch", "0.5"], OSC_GROUND_DETAIL=detail).pictures
        away.append(sum(abs(p - q) for one, other in zip(drawn.rows, exact.rows)
                        for p, q in zip(one, other)) / (drawn.width * drawn.height))
    print(f"picture-quality: the ground is off by {away[0]:.2f}, {away[1]:.2f} and {away[2]:.2f} at low, "
          f"normal and high")
    assert away[0] > away[1] > away[2], "more detail is no nearer to the heights"


def fidelity(args: argparse.Namespace) -> None:
    """Normal has a plain water, and one reading of the shadow map on what High shades with five:
    here on trees, with a coarse map, or the difference would be smaller than a pixel."""
    water = ["--camera-x", "256", "--camera-z", "256", "--camera-dist", "120", "--camera-pitch", "0.9"]
    trees = ["--camera-x", "205", "--camera-z", "560", "--camera-dist", "40", "--camera-pitch", "0.9"]
    steps = [f"set('fidelity', {n}) set('shadow_resolution', 512)" for n in (2, 1, 2)]
    for place, view in (("water", water), ("trees", trees)):
        high, normal, again = Match(args, steps, view).pictures
        share = len(high.changed(normal)) / (high.width * high.height)
        print(f"picture-quality: Normal differs from High in {share:.1%} of a picture of {place}")
        assert share > 0.9 if place == "water" else 0 < share < 0.5, f"not what Normal does with {place}"
        assert not high.changed(again), "set back, something is left"


OPTIONS = {"antialiasing": antialiasing, "shadows": shadows, "textures": textures, "ground": ground,
           "fidelity": fidelity}


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--engine", required=True, type=Path)
    parser.add_argument("--option", choices=OPTIONS, required=True)
    parser.add_argument("--game", choices=("faf", "vanilla"), default="faf")
    parser.add_argument("--output", type=Path)
    args = parser.parse_args()
    for key in ("OSC_FAF_INIT" if args.game == "faf" else "OSC_VANILLA_INIT", "OSC_FA_PATH"):
        if not os.environ.get(key):
            print(f"picture-quality: SKIP missing {key}")
            return SKIP
    OPTIONS[args.option](args)
    print(f"picture-quality ({args.option}, {args.game}): PASS")
    return 0


if __name__ == "__main__":
    try:
        raise SystemExit(capture_dirs.run(main))
    except (AssertionError, OSError, subprocess.TimeoutExpired) as error:
        print(f"picture-quality: FAIL {error}")
        raise SystemExit(1)
