#pragma once

#include "core/types.hpp"

#include <vector>

namespace osc { struct BootContext; }
namespace osc::sim { class SimState; }
namespace osc::renderer { class Camera; }

namespace osc::diagnostics {

/// --profile: measure from here on. Two variables ask for more:
///   OSC_PROFILE_ROWS=<file>  every tick or frame as a row (Profiler::record_rows)
///   OSC_PROFILE_UNIT=instructions|cycles  (macOS) what the zones count instead of time,
///                            for a machine that is busy; the GPU's stay in milliseconds
///   OSC_LUA_SAMPLE=<n>       in which script functions every n-th instruction is,
///                            of the match on --map and of the interface. It moves the
///                            scripts' collector and so a FAF game, unless that runs at
///                            fixed ticks (OSC_LUA_GC_EVERY)
void begin_profile(const BootContext& ctx);
/// Print it: the zones of the last 120 frames, the scripts since the last time.
void report_profile();

/// OSC_PROFILE_STOPS=<tick>@<zoom>[+],...: where a run with --capture-frames measures.
/// The frames up to the n-th picture are drawn from the n-th stop on; on the way to it
/// the match is played, a tick each time round, and nothing is drawn. A whole match
/// can so be measured at minute 5 and at minute 45 in one run (tools/profile_game.py).
/// With a + the army's mobile units in view are selected.
class ProfileStops {
public:
    /// Builds the game's interface, which --map leaves out: a player has it.
    explicit ProfileStops(const BootContext& ctx);

    /// Is the match still on its way to the stop of the next picture? The first ten
    /// seconds are always drawn: the interface sets itself up in them.
    bool on_the_way(size_t picture, long frame) const;

    /// Look at the place where `army` sees the most units, once for each stop.
    void look(size_t picture, long frame, i32 army, renderer::Camera& camera);

private:
    struct Stop {
        u32 tick = 0;
        f32 zoom = 0;
        bool select = false;
    };
    const BootContext& ctx_;
    std::vector<Stop> stops_;
    size_t looked_ = 0; ///< How many of the stops have had their look.
};

} // namespace osc::diagnostics
