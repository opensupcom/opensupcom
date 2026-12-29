#pragma once

#include <filesystem>
#include <string>
#include <vector>

#include "content/content_validation.hpp"

// Looks for the game on this computer. What it finds is only offered. Finding nothing is
// nothing unusual.

namespace osc::content {

struct DiscoveryCandidate {
    std::filesystem::path path;
    RootKind kind = RootKind::ForgedAlliance;

    // For the player: "Steam library", "FAF client configuration", "common install location".
    std::string how_found;

    // By validate_root(). One that is not good is offered as well and says why.
    RootValidation validation;
};

// The best first. Never throws; what cannot be read is passed over.
std::vector<DiscoveryCandidate> discover(RootKind kind);

}  // namespace osc::content
