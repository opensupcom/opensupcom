#pragma once

#include "core/types.hpp"
#include "map/decal_geometry.hpp"
#include "picture/effects.hpp"

#include <array>
#include <memory>
#include <vector>

namespace osc::sim {
class SimState;
} // namespace osc::sim

namespace osc::picture {

struct MarksFound;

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

    /// All that `army` has found; the same object while that is the same.
    std::shared_ptr<const std::vector<MarksFound>> found_by(i32 army);

private:
    struct Found {
        const Effect* mark = nullptr; ///< it was this when the next two were worked out
        u32 armies = 0;               ///< a bit for each that has found it
        bool underwater = false;
        map::DecalBounds area{};
    };
    /// The marks of a piece of Effects. There can be hundreds of thousands, and most were found long ago
    /// by everybody who ever will: only what may still change is looked at.
    struct Piece {
        std::shared_ptr<const Effects::Piece> of; ///< with these marks, one for one
        std::vector<Found> found;
        u32 wanted = 0; ///< the armies that may find one of them yet
        u32 told = 0;   ///< by the bits of MarksFound, for told_to_
    };
    void take_in(const sim::SimState& sim, Piece& piece, const std::shared_ptr<const Effects::Piece>& now);
    bool may_find(const sim::SimState& sim, const Found& found, u32 army, u32 tick) const;
    void find(Found& found, u32 army) const;
    void note(Piece& piece);
    void look_at_armies(const sim::SimState& sim);

    std::vector<Piece> pieces_, next_; ///< by rising number, without those that have no marks
    // In this tick, a bit per army.
    std::array<u32, 32> friends_{}; ///< whom each takes for an ally, itself among them
    u32 playing_ = 0, count_ = 0;
    std::shared_ptr<const std::vector<MarksFound>> told_;
    i32 told_to_ = -1;
    bool told_is_old_ = true;
    u32 tick_ = 0, looks_from_ = 0; ///< of the last update, and the first of the ticks that it made up for
    bool started_ = false;
};

} // namespace osc::picture
