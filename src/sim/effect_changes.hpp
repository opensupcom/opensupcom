#pragma once

#include "core/types.hpp"

#include <algorithm>
#include <vector>

namespace osc::sim {

/// When something was last changed in the effects, for so many of them at a time by their ids. There
/// are up to twenty thousand, and in a tick a few hundred change: whoever keeps a copy looks only
/// at those pieces again.
class EffectChanges {
public:
    static constexpr u32 PIECE = 32;

    /// Returns the clock.
    u64 note(u32 id) {
        const size_t piece = id / PIECE;
        if (piece >= last_.size()) last_.resize(std::max<size_t>(piece + 1, last_.size() * 2), 0);
        return last_[piece] = ++clock_;
    }
    u64 clock() const { return clock_; }
    /// The clock when that piece was changed the last time.
    u64 last(size_t piece) const { return piece < last_.size() ? last_[piece] : 0; }

private:
    u64 clock_ = 0;
    std::vector<u64> last_;
};

} // namespace osc::sim
