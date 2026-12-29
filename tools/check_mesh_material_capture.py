#!/usr/bin/env python3
"""Every kind of surface that a mesh can have is drawn as what it is, and none is left out."""
from __future__ import annotations

import argparse
import os
import pathlib
import re
import subprocess
import sys

import capture_dirs


SKIP = 77
# The one blueprint that rightly has no mesh: wreckage gets its own from the scripts. Any other
# name in that list is a fault.
# The scene has three clouds of explosions (NukeUEF, NukeEMP, TMeshOuterCloud), a commander in
# the shield it arrives with (PhaseShield), and a Seraphim factory being built (SeraphimBuild).
# The last two need some seconds, so there is a late picture for them.
MESHLESS_BY_DESIGN = {"/props/DefaultWreckage/DefaultWreckage_prop.bp"}
EARLY = {"NukeEMP", "NukeUEF", "TMeshOuterCloud"}
LATE = {"PhaseShield", "SeraphimBuild"}
FRAMES = "10,220"


def _decode_png_rgb(data: bytes) -> tuple[int, int, list[bytes]]:
    """A small PNG as rows of RGB, without a library. Anything but 8 bits is an error."""
    import struct
    import zlib
    if data[:8] != b"\x89PNG\r\n\x1a\n":
        raise RuntimeError("not a PNG")
    pos, width, height, bit_depth, color_type, idat = 8, 0, 0, 0, 0, b""
    while pos < len(data):
        (length,) = struct.unpack(">I", data[pos:pos + 4])
        ctype = data[pos + 4:pos + 8]
        chunk = data[pos + 8:pos + 8 + length]
        if ctype == b"IHDR":
            width, height, bit_depth, color_type = struct.unpack(
                ">IIBB", chunk[:10])
        elif ctype == b"IDAT":
            idat += chunk
        elif ctype == b"IEND":
            break
        pos += 12 + length
    if bit_depth != 8 or color_type not in (2, 6):
        raise RuntimeError(
            f"unsupported PNG shape (depth={bit_depth} color={color_type})")
    bpp = 3 if color_type == 2 else 4
    raw = zlib.decompress(idat)
    stride = width * bpp
    rows: list[bytes] = []
    prev = bytearray(stride)
    off = 0
    for _ in range(height):
        f = raw[off]
        line = bytearray(raw[off + 1:off + 1 + stride])
        off += 1 + stride
        for i in range(stride):
            a = line[i - bpp] if i >= bpp else 0
            b = prev[i]
            c = prev[i - bpp] if i >= bpp else 0
            if f == 1:
                line[i] = (line[i] + a) & 0xFF
            elif f == 2:
                line[i] = (line[i] + b) & 0xFF
            elif f == 3:
                line[i] = (line[i] + (a + b) // 2) & 0xFF
            elif f == 4:
                pa, pb, pc = abs(b - c), abs(a - c), abs(a + b - 2 * c)
                pr = a if pa <= pb and pa <= pc else (
                    b if pb <= pc else c)
                line[i] = (line[i] + pr) & 0xFF
        prev = line
        if bpp == 4:
            rgb = bytearray(width * 3)
            for x in range(width):
                rgb[3 * x] = line[4 * x]
                rgb[3 * x + 1] = line[4 * x + 1]
                rgb[3 * x + 2] = line[4 * x + 2]
            rows.append(bytes(rgb))
        else:
            rows.append(bytes(line))
    return width, height, rows


def top_sky_fraction(frame: pathlib.Path) -> float:
    """Which part of the upper third has one colour. A camera that looks at the sky or from
    below the ground sees nothing but one colour there.
    """
    import subprocess
    import tempfile
    thumb = frame.parent / (frame.stem + "-thumb.png")
    subprocess.run(["sips", "-Z", "72", str(frame), "--out", str(thumb)],
                   check=True, capture_output=True)
    data = pathlib.Path(thumb).read_bytes()
    w, h, rows = _decode_png_rgb(data)
    band = rows[: max(1, h // 3)]
    counts: dict[tuple[int, int, int], int] = {}
    total = 0
    for row in band:
        for x in range(0, w * 3, 3):
            px = (row[x], row[x + 1], row[x + 2])
            counts[px] = counts.get(px, 0) + 1
            total += 1
    thumb.unlink(missing_ok=True)
    modal = max(counts.values())
    return modal / total if total else 1.0


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--engine", required=True, type=pathlib.Path)
    parser.add_argument("--stage", required=True, type=pathlib.Path)
    parser.add_argument("--output", required=True, type=pathlib.Path)
    args = parser.parse_args()

    fa_path = os.environ.get("OSC_FA_PATH", "")
    init = os.environ.get("OSC_FAF_INIT", "") or os.environ.get("OSC_INIT", "")
    if not fa_path or not pathlib.Path(fa_path).is_dir() or not init or not pathlib.Path(init).is_file():
        print("mesh-material capture: game install unavailable; source .opensupcom.env")
        return SKIP
    if not os.environ.get("VK_ICD_FILENAMES"):
        print("mesh-material capture: VK_ICD_FILENAMES is unset")
        return SKIP

    folder = capture_dirs.new_dir("run-", args.output)
    env = os.environ.copy()
    env["OSC_STAGE_LUA"] = args.stage.read_text(encoding="utf-8")
    # The units themselves and not their icons.
    env["OSC_STAGE_UI_FRAME"] = "1"
    env["OSC_STAGE_UI_LUA"] = "ConExecute('ui_NisRenderIcons false')"
    command = [
        str(args.engine), "--init", init, "--fa-path", fa_path,
        "--map", "/maps/SCMP_009/SCMP_009_scenario.lua",
        # Without fog, because the units are enemies.
        "--no-fow",
        # From above and near, so that all of them are in the picture.
        "--camera-x", "172", "--camera-z", "572", "--camera-dist", "175",
        "--camera-pitch", "0.9", "--capture-frames", FRAMES,
        "--capture-dir", str(folder),
    ]
    result = subprocess.run(command, env=env, text=True,
                            stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                            timeout=300)
    log_path = folder / "run.log"
    log_path.write_text(result.stdout, encoding="utf-8")
    if result.returncode:
        raise RuntimeError(
            f"engine exited {result.returncode}; inspect {log_path}")
    if "[stage-ui] OSC_STAGE_UI_LUA ran at frame 1 " not in result.stdout:
        raise RuntimeError(f"mesh-mode fixture did not run; inspect {log_path}")
    # An option that the program does not know would move the camera without an error.
    if "unrecognised command-line option" in result.stdout:
        raise RuntimeError(
            f"the engine rejected an option in this gate's own command line "
            f"(see {log_path}) — a camera flag was probably misspelled and "
            f"is being ignored")
    if "Shader compile error" in result.stdout or "shaders failed to compile" in result.stdout:
        raise RuntimeError(f"mesh shader compilation failed; inspect {log_path}")

    # The camera sees the ground, by the first picture. The names of the surfaces alone would
    # also be right from below.
    first_frame = folder / f"frame_{FRAMES.split(',')[0]}.png"
    sky = top_sky_fraction(first_frame)
    if sky > 0.85:
        raise RuntimeError(
            f"{sky:.0%} of the first frame's top third is one flat colour — "
            f"the camera is framing sky, not the fixture. Check the "
            f"--camera-* flags; inspect {log_path}")
    frame_count = len(FRAMES.split(","))
    # In the first picture every mesh is found; later ones may lack those of shots. A surface
    # that we do not have is a fault in any of them.
    unresolved = re.findall(r"\[capture\] mesh_unresolved=(\d+)", result.stdout)
    unresolved_ids = re.findall(
        r"\[capture\] mesh_unresolved_ids=([^\n\r]*)", result.stdout)
    unimplemented = re.findall(
        r"\[capture\] mesh_unimplemented_instances=(\d+)", result.stdout)
    if (len(unresolved) != frame_count or len(unimplemented) != frame_count
            or len(unresolved_ids) != frame_count):
        raise RuntimeError(
            f"expected {frame_count} per-frame census lines, found "
            f"{len(unresolved)} unresolved / {len(unresolved_ids)} "
            f"unresolved-ids / {len(unimplemented)} "
            f"unimplemented; inspect {log_path}")
    early_ids = {i for i in unresolved_ids[0].split(",") if i}
    # If the list and the number differ the program counts wrongly.
    if len(early_ids) != int(unresolved[0]):
        raise RuntimeError(
            f"mesh_unresolved={unresolved[0]} but the id census names "
            f"{len(early_ids)}: {sorted(early_ids)}; inspect {log_path}")
    # Without case, because the names come in both ways.
    tolerated = {name.lower() for name in MESHLESS_BY_DESIGN}
    unexpected = sorted(i for i in early_ids if i.lower() not in tolerated)
    if unexpected:
        raise RuntimeError(
            f"blueprint(s) failed to resolve a mesh on the fixture frame: "
            f"{unexpected}; texture/mesh failure can masquerade as material "
            f"failure. Only {sorted(MESHLESS_BY_DESIGN)} ship without a "
            f"Display table and are tolerated; inspect {log_path}")
    if any(v != "0" for v in unimplemented):
        raise RuntimeError(
            "a drawn mesh retained the generic material fallback; "
            f"inspect {log_path}")

    matches = re.findall(r"\[capture\] mesh_materials=([^\n\r]*)", result.stdout)
    if len(matches) != 2:
        raise RuntimeError(
            f"expected one material census per capture frame, found "
            f"{len(matches)}; inspect {log_path}")

    def census(match: str) -> dict[str, int]:
        counts: dict[str, int] = {}
        for cell in match.split(","):
            if not cell:
                continue
            name, value = cell.rsplit(":", 1)
            counts[name] = int(value)
        return counts

    early = census(matches[0])
    late = census(matches[1])
    missing_early = sorted(name for name in EARLY if early.get(name, 0) < 1)
    if missing_early:
        raise RuntimeError(
            f"required material(s) absent from frame-10 draw population: "
            f"{missing_early}; census={early}; inspect {log_path}")
    missing_late = sorted(name for name in LATE if late.get(name, 0) < 1)
    if missing_late:
        raise RuntimeError(
            f"required material(s) absent from frame-220 draw population: "
            f"{missing_late}; census={late}; inspect {log_path}")
    for frame in FRAMES.split(","):
        png = folder / f"frame_{frame}.png"
        if not png.is_file():
            raise RuntimeError(f"capture retained no frame: {png}")
    print("mesh-material capture: PASS " +
          ", ".join(f"{name}={early[name]}" for name in sorted(EARLY)) +
          " | " +
          ", ".join(f"{name}={late[name]}" for name in sorted(LATE)) +
          f" | frame-10 unresolved={len(early_ids)} "
          f"(all meshless by design: {sorted(early_ids)})")
    print(f"mesh-material capture artifacts: {folder}/frame_10.png, "
          f"{folder}/frame_{FRAMES.split(',')[1]}.png")
    return 0


if __name__ == "__main__":
    try:
        raise SystemExit(capture_dirs.run(main))
    except (RuntimeError, subprocess.TimeoutExpired) as error:
        print(f"mesh-material capture: FAIL: {error}", file=sys.stderr)
        raise SystemExit(1)
