#pragma once
/// The one place that knows both sides: it reads the match and writes the picture.

#include "picture/decal_sight.hpp"
#include "picture/effects_maker.hpp"
#include "picture/picture.hpp"
#include "picture/sight.hpp"

#include <memory>
#include <mutex>
#include <vector>

namespace osc::sim {
class SimState;
}

namespace osc::picture {

class Names;

/// Pictures that nobody has any more, for their memory: one of a large match has megabytes. Whoever lets
/// go of one last gives it back, on whichever thread.
class UsedPictures {
public:
    std::unique_ptr<Picture> take();
    void give_back(std::unique_ptr<Picture> picture);

private:
    static constexpr size_t MOST = 4; ///< a fast replay has many at once, and then never again
    std::mutex mutex_;
    std::vector<std::unique_ptr<Picture>> pictures_;
};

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
    /// Shared with the pictures that are still somewhere, which may outlive this.
    std::shared_ptr<UsedPictures> used_ = std::make_shared<UsedPictures>();

    void look_at_ground(const sim::SimState& sim, Picture& p);
};

/// A single one, for who needs no more.
std::shared_ptr<const Picture> picture_of(const sim::SimState& sim, i32 viewer);

} // namespace osc::picture
