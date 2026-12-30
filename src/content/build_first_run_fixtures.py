#!/usr/bin/env python3
"""Makes the folders and archives for tests/test_content_validation.cpp.
Real zip archives, because that is what the check mounts. Each has only the files that are
asked for. An archive without entries is one of the cases.
"""

from __future__ import annotations

import os
import sys
import zipfile
from pathlib import Path


# The names in required_system_files() of src/content/content_validation.cpp.
SYSTEM_FILES = [
    "lua/RuleInit.lua",
    "lua/system/class.lua",
    "lua/system/import.lua",
    "lua/system/config.lua",
    "lua/system/repr.lua",
    "lua/system/utils.lua",
    "lua/footprints.lua",
    "lua/system/Blueprints.lua",
]

# What detect_game_profile() (src/core/game_profile.cpp) looks for: with any of them it is FAF.
FAF_MARKERS = [
    "lua/sim/NavUtils.lua",
    "lua/sim/NavGenerator.lua",
    "lua/sim/MatchState.lua",
]

# By its commanders the validator tells Forged Alliance from the first game.
UNITS = ["units/UEL0001/UEL0001_unit.bp", "units/XSL0001/XSL0001_unit.bp"]

STUB = "-- fixture stub; the validator only checks existence\n"


def write_zip(path: Path, members: dict[str, str]) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    with zipfile.ZipFile(path, "w", zipfile.ZIP_DEFLATED) as zf:
        for name, body in members.items():
            zf.writestr(name, body)


def write_faf_init(root: Path) -> None:
    """The file that starts FAF, beside its archives."""
    (root / "bin").mkdir(parents=True, exist_ok=True)
    (root / "bin" / "init_faf.lua").write_text(STUB, encoding="utf-8")


def build(out_root: Path) -> None:
    # -- valid_fa_root --
    # A good folder of Forged Alliance.
    write_zip(
        out_root / "valid_fa_root" / "gamedata" / "mohodata.scd",
        {name: STUB for name in SYSTEM_FILES},
    )
    write_zip(
        out_root / "valid_fa_root" / "gamedata" / "units.scd",
        {name: STUB for name in UNITS},
    )

    # -- first_game_root --
    # Supreme Commander of 2007: the same folder and files, three factions.
    write_zip(
        out_root / "first_game_root" / "gamedata" / "lua.scd",
        {name: STUB for name in SYSTEM_FILES + UNITS[:1]},
    )

    # -- fa_root_missing_system_files --
    # An archive is there, but not the files the engine needs.
    write_zip(
        out_root / "fa_root_missing_system_files" / "gamedata" / "lua.scd",
        {"lua/system/other.lua": STUB},
    )

    # -- fa_root_empty_gamedata --
    # No archives.
    (out_root / "fa_root_empty_gamedata" / "gamedata").mkdir(
        parents=True, exist_ok=True
    )

    # -- fa_root_missing_gamedata --
    # No gamedata.
    (out_root / "fa_root_missing_gamedata").mkdir(parents=True, exist_ok=True)

    # -- fa_parent_dir --
    # The folder above the game's.
    write_zip(
        out_root / "fa_parent_dir" / "Supreme Commander Forged Alliance"
        / "gamedata" / "mohodata.scd",
        {name: STUB for name in SYSTEM_FILES},
    )

    # -- fa_gamedata_as_root --
    # The folder below it.
    write_zip(
        out_root / "fa_gamedata_as_root" / "effects.scd",
        {name: STUB for name in SYSTEM_FILES},
    )

    # -- valid_faf_root --
    # A good folder of FAF: lua.nx2 has its own files and those of the engine.
    write_zip(
        out_root / "valid_faf_root" / "gamedata" / "lua.nx2",
        {name: STUB for name in SYSTEM_FILES + FAF_MARKERS + UNITS},
    )
    write_faf_init(out_root / "valid_faf_root")

    # -- faf_root_without_bin --
    # The archives alone, without the folder that holds what starts them.
    write_zip(
        out_root / "faf_root_without_bin" / "gamedata" / "lua.nx2",
        {name: STUB for name in SYSTEM_FILES + FAF_MARKERS + UNITS},
    )

    # -- faf_root_no_faf_markers --
    # The game's folder given for FAF's.
    write_zip(
        out_root / "faf_root_no_faf_markers" / "gamedata" / "lua.scd",
        {name: STUB for name in SYSTEM_FILES},
    )

    # -- faf_root_without_gamedata --
    # No gamedata.
    (out_root / "faf_root_without_gamedata").mkdir(parents=True, exist_ok=True)

    # -- faf_root_with_readonly_fa_path_lua --
    # Good, but fa_path.lua cannot be written.
    write_zip(
        out_root / "faf_root_with_readonly_fa_path_lua" / "gamedata"
        / "lua.nx2",
        {name: STUB for name in SYSTEM_FILES + FAF_MARKERS},
    )
    write_faf_init(out_root / "faf_root_with_readonly_fa_path_lua")
    readonly_lua = (
        out_root / "faf_root_with_readonly_fa_path_lua" / "fa_path.lua"
    )
    # Removed first, because it could not be overwritten the next time. Windows does not even
    # remove a file that nobody may write to.
    if readonly_lua.exists():
        os.chmod(readonly_lua, 0o644)
        readonly_lua.unlink()
    readonly_lua.write_text(
        'fa_path = "/nonexistent"\nGameType = "faf"\n'
    , encoding="utf-8")
    # Nobody may write to it. The tests use a copy.
    os.chmod(readonly_lua, 0o444)

    # -- For the search --
    # Steam's libraryfolders.vdf with two libraries.
    (out_root / "discovery").mkdir(parents=True, exist_ok=True)
    (out_root / "discovery" / "libraryfolders.vdf").write_text(
        '"libraryfolders"\n'
        "{\n"
        '\t"0"\n'
        "\t{\n"
        '\t\t"path"\t\t"/Users/example/Library/Application Support/Steam"\n'
        '\t\t"label"\t\t""\n'
        "\t}\n"
        '\t"1"\n'
        "\t{\n"
        '\t\t"path"\t\t"/Volumes/External/SteamLibrary"\n'
        "\t}\n"
        "}\n"
    , encoding="utf-8")

    # As FAF's client writes it.
    (out_root / "discovery" / "fa_path.lua").write_text(
        'fa_path = "/Users/example/dev/supcom/Supreme Commander Forged Alliance"\n'
        'custom_vault_path = "/Users/example/dev/supcom/FAForever/user/My Games/Gas Powered Games/Supreme Commander Forged Alliance"\n'
        'GameType = "faf"\n'
        'GameVersion = "3750"\n'
        'ClientVersion = "2023.1.2"\n'
    , encoding="utf-8")


def main(argv: list[str]) -> int:
    if len(argv) != 2:
        print(f"usage: {argv[0]} <output_dir>", file=sys.stderr)
        return 2
    out_root = Path(argv[1])
    out_root.mkdir(parents=True, exist_ok=True)
    build(out_root)
    print(f"first-run fixtures: wrote to {out_root}")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
