#!/usr/bin/env python3
"""OpenSupcom changes nothing outside its own folders: to be run for both games before each release.

    python3 tools/check_own_folders.py --engine build-rel/opensupcom --profile faf      (or vanilla)
    python3 tools/check_own_folders.py --selftest      does the comparison notice a change? Needs no game

A home folder is made up. In it are the game and FAF's data folder, with every small file as a copy and the large ones as
links to the installed ones, and what the original program and FAF's client keep there: settings, a cache of shaders,
saved games, maps. Then, in hidden windows:

  - a first start: the setup screen, filled in as by a player, the menu, an option, a match, its score, its replay, and out
    (tests/data/own-folders.lua);
  - the next one: the setup screen again, left with Back, and the menu. FAF's folder has no fa_path.lua then, and its start
    file is a stranger's, who tries to delete a saved game and more.

Before and after each, everything outside our folders is compared, the working directory and the one for temporary files
as well: names, kinds, rights, sizes and times, those of the folders too, so that a file that came and went is noticed,
and of every small file what is in it. What a click cannot do in a hidden window is not reached: the system's own dialog
for choosing a folder, full screen, the trash, the browser. And no run that nobody watches writes opensupcom.log, but
opensupcom-unattended.log beside it.

A computer without a graphics chip draws a frame in seconds: --size 640x400 --patience 3000 there.
"""
from __future__ import annotations

import argparse
import hashlib
import os
from pathlib import Path
import re
import shutil
import stat
import subprocess
import sys
import tempfile
import time

import capture_dirs

SKIP = 77
DATA = Path(__file__).resolve().parent.parent / "tests" / "data"
EVERY, FRAMES = 10, 15000  # the script runs so often, and one that has got stuck ends there
SMALL = 64 * 1024
ORIGINAL = "Gas Powered Games/Supreme Commander Forged Alliance"


def seen(path: Path) -> tuple:
    """What there is to know about a file, a folder or a link, without the time when it was last read."""
    own = path.lstat()
    if stat.S_ISLNK(own.st_mode):
        try:
            there = path.stat()
        except OSError:
            return "link to nothing", os.readlink(path)
        return "link", os.readlink(path), there.st_size, there.st_mtime_ns
    if stat.S_ISDIR(own.st_mode):
        return "folder", stat.S_IMODE(own.st_mode), own.st_mtime_ns
    content = hashlib.sha256(path.read_bytes()).hexdigest() if own.st_size <= SMALL else ""
    return "file", stat.S_IMODE(own.st_mode), own.st_size, own.st_mtime_ns, content


def all_of(roots: list[Path], ours: list[Path]) -> dict[str, tuple]:
    """Everything in `roots`, but not what is in `ours`."""
    found = {}
    for root in roots:
        found[str(root)] = seen(root)
        for folder, folders, files in os.walk(root):
            at = Path(folder)
            folders[:] = [name for name in folders if at / name not in ours]
            for name in folders + files:
                found[str(at / name)] = seen(at / name)
    return found


def differences(before: dict, after: dict) -> list[str]:
    out = [f"new: {name}" for name in sorted(after.keys() - before.keys())]
    out += [f"gone: {name}" for name in sorted(before.keys() - after.keys())]
    out += [f"changed: {name}: {before[name]} is now {after[name]}"
            for name in sorted(before.keys() & after.keys()) if before[name] != after[name]]
    return out


def second_copy(source: Path, target: Path) -> None:
    """The folder with its small files as copies and the others as links; a second name, or a copy, where the system
    allows no links."""
    for folder, folders, files in os.walk(source):
        here = target / Path(folder).relative_to(source)
        here.mkdir(parents=True, exist_ok=True)
        for name in files:
            old, new = Path(folder) / name, here / name
            if old.stat().st_size <= SMALL:
                shutil.copy2(old, new)
                new.chmod(0o644)
                continue
            for way in (os.symlink, os.link, shutil.copy2):
                try:
                    way(old.resolve(), new)
                    break
                except OSError:
                    if way is shutil.copy2:
                        raise


def write(file: Path, text: str) -> None:
    file.parent.mkdir(parents=True, exist_ok=True)
    file.write_text(text, encoding="utf-8")


def selftest() -> int:
    """Each of these is done to a folder, and has to be noticed; reading in it has not."""
    def same_size(root: Path) -> None:
        file = root / "sub/small.txt"
        times = file.stat()
        file.write_text("thEre", encoding="utf-8")
        os.utime(file, ns=(times.st_atime_ns, times.st_mtime_ns))

    def came_and_went(root: Path) -> None:
        (root / "sub/short.tmp").write_text("x", encoding="utf-8")
        (root / "sub/short.tmp").unlink()

    changes = {
        "a new file": lambda root: write(root / "sub/new.txt", "x"),
        "a new folder": lambda root: (root / "new").mkdir(),
        "a file that has gone": lambda root: (root / "sub/small.txt").unlink(),
        "another name": lambda root: (root / "sub/small.txt").rename(root / "sub/Small2.txt"),
        "another letter, with the old time": same_size,
        "a large file written to its end": lambda root: (root / "large.bin").open("ab").write(b"x"),
        "the same written again": lambda root: write(root / "sub/small.txt", "there"),
        "a file that came and went": came_and_went,
    }
    missed = []
    with tempfile.TemporaryDirectory() as temp:
        for number, (name, change) in enumerate({"nothing": lambda root: None, **changes}.items()):
            root = Path(temp) / str(number)
            write(root / "sub/small.txt", "there")
            write(root / "Ours/mine.txt", "x")
            (root / "large.bin").write_bytes(b"x" * (SMALL + 1))
            before = all_of([root], [root / "Ours"])
            time.sleep(0.05)  # longer than the clock of any disk needs for its next step
            (root / "sub/small.txt").read_bytes()
            write(root / "Ours/another.txt", "x")
            change(root)
            noticed = bool(differences(before, all_of([root], [root / "Ours"])))
            if noticed != (name != "nothing"):
                missed.append(name)
    print(f"own folders, selftest: {'FAIL, wrong about ' + ', '.join(missed) if missed else f'PASS, {len(changes)} changes'}")
    return 1 if missed else 0


def main(args: argparse.Namespace) -> int:
    faf = args.profile == "faf"
    init, fa = os.getenv("OSC_FAF_INIT" if faf else "OSC_VANILLA_INIT"), os.getenv("OSC_FA_PATH")
    if not init or not fa or not Path(init).is_file() or not Path(fa).is_dir():
        print("own folders: SKIP, the game's folder and an init file are needed")
        return SKIP
    work = capture_dirs.new_dir("osc-own-folders-")
    home, here, temp = work / "home", work / "here", work / "temp"
    game, client = home / "Games/Forged Alliance", home / ".faforever"

    # -- What a player has --
    if sys.platform == "darwin":
        ours = [home / "Library/Application Support/OpenSupcom", home / "Library/Logs/OpenSupcom",
                home / "Library/Caches/OpenSupcom"]
    elif os.name == "nt":  # its log goes to the player's real folder for that, which is ours
        ours = [home / "AppData/Local/OpenSupcom", temp / "OpenSupcom"]
    else:
        ours = [home / ".config/opensupcom", home / ".local/state/opensupcom", home / ".cache/OpenSupcom"]
    # What the graphics driver and the sound system of Linux keep for every program.
    systems = [home / name for name in (".cache/mesa_shader_cache", ".cache/mesa_shader_cache_db", ".cache/nvidia", ".nv",
                                        ".config/pulse")] if sys.platform.startswith("linux") else []
    for folder in (*ours, *systems, here, temp):
        folder.mkdir(parents=True, exist_ok=True)
    second_copy(Path(fa), game)
    if faf:
        second_copy(Path(init).resolve().parent.parent, client)
        shutil.copyfile(DATA / "fa_path_client_fixture.lua", client / "fa_path.lua")
    for place in ("AppData/Local", ".local/share", "Library/Application Support", ".wine/drive_c/users/me/AppData/Local"):
        write(home / place / ORIGINAL / "Game.prefs", "profile = {}\n")
        write(home / place / ORIGINAL / "cache/mesh.1.5.3599", "a shader of the original")
        write(home / place / ORIGINAL / "cache/particle.9999", "another one")
    write(home / "Documents/My Games" / ORIGINAL / "savegames/Me/mine.SCFASaveGame", "mine")
    write(home / "Documents/My Games" / ORIGINAL / "replays/Me/mine.SCFAReplay", "mine")
    write(home / "Documents/My Games" / ORIGINAL / "maps/half a map/half_scenario.lua", "version = 3\n")
    write(here / "fa_path.lua", "-- somebody else's\n")

    watched = [home, here, temp]
    if os.name == "nt":  # the system's folders cannot be moved for one program, so the real ones are looked at
        watched += [folder for folder in (Path(os.environ["LOCALAPPDATA"]) / "Gas Powered Games",
                                          Path.home() / "Documents/My Games/Gas Powered Games") if folder.is_dir()]

    env = {name: value for name, value in os.environ.items() if not name.startswith("OSC_") or name == "OSC_NO_SCREEN"}
    env |= {"HOME": str(home), "CFFIXED_USER_HOME": str(home), "TMPDIR": str(temp), "TEMP": str(temp), "TMP": str(temp),
            "XDG_CONFIG_HOME": str(home / ".config"), "XDG_STATE_HOME": str(home / ".local/state"),
            "XDG_CACHE_HOME": str(home / ".cache"), "OSC_MUTE_AUDIO": "1", "OSC_NO_WINDOW": "1"}
    config = ours[0] / "config.json"
    width, _, height = args.size.partition("x")
    size = ["--width", width, "--height", height] if height else []
    count = 0

    def run(part: str, options: list[str], more: dict[str, str]) -> str:
        nonlocal count
        before = all_of(watched, ours + systems)
        count = len(before)
        begin = time.monotonic()
        with (work / f"{part}.log").open("w", encoding="utf-8") as out:
            code = subprocess.run([str(args.engine.resolve()), "--config", str(config), "--hidden-window",
                                   "--capture-dir", str(work / f"{part}-pictures"), *size, *options],
                                  stdin=subprocess.DEVNULL, stdout=out, stderr=subprocess.STDOUT,
                                  timeout=args.patience, cwd=here,
                                  env=env | more).returncode
        log = (work / f"{part}.log").read_text(encoding="utf-8", errors="replace")
        if re.search(r"No window could be opened|Failed to create Vulkan instance|windowing_extensions_not_present", log):
            print("own folders: no window to draw in on this computer: SKIPPED, not passed")
            raise SystemExit(SKIP)
        assert code >= 0, f"'{part}' has crashed: {code}"
        changed = [line.replace(str(work), "") for line in differences(before, all_of(watched, ours + systems))]
        assert not changed, f"'{part}' has changed what is not ours:\n  " + "\n  ".join(changed[:40])
        assert f"[profile] {'faf' if faf else 'vanilla'}-exe" in log and "Front-end menu CreateUI() succeeded" in log, \
            f"'{part}' did not get to the menu of this game"
        print(f"own folders ({args.profile}): '{part}' took {time.monotonic() - begin:.0f} s", flush=True)
        return log

    # -- The first evening --
    fill = ["--first-run-autoapply", str(game)] + (["--first-run-autoapply-faf", str(client)] if faf else [])
    log = run("first", [*fill, "--first-run-click", "button.log,choice.log", "--capture-frames", str(FRAMES)],
              {"OSC_STAGE_UI_LUA": (DATA / "own-folders.lua").read_text(encoding="utf-8"),
               "OSC_STAGE_UI_FRAME": ",".join(map(str, range(300, FRAMES, EVERY)))})
    steps = re.findall(r"\[own folders\] (.*)", log)
    assert "done" in steps, f"the evening ended after: {steps[-2:]}"
    assert "OSC_STAGE_UI_LUA raised" not in log, "the player's script has raised an error"
    assert "The replay is the match that was recorded" in log, "the replay was not watched to its end"
    # It has written what it had to, or a run that wrote nothing at all would pass.
    made = {path.name for folder in ours for path in folder.rglob("*") if path.is_file()}
    wanted = {"config.json", "Game.prefs", "LastGame.OSCReplay"} | (set() if os.name == "nt" else {"opensupcom-unattended.log"})
    assert wanted <= made, f"our own folders have only {sorted(made)}"

    # -- The next one --
    tries = []
    if faf:
        (client / "fa_path.lua").unlink()
        saved = home / "Documents/My Games" / ORIGINAL / "savegames/Me/mine.SCFASaveGame"
        tries = [f"os.remove([[{saved}]])", f"os.rename([[{saved}]], [[{saved}.old]])", f"io.open([[{saved}]], 'w')",
                 f"io.output([[{game / 'new.txt'}]])", f"io.open([[{client / 'new.txt'}]], 'a')", f"os.remove([[{config}]])"]
        start = client / "bin/init_faf.lua"
        start.write_bytes("".join(f"pcall(function() {one} end) " for one in tries).encode() + start.read_bytes())
    log = run("second", ["--setup", "--first-run-back", "--capture-frames", "60"], {})
    assert "back into the game as it was" in log, "the setup screen was not there, or has no way back"
    refused = log.count("The start script may not change")
    assert refused == len(tries) and config.is_file(), f"of the stranger's {len(tries)} tries {refused} were refused"

    print(f"own folders ({args.profile}): {count} files and folders outside of ours are as they were, and ours have "
          f"{len(made)} files. PASS")
    return 0


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--engine", type=Path)
    parser.add_argument("--profile", choices=("faf", "vanilla"))
    parser.add_argument("--selftest", action="store_true")
    parser.add_argument("--size", default="", help="of the hidden window, as 640x400")
    parser.add_argument("--patience", type=int, default=500, help="seconds for each of the two starts")
    options = parser.parse_args()
    if options.selftest:
        raise SystemExit(selftest())
    if not options.engine or not options.profile:
        parser.error("--engine and --profile are needed, or --selftest")
    try:
        raise SystemExit(capture_dirs.run(lambda: main(options)))
    except (AssertionError, OSError, subprocess.TimeoutExpired) as e:
        print(f"own folders: FAIL, {e}")
        raise SystemExit(1)
