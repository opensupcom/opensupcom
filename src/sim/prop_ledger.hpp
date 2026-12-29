#pragma once

#include <array>
#include <map>
#include <string>
#include <vector>

#include "core/types.hpp"

namespace osc::sim {

/// Counts the props that are made, killed and destroyed, and which line of which script did it.
struct PropLedger {
    struct Site {
        u64 count = 0;
        /// Only the first few, so that it cannot grow.
        std::vector<std::array<f32, 3>> sample_positions;
        /// Blueprints seen here, capped for the same reason.
        std::map<std::string, u64> blueprints;
    };

    u64 created = 0;
    std::map<std::string, u64> created_by_blueprint;
    u64 destroyed = 0;
    /// By the caller of Kill: Destroy always comes from the same line.
    u64 killed = 0;
    std::map<std::string, Site> killed_by_site;
    /// By the script's `source:line`, or "<no lua frame>".
    std::map<std::string, Site> destroyed_by_site;

    /// Ticks at which destruction happened, coarsely bucketed. "63 in the
    /// first 30 seconds" is a different fault from "63 spread over 20
    /// minutes", and the totals alone cannot tell them apart.
    std::map<u64, u64> destroyed_by_tick_bucket;

    /// Props made more than one ogrid above the ground.
    u64 born_airborne = 0;
    f32 born_worst_delta = 0;
    /// By the `source:line` that made them, with the height.
    struct BornSite {
        u64 count = 0;
        std::map<std::string, u64> blueprints;
        std::vector<std::array<f32, 4>> samples; // x, y, z, delta
    };
    std::map<std::string, BornSite> born_airborne_by_site;
};

PropLedger& prop_ledger();

/// Logs the number of props made even if none was destroyed.
void log_prop_ledger();

} // namespace osc::sim
