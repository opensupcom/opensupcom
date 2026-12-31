#pragma once

#include "picture/picture_maker.hpp"

namespace osc::map {
class Terrain;
}

namespace osc::picture {

/// Where whoever shows a match gets its pictures from, without any other way to the match. One for
/// each match, and gone before it.
class PictureSource {
public:
    explicit PictureSource(const sim::SimState& sim) : sim_(sim) {}

    /// As `viewer` is shown the match now. The same picture again until there has been a tick or a
    /// player has done something.
    const std::shared_ptr<const Picture>& now(i32 viewer);
    /// Something else has changed the match, such as a test.
    void look_again() { anew_ = true; }

    /// The ground of the match itself, null without a map: to make a copy of it, which then follows
    /// Picture::heights.
    const map::Terrain* ground() const;

private:
    const sim::SimState& sim_;
    PictureMaker maker_;
    std::shared_ptr<const Picture> last_;
    u64 inputs_ = 0; ///< SimState::inputs_taken of last_
    bool anew_ = false;
};

} // namespace osc::picture
