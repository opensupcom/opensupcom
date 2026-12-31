#pragma once

#include "picture/effects.hpp"

#include <memory>
#include <vector>

namespace osc::sim {
class SimState;
}

namespace osc::picture {

class Names;

/// The effects of a match, out of the last ones and what has changed since.
class EffectsMaker {
public:
    const std::shared_ptr<const Effects>& make(const sim::SimState& sim, Names& names);
    /// The props that Effects::Piece::props names, each once, by ascending id. Some may be gone.
    const std::vector<u32>& props() const { return props_; }
    void forget() { *this = {}; }

private:
    std::shared_ptr<const Effects> last_;
    u64 seen_ = 0; ///< the clock of sim::EffectChanges
    u32 newest_ = 0;
    std::vector<u32> props_;
};

} // namespace osc::picture
