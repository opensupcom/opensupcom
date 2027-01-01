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
import re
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
    """The middle of a picture: how bright each pixel is, and its colours."""

    def __init__(self, path: Path):
        width, height, pixels = read_rgba8_png(path)
        self.whole = (width, height)
        self.width, self.height = width // 3, height // 3
        self.rows, self.colours = [], []
        for y in range(self.height, 2 * self.height):
            row = pixels[(y * width + self.width) * 4:(y * width + 2 * self.width) * 4]
            colours = [row[channel::4] for channel in range(3)]
            self.colours.append(colours)
            self.rows.append([r + g + b for r, g, b in zip(*colours)])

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


def shimmer(args: argparse.Namespace) -> None:
    """Shimmering air, which only High has: behind it the picture is moved and not coloured. So each
    pixel that it changes has a colour of the picture without it, from as near as an effect can
    reach, which is half a hundredth of the picture. It takes one copy of the picture, beside the one
    for the water, and none when it is out of sight."""
    air = """local x, z = 341, 665
        for at = -1, 1 do
            local e = import('/lua/sim/Entity.lua').Entity()
            Warp(e, {x + at * 3, GetTerrainHeight(x, z) + 1, z})
            CreateEmitterAtEntity(e, 1, '/effects/emitters/hydrocarbon_heatshimmer_01_emit.bp')
        end"""
    # Without shadows, which High has softer on the trees there, and without a glow.
    pick = ("ConExecute('ren_Ui false') ConExecute('ren_bloom false') ConExecute('shadow_Fidelity 0') "
            "local all = GetAntiAliasingOptions() "
            "set('antialiasing', all[{}] or all[table.getn(all)]) set('fidelity', {})")
    steps = [pick.format(samples, detail) for samples in (1, 2, 3, 4) for detail in (2, 1)]
    aside = ("local c = GetCamera('WorldCamera') local s = c:SaveSettings() s.Focus[1] = s.Focus[1] + 60 "
             "c:RestoreSettings(s) set('fidelity', 2)")
    match = Match(args, steps + [aside],
                  ["--width", "640", "--height", "360", "--camera-x", "341", "--camera-z", "665",
                   "--camera-dist", "16", "--camera-pitch", "1.1"], OSC_STAGE_LUA=air)
    drawn = [tuple(map(int, found)) for found in
             re.findall(r"\[capture\] shimmer particles=(\d+) scene_copies=(\d+)", match.log)]
    print(f"picture-quality: particles that bend the picture, and copies of it: {drawn}")
    assert len(drawn) == len(steps) + 1, "a frame does not say what it drew"
    bent, for_water = drawn[-1]
    assert bent == 0, "it is drawn out of sight"
    assert all(bent > 0 and copies == for_water + 1 for bent, copies in drawn[0:-1:2]), \
        "High shows no shimmering air, or copies the picture more than once for it"
    assert not any(map(any, drawn[1::2])), "Normal has some, or copies the picture"
    for samples, (with_air, without) in enumerate(zip(match.pictures[0:-1:2], match.pictures[1::2])):
        across, down = (side // 200 + 2 for side in with_air.whole)
        changed = [(x, y) for x, y in without.changed(with_air, 6)
                   if across <= x < without.width - across and down <= y < without.height - down]
        foreign = 0
        looked_at = changed[::max(1, len(changed) // 2000)]
        for x, y in looked_at:
            near = without.colours[y - down:y + down + 1]
            for channel in range(3):
                values = [v for row in near for v in row[channel][x - across:x + across + 1]]
                if not min(values) - 2 <= with_air.colours[y][channel][x] <= max(values) + 2:
                    foreign += 1
                    break
        print(f"picture-quality: at step {samples} of Anti-Aliasing it changes {len(changed)} pixels; of "
              f"{len(looked_at)} of them {foreign} have a colour that was not there")
        assert len(changed) > 500, "it moves nothing"
        assert not foreign, "it colours the picture"


OPTIONS = {"antialiasing": antialiasing, "shadows": shadows, "textures": textures, "ground": ground,
           "fidelity": fidelity, "shimmer": shimmer}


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
