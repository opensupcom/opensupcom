#pragma once

#include "core/types.hpp"
#include "map/decal_geometry.hpp"

#include <array>
#include <memory>
#include <vector>

namespace osc::sim {
class SimState;
} // namespace osc::sim

namespace osc::picture {

struct Effect;
struct Effects;

/// Which armies have found which runtime decal, as CDecalBuffer keeps it (exe 0x00780960,
/// 0x00780cd0, 0x007805d0):
///   - One that belongs to no army is everybody's.
///   - Otherwise an army finds it when it is allied with the owner or sees any part of it, on its side of the water. Its allies find it with it.
///   - Each tick one army looks, in turn.
///   - Found stays found, in the fog too, until the decal is removed.
///   - A splat (CreateSplat, CreateSplatOnBone) is shown to its owner's allies when it is made. Others have its first ten ticks to see it, and none at all when it was made to last for ever.
/// So an enemy's tarmac does not give away the building in the fog above it. Kept here and not in
/// the match, because nothing but the picture depends on it.
class DecalSight {
public:
    void clear();

    /// After each tick, or later: it makes up the ticks since the last call. `effects` is what there
    /// is now.
    void update(const sim::SimState& sim, const Effects& effects);

    /// Does `army`'s player see decal `id`? An observer (below zero) sees all.
    bool shown(u32 id, i32 army) const;

    /// All that `army` has found, by id; the same object while that is the same.
    std::shared_ptr<const std::vector<u32>> found_by(i32 army);

private:
    struct Found {
        u32 id = 0;
        u32 armies = 0; ///< a bit per army
        const Effect* as = nullptr; ///< it was this when these two were worked out
        map::DecalBounds area{};
        bool underwater = false;
    };
    bool may_find(const sim::SimState& sim, const Found& found, u32 army, u32 tick) const;
    void find(Found& found, u32 army) const;
    void look_at_armies(const sim::SimState& sim);

    std::vector<Found> found_, next_; ///< by rising id
    // In this tick, a bit per army.
    std::array<u32, 32> friends_{}; ///< whom each takes for an ally, itself among them
    u32 playing_ = 0, count_ = 0;
    std::shared_ptr<const std::vector<u32>> told_;
    std::vector<u32> telling_;
    u32 tick_ = 0;
    bool started_ = false;
};

} // namespace osc::picture
