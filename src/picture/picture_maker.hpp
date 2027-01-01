#pragma once
/// The one place that knows both sides: it reads the match and writes the picture.

#include "picture/decal_sight.hpp"
#include "picture/effects_maker.hpp"
#include "picture/picture.hpp"
#include "picture/sight.hpp"

#include <memory>
#include <vector>

namespace osc::sim {
class SimState;
}

namespace osc::picture {

class Names;

/// Makes one picture after another of a match. What has not changed it takes from the last one, so
/// everybody who wants pictures of their own has a maker of their own.
class PictureMaker {
public:
    PictureMaker();
    ~PictureMaker();
    PictureMaker(const PictureMaker&) = delete;
    PictureMaker& operator=(const PictureMaker&) = delete;

    /// As `viewer` is shown the match, now. Between two beats, while nothing changes it.
    std::shared_ptr<const Picture> make(const sim::SimState& sim, i32 viewer);
    /// Nothing is remembered, as before the first.
    void forget();

private:
    std::shared_ptr<Names> names_;
    std::shared_ptr<const Picture> last_;
    u64 props_seen_ = 0; ///< EntityRegistry::prop_clock of last_
    EffectsMaker effects_;
    SightMaker sight_;
    DecalSight decals_;
    u64 heights_seen_ = 0; ///< Heightmap::revision of last_
    Orders room_;
    /// Pictures that nobody may have any more, for their memory.
    std::vector<std::shared_ptr<Picture>> made_;

    std::shared_ptr<Picture> empty_one();
    void look_at_ground(const sim::SimState& sim, Picture& p);
};

/// A single one, for who needs no more.
std::shared_ptr<const Picture> picture_of(const sim::SimState& sim, i32 viewer);

} // namespace osc::picture
