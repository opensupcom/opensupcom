#!/usr/bin/env python3
"""The lobby appears with its background, not before it.

Its script makes the background last. From the first frame that shows the lobby, its panel
and the background beside it are as they stay, and nothing is added later.
"""
from __future__ import annotations

import argparse
import os
from pathlib import Path
import subprocess

import capture_dirs
from check_water_surface_capture import read_rgba8_png

SKIP = 77
FRAMES = [*range(2, 25), 60]
SHOWN = 6.0   # of 255: this near to how it stays, it is the lobby and not the menu
LATE = 0.2    # and this much is a picture that came later


def region(picture, x0: float, x1: float, y0: float, y1: float) -> bytes:
    width, height, pixels = picture
    rows = range(int(height * y0), int(height * y1), 4)
    a, b = int(width * x0) * 4, int(width * x1) * 4
    return b"".join(bytes(pixels[y * width * 4 + a:y * width * 4 + b]) for y in rows)


def difference(one: bytes, other: bytes) -> float:
    return sum(abs(p - q) for p, q in zip(one[::7], other[::7])) / max(1, len(one[::7]))


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--engine", required=True, type=Path)
    parser.add_argument("--output", type=Path)
    args = parser.parse_args()
    env = dict(os.environ, OSC_MUTE_AUDIO="1")
    for key in ("OSC_FAF_INIT", "OSC_FAF_PATH", "OSC_FA_PATH"):
        if not env.get(key):
            print(f"lobby-pictures: SKIP missing {key}")
            return SKIP
    run = capture_dirs.new_dir("lobby-pictures-", args.output)
    command = [str(args.engine.resolve()), "--init", env["OSC_FAF_INIT"],
               "--fa-path", env["OSC_FA_PATH"], "--faf-data", env["OSC_FAF_PATH"],
               "--capture-lobby", "--capture-frames", ",".join(map(str, FRAMES)),
               "--capture-dir", str(run)]
    with (run / "run.log").open("w", encoding="utf-8") as log_file:
        code = subprocess.run(command, env=env, stdin=subprocess.DEVNULL, stdout=log_file,
                              stderr=subprocess.STDOUT, timeout=300).returncode
    log = (run / "run.log").read_text(errors="replace", encoding="utf-8")
    if "windowing_extensions_not_present" in log or "Failed to create Vulkan instance" in log:
        print("lobby-pictures: no Vulkan surface, SKIPPED, not passed")
        return SKIP
    assert code == 0, f"engine exit {code}"

    pictures = {n: read_rgba8_png(run / f"frame_{n}.png") for n in FRAMES}
    parts = {"panel": (0.4, 0.6, 0.3, 0.7), "background": (0.0, 0.04, 0.2, 0.8)}
    last = {name: region(pictures[FRAMES[-1]], *where) for name, where in parts.items()}
    off = {n: {name: difference(region(pictures[n], *where), last[name])
               for name, where in parts.items()} for n in FRAMES}
    for n in FRAMES:
        print(f"lobby-pictures: frame {n}: panel {off[n]['panel']:.1f}, "
              f"background {off[n]['background']:.1f} from how they stay")
    before = max(off[n]["background"] for n in FRAMES)
    assert before > SHOWN, "the menu before it has the same background: nothing measured"
    shown = next(n for n in FRAMES if off[n]["panel"] <= SHOWN)
    assert shown < FRAMES[-1], "the panel is not there before the last frame: nothing measured"
    late = {name: max(off[n][name] for n in FRAMES if n >= shown) for name in parts}
    assert max(late.values()) <= LATE, (
        f"the lobby is there in frame {shown}, and pictures are added after it: "
        + ", ".join(f"{name} {value:.1f}" for name, value in late.items()))
    print(f"lobby-pictures: PASS, all of it in frame {shown}")
    return 0


if __name__ == "__main__":
    try:
        raise SystemExit(capture_dirs.run(main))
    except (AssertionError, OSError, StopIteration, subprocess.TimeoutExpired) as error:
        print(f"lobby-pictures: FAIL {error}")
        raise SystemExit(1)
