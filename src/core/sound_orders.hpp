#pragma once

#include "core/math_types.hpp"
#include "core/types.hpp"

#include <memory>
#include <string>
#include <variant>
#include <vector>

namespace osc {

/// A sound of the game's banks. `cutoff` names the variable that says how far away the camera may be;
/// empty is no limit.
struct SoundCue {
    std::string bank, cue, cutoff;
    bool operator==(const SoundCue&) const = default;
};

/// What the match wants to be heard, one thing after another. It only tells and is never answered, so
/// whoever plays it (SoundManager::hear) may do that later and beside the match.
struct SoundOrders {
    struct Once {
        SoundCue sound;
        Vector3 at;
    };
    /// The loop that this entity had is not wanted any more.
    struct LoopEnds {
        u32 entity = 0;
    };
    struct Loop {
        u32 entity = 0;
        std::shared_ptr<const SoundCue> sound;
        Vector3 at;
        f32 radius = 0;       ///< the size the renderer culls the entity by
        bool in_sight = true; ///< of the watched army
    };
    /// At the end of a beat: every loop that anything has, and no others.
    struct Loops {
        std::vector<Loop> all;
    };

    std::vector<std::variant<Once, LoopEnds, Loops>> list;
};

} // namespace osc
