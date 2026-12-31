#pragma once

#include "core/types.hpp"

#include <string>

namespace osc { struct BootContext; }
namespace osc::sim { class SimState; }

namespace osc::diagnostics {

struct SkirmishOptions {
    i32 armies = 2;                // --ai-armies
    bool print_baseline = false;   // --baseline
    bool print_digest = false;     // --sync-digest
    bool pictures = false;         // --pictures
    bool upgrade_commander = false; // --acu-path-test
};

/// --ai-skirmish: computers against each other, without a window, until one has won or --ticks are
/// over. The numbers of the compatibility baseline come from it. Returns the program's exit code.
int run_ai_skirmish(const BootContext& ctx, const SkirmishOptions& options);

/// The parts of the sync hash, for --sync-digest and for a run with pictures.
std::string sync_digest_line(const sim::SimState& sim, u32 tick);

} // namespace osc::diagnostics
