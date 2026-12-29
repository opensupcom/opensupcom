#pragma once

// The parts of discover() that tests call directly.

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace osc::content::internal {

// Where, and how it was found, for the player.
struct CandidateSource {
    std::filesystem::path path;
    std::string how_found;
};

// The folders named in Steam's libraryfolders.vdf, in the order of the file. Empty if it is
// damaged.
std::vector<std::filesystem::path> parse_library_folders_vdf(
    std::string_view text);

// The value of fa_path in a fa_path.lua. Read as text, not run.
std::optional<std::string> read_fa_path_assignment(std::string_view lua_text);

// Where the game may be, the best first. Steam's file is $STEAM_LIBRARY_FOLDERS_VDF if set.
std::vector<CandidateSource> fa_candidate_sources();

// Where FAF may be, the best first.
std::vector<CandidateSource> faf_candidate_sources();

}  // namespace osc::content::internal
