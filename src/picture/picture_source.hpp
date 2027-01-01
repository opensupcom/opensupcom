#pragma once

#include "picture/picture_maker.hpp"

#include <deque>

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
    /// player has done something. Not while a beat is calculated.
    const std::shared_ptr<const Picture>& now(i32 viewer);
    /// The one to be drawn: that of now(), or while ahead() the one whose time it is.
    const std::shared_ptr<const Picture>& to_draw(i32 viewer);

    // -- When the match is calculated beside the drawing --
    // It is one beat ahead of what is drawn, or several in a fast replay, and their pictures wait here.
    void go_ahead(bool on);
    bool ahead() const { return ahead_; }
    void wait_for_its_time(std::shared_ptr<const Picture> picture) { waiting_.push_back(std::move(picture)); }
    size_t waiting() const { return waiting_.size(); }
    /// The next of them is drawn from now on.
    void show_next();
    /// False from the beginning of a beat to its end: to_draw() does not look at the match then.
    void set_match_rests(bool rests) { rests_ = rests; }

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

    void follow_inputs(i32 viewer);
    bool ahead_ = false, rests_ = true;
    std::deque<std::shared_ptr<const Picture>> waiting_; ///< the oldest first
    std::shared_ptr<const Picture> shown_;
};

/// `shown` with the orders that its units have in `newer`.
std::shared_ptr<const Picture> with_orders_of(const Picture& shown, const Picture& newer);

} // namespace osc::picture
