#pragma once

#include "core/types.hpp"
#include "renderer/range_overlays.hpp"

#include <array>
#include <functional>
#include <vector>

namespace osc::renderer {

/// Which parts of a group's rings have to be drawn. Of a crowd only the outline shows, and a
/// ring is no small thing to draw: each of its walls reaches over much of the screen. What is
/// left out could not change a pixel.
class RangeOutline {
public:
    /// A ring has so many corners (exe 0x7f3e74), and is drawn whole or in pieces from one corner
    /// to the next.
    static constexpr u32 SLICES = 45;
    /// The stencil counts to this before it begins again at 0.
    static constexpr u32 MOST = 0x7F;

    struct Piece {
        f32 x, z;                    ///< the middle of the ring
        f32 inner, outer;            ///< its radii, or the inner one where the enclosed begins
        std::array<f32, 2> from, to; ///< the two corners, seen from the middle; not of a whole ring
        f32 low, high;               ///< the ground that the piece has to do with
    };
    /// Pieces, or whole rings.
    struct Part {
        std::vector<Piece> pieces;
        /// Where a batch ends. No place lies in more than MOST rings of one.
        std::vector<u32> batches;
        u32 rings = 0; ///< in the last batch
    };
    struct Shape {
        Part whole, pieces;
    };
    struct Parts {
        Shape enclosed;     ///< what lies between the lines, where no line may show
        Shape inner, outer; ///< the lines
    };
    /// What a view makes of the rings, in squares.
    struct Look {
        f32 inner_width = 0, outer_width = 0;
        /// So near to a border nothing is taken for certain: some pixels.
        f32 margin = 0.05f;
        /// Up to this radius a ring is drawn whole, if all of its line shows.
        f32 small = 0;
        bool everything = false; ///< leave nothing out
        /// The lowest and the highest ground from box[0] to box[2] along x and from box[1] to
        /// box[3] along z, or false if none is drawn there. Without it the ground can be anywhere.
        std::function<bool(const std::array<f32, 4>& box, f32& low, f32& high)> ground;
    };

    /// The parts of the first `count` rings, until the next call.
    const Parts& find(const std::vector<RangeRing>& rings, size_t count, const Look& look);

private:
    /// One of a ring's two lines, in pieces.
    struct Line {
        u32 ring;
        f32 x, z;         ///< the ring's middle
        f32 lower, upper; ///< the circles between which it lies
        f32 reach;        ///< of a piece from its middle, which is at this radius
        f32 middle;
    };
    /// What of a ring is needed to hide lines.
    struct Cover {
        u64 slices = 0;
        f32 begins = 0;
        std::array<std::array<f32, 2>, SLICES> ground;
    };

    void sort_into_cells(const std::vector<RangeRing>& rings, size_t count);
    void line_of(u32 ring, bool outer);
    bool covers(u32 other, const Line& line, u32 slice) const;
    u64 covered(u32 other, const Line& line) const;
    u32 cover_ahead(const Line& line, u32 slice, bool outer) const;
    u32 cover_near(const Line& line, u32 slice);
    void hide_part(const Line& line, u32 slice, f32 low, f32 high);
    void hide(u32 ring, u64 slices, f32 begins, f32 low, f32 high);
    bool ground(const Line& line, u32 slice, f32& low, f32& high) const;
    void add(Part& part, u32 ring, f32 inner, u64 slices, const std::array<f32, 2>* ground) const;
    void add_whole(Shape& shape, u32 ring, f32 inner, f32 low, f32 high) const;
    void begin_ring(Part& part) const;

    /// The rings in the order of their cells, and so a row of cells is one stretch of them.
    std::vector<f32> x_, z_, inner_, outer_;
    std::vector<f32> sure_; ///< within this radius a place is enclosed, but for the hole
    std::vector<f32> hole_; ///< 0 without one
    std::vector<f32> edge_; ///< beyond this radius nothing is enclosed
    std::vector<u32> cells_;
    u32 across_ = 1, down_ = 1;
    f32 left_ = 0, top_ = 0, cell_ = 1, widest_ = 0;
    Look look_;

    std::vector<Cover> covers_;
    std::vector<u32> covering_;
    std::vector<u32> near_; ///< the rings that may enclose some of a piece
    std::vector<u8> hits_;
    Parts parts_;
};

} // namespace osc::renderer
