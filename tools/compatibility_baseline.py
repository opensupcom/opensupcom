#!/usr/bin/env python3
"""Does the program still do the same after a change under the bonnet?

    verify                 what must hold of any program with any game data (ctest)
    compare --against B    this program and another one, side by side on this machine
    capture                write the list of functions for scripts anew

`compare` needs the program from before; build it in a worktree of its own. It says what
differs, and where the two matches part first.

`verify` asks for what does not depend on the game's files:

  * a skirmish of the computer against itself runs the same twice;
  * who is allied: everybody has an answer about everybody, both sides give the same
    one, and nobody who plays is allied with anybody but civilians;
  * front end, game, front end, game: the program gets through, without a complaint;
  * both of these are drawn, and are not the same picture;
  * the functions for scripts are those of the list, which is our own.

Pictures need Vulkan. Without it `verify` says so and leaves them out.
"""
from __future__ import annotations

import argparse
import hashlib
import json
import re
import os
import pathlib
import shutil
import subprocess
import sys

REPO = pathlib.Path(__file__).resolve().parent.parent
DEFAULT_OUT = REPO / "tests" / "data" / "compatibility-baseline.json"

# From the environment. By hand: load .opensupcom.env first.
VANILLA_INIT = os.environ.get("OSC_VANILLA_INIT") or \
    "OSC_VANILLA_INIT-is-not-set"
FAF_INIT = os.environ.get("OSC_FAF_INIT") or \
    "OSC_FAF_INIT-is-not-set"
FA_PATH = os.environ.get("OSC_FA_PATH") or \
    "OSC_FA_PATH-is-not-set"
MAP = "/maps/SCMP_009/SCMP_009_scenario.lua"
TICKS = 300

# The program: --engine, or the one of build-rel. ctest gives the one that it has just built.
_engine = REPO / "build-rel" / "opensupcom"


def engine() -> pathlib.Path:
    return _engine


def capture_root() -> pathlib.Path:
    """Where the pictures go: beside the program."""
    return engine().parent / "capture"


def run(args: list[str], timeout: int = 600) -> str:
    r = subprocess.run([str(engine()), *args], capture_output=True, text=True,
                       timeout=timeout)
    return r.stdout + r.stderr


def baseline_run(init: str) -> dict:
    """One run for two things: the checksum of the simulation, and who is allied with whom."""
    out = run(["--baseline", "--ai-skirmish", "--init", init,
               "--fa-path", FA_PATH, "--map", MAP, "--ticks", str(TICKS)])
    checkpoints = [l.strip() for l in out.splitlines()
                   if l.startswith("BASELINE ")]
    alliances = [l.strip() for l in out.splitlines()
                 if l.startswith("ALLIANCE ")]
    return {
        "sim_digest": {
            "ticks": TICKS,
            "map": MAP,
            "checkpoints": checkpoints,
            "digest":
                hashlib.sha256("\n".join(checkpoints).encode()).hexdigest()[:16],
        },
        # Who is allied, as lines and not as a checksum, so that one can see what has changed.
        # It depends on the scripts: FAF allies everybody with the civilians, and vanilla does
        # not.
        "alliance_census": {
            "ticks": TICKS,
            "map": MAP,
            "checkpoints": alliances,
        },
    }


def binding_surface() -> dict:
    """What scripts can call, as a checksum and as numbers, because those say whether there is
    more or less.
    """
    out = run(["--dump-bindings"])
    rows = sorted(l for l in out.splitlines() if l and not l.startswith("#"))
    per_state: dict[str, int] = {}
    for r in rows:
        c = r.split("\t")
        if len(c) >= 2:
            per_state[f"{c[0]}/{c[1].split(':')[0]}"] = (
                per_state.get(f"{c[0]}/{c[1].split(':')[0]}", 0) + 1)
    return {
        "total_rows": len(rows),
        "per_state": per_state,
        "digest": hashlib.sha256("\n".join(rows).encode()).hexdigest()[:16],
    }


def session_cycle(init: str) -> dict:
    """Menu, match, menu, match, by the lines of the log."""
    out = run(["--full-smoke-test", "--init", init, "--fa-path", FA_PATH,
               "--map", MAP, "--ai-skirmish", "--ticks", "300"])
    transitions = [l.split("GameState: ")[1].strip()
                   for l in out.splitlines() if "GameState: " in l]
    issues = None
    for l in out.splitlines():
        if "Smoke Test Report" in l:
            issues = l.split("Smoke Test Report (")[1].split(")")[0]
    return {"transitions": transitions, "smoke": issues}


def screenshots(init: str) -> dict:
    """Pictures of the menu and of a match, from one program. Needs a display; without one it
    writes `status: NO DISPLAY`. 16x16 brightnesses, coarse on purpose: a black screen or a
    missing interface is found, and how a driver rounds does not matter.
    """
    out_dir = capture_root()
    rows: dict[str, dict] = {}

    # The menu fades in and is there at frame 60 or 61, by how long the start took: one program
    # gives two pictures there. It is asked for later.
    for label, extra, frames in (("frontend", [], "180"), ("game", ["--map", MAP], "60,180")):
        sub = out_dir / label
        shutil.rmtree(sub, ignore_errors=True)   # never the pictures of an earlier run
        # Without fog, which has a test of its own.
        text = run(["--init", init, "--fa-path", FA_PATH, "--no-fow", *extra,
                    "--capture-frames", frames, "--capture-dir", str(sub)])
        if "windowing_extensions_not_present" in text or \
                "Failed to create Vulkan" in text:
            return {
                "status": "NO DISPLAY",
                "reason": "the engine needs a window and a Vulkan surface; "
                          "this host has neither. Run capture on a desktop "
                          "session (VK_ICD_FILENAMES must point at the "
                          "MoltenVK ICD).",
            }
        man = sub / "manifest.tsv"
        if not man.exists():
            return {"status": "FAILED",
                    "reason": f"no manifest written for {label}"}
        for line in man.read_text(encoding="utf-8").splitlines():
            if not line or line.startswith("#"):
                continue
            frame, w, h, black, sig, _png = line.split("\t")
            rows[f"{label}/{frame}"] = {
                "size": f"{w}x{h}",
                "black_fraction": round(float(black), 4),
                "signature": sig,
            }
    return {"status": "CAPTURED", "frames": rows}


# How much two pictures may differ. All else has to be equal.
SIGNATURE_CELL_TOLERANCE = 24    # per-cell luminance delta, 0..255
SIGNATURE_MAX_CELLS = 16         # of 256 cells, how many may exceed it
BLACK_FRACTION_TOLERANCE = 0.02


def compare_screenshots(old: dict, new: dict) -> list[str]:
    """What is different in two sets of pictures."""
    out: list[str] = []
    if old.get("status") != "CAPTURED" or new.get("status") != "CAPTURED":
        # No fault: one was made without a display.
        if old.get("status") != new.get("status"):
            out.append(f"screenshots: status {old.get('status')} -> "
                       f"{new.get('status')} (not compared)")
        return out

    for frame in sorted(set(old.get("frames", {})) | set(new.get("frames", {}))):
        o = old.get("frames", {}).get(frame)
        n = new.get("frames", {}).get(frame)
        if o is None or n is None:
            out.append(f"screenshots: frame {frame} "
                       f"{'added' if o is None else 'removed'}")
            continue

        db = abs(o["black_fraction"] - n["black_fraction"])
        if db > BLACK_FRACTION_TOLERANCE:
            out.append(f"screenshots: frame {frame} black_fraction "
                       f"{o['black_fraction']} -> {n['black_fraction']}")

        so, sn = o["signature"], n["signature"]
        if len(so) != len(sn):
            out.append(f"screenshots: frame {frame} signature length changed")
            continue
        over = sum(1 for i in range(0, len(so), 2)
                   if abs(int(so[i:i+2], 16) - int(sn[i:i+2], 16))
                   > SIGNATURE_CELL_TOLERANCE)
        if over > SIGNATURE_MAX_CELLS:
            out.append(f"screenshots: frame {frame} signature differs in "
                       f"{over} of 256 cells (limit {SIGNATURE_MAX_CELLS}); "
                       f"compare build-rel/capture/frame_{frame}.png")
    return out


GAMES = {"vanilla": VANILLA_INIT, "faf": FAF_INIT}
CYCLE = ["init -> loading", "loading -> game", "game -> front-end", "front-end -> loading",
         "loading -> game", "game -> score", "score -> front-end"]


def measure() -> dict:
    runs = {game: baseline_run(init) for game, init in GAMES.items()}
    return {
        "sim_digest": {game: run["sim_digest"] for game, run in runs.items()},
        "alliance_census": {game: run["alliance_census"] for game, run in runs.items()},
        "binding_surface": binding_surface(),
        "session_cycle": {game: session_cycle(init) for game, init in GAMES.items()},
        "screenshots": {game: screenshots(init) for game, init in GAMES.items()},
    }


def broken(first: dict, again: dict) -> list[str]:
    """What does not hold of one program: `first` everything, `again` its sim_digest once more."""
    out = []
    for game in GAMES:
        ran = first["sim_digest"][game]["checkpoints"]
        if len(ran) != TICKS // 50 or any(" entities=0 " in line for line in ran):
            out.append(f"{game}: the skirmish did not run: {ran}")
        else:
            out += [f"{game}: two runs of one program part{m}"
                    for m in diff(ran, again[game]["checkpoints"])]
        for line in first["alliance_census"][game]["checkpoints"] or [""]:
            n = {k: int(v) for k, v in re.findall(r"(\w+)=(\d+)", line)}
            if not n or n["allied"] + n["enemy"] + n["neutral"] != n["armies"] * (n["armies"] - 1) \
                    or n["asym"] or n["allied"] != n["allied_civ"] or not n["enemy"]:
                out.append(f"{game}: who is allied: {line or 'nothing printed'}")
                break
        cycle = first["session_cycle"][game]
        if cycle["transitions"] != CYCLE or not (cycle["smoke"] or "").startswith("0 unique issues"):
            out.append(f"{game}: the way through two games: {cycle}")
        shown = first["screenshots"][game]
        if shown["status"] != "CAPTURED":
            if shown["status"] != "NO DISPLAY":
                out.append(f"{game}: pictures: {shown}")
            continue
        frames = shown["frames"]
        # A menu without its film, which not every copy of the game has, is black for the
        # greater part.
        out += [f"{game}: {name} is black ({frames[name]['black_fraction']:.0%})"
                for name, most in (("frontend/180", 0.95), ("game/60", 0.25), ("game/180", 0.25))
                if frames[name]["black_fraction"] > most]
        if not compare_screenshots({"status": "CAPTURED", "frames": {"x": frames["frontend/180"]}},
                                   {"status": "CAPTURED", "frames": {"x": frames["game/180"]}}):
            out.append(f"{game}: the game looks like the front end")
    return out


def diff(old, new, path="") -> list[str]:
    out = []
    if isinstance(old, dict) and isinstance(new, dict):
        if path == "/screenshots":   # with a tolerance: see compare_screenshots
            return [f"/screenshots/{game}: {m}" for game in sorted(old)
                    for m in compare_screenshots(old[game], new[game])]
        for k in sorted(set(old) | set(new)):
            if k not in old:
                out.append(f"{path}/{k}: ADDED")
            elif k not in new:
                out.append(f"{path}/{k}: REMOVED")
            else:
                out += diff(old[k], new[k], f"{path}/{k}")
    elif isinstance(old, list) and isinstance(new, list):
        if old != new:
            # The first tick at which they differ.
            for i, (a, b) in enumerate(zip(old, new)):
                if a != b:
                    out.append(f"{path}[{i}]: {a!r} -> {b!r}")
                    break
            else:
                out.append(f"{path}: length {len(old)} -> {len(new)}")
    elif old != new:
        out.append(f"{path}: {old!r} -> {new!r}")
    return out


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("mode", choices=("capture", "verify", "compare"))
    ap.add_argument("--file", default=str(DEFAULT_OUT))
    ap.add_argument("--engine", default=None,
                    help="the binary to measure (default build-rel/opensupcom)")
    ap.add_argument("--against", help="the binary to compare it with")
    args = ap.parse_args()

    global _engine
    if args.engine:
        _engine = pathlib.Path(args.engine).resolve()
    if args.mode == "compare" and not args.against:
        ap.error("compare needs --against")
    for program in filter(None, (engine(), args.against)):
        if not pathlib.Path(program).exists():
            print(f"{program} not found; build first", file=sys.stderr)
            return 2

    path = pathlib.Path(args.file)
    if args.mode == "capture":
        sealed = {"note": "The names our programs offer to the scripts, sealed by tools/compatibility_baseline.py "
                          "capture. Nothing here depends on the game data.",
                  "binding_surface": binding_surface()}
        path.write_text(json.dumps(sealed, indent=1) + "\n", encoding="utf-8")
        print(f"{path}: {sealed['binding_surface']}")
        return 0

    # 77 means skipped for ctest. It still counts as passed there, so look at the number of
    # skips.
    for p in (VANILLA_INIT, FAF_INIT, FA_PATH):
        if not pathlib.Path(p).exists():
            print(f"SKIPPED: {p} not present — this baseline needs both game "
                  "installs.", file=sys.stderr)
            return 77

    here = measure()
    if args.mode == "compare":
        _engine = pathlib.Path(args.against).resolve()
        changes = diff(measure(), here)
        print(f"{len(changes)} difference(s) between {args.against} and {args.engine or 'this build'}")
    else:
        changes = broken(here, {game: baseline_run(init)["sim_digest"] for game, init in GAMES.items()})
        changes += diff({"binding_surface": json.loads(path.read_text(encoding="utf-8"))["binding_surface"]},
                        {"binding_surface": here["binding_surface"]})
        for game, shown in here["screenshots"].items():
            if shown["status"] == "NO DISPLAY":
                print(f"{game}: no pictures: {shown['reason']}")
        print("compatibility baseline: " + (f"{len(changes)} thing(s) do not hold" if changes else "holds"))
    for c in changes:
        print(f"    {c}")
    return 1 if changes else 0


if __name__ == "__main__":
    sys.exit(main())
