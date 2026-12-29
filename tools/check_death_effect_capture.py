#!/usr/bin/env python3
"""When a unit is killed its explosion is seen. The game's scripts make it (Unit.lua,
defaultexplosions.lua) through CreateEmitterAtEntity, CreateAttachedEmitter and
CreateLightParticle.
Two runs with the same camera, one in which the unit is killed at a frame
(--capture-unit-kill-frame) and one in which it is not, because the map has effects of its
own:
  before that frame both are alike
  after it the first has more effects
  and a light, which the other never has
  and it is brighter there, in every picture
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

FRAME_RE = re.compile(r"\[capture\] frame (\d+) \d+x\d+ black=")
EMITTER_RE = re.compile(
    r"\[capture\] particle_emitters=(\d+) active=(\d+) particles=(\d+) "
    r"lights=(\d+)")


def run_capture(engine: pathlib.Path, output: pathlib.Path, contract: dict,
                with_kill: bool) -> tuple[pathlib.Path, str]:
    fa_path = os.environ.get("OSC_FA_PATH", "")
    faf_init = os.environ.get("OSC_FAF_INIT", "")
    if not fa_path or not pathlib.Path(fa_path).is_dir():
        print("death-effect capture: OSC_FA_PATH is absent or invalid; "
              "source ./.opensupcom.env — SKIPPED, not passed")
        raise SystemExit(SKIP)
    if not faf_init or not pathlib.Path(faf_init).is_file():
        print("death-effect capture: OSC_FAF_INIT is absent or invalid; "
              "source ./.opensupcom.env — SKIPPED, not passed")
        raise SystemExit(SKIP)
    if not engine.is_file():
        raise RuntimeError(f"engine does not exist: {engine}")

    output.mkdir(parents=True, exist_ok=True)
    run_dir = capture_dirs.new_dir("death-" if with_kill else "control-", output)
    camera = contract["camera"]
    frames = [int(value) for value in contract["frames"]]
    command = [
        str(engine), "--init", faf_init, "--fa-path", fa_path,
        "--map", contract["map"],
        "--camera-x", str(camera["x"]),
        "--camera-z", str(camera["z"]),
        "--camera-dist", str(camera["distance"]),
        "--camera-yaw", str(camera["yaw"]),
        "--camera-pitch", str(camera["pitch"]),
        "--camera-fov", str(camera["fov"]),
        "--no-fow", "--capture-frames", ",".join(map(str, frames)),
        "--capture-dir", str(run_dir),
        "--capture-unit", contract["unit"],
    ]
    if with_kill:
        command.extend(
            ["--capture-unit-kill-frame", str(contract["kill_frame"])])
    environment = os.environ.copy()
    environment["OSC_MUTE_AUDIO"] = "1"
    result = subprocess.run(command, capture_output=True, text=True,
                            env=environment, timeout=300)
    log = result.stdout + result.stderr
    (run_dir / "run.log").write_text(log, encoding="utf-8")
    if ("windowing_extensions_not_present" in log or
            "Failed to create Vulkan instance" in log):
        print("death-effect capture: no window/Vulkan surface; run on a "
              "desktop session — SKIPPED, not passed")
        raise SystemExit(SKIP)
    if result.returncode != 0:
        tail = "\n".join(log.splitlines()[-30:])
        raise RuntimeError(
            f"engine exited {result.returncode}; retained log "
            f"{run_dir / 'run.log'}\n{tail}")
    return run_dir, log


def emitter_counts(log: str) -> dict[int, tuple[int, int]]:
    """{frame: (effects, lights)}, from the log."""
    out: dict[int, tuple[int, int]] = {}
    current = None
    for line in log.splitlines():
        m = FRAME_RE.search(line)
        if m:
            current = int(m.group(1))
            continue
        m = EMITTER_RE.search(line)
        if m and current is not None:
            out[current] = (int(m.group(2)), int(m.group(4)))
            current = None
    return out


def death_site_metrics(subject_png: pathlib.Path, control_png: pathlib.Path,
                       region: dict) -> tuple[float, float, int]:
    """(how much brighter, which part is brighter, number of pixels)."""
    sw, sh, subject = read_rgba8_png(subject_png)
    cw, ch, control = read_rgba8_png(control_png)
    if (sw, sh) != (cw, ch):
        raise RuntimeError("subject and control capture sizes differ")
    step = int(region.get("sample_step", 2))
    margin = int(region.get("brighter_margin", 30))
    total = 0
    brighter = 0
    count = 0
    for y in range(int(sh * float(region["y0"])), int(sh * float(region["y1"])),
                   step):
        for x in range(int(sw * float(region["x0"])),
                       int(sw * float(region["x1"])), step):
            offset = (y * sw + x) * 4
            s = subject[offset] + subject[offset + 1] + subject[offset + 2]
            c = control[offset] + control[offset + 1] + control[offset + 2]
            total += s - c
            brighter += s > c + margin
            count += 1
    if count == 0:
        raise RuntimeError("death-site region sampled zero pixels")
    return total / (count * 3), brighter / count, count


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--engine", type=pathlib.Path, required=True)
    parser.add_argument("--contract", type=pathlib.Path, required=True)
    parser.add_argument("--output", type=pathlib.Path, required=True)
    args = parser.parse_args()
    try:
        contract = json.loads(args.contract.read_text(encoding="utf-8"))
        frames = [int(value) for value in contract["frames"]]
        pre_frame = int(contract["pre_frame"])
        burst_frames = [int(value) for value in contract["burst_frames"]]
        if pre_frame not in frames or not all(f in frames for f in burst_frames):
            raise ValueError("pre_frame and burst_frames must be captured")
        kill_frame = int(contract["kill_frame"])
        if not pre_frame < kill_frame < min(burst_frames):
            raise ValueError("need pre_frame < kill_frame < burst frames")

        subject_dir, subject_log = run_capture(
            args.engine, args.output, contract, True)
        control_dir, control_log = run_capture(
            args.engine, args.output, contract, False)

        # First: it was killed at that frame, and all pictures are there.
        kill_line = f"[capture] subject Kill()ed at frame {kill_frame}"
        if kill_line not in subject_log:
            raise RuntimeError(f"the subject was never killed: {kill_line!r} "
                               "is absent from the subject log")
        subject_emitters = emitter_counts(subject_log)
        control_emitters = emitter_counts(control_log)
        if (sorted(subject_emitters) != frames or
                sorted(control_emitters) != frames):
            raise RuntimeError(
                f"emitter census missing frames: subject "
                f"{sorted(subject_emitters)}, control "
                f"{sorted(control_emitters)}, want {frames}")

        # Before that both are alike.
        s_pre, _ = subject_emitters[pre_frame]
        c_pre, _ = control_emitters[pre_frame]
        if s_pre != c_pre:
            raise RuntimeError(
                f"control is not matched: pre-kill emitters {s_pre} vs "
                f"{c_pre}")
        pre_mean, pre_brighter, samples = death_site_metrics(
            subject_dir / f"frame_{pre_frame}.png",
            control_dir / f"frame_{pre_frame}.png",
            contract["death_region"])
        if samples < int(contract["min_samples"]):
            raise RuntimeError(
                f"death-site sample has only {samples} pixels")
        if abs(pre_mean) > float(contract["max_pre_mean_delta"]):
            raise RuntimeError(
                f"control is not matched: pre-kill mean luminance delta "
                f"{pre_mean:+.6f}")

        # And then they are not.
        min_emitter_delta = int(contract["min_emitter_delta"])
        min_peak_lights = int(contract["min_peak_lights"])
        min_peak_mean = float(contract["min_peak_mean_luminance_delta"])
        min_brighter = float(contract["min_brighter_fraction"])
        peak_delta = 0
        peak_lights = 0
        peak_mean = 0.0
        burst_report = []
        for frame in burst_frames:
            s_emit, s_light = subject_emitters[frame]
            c_emit, c_light = control_emitters[frame]
            mean, brighter, _ = death_site_metrics(
                subject_dir / f"frame_{frame}.png",
                control_dir / f"frame_{frame}.png",
                contract["death_region"])
            delta = s_emit - c_emit
            lights = s_light - c_light
            peak_delta = max(peak_delta, delta)
            peak_lights = max(peak_lights, lights)
            peak_mean = max(peak_mean, mean)
            burst_report.append(
                f"frame={frame} emitters={s_emit}-{c_emit}={delta:+d} "
                f"lights={lights:+d} mean={mean:+.3f} brighter={brighter:.4f}")
            if brighter < min_brighter:
                raise RuntimeError(
                    f"frame {frame}: only {brighter:.4f} of death-site "
                    f"pixels brighter than control (< {min_brighter:.4f}) — "
                    f"no fire reached the screen")
        if peak_delta < min_emitter_delta:
            raise RuntimeError(
                f"peak emitter delta {peak_delta:+d} < "
                f"{min_emitter_delta:+d} — the death created no emitters")
        if peak_lights < min_peak_lights:
            raise RuntimeError(
                f"peak light-particle delta {peak_lights:+d} < "
                f"{min_peak_lights:+d} — CreateLightParticle never fired")
        if peak_mean < min_peak_mean:
            raise RuntimeError(
                f"peak mean luminance delta {peak_mean:+.3f} < "
                f"{min_peak_mean:+.3f} — no flash reached the screen")

        print("death-effect capture: PASS")
        print(f"  baseline: pre-kill emitters {s_pre}=={c_pre}, "
              f"mean={pre_mean:+.6f}, samples={samples}")
        for line in burst_report:
            print(f"  {line}")
        print(f"  peaks: emitters={peak_delta:+d} lights={peak_lights:+d} "
              f"mean={peak_mean:+.3f}")
        print(f"death-effect artifacts: {subject_dir} {control_dir}")
    except (OSError, KeyError, ValueError, RuntimeError,
            subprocess.TimeoutExpired) as error:
        print(f"death-effect capture: FAIL: {error}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(capture_dirs.run(main))
