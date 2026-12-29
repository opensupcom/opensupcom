#pragma once

#include "core/types.hpp"

#include <vector>

namespace osc::sim {
class IEffect;
class SimState;
} // namespace osc::sim

namespace osc::renderer {

/// Which armies have found which runtime decal, as CDecalBuffer keeps it (exe 0x00780960,
/// 0x00780cd0, 0x007805d0):
///   - One that belongs to no army is everybody's.
///   - Otherwise an army finds it when it is allied with the owner or sees any part of it, on its side of the water. Its allies find it with it.
///   - Each tick one army looks, in turn.
///   - Found stays found, in the fog too, until the decal is removed.
///   - A splat (CreateSplat, CreateSplatOnBone) is shown to its owner's allies when it is made. Others have its first ten ticks to see it, and none at all when it was made to last for ever.
/// So an enemy's tarmac does not give away the building in the fog above it. Kept by the
/// renderer, because nothing but the picture depends on it.
class DecalSight {
public:
    void clear();

    /// Once per frame, before shown(). Makes up the ticks since the last call.
    void update(const sim::SimState& sim);

    /// Does `army`'s player see decal `id`? An observer (below zero) sees all.
    bool shown(u32 id, i32 army) const;

private:
    struct Found {
        u32 id = 0;
        u32 armies = 0; ///< a bit per army
    };
    static bool may_find(const sim::SimState& sim, const sim::IEffect& decal,
                         u32 army, u32 tick);
    static void find(const sim::SimState& sim, Found& found, u32 army);

    std::vector<Found> found_, next_; ///< by rising id, as the registry is
    u32 tick_ = 0;
    bool started_ = false;
};

} // namespace osc::renderer
