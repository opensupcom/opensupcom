#pragma once

#include <filesystem>
#include <string>
#include <string_view>

namespace osc::content {

/// What GetVersion answers in the original program, "1.6.6". It is not in the
/// file's version resource, which says 1.5.0.1 in every edition: the program
/// prints two constants of its code (0x004da830 in SupremeCommander.exe), and
/// they are read from there. Empty for a file in which they are not found.
std::string program_version(const std::filesystem::path& program);

/// The version in the text of FAF's /lua/version.lua: "3836 (FAF, 90d9ae8a)".
std::string faf_version(std::string_view version_lua);

/// The number of the game's version, "1.6.6", and of FAF's files, "3836"; empty for what
/// is not there or not known.
struct GameVersions {
    std::string game, faf;
};

/// For the head of the log: a line with the version of the game in `fa_root`, and
/// one with that of FAF's files if there is a folder of them.
GameVersions log_game_versions(const std::filesystem::path& fa_root,
                       const std::filesystem::path& faf_root);

} // namespace osc::content
