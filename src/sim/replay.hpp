#pragma once

#include "core/types.hpp"
#include "sim/command_scheduler.hpp"

#include <string>
#include <string_view>
#include <vector>

namespace osc::sim {

/// The orders of a match and what is needed to start it. Fed to a new simulation they give the
/// same match.
struct Replay {
    static constexpr u32 kVersion = 2; // formation name/heading in command payload

    u32 version = kVersion;
    u32 final_tick = 0;               // last tick the recording covers
    u32 command_delay = 0;            // scheduler delay in effect
    std::string victory_condition;    // game-mode context (informational)
    std::vector<ScheduledCommand> commands; // in submission order

    std::vector<u8> serialize() const;

    /// False for a wrong magic or version, a cut-off file or an unknown order, with one line in
    /// the log. `name` is the path of the file; `out` is then empty.
    static bool deserialize(const std::vector<u8>& bytes, Replay& out,
                            std::string_view name = "(memory)");
};

} // namespace osc::sim
