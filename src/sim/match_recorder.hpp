#pragma once

#include "core/types.hpp"

#include <filesystem>

namespace osc::sim {

class SimState;
struct SimInput;

/// Writes a match down while it is played. The same start, the same inputs after the same ticks and
/// the same distance between two collections of garbage are the same match.
class MatchRecorder {
public:
    virtual ~MatchRecorder() = default;
    /// A player has sent this, after tick `tick` and before the next. Told before it is done.
    virtual void sent(u32 tick, const SimInput& input) = 0;
    /// A tick is over.
    virtual void ticked(const SimState& sim) = 0;
    /// The player leaves. What the scripts still do then is not the match any more.
    virtual void left() = 0;
    /// Puts what there is of the match so far into another file as well. False when that did not work.
    virtual bool copy_to(const std::filesystem::path& file) const = 0;
};

} // namespace osc::sim
