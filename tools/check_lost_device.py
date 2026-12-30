#!/usr/bin/env python3
"""When the graphics chip is reset under the program for good, it ends and says why,
instead of going on with a black picture: in a match, and in the setup screen. The queue's
answer to one picture is replaced; what notices it and the end are the real ones."""
from __future__ import annotations

import argparse
import os
from pathlib import Path
import re
import subprocess

import capture_dirs

SKIP = 77


def run(name: str, engine: Path, root: Path, at: int, arguments: list[str], env: dict) -> str:
    done = subprocess.run([str(engine.resolve()), *arguments], env=dict(env, OSC_STAGE_LOSE_DEVICE=str(at)),
                          stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                          text=True, errors="replace", timeout=240)
    log = done.stdout
    (root / f"{name}.log").write_text(log, encoding="utf-8")
    if re.search("windowing_extensions_not_present|Failed to create Vulkan instance|No window could be", log):
        print("lost-device: no Vulkan surface, SKIPPED, not passed")
        raise SystemExit(SKIP)
    errors = re.findall(r"\[error\] (.*)", log)
    assert errors and "graphics of this computer were reset" in errors[-1], \
        f"{name}: the last error does not say why: {errors[-1:]}: {root}"
    assert done.returncode == 1, f"{name}: exit {done.returncode}: {root}"
    print(f"lost-device: {name}: {errors[-1]}")
    return log


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--engine", required=True, type=Path)
    args = parser.parse_args()
    for key in ("OSC_FAF_INIT", "OSC_FA_PATH"):
        if not os.environ.get(key):
            print(f"lost-device: SKIP missing {key}")
            return SKIP
    root = capture_dirs.new_dir("lost-device-")
    env = dict(os.environ, OSC_MUTE_AUDIO="1")

    log = run("match", args.engine, root, 200,
              ["--init", env["OSC_FAF_INIT"], "--fa-path", env["OSC_FA_PATH"],
               "--map", "/maps/SCMP_009/SCMP_009_scenario.lua", "--capture-frames", "600",
               "--capture-dir", str(root)], env)
    frames = re.search(r"\[beatcadence\] frames=(\d+)", log)
    assert frames, f"the frames did not end as they do when the window is closed: {root}"
    assert int(frames[1]) <= 200, f"it ran on for {frames[1]} frames: {root}"

    (root / "home").mkdir()
    fresh = {k: v for k, v in env.items()
             if k not in ("OSC_FA_PATH", "OSC_FAF_PATH", "OSC_INIT", "OSC_PROFILE")}
    fresh["HOME"] = str(root / "home")
    log = run("setup", args.engine, root, 5,
              ["--config", str(root / "home" / "config.json"), "--faf-data", str(root / "no-such-faf"),
               "--hidden-window", "--first-run-frames", "600", "--capture-dir", str(root)], fresh)
    assert "FRAME-GATE" not in log, f"the setup screen went on: {root}"
    print("lost-device: PASS")
    return 0


if __name__ == "__main__":
    try:
        raise SystemExit(capture_dirs.run(main))
    except (AssertionError, OSError, subprocess.TimeoutExpired) as error:
        print(f"lost-device: FAIL {error}")
        raise SystemExit(1)
