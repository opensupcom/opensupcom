#pragma once

#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

#include "config/host_config.hpp"
#include "config/validation.hpp"

// Is this folder one of Forged Alliance, or one of FAF? By mounting its archives and asking for
// files, without Lua: for those the engine loads by name, and by detect_game_profile for what
// makes it FAF. Which archives an init file would mount cannot be asked here, since that is in
// Lua.

namespace osc::content {

enum class RootKind {
    ForgedAlliance,  // required to play
    FafData,         // optional; must never block the retail-only route
};

const char* root_kind_name(RootKind kind);

/// Whether the system refused, and did not merely find nothing: rights to the file, or
/// macOS, which keeps programs out of Documents, Desktop, Downloads and other disks
/// until the player allows it (Privacy & Security) and calls that EPERM.
bool was_refused(const std::error_code& ec);

// The files that InitLoader::load_blueprints loads by name, and then those of retail's
// /lua/RuleInit.lua. Written here again, because this must not include src/lua;
// tests/test_first_run_contracts.cpp compares the two.
const std::vector<std::string_view>& required_system_files();

struct RootValidation {
    RootKind kind = RootKind::ForgedAlliance;
    std::filesystem::path path;

    // Without a good folder of the game nothing goes on. FAF's may be missing.
    bool usable = false;

    // What it turned out to be.
    config::ContentProfile detected_profile = config::ContentProfile::Unknown;

    // For FAF only: can <fafRoot>/fa_path.lua be written? By that file FAF finds the game.
    bool can_record_fa_path = false;

    std::vector<config::FieldDiagnosis> diagnoses;
};

// Changes nothing and writes nothing.
RootValidation validate_root(RootKind kind, const std::filesystem::path& path);

// What is only wrong with the two together: swapped, or not fit for what was chosen.
config::ValidationReport validate_pair(const RootValidation& fa,
                                       const RootValidation& faf,
                                       config::ContentProfile chosen);

}  // namespace osc::content
