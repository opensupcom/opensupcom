#pragma once

#include "core/types.hpp"
#include "renderer/range_outline.hpp"

#include <array>
#include <vector>

namespace osc::renderer {

/// Pieces of rings that are drawn together, and the rectangle of the picture outside of which
/// none of them changes anything. Their walls are as high as in the original and would reach over
/// much of the screen, and shorter ones would not meet the ground at quite the same pixels.
struct RangePlace {
    i32 x = 0, y = 0; ///< in pixels
    u32 width = 0, height = 0;
    u32 first = 0, count = 0;
};

/// Sorts pieces by where they are in the picture.
class RangePlaces {
public:
    struct Picture {
        std::array<f32, 16> view_proj{};
        u32 width = 0, height = 0;
    };
    /// Appends pieces[from] to pieces[to - 1] to `out` in the order of their places, without
    /// those beside the picture, and returns the places. `radii` says between which two circles a
    /// piece lies.
    template <class Radii>
    const std::vector<RangePlace>& sort(const std::vector<RangeOutline::Piece>& pieces, u32 from, u32 to,
                                        const Picture& picture, std::vector<RangeOutline::Piece>& out,
                                        Radii&& radii) {
        begin(to - from, picture);
        for (u32 i = from; i < to; ++i) {
            const std::array<f32, 2> between = radii(pieces[i]);
            see(pieces[i], i, between);
        }
        return finish(pieces, out);
    }

private:
    using Box = std::array<f32, 4>; ///< left, top, right, bottom
    struct Seen {
        u32 piece, cell;
        Box box;
    };
    void begin(u32 count, const Picture& picture);
    void see(const RangeOutline::Piece& piece, u32 index, const std::array<f32, 2>& radii);
    const std::vector<RangePlace>& finish(const std::vector<RangeOutline::Piece>& pieces,
                                          std::vector<RangeOutline::Piece>& out);

    Picture picture_;
    u32 cells_ = 1; ///< a side
    std::vector<Seen> seen_;
    std::vector<Box> boxes_;
    std::vector<u32> counts_, next_;
    std::vector<RangePlace> places_;
};

} // namespace osc::renderer
