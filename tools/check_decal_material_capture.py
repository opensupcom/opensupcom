#!/usr/bin/env python3
"""The marks on the ground are drawn with all of their kinds: each has a pipeline, no mark of
the maps is left out, and those with a texture for their shine have found it.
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


SKIP = 77
DECAL_LINE = re.compile(
    r"Decals: type1=(?P<type1>\d+) type2=(?P<type2>\d+) "
    r"type4=(?P<type4>\d+) type6=(?P<type6>\d+) "
    r"type7=(?P<type7>\d+) type8=(?P<type8>\d+) "
    r"rendered=(?P<rendered>\d+) "
    r"normalRendered=(?P<normal_rendered>\d+) "
    r"albedoTextures=(?P<albedo_textures>\d+) "
    r"normalTextures=(?P<normal_textures>\d+) "
    r"normalRecords=(?P<normal_resolved>\d+)/(?P<normal_total>\d+) "
    r"normalMissing=(?P<normal_missing>\d+) "
    r"specTextures=(?P<spec_textures>\d+) "
    r"specRecords=(?P<spec_resolved>\d+)/(?P<spec_total>\d+) "
    r"missing=(?P<spec_missing>\d+)"
)
SUBMITTED_LINE = re.compile(
    r"\[capture\] decal_submitted type1=(?P<type1>\d+) "
    r"type4=(?P<type4>\d+) type6=(?P<type6>\d+) type8=(?P<type8>\d+)"
)
MARKS_LINE = re.compile(r"\[capture\] ground seen=\d+ lit=\d+ marks=(\d+) ")


def read_capture(manifest: pathlib.Path, frame: int) -> dict:
    if not manifest.is_file():
        raise RuntimeError(f"capture wrote no manifest: {manifest}")
    rows = []
    for line in manifest.read_text(encoding="utf-8").splitlines():
        if not line or line.startswith("#"):
            continue
        columns = line.split("\t")
        if len(columns) != 6:
            raise RuntimeError(f"malformed manifest row: {line!r}")
        if int(columns[0]) == frame:
            rows.append(columns)
    if len(rows) != 1:
        raise RuntimeError(
            f"manifest has {len(rows)} rows for frame {frame}, expected 1"
        )
    row = rows[0]
    png = pathlib.Path(row[5])
    if not png.is_file():
        raise RuntimeError(f"manifest names no retained PNG: {png}")
    return {
        "width": int(row[1]),
        "height": int(row[2]),
        "black": float(row[3]),
        "png": png,
    }


def run_fixture(engine: pathlib.Path, output: pathlib.Path, contract: dict,
                fixture: dict, fa_path: str, faf_init: str) -> None:
    run_dir = capture_dirs.new_dir(f"{fixture['name']}-", output)
    camera = fixture["camera"]
    frame = int(contract["frame"])
    command = [
        str(engine),
        "--init", faf_init,
        "--fa-path", fa_path,
        "--map", fixture["map"],
        "--camera-x", str(camera["x"]),
        "--camera-z", str(camera["z"]),
        "--camera-dist", str(camera["distance"]),
        "--camera-yaw", str(camera["yaw"]),
        "--camera-pitch", str(camera["pitch"]),
        "--camera-fov", str(camera["fov"]),
        # Without fog, so that only the marks count.
        "--no-fow",
        "--capture-frames", str(frame),
        "--capture-dir", str(run_dir),
    ]
    environment = os.environ.copy()
    environment["OSC_MUTE_AUDIO"] = "1"
    result = subprocess.run(
        command, capture_output=True, text=True, env=environment, timeout=300
    )
    log = result.stdout + result.stderr
    log_path = run_dir / "run.log"
    log_path.write_text(log, encoding="utf-8")
    if ("windowing_extensions_not_present" in log or
            "Failed to create Vulkan instance" in log):
        print(
            "decal-material capture: no window/Vulkan surface; run on a "
            "desktop session — SKIPPED, not passed"
        )
        raise SystemExit(SKIP)
    if result.returncode != 0:
        tail = "\n".join(log.splitlines()[-30:])
        raise RuntimeError(
            f"{fixture['name']}: engine exited {result.returncode}; retained "
            f"log {log_path}\n{tail}"
        )
    if ("Failed to create graphics pipeline" in log or
            "One or more shaders failed to compile" in log):
        raise RuntimeError(f"{fixture['name']}: decal pipeline creation failed")

    matches = list(DECAL_LINE.finditer(log))
    if len(matches) != 1:
        raise RuntimeError(
            f"{fixture['name']}: found {len(matches)} decal census lines, "
            f"expected one; inspect {log_path}"
        )
    actual = {
        key: int(value) for key, value in matches[0].groupdict().items()
    }
    for key, wanted in fixture["expected"].items():
        if actual[key] != int(wanted):
            raise RuntimeError(
                f"{fixture['name']}: {key}={actual[key]}, expected {wanted}; "
                f"inspect {log_path}"
            )
    submitted = actual["type1"] + actual["type4"] + actual["type6"] + actual["type8"]
    if actual["rendered"] != submitted:
        raise RuntimeError(
            f"{fixture['name']}: rendered={actual['rendered']} but the recovered "
            f"pass population is {submitted}"
        )
    normal_submitted = actual["type2"] + actual["type7"]
    if actual["normal_rendered"] != normal_submitted:
        raise RuntimeError(
            f"{fixture['name']}: normalRendered={actual['normal_rendered']} "
            f"but the normal-pass population is {normal_submitted}"
        )
    if (actual["normal_resolved"] + actual["normal_missing"] !=
            actual["normal_total"]):
        raise RuntimeError(
            f"{fixture['name']}: normal texture denominator is incomplete"
        )
    if actual["spec_resolved"] + actual["spec_missing"] != actual["spec_total"]:
        raise RuntimeError(f"{fixture['name']}: specular denominator is incomplete")
    # A mark is the ground under it, drawn once more.
    under = MARKS_LINE.findall(log)
    if len(under) != 1 or int(under[0]) <= 0:
        raise RuntimeError(f"{fixture['name']}: no ground was drawn as marks")

    submitted_matches = list(SUBMITTED_LINE.finditer(log))
    if len(submitted_matches) != 1:
        raise RuntimeError(
            f"{fixture['name']}: found {len(submitted_matches)} per-frame "
            f"decal submission lines, expected one; inspect {log_path}"
        )
    frame_submitted = {
        key: int(value)
        for key, value in submitted_matches[0].groupdict().items()
    }
    for key, wanted in fixture.get("expected_submitted", {}).items():
        if frame_submitted[key] != int(wanted):
            raise RuntimeError(
                f"{fixture['name']}: submitted {key}={frame_submitted[key]}, "
                f"expected {wanted}; inspect {log_path}"
            )

    capture = read_capture(run_dir / "manifest.tsv", frame)
    if capture["width"] <= 0 or capture["height"] <= 0:
        raise RuntimeError(f"{fixture['name']}: invalid capture dimensions")
    if capture["black"] > float(contract["black_fraction_max"]):
        raise RuntimeError(
            f"{fixture['name']}: black fraction {capture['black']:.6f} exceeds "
            f"{float(contract['black_fraction_max']):.6f}"
        )
    print(
        f"decal-material capture: PASS {fixture['name']} "
        f"types=1:{actual['type1']},4:{actual['type4']},6:{actual['type6']},"
        f"8:{actual['type8']} rendered={actual['rendered']} "
        f"submitted=1:{frame_submitted['type1']},4:{frame_submitted['type4']},"
        f"6:{frame_submitted['type6']},8:{frame_submitted['type8']} "
        f"spec={actual['spec_resolved']}/{actual['spec_total']} "
        f"missing={actual['spec_missing']} artifact={capture['png']}"
    )


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--engine", type=pathlib.Path, required=True)
    parser.add_argument("--contract", type=pathlib.Path, required=True)
    parser.add_argument("--output", type=pathlib.Path, required=True)
    args = parser.parse_args()
    try:
        fa_path = os.environ.get("OSC_FA_PATH", "")
        faf_init = os.environ.get("OSC_FAF_INIT", "")
        if not fa_path or not pathlib.Path(fa_path).is_dir():
            print(
                "decal-material capture: OSC_FA_PATH is absent or invalid; "
                "source ./.opensupcom.env — SKIPPED, not passed"
            )
            return SKIP
        if not faf_init or not pathlib.Path(faf_init).is_file():
            print(
                "decal-material capture: OSC_FAF_INIT is absent or invalid; "
                "source ./.opensupcom.env — SKIPPED, not passed"
            )
            return SKIP
        if not args.engine.is_file():
            raise RuntimeError(f"engine does not exist: {args.engine}")
        contract = json.loads(args.contract.read_text(encoding="utf-8"))
        args.output.mkdir(parents=True, exist_ok=True)
        for fixture in contract["fixtures"]:
            run_fixture(args.engine, args.output, contract, fixture,
                        fa_path, faf_init)
    except (OSError, ValueError, RuntimeError, subprocess.TimeoutExpired) as error:
        print(f"decal-material capture: FAIL: {error}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(capture_dirs.run(main))
