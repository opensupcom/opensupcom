#!/usr/bin/env python3
"""At the end of a match the result is seen.

gameresult.lua builds the screen when Sync.GameResult comes (that it comes is tested by
check_gameover_result_chain.py), and its panel grows out of a control by lazy variables. The
panel and a place beside it get a coloured background made for this test, so that the ground
has no part in it. The panel has to make its background darker, its letters have to add
bright pixels, and the place beside it must not change.

First of all the match has to have begun.
"""
from __future__ import annotations

import argparse
import os
from pathlib import Path
import re
import subprocess
import sys

sys.path.insert(0, str(Path(__file__).resolve().parent))
import capture_dirs
from check_water_surface_capture import read_rgba8_png  # noqa: E402

SKIP = 77

# Where the message is, and a place beside it, as parts of the picture. Both get a background
# made for this test.
PANEL = (0.39, 0.18, 0.62, 0.25)     # left, top, right, bottom
CONTROL = (0.39, 0.55, 0.62, 0.62)   # same width/height, well below the panel

# As UserSync.lua does it when the result comes.
STAGE = """
local frame = GetFrame(0)
local Bitmap = import('/lua/maui/bitmap.lua').Bitmap
for _, box in {{0.39, 0.18, 0.62, 0.25}, {0.39, 0.55, 0.62, 0.62}} do
    local backing = Bitmap(frame)
    backing:SetSolidColor('ffff00ff')
    backing.Left:Set(frame.Width() * box[1])
    backing.Top:Set(frame.Height() * box[2])
    backing.Right:Set(frame.Width() * box[3])
    backing.Bottom:Set(frame.Height() * box[4])
    backing.Depth:Set(frame.Depth())
    backing:DisableHitTest()
end
ForkThread(function()
WaitSeconds(0.5)
LOG('[gameover-gate] focus=' .. tostring(GetFocusArmy()))
local ok, err = pcall(function()
    import('/lua/ui/game/gameresult.lua').DoGameResult(GetFocusArmy(),
                                                      'defeat -10')
end)
LOG('[gameover-gate] DoGameResult ok=' .. tostring(ok) .. ' ' .. tostring(err))
end)
"""

STAGE_FRAME = 680
BEFORE_FRAME = 690
AFTER_FRAME = 790


def crop_stats(width: int, height: int, rgba: bytes, box):
    x0 = int(box[0] * width)
    y0 = int(box[1] * height)
    x1 = int(box[2] * width)
    y1 = int(box[3] * height)
    total = 0
    dark = 0
    bright = 0
    lum = 0
    for y in range(y0, y1):
        row = (y * width) * 4
        for x in range(x0, x1):
            i = row + x * 4
            v = (rgba[i] * 299 + rgba[i + 1] * 587 + rgba[i + 2] * 114) // 1000
            lum += v
            total += 1
            if v < 40:
                dark += 1
            if v > 200:
                bright += 1
    return {"total": total, "dark": dark, "bright": bright,
            "mean": lum / total if total else 0.0}


def crop_change(width, height, before, after, box):
    darkened = brightened = 0
    for y in range(int(box[1]*height), int(box[3]*height)):
        for x in range(int(box[0]*width), int(box[2]*width)):
            i = (y*width+x)*4
            b = before[i]*299 + before[i+1]*587 + before[i+2]*114
            a = after[i]*299 + after[i+1]*587 + after[i+2]*114
            darkened += a < b
            brightened += a > b
    return darkened, brightened


def score(log: str, before_png: Path, after_png: Path) -> int:
    # -- First: it has run --
    started = log.rfind("Session started.")
    game = log.rfind("GameState: loading -> game")
    if started < 0 or game < started:
        print("gameover-screen: SKIP — no completed session "
              "(both milestones required)")
        return SKIP
    if "[gameover-gate] DoGameResult ok=true" not in log:
        print("gameover-screen: FAIL — the shipped DoGameResult never ran, so "
              "the frames below are not a result screen. Look for "
              "'[gameover-gate]' in the log.")
        return 1

    captures = dict(re.findall(
        r"\[capture\] frame (\d+) \d+x\d+ black=[^\n]*? -> ([^\r\n]+)", log))
    for want in (str(BEFORE_FRAME), str(AFTER_FRAME)):
        if want not in captures:
            print(f"gameover-screen: FAIL — frame {want} was never captured")
            return 1

    bw, bh, before = read_rgba8_png(before_png)
    aw, ah, after = read_rgba8_png(after_png)
    if (bw, bh) != (aw, ah):
        print("gameover-screen: FAIL — the two frames differ in size")
        return 1

    b_panel = crop_stats(bw, bh, before, PANEL)
    a_panel = crop_stats(aw, ah, after, PANEL)
    b_ctl = crop_stats(bw, bh, before, CONTROL)
    a_ctl = crop_stats(aw, ah, after, CONTROL)
    darkened, brightened = crop_change(bw, bh, before, after, PANEL)

    print(f"gameover-screen: panel crop before mean={b_panel['mean']:.1f} "
          f"dark={b_panel['dark']}/{b_panel['total']} "
          f"bright={b_panel['bright']}/{b_panel['total']}")
    print(f"gameover-screen: panel crop after  mean={a_panel['mean']:.1f} "
          f"dark={a_panel['dark']}/{a_panel['total']} "
          f"bright={a_panel['bright']}/{a_panel['total']}")
    print(f"gameover-screen: control crop before mean={b_ctl['mean']:.1f} "
          f"after mean={a_ctl['mean']:.1f}")
    print(f"gameover-screen: backdrop darkened={darkened} brightened={brightened} "
          f"of {b_panel['total']}")

    failures = []
    # The background is there in both places, and nothing else is.
    if b_panel['dark'] or b_panel['bright'] or b_ctl['dark'] or b_ctl['bright']:
        failures.append('controlled backdrop absent or occluded before announcement')
    # The panel makes the background darker, and that is more than what its letters make
    # brighter.
    if not darkened > brightened:
        failures.append(
            f"the announcement panel never covered the backdrop: darkened "
            f"{darkened} must exceed brightened {brightened}. The "
            f"box is empty — the panel stays at its origin control "
            f"when the lazyvar dependency from `import('/lua/lazyvar.lua')` "
            f"to a control edge is not tracked.")
    # The letters and the border are there. What they say is not read.
    if not a_panel["bright"] > b_panel["bright"]:
        failures.append(
            f"no bright announcement detail in the panel: bright pixels "
            f"{b_panel['bright']} -> {a_panel['bright']}. "
            f"`DoGameResult` ran, so the Victory/Defeat title is owed.")
    # The other place has not changed, so it is not the whole picture that got darker.
    if crop_change(bw, bh, before, after, CONTROL) != (0, 0):
        failures.append(
            f"the control crop moved by {abs(a_ctl['mean'] - b_ctl['mean']):.1f} "
            f"(controlled backdrop must be unchanged), so A/B prove nothing "
            f"about the result screen.")

    for f in failures:
        print(f"gameover-screen: FAIL — {f}")
    if failures:
        print(f"gameover-screen: images={before_png} {after_png}")
        return 1
    print("gameover-screen: PASS — panel attenuated the backdrop and added "
          "bright detail, control crop steady")
    return 0


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--engine", type=Path, required=True)
    parser.add_argument("--keep", action="store_true")
    args = parser.parse_args()

    init = os.getenv("OSC_FAF_INIT")
    fa = os.getenv("OSC_FA_PATH")
    faf = os.getenv("OSC_FAF_PATH")
    if not init or not fa or not Path(init).is_file() or not Path(fa).is_dir():
        print("gameover-screen: SKIP — FAF init and FA installation required")
        return SKIP

    work = capture_dirs.new_dir("osc699-gameover-")
    log_path = work / "run.log"
    command = [str(args.engine.resolve()), "--init", init, "--fa-path", fa,
               "--capture-lobby-launch",
               "--capture-frames", f"{BEFORE_FRAME},{AFTER_FRAME}",
               "--capture-dir", str(work)]
    if faf:
        command += ["--faf-data", faf]
    env = dict(os.environ)
    env["OSC_STAGE_UI_LUA"] = STAGE
    env["OSC_STAGE_UI_FRAME"] = str(STAGE_FRAME)
    env["OSC_MUTE_AUDIO"] = "1"
    print(f"gameover-screen: init={init} faf={faf} log={log_path}", flush=True)
    with log_path.open("w", encoding="utf-8") as output:
        result = subprocess.run(command, stdin=subprocess.DEVNULL, stdout=output,
                                stderr=subprocess.STDOUT, timeout=300, env=env)
    if result.returncode != 0:
        raise RuntimeError(f'engine exit {result.returncode}: {log_path}')
    log = log_path.read_text(errors="replace", encoding="utf-8")
    return score(log, work / f"frame_{BEFORE_FRAME}.png",
                 work / f"frame_{AFTER_FRAME}.png")


if __name__ == "__main__":
    try:
        raise SystemExit(capture_dirs.run(main))
    except (OSError, RuntimeError, ValueError, subprocess.TimeoutExpired) as e:
        print(f"gameover-screen: FAIL — {e}")
        raise SystemExit(1)
