#pragma once

#include "core/types.hpp"
#include "map/decal_geometry.hpp"
#include "map/heightmap.hpp"
#include "renderer/frustum.hpp"

#include <array>
#include <optional>
#include <vector>

namespace osc::renderer {

/// From how many of its heights each part of the ground is drawn: from every one where a
/// coarser surface would be seen to miss, from every 2nd, 4th, 8th ... where it is far or flat.
/// A part is divided while its error is `ren_ViewError` of the width of the view there, as in
/// the original (exe 0x00813bc0).
/// What is drawn is made of pieces of 8 by 8 squares, all with the same index list. A piece
/// that has a coarser one beside it uses only that one's points along that side, so there are
/// no gaps, and none is more than three levels coarser than what lies beside it.
class GroundDetail {
public:
    static constexpr u32 SQUARES = 8; ///< along the side of a piece
    static constexpr u32 POINTS = (SQUARES + 1) * (SQUARES + 1);
    static constexpr u32 TRIANGLES = SQUARES * SQUARES * 2;

    struct Piece {
        u32 x = 0, z = 0; ///< its first point
        u32 level = 0;    ///< its points are 1 << level apart
        /// The levels beside it at -x, +x, -z and +z, its own where the ground there is as fine
        /// or finer.
        std::array<u32, 4> beside{};
        bool operator==(const Piece&) const = default;
    };
    /// Which height a point of the piece's grid is drawn at. shaders::ground_glsl says the same
    /// for the card.
    std::array<u32, 2> point(const Piece& piece, u32 column, u32 row) const;
    /// The index list of every piece, or of its first `squares` by `squares`: two triangles a
    /// square, split from its (0, 1) to its (1, 0) corner.
    static std::vector<u16> triangles(u32 squares = SQUARES);

    /// Four by four squares of a piece: what marks are made of, most of which are much smaller
    /// than the pieces they lie on.
    struct Quarter {
        Piece piece;
        u32 column = 0, row = 0; ///< its first point
        bool operator==(const Quarter&) const = default;
    };
    static constexpr u32 HALF = SQUARES / 2;

    void build(const map::Heightmap& heightmap);
    /// After the heights in this block changed.
    void update(const map::Heightmap& heightmap, const map::GridRect& changed);
    void clear();

    /// How this frame sees the ground.
    struct Look {
        std::array<f32, 4> width{}; ///< Camera::lod_plane()
        std::optional<f32> water;   ///< its height, if the map has any
        f32 error = 0.003f;       ///< ren_ViewError (EXE 0xfb7c74)
        f32 shore_error = 0.4f;   ///< of it: ren_ShoreErrorCoeff (EXE 0xfb7c80)
        /// The narrowest view of ground that is only there for the shadow it throws into the
        /// picture: behind the eye there is no width.
        f32 least_width = 0.0f;
    };
    /// The pieces for this frame. Those a camera sees and those the light does come from one
    /// surface.
    void choose(const Look& look, const Frustum& camera, const Frustum* light);
    const std::vector<Piece>& seen() const { return seen_; }
    const std::vector<Piece>& lit() const { return lit_; }
    /// Append what covers a block of ground, of the pieces chosen.
    void under(const map::DecalBounds& block, std::vector<Quarter>& out) const;

    /// Between which heights the surface chosen lies from box[0] to box[2] along x and from
    /// box[1] to box[3] along z. False if none of it is drawn.
    bool heights(const map::Heightmap& heightmap, const std::array<f32, 4>& box, f32& low, f32& high) const;

    /// How far the surface drawn from every 1 << level can lie from the heights, somewhere in
    /// the piece that begins at (x, z).
    f32 error(u32 level, u32 x, u32 z) const;
    u32 levels() const { return static_cast<u32>(levels_.size()); }

private:
    struct Node {
        f32 error = 0, low = 0, high = 0;
    };
    struct Level {
        u32 across = 0, down = 0;
        std::vector<Node> nodes;
    };
    struct Box {
        std::array<f32, 3> low, high;
        bool reached_by(const Frustum& f) const {
            return f.is_box_visible(low[0], low[1], low[2], high[0], high[1],
                                    high[2]);
        }
    };
    struct Sight {
        const Look& look;
        const Frustum& camera;
        const Frustum* light;
    };
    struct Taken {
        u32 nx, nz;
        bool seen, lit;
    };
    Node measure(const map::Heightmap& heightmap, u32 level, u32 nx, u32 nz) const;
    Box box(u32 level, u32 nx, u32 nz) const;
    void visit(const Sight& sight, u32 level, u32 nx, u32 nz);
    /// Draw this node as one piece, if anybody sees it.
    void take(const Sight& sight, u32 level, u32 nx, u32 nz);
    void cover(u32 level, u32 nx, u32 nz, u8 with);
    /// Divide what is too coarse for what lies beside it.
    void soften(const Sight& sight);
    Piece piece(u32 level, u32 x, u32 z) const;

    static constexpr u8 NOTHING = 0xff;
    u32 width_ = 0, height_ = 0; ///< of the map, in squares
    std::vector<Level> levels_;
    /// The level drawn over each block of 8 by 8 squares.
    std::vector<u8> drawn_;
    std::vector<std::vector<Taken>> taken_; ///< by level; some divided later
    std::vector<Piece> seen_, lit_;
};

} // namespace osc::renderer
