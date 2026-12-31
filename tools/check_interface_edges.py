#!/usr/bin/env python3
"""The menu panel of a match, pixel for pixel what its picture files say.

On a screen with two pixels a point the outermost pixel of a picture could have a part of
its opposite edge in it, seen as a thin light line. The original has two things against
that, and each is held here by pictures of its own:

  * the outermost texel of a file is a border, which is not shown. The eight pictures of the
    panel have it. They are as they should be with any sampler.
  * the sampler ends at the edge. One of the eight is put on the ground once more with a
    border of 0, so that all of its file is shown; that one needs the sampler.

The engine draws these over a plain colour, and once more without them. The same is then
composed here, from the files in the game's own archives and the frame without them. The two
have to agree, so the pictures may be another skin's or a mod's.
"""
from __future__ import annotations

import argparse
import os
from pathlib import Path
import re
import struct
import subprocess
import zipfile

import capture_dirs
from check_water_surface_capture import read_rgba8_png

SKIP = 77
BUILD, WITH, WITHOUT = 5, 300, 330  # frames; the panel has slid in by then
LATER = 20                # and the picture is taken so long after the step
CLOSE = 6                 # of 255: the graphics chip mixes texels in steps of its own

STAGE = """
-- A match begun with --map has the bare world, and no interface.
if osc_stage_run == 1 then return import('/lua/ui/game/gamemain.lua').CreateUI(false) end
local panel = import('/lua/ui/game/tabs.lua').controls
local function tell(c)
    LOG(string.format('[edges] %s %d %.3f %.3f %.3f %.3f', c._filename._texture(),
        c._filename._border, c.Left(), c.Top(), c.Right(), c.Bottom()))
end
if osc_stage_run == 2 then
    panel.collapseArrow:Hide()
    panel.tabContainer:Hide()
    for _, bar in {panel.bgTop, panel.bgBottom} do
        for _, name in {'center', 'left', 'right', 'centerLeft', 'centerRight'} do
            if bar[name] then tell(bar[name]) end
        end
    end
    local Bitmap = import('/lua/maui/bitmap.lua').Bitmap
    local ground = Bitmap(GetFrame(0))
    ground:SetSolidColor('ff425028')
    ground.Left:Set(panel.bgTop.Left() - 20)
    ground.Right:Set(panel.bgTop.Right() + 20)
    ground.Top:Set(0)
    ground.Bottom:Set(300)
    ground.Depth:Set(1)
    ground:DisableHitTest()
    local whole = Bitmap(ground)
    whole:SetTexture(panel.bgTop.left._filename._texture(), 0)
    whole.Left:Set(ground.Left() + 50)
    whole.Top:Set(220)
    whole.Depth:Set(10000)
    whole:DisableHitTest()
    panel.osc_whole = whole
    tell(whole)
    LOG(string.format('[edges] screen %.3f %.3f', GetFrame(0).Width(), GetFrame(0).Height()))
else
    panel.bgTop:Hide()
    panel.bgBottom:Hide()
    panel.osc_whole:Hide()
end
"""


Texel = tuple[float, float, float, float]


def colours(block: bytes, four: bool) -> list[Texel]:
    """The sixteen texels of a block's colours. `four`: DXT5, which has no clear one."""
    a, b, which = struct.unpack("<HHI", block)
    one, other = ([(c >> 11) * 255 / 31, (c >> 5 & 63) * 255 / 63, (c & 31) * 255 / 31]
                  for c in (a, b))

    def mix(m: int, n: int) -> Texel:
        return (*((m * p + n * q) / (m + n) for p, q in zip(one, other)), 255)

    table = [mix(1, 0), mix(0, 1)]
    table += [mix(2, 1), mix(1, 2)] if four or a > b else [mix(1, 1), (0, 0, 0, 0)]
    return [table[which >> 2 * i & 3] for i in range(16)]


def alphas(block: bytes) -> list[float]:
    a, b = block[0], block[1]
    which = int.from_bytes(block[2:8], "little")
    table = [a, b] + ([((7 - i) * a + i * b) / 7 for i in range(1, 7)] if a > b
                      else [((5 - i) * a + i * b) / 5 for i in range(1, 5)] + [0, 255])
    return [table[which >> 3 * i & 7] for i in range(16)]


def decode(dds: bytes) -> list[list[Texel]]:
    """The largest level of a DXT1 or DXT5 file, as rows of texels."""
    height, width = struct.unpack_from("<II", dds, 12)
    kind = dds[84:88]
    if dds[:4] != b"DDS " or kind not in (b"DXT1", b"DXT5"):
        raise RuntimeError(f"a picture that this check cannot read: {kind!r}")
    size = 16 if kind == b"DXT5" else 8
    across = (width + 3) // 4
    rows = [[(0, 0, 0, 0)] * width for _ in range(height)]
    for y in range(height):
        for x in range(width):
            if y % 4 == 0 and x % 4 == 0:
                at = 128 + (y // 4 * across + x // 4) * size
                block = dds[at:at + size]
                texels = colours(block[-8:], size == 16)
                if size == 16:
                    texels = [(*t[:3], a) for t, a in zip(texels, alphas(block[:8]))]
                for i, texel in enumerate(texels):
                    if y + i // 4 < height and x + i % 4 < width:
                        rows[y + i // 4][x + i % 4] = texel
    return rows


def picture(name: str, game: str) -> list[list[Texel]]:
    """The file as the game mounts it: FAF's archives come before those of the game."""
    folders = [Path(os.environ["OSC_FA_PATH"]) / "gamedata"]
    if game == "faf":
        folders.insert(0, Path(os.environ["OSC_FAF_PATH"]) / "gamedata")
    wanted = name.lower().lstrip("/")
    for folder in folders:
        for archive in sorted(folder.glob("*.nx2")) + sorted(folder.glob("*.scd")):
            with zipfile.ZipFile(archive) as pack:
                for entry in pack.namelist():
                    if entry.lower() == wanted:
                        return decode(pack.read(entry))
    raise RuntimeError(f"no archive has {name}")


def compose(ground: tuple[int, int, bytes], pieces: list, scale: float) -> dict[int, Texel]:
    """What each pixel of the pieces should be, by its place in the frame."""
    width, _, rgba = ground
    out: dict[int, Texel] = {}
    for rows, border, (left, top, right, bottom) in pieces:
        inner_w, inner_h = len(rows[0]) - 2 * border, len(rows) - 2 * border

        def across(pixel: int, low: float, high: float, inner: int, size: int):
            at = border + ((pixel + 0.5) / scale - low) / (high - low) * inner - 0.5
            first = int(at // 1)
            return (min(max(first, 0), size - 1), min(max(first + 1, 0), size - 1), at - first)

        columns = {x: across(x, left, right, inner_w, len(rows[0]))
                   for x in range(round(left * scale), round(right * scale))}
        for y in range(round(top * scale), round(bottom * scale)):
            up, down, v = across(y, top, bottom, inner_h, len(rows))
            for x, (a, b, u) in columns.items():
                r, g, blue, alpha = (
                    (rows[up][a][i] * (1 - u) + rows[up][b][i] * u) * (1 - v) +
                    (rows[down][a][i] * (1 - u) + rows[down][b][i] * u) * v for i in range(4))
                at = y * width + x
                under = out.get(at) or rgba[at * 4:at * 4 + 3]
                part = alpha / 255
                out[at] = tuple(c * part + g0 * (1 - part)
                                for c, g0 in zip((r, g, blue), under))
    return out


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--engine", required=True, type=Path)
    parser.add_argument("--game", choices=("faf", "vanilla"), default="faf")
    parser.add_argument("--output", type=Path)
    args = parser.parse_args()
    init = "OSC_FAF_INIT" if args.game == "faf" else "OSC_VANILLA_INIT"
    for key in (init, "OSC_FA_PATH", *(["OSC_FAF_PATH"] if args.game == "faf" else [])):
        if not os.environ.get(key):
            print(f"interface-edges: SKIP missing {key}")
            return SKIP
    run = capture_dirs.new_dir(f"{args.game}-", args.output)
    env = dict(os.environ, OSC_MUTE_AUDIO="1", OSC_NO_SCREEN="2", OSC_STAGE_UI_LUA=STAGE,
               OSC_STAGE_UI_FRAME=f"{BUILD},{WITH},{WITHOUT}")
    command = [str(args.engine.resolve()), "--init", env[init], "--fa-path", env["OSC_FA_PATH"],
               "--map", "/maps/SCMP_009/SCMP_009_scenario.lua",
               "--capture-frames", f"{WITH + LATER},{WITHOUT + LATER}", "--capture-dir", str(run)]
    with (run / "run.log").open("w", encoding="utf-8") as log_file:
        code = subprocess.run(command, env=env, stdin=subprocess.DEVNULL, stdout=log_file,
                              stderr=subprocess.STDOUT, timeout=240).returncode
    log = (run / "run.log").read_text(errors="replace", encoding="utf-8")
    if "windowing_extensions_not_present" in log or "Failed to create Vulkan instance" in log:
        print("interface-edges: no Vulkan surface, SKIPPED, not passed")
        return SKIP
    assert code == 0, f"engine exit {code}"
    assert "OSC_STAGE_UI_LUA raised" not in log, "the stage raised; see run.log"

    number = r" (-?[\d.]+)"
    found = re.findall(r"\[edges\] (\S+\.dds) (\d+)" + 4 * number, log)
    screen = re.search(r"\[edges\] screen" + 2 * number, log)
    borders = [int(border) for _, border, *_ in found]
    assert borders == [1] * 8 + [0] and screen, f"eight pictures and one: {borders}"
    pieces = [(picture(name, args.game), int(border), tuple(map(float, place)))
              for name, border, *place in found]
    shown = read_rgba8_png(run / f"frame_{WITH + LATER}.png")
    ground = read_rgba8_png(run / f"frame_{WITHOUT + LATER}.png")
    scale = shown[0] / float(screen[1])
    assert scale == 2, f"{scale} pixels a point"

    expected = compose(ground, pieces, scale)
    wrong, drawn = [], 0
    for at, colour in expected.items():
        seen = shown[2][at * 4:at * 4 + 3]
        drawn += any(abs(a - b) > CLOSE for a, b in zip(seen, ground[2][at * 4:at * 4 + 3]))
        if any(abs(a - b) > CLOSE for a, b in zip(seen, colour)):
            wrong.append((at % shown[0], at // shown[0]))
    print(f"interface-edges ({args.game}): {len(expected)} pixels of pictures, {drawn} of them "
          f"not as the ground is, {len(wrong)} not as the files say")
    assert drawn > len(expected) / 4, "the panel is not in the picture"
    assert not wrong, f"pixels that no file accounts for, the first at {wrong[:5]}"
    print("interface-edges: PASS")
    return 0


if __name__ == "__main__":
    try:
        raise SystemExit(capture_dirs.run(main))
    except (AssertionError, OSError, RuntimeError, subprocess.TimeoutExpired) as error:
        print(f"interface-edges: FAIL {error}")
        raise SystemExit(1)
