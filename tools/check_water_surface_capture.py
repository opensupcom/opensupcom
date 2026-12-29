#!/usr/bin/env python3
"""The water at a fixed place. The first picture is held against numbers in a file, 16x16
brightnesses and coarse on purpose, and between the pictures the open water has to move.
"""
from __future__ import annotations

import argparse
import json
import os
import pathlib
import struct
import subprocess
import sys
import zlib

# The numbers are kept for each version of the game's files, see tools/corpus_tag.py.
sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
import capture_dirs
from corpus_tag import resolve_per_corpus, corpus_key  # noqa: E402


SKIP = 77
CAPTURE_SIGNATURE_HELP = (
    "write the measured signature into the contract under the "
    "mounted corpus key instead of comparing")


def load_contract(path: pathlib.Path) -> dict:
    contract = json.loads(path.read_text(encoding="utf-8"))
    signature, sig_key = resolve_per_corpus(contract)
    # It says whose numbers it took.
    contract["expected_signature"] = signature
    contract["_signature_corpus"] = sig_key
    if len(signature) != 512:
        raise ValueError(
            f"expected_signature has {len(signature)} hex digits, expected 512"
        )
    bytes.fromhex(signature)
    frame = int(contract["frame"])
    motion_frame = int(contract["motion_frame"])
    if motion_frame <= frame:
        raise ValueError(
            f"motion_frame {motion_frame} must follow surface frame {frame}"
        )
    region = contract["motion_region"]
    for key in ("x_fraction", "y_fraction", "width_fraction", "height_fraction"):
        value = float(region[key])
        if value < 0.0 or value > 1.0:
            raise ValueError(f"motion_region.{key}={value} is outside [0, 1]")
    if float(region["width_fraction"]) <= 0.0 or float(region["height_fraction"]) <= 0.0:
        raise ValueError("motion_region must have positive width and height")
    if (float(region["x_fraction"]) + float(region["width_fraction"]) > 1.0 or
            float(region["y_fraction"]) + float(region["height_fraction"]) > 1.0):
        raise ValueError("motion_region extends outside the captured image")
    return contract


def read_manifest(path: pathlib.Path, frame: int) -> dict:
    if not path.is_file():
        raise RuntimeError(f"capture wrote no manifest: {path}")
    matches = []
    for line in path.read_text(encoding="utf-8").splitlines():
        if not line or line.startswith("#"):
            continue
        columns = line.split("\t")
        if len(columns) != 6:
            raise RuntimeError(
                f"malformed manifest row ({len(columns)} columns): {line!r}"
            )
        if int(columns[0]) == frame:
            matches.append(columns)
    if len(matches) != 1:
        raise RuntimeError(
            f"manifest has {len(matches)} rows for required frame {frame}, expected 1"
        )
    row = matches[0]
    return {
        "frame": int(row[0]),
        "width": int(row[1]),
        "height": int(row[2]),
        "black_fraction": float(row[3]),
        "signature": row[4],
        "png": pathlib.Path(row[5]),
    }


def check_capture(contract: dict, capture: dict) -> None:
    signature = capture["signature"]
    expected = contract["expected_signature"]
    if len(signature) != len(expected):
        raise RuntimeError(
            f"signature has {len(signature)} hex digits, expected {len(expected)}"
        )
    try:
        actual_cells = list(bytes.fromhex(signature))
        expected_cells = list(bytes.fromhex(expected))
    except ValueError as error:
        raise RuntimeError(f"manifest signature is not hexadecimal: {error}") from error

    width = capture["width"]
    height = capture["height"]
    if width <= 0 or height <= 0:
        raise RuntimeError(f"invalid capture size {width}x{height}")
    aspect = width / height
    expected_aspect = float(contract["expected_aspect_ratio"])
    aspect_tolerance = float(contract["aspect_ratio_tolerance"])
    if abs(aspect - expected_aspect) > aspect_tolerance:
        raise RuntimeError(
            f"capture aspect ratio {aspect:.6f} is outside "
            f"{expected_aspect:.6f} +/- {aspect_tolerance:.6f}"
        )

    black = capture["black_fraction"]
    black_max = float(contract["black_fraction_max"])
    if black > black_max:
        raise RuntimeError(
            f"capture black fraction {black:.6f} exceeds {black_max:.6f}"
        )

    tolerance = int(contract["signature_cell_tolerance"])
    max_cells = int(contract["signature_max_cells"])
    deltas = [abs(actual - wanted)
              for actual, wanted in zip(actual_cells, expected_cells)]
    over = sum(delta > tolerance for delta in deltas)
    mean = sum(deltas) / len(deltas)
    if over > max_cells:
        # It prints what it has measured, because otherwise nobody could write new numbers.
        raise RuntimeError(
            f"water surface signature differs in {over}/256 cells "
            f"(limit {max_cells}, per-cell tolerance {tolerance}); "
            f"mean cell delta {mean:.3f}; inspect {capture['png']}\n"
            f"  baseline corpus : {contract.get('_signature_corpus')}\n"
            f"  mounted corpus  : {corpus_key()}\n"
            f"  measured        : {signature}"
        )
    if not capture["png"].is_file():
        raise RuntimeError(f"manifest names no retained PNG: {capture['png']}")
    print(
        f"water-surface capture: PASS frame={capture['frame']} "
        f"size={width}x{height} black={black:.6f} "
        f"cells-over-{tolerance}={over}/256 mean-cell-delta={mean:.3f}"
    )
    print(f"water-surface capture artifact: {capture['png']}")


def read_rgba8_png(path: pathlib.Path) -> tuple[int, int, bytes]:
    """An RGBA8 PNG as frame_capture writes it."""
    data = path.read_bytes()
    if data[:8] != b"\x89PNG\r\n\x1a\n":
        raise RuntimeError(f"capture is not a PNG: {path}")

    offset = 8
    width = height = None
    compressed = bytearray()
    saw_iend = False
    while offset + 12 <= len(data):
        length = struct.unpack_from(">I", data, offset)[0]
        chunk_type = data[offset + 4:offset + 8]
        payload_start = offset + 8
        payload_end = payload_start + length
        chunk_end = payload_end + 4
        if chunk_end > len(data):
            raise RuntimeError(f"truncated PNG chunk in {path}")
        payload = data[payload_start:payload_end]
        if chunk_type == b"IHDR":
            if length != 13:
                raise RuntimeError(f"invalid IHDR length in {path}")
            width, height, depth, color, compression, filtering, interlace = (
                struct.unpack(">IIBBBBB", payload)
            )
            if (depth, color, compression, filtering, interlace) != (8, 6, 0, 0, 0):
                raise RuntimeError(
                    f"unsupported PNG format in {path}: depth={depth} color={color} "
                    f"compression={compression} filter={filtering} interlace={interlace}"
                )
        elif chunk_type == b"IDAT":
            compressed.extend(payload)
        elif chunk_type == b"IEND":
            saw_iend = True
            break
        offset = chunk_end

    if width is None or height is None or not compressed or not saw_iend:
        raise RuntimeError(f"PNG is missing IHDR, IDAT, or IEND: {path}")
    if width <= 0 or height <= 0:
        raise RuntimeError(f"invalid PNG dimensions {width}x{height}: {path}")

    try:
        filtered = zlib.decompress(bytes(compressed))
    except zlib.error as error:
        raise RuntimeError(f"cannot decompress PNG {path}: {error}") from error
    stride = width * 4
    expected = height * (stride + 1)
    if len(filtered) != expected:
        raise RuntimeError(
            f"decoded PNG has {len(filtered)} bytes, expected {expected}: {path}"
        )

    def paeth(left: int, above: int, upper_left: int) -> int:
        estimate = left + above - upper_left
        dl = abs(estimate - left)
        da = abs(estimate - above)
        du = abs(estimate - upper_left)
        if dl <= da and dl <= du:
            return left
        if da <= du:
            return above
        return upper_left

    pixels = bytearray(height * stride)
    source = 0
    for y in range(height):
        filter_type = filtered[source]
        source += 1
        if filter_type > 4:
            raise RuntimeError(f"unsupported PNG filter {filter_type}: {path}")
        row_start = y * stride
        prior_start = row_start - stride
        for x in range(stride):
            encoded = filtered[source]
            source += 1
            left = pixels[row_start + x - 4] if x >= 4 else 0
            above = pixels[prior_start + x] if y > 0 else 0
            upper_left = pixels[prior_start + x - 4] if y > 0 and x >= 4 else 0
            if filter_type == 0:
                decoded = encoded
            elif filter_type == 1:
                decoded = encoded + left
            elif filter_type == 2:
                decoded = encoded + above
            elif filter_type == 3:
                decoded = encoded + ((left + above) // 2)
            else:
                decoded = encoded + paeth(left, above, upper_left)
            pixels[row_start + x] = decoded & 0xFF
    return width, height, bytes(pixels)


def check_motion(contract: dict, first: dict, second: dict) -> None:
    first_width, first_height, first_pixels = read_rgba8_png(first["png"])
    second_width, second_height, second_pixels = read_rgba8_png(second["png"])
    if (first_width, first_height) != (second_width, second_height):
        raise RuntimeError(
            "temporal captures have different dimensions: "
            f"{first_width}x{first_height} vs {second_width}x{second_height}"
        )
    if (first_width, first_height) != (first["width"], first["height"]):
        raise RuntimeError("first PNG dimensions disagree with its manifest row")
    if (second_width, second_height) != (second["width"], second["height"]):
        raise RuntimeError("second PNG dimensions disagree with its manifest row")

    region = contract["motion_region"]
    x0 = round(first_width * float(region["x_fraction"]))
    y0 = round(first_height * float(region["y_fraction"]))
    region_width = round(first_width * float(region["width_fraction"]))
    region_height = round(first_height * float(region["height_fraction"]))
    x1 = min(first_width, x0 + region_width)
    y1 = min(first_height, y0 + region_height)
    if x1 <= x0 or y1 <= y0:
        raise RuntimeError("motion region is empty at the captured resolution")

    changed = 0
    channel_delta = 0
    changed_channel_delta = 0
    for y in range(y0, y1):
        for x in range(x0, x1):
            offset = (y * first_width + x) * 4
            deltas = [abs(first_pixels[offset + channel] -
                          second_pixels[offset + channel])
                      for channel in range(3)]
            pixel_delta = sum(deltas)
            channel_delta += pixel_delta
            if pixel_delta != 0:
                changed += 1
                changed_channel_delta += pixel_delta

    total = (x1 - x0) * (y1 - y0)
    changed_fraction = changed / total
    mean_channel_delta = channel_delta / (total * 3)
    changed_mean_channel_delta = (
        changed_channel_delta / (changed * 3) if changed else 0.0
    )
    min_changed_fraction = float(contract["motion_min_changed_fraction"])
    min_mean_channel_delta = float(contract["motion_min_mean_channel_delta"])
    if (changed_fraction < min_changed_fraction or
            mean_channel_delta < min_mean_channel_delta):
        raise RuntimeError(
            f"water is temporally static in frames {first['frame']} and "
            f"{second['frame']}: changed={changed}/{total} "
            f"({changed_fraction:.6f}, minimum {min_changed_fraction:.6f}), "
            f"mean-channel-delta={mean_channel_delta:.6f} "
            f"(minimum {min_mean_channel_delta:.6f}); inspect "
            f"{first['png']} and {second['png']}"
        )
    print(
        f"water-motion capture: PASS frames={first['frame']},{second['frame']} "
        f"region={x0},{y0} {x1 - x0}x{y1 - y0} "
        f"changed={changed}/{total} ({changed_fraction:.6f}) "
        f"mean-channel-delta={mean_channel_delta:.6f} "
        f"changed-mean-channel-delta={changed_mean_channel_delta:.6f}"
    )
    print(f"water-motion capture artifacts: {first['png']} {second['png']}")


def game_folders() -> tuple[str, str]:
    """OSC_FA_PATH and OSC_FAF_INIT; skips where there is no game."""
    fa_path = os.environ.get("OSC_FA_PATH", "")
    faf_init = os.environ.get("OSC_FAF_INIT", "")
    if not fa_path or not pathlib.Path(fa_path).is_dir():
        print(
            "water-surface capture: OSC_FA_PATH is absent or invalid; "
            "source ./.opensupcom.env — SKIPPED, not passed"
        )
        raise SystemExit(SKIP)
    if not faf_init or not pathlib.Path(faf_init).is_file():
        print(
            "water-surface capture: OSC_FAF_INIT is absent or invalid; "
            "source ./.opensupcom.env — SKIPPED, not passed"
        )
        raise SystemExit(SKIP)
    return fa_path, faf_init


def capture(engine: pathlib.Path, output_root: pathlib.Path,
            contract: dict) -> pathlib.Path:
    fa_path, faf_init = game_folders()
    if not engine.is_file():
        raise RuntimeError(f"engine does not exist: {engine}")

    output_root.mkdir(parents=True, exist_ok=True)
    run_dir = capture_dirs.new_dir("run-", output_root)
    camera = contract["camera"]
    frame = int(contract["frame"])
    motion_frame = int(contract["motion_frame"])
    command = [
        str(engine),
        "--init", faf_init,
        "--fa-path", fa_path,
        "--map", contract["map"],
        "--camera-x", str(camera["x"]),
        "--camera-z", str(camera["z"]),
        "--camera-dist", str(camera["distance"]),
        "--camera-yaw", str(camera["yaw"]),
        "--camera-pitch", str(camera["pitch"]),
        # With a lens of its own, because the numbers are of the whole picture.
        "--camera-fov", str(camera.get("fov", 0.785)),
        # Without fog.
        "--no-fow",
        "--capture-frames", f"{frame},{motion_frame}",
        "--capture-dir", str(run_dir),
    ]
    environment = os.environ.copy()
    environment["OSC_MUTE_AUDIO"] = "1"
    result = subprocess.run(
        command, capture_output=True, text=True, env=environment, timeout=300
    )
    log = result.stdout + result.stderr
    (run_dir / "run.log").write_text(log, encoding="utf-8")
    no_display = (
        "windowing_extensions_not_present" in log
        or "Failed to create Vulkan instance" in log
    )
    if no_display:
        print(
            "water-surface capture: no window/Vulkan surface; run on a "
            "desktop session — SKIPPED, not passed"
        )
        raise SystemExit(SKIP)
    if result.returncode != 0:
        tail = "\n".join(log.splitlines()[-30:])
        raise RuntimeError(
            f"engine exited {result.returncode}; retained log {run_dir / 'run.log'}\n"
            f"{tail}"
        )
    return run_dir / "manifest.tsv"


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--engine", type=pathlib.Path)
    parser.add_argument("--contract", type=pathlib.Path, required=True)
    parser.add_argument("--output", type=pathlib.Path)
    parser.add_argument(
        "--manifest", type=pathlib.Path,
        help="check a retained manifest instead of launching the engine",
    )
    parser.add_argument("--capture-signature", action="store_true",
                        help="%s" % CAPTURE_SIGNATURE_HELP)
    args = parser.parse_args()
    if args.manifest is None and (args.engine is None or args.output is None):
        parser.error("--engine and --output are required without --manifest")

    try:
        if args.capture_signature:
            # To write new numbers none need to be there.
            raw = json.loads(args.contract.read_text(encoding="utf-8"))
            manifest = args.manifest or capture(args.engine, args.output, raw)
            first = read_manifest(manifest, int(raw["frame"]))
            key = corpus_key()
            table = raw.get("expected_signature")
            if isinstance(table, str):
                table = {}          # legacy single value; supersede it
            table = dict(table or {})
            table[key] = first["signature"]
            raw["expected_signature"] = table
            args.contract.write_text(json.dumps(raw, indent=1) + "\n",
                                     encoding="utf-8")
            print(f"water-surface capture: sealed {key} = "
                  f"{first['signature'][:32]}...")
            print(f"  corpora in contract: {', '.join(sorted(table))}")
            return 0
        if args.manifest is None:
            game_folders()      # before the seal, which is one per version of FAF
        contract = load_contract(args.contract)
        manifest = args.manifest
        if manifest is None:
            manifest = capture(args.engine, args.output, contract)
        first = read_manifest(manifest, int(contract["frame"]))
        second = read_manifest(manifest, int(contract["motion_frame"]))
        check_capture(contract, first)
        check_motion(contract, first, second)
    except (OSError, ValueError, RuntimeError, subprocess.TimeoutExpired) as error:
        print(f"water-surface capture: FAIL: {error}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(capture_dirs.run(main))
