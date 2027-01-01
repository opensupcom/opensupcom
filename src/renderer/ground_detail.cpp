#include "renderer/ground_detail.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <limits>

namespace osc::renderer {

namespace {

/// A piece beside one of this many levels more still has a point of it at each of its corners,
/// and so covers its own square and nothing else.
constexpr u32 STEEPEST = std::countr_zero(GroundDetail::SQUARES);

} // namespace

std::vector<u16> GroundDetail::triangles(u32 squares) {
    std::vector<u16> out;
    out.reserve(size_t{squares} * squares * 6);
    constexpr u16 row = SQUARES + 1;
    for (u16 z = 0; z < squares; ++z) {
        for (u16 x = 0; x < squares; ++x) {
            const u16 tl = static_cast<u16>(z * row + x);
            const u16 tr = tl + 1, bl = tl + row, br = tl + row + 1;
            out.insert(out.end(), {tl, bl, tr, tr, bl, br});
        }
    }
    return out;
}

std::array<u32, 2> GroundDetail::point(const Piece& piece, u32 column,
                                       u32 row) const {
    u32 x = piece.x + (column << piece.level);
    u32 z = piece.z + (row << piece.level);
    const auto coarser = [](u32 v, u32 level) { return v >> level << level; };
    if (column == 0) z = coarser(z, piece.beside[0]);
    if (column == SQUARES) z = coarser(z, piece.beside[1]);
    if (row == 0) x = coarser(x, piece.beside[2]);
    if (row == SQUARES) x = coarser(x, piece.beside[3]);
    return {std::min(x, width_), std::min(z, height_)};
}

GroundDetail::Node GroundDetail::measure(const map::Heightmap& hm, u32 level,
                                         u32 nx, u32 nz) const {
    Node node;
    if (level == 0) {
        // Drawn as it is.
        node.low = std::numeric_limits<f32>::max();
        node.high = std::numeric_limits<f32>::lowest();
        const u32 x0 = nx * SQUARES, z0 = nz * SQUARES;
        for (u32 z = z0; z <= std::min(z0 + SQUARES, height_); ++z) {
            for (u32 x = x0; x <= std::min(x0 + SQUARES, width_); ++x) {
                const f32 h = hm.get_height_at_grid(x, z);
                node.low = std::min(node.low, h);
                node.high = std::max(node.high, h);
            }
        }
        return node;
    }
    // The finer level's surface differs most from this one at one of its points, all of which
    // lie on this one's edges: the triangles of the two are split along the same lines.
    const u32 step = 1u << level, half = step / 2;
    const u32 x0 = nx * SQUARES * step, z0 = nz * SQUARES * step;
    f32 worst = 0.0f;
    const auto between = [&](u32 x, u32 z, u32 ax, u32 az, u32 bx, u32 bz) {
        worst = std::max(worst,
                         std::abs(hm.get_height_at_grid(x, z) -
                                  0.5f * (hm.get_height_at_grid(ax, az) +
                                          hm.get_height_at_grid(bx, bz))));
    };
    for (u32 z = z0; z <= std::min(z0 + SQUARES * step, height_); z += step) {
        for (u32 x = x0; x <= std::min(x0 + SQUARES * step, width_); x += step) {
            const bool right = x + step <= std::min(x0 + SQUARES * step, width_);
            const bool below = z + step <= std::min(z0 + SQUARES * step, height_);
            if (right) between(x + half, z, x, z, x + step, z);
            if (below) between(x, z + half, x, z, x, z + step);
            if (right && below)
                between(x + half, z + half, x + step, z, x, z + step);
        }
    }
    const auto& finer = levels_[level - 1];
    node.low = std::numeric_limits<f32>::max();
    node.high = std::numeric_limits<f32>::lowest();
    for (u32 z = nz * 2; z < std::min(nz * 2 + 2, finer.down); ++z) {
        for (u32 x = nx * 2; x < std::min(nx * 2 + 2, finer.across); ++x) {
            const Node& child = finer.nodes[size_t{z} * finer.across + x];
            node.error = std::max(node.error, child.error);
            node.low = std::min(node.low, child.low);
            node.high = std::max(node.high, child.high);
        }
    }
    node.error += worst;
    return node;
}

void GroundDetail::build(const map::Heightmap& hm) {
    clear();
    width_ = hm.map_width();
    height_ = hm.map_height();
    drawn_.assign(size_t{(width_ + SQUARES - 1) / SQUARES} *
                      ((height_ + SQUARES - 1) / SQUARES), NOTHING);
    for (u32 level = 0;; ++level) {
        const u32 side = SQUARES << level;
        levels_.push_back({(width_ + side - 1) / side,
                           (height_ + side - 1) / side, {}});
        auto& made = levels_.back();
        made.nodes.resize(size_t{made.across} * made.down);
        for (u32 z = 0; z < made.down; ++z)
            for (u32 x = 0; x < made.across; ++x)
                made.nodes[size_t{z} * made.across + x] =
                    measure(hm, level, x, z);
        // Not coarser than the map's own sides can be measured with.
        const u32 next = 2u << level;
        if ((made.across == 1 && made.down == 1) || width_ % next ||
            height_ % next)
            return;
    }
}

void GroundDetail::update(const map::Heightmap& hm,
                          const map::GridRect& changed) {
    for (u32 level = 0; level < levels_.size(); ++level) {
        auto& at = levels_[level];
        const u32 side = SQUARES << level;
        // A point on a border belongs to the pieces on both sides.
        const auto first = [&](u32 v) { return v ? (v - 1) / side : 0; };
        const u32 x1 = std::min(changed.x1 / side, at.across - 1);
        const u32 z1 = std::min(changed.z1 / side, at.down - 1);
        for (u32 z = first(changed.z0); z <= z1; ++z)
            for (u32 x = first(changed.x0); x <= x1; ++x)
                at.nodes[size_t{z} * at.across + x] = measure(hm, level, x, z);
    }
}

void GroundDetail::clear() {
    width_ = height_ = 0;
    levels_.clear();
    drawn_.clear();
    seen_.clear();
    lit_.clear();
}

f32 GroundDetail::error(u32 level, u32 x, u32 z) const {
    const auto& at = levels_[level];
    const u32 side = SQUARES << level;
    return at.nodes[size_t{z / side} * at.across + x / side].error;
}

bool GroundDetail::heights(const map::Heightmap& heightmap, const std::array<f32, 4>& box, f32& low,
                           f32& high) const {
    if (levels_.empty() || box[2] < 0 || box[3] < 0 || box[0] > static_cast<f32>(width_) ||
        box[1] > static_cast<f32>(height_))
        return false;
    const auto within = [](f32 at, u32 side) {
        return static_cast<u32>(std::clamp(at, 0.0f, static_cast<f32>(side)));
    };
    const u32 x0 = within(std::floor(box[0]), width_), x1 = within(std::ceil(box[2]), width_);
    const u32 z0 = within(std::floor(box[1]), height_), z1 = within(std::ceil(box[3]), height_);
    const auto& finest = levels_[0];
    low = std::numeric_limits<f32>::max();
    high = std::numeric_limits<f32>::lowest();
    // A point on a border belongs to the blocks on both sides, and a piece is drawn with the
    // points of a coarser one beside it.
    const u32 bx0 = x0 ? (x0 - 1) / SQUARES : 0, bx1 = std::min(x1 / SQUARES, finest.across - 1);
    const u32 bz0 = z0 ? (z0 - 1) / SQUARES : 0, bz1 = std::min(z1 / SQUARES, finest.down - 1);
    f32 worst = 0;
    bool drawn = false;
    for (u32 bz = bz0; bz <= bz1; ++bz)
        for (u32 bx = bx0; bx <= bx1; ++bx) {
            const u8 level = drawn_[size_t{bz} * finest.across + bx];
            if (level == NOTHING) continue;
            drawn = true;
            const Piece of = piece(level, (bx >> level << level) * SQUARES, (bz >> level << level) * SQUARES);
            const u32 coarsest = std::max(level + 0u, *std::ranges::max_element(of.beside));
            worst = std::max(worst, error(coarsest, bx * SQUARES, bz * SQUARES));
            const Node& node = finest.nodes[size_t{bz} * finest.across + bx];
            low = std::min(low, node.low), high = std::max(high, node.high);
        }
    if (!drawn) return false;
    // A few heights are soon looked at one by one.
    if ((x1 - x0 + 1) * (z1 - z0 + 1) <= SQUARES * SQUARES) {
        const u16* const samples = heightmap.samples().data();
        u16 least = std::numeric_limits<u16>::max(), most = 0;
        for (u32 z = z0; z <= z1; ++z)
            for (const u16 *h = samples + size_t{z} * heightmap.grid_width() + x0, *end = h + (x1 - x0); h <= end; ++h)
                least = std::min(least, *h), most = std::max(most, *h);
        low = static_cast<f32>(least) * heightmap.scale();
        high = static_cast<f32>(most) * heightmap.scale();
    }
    low -= worst, high += worst;
    return true;
}

GroundDetail::Box GroundDetail::box(u32 level, u32 nx, u32 nz) const {
    const auto& at = levels_[level];
    const Node& node = at.nodes[size_t{nz} * at.across + nx];
    const u32 side = SQUARES << level;
    return {{static_cast<f32>(nx * side), node.low, static_cast<f32>(nz * side)},
            {static_cast<f32>(std::min((nx + 1) * side, width_)), node.high,
             static_cast<f32>(std::min((nz + 1) * side, height_))}};
}

void GroundDetail::cover(u32 level, u32 nx, u32 nz, u8 with) {
    const u32 blocks = 1u << level;
    const u32 across = levels_[0].across, down = levels_[0].down;
    for (u32 z = nz * blocks; z < std::min((nz + 1) * blocks, down); ++z)
        std::fill_n(drawn_.begin() + size_t{z} * across + nx * blocks,
                    std::min(blocks, across - nx * blocks), with);
}

void GroundDetail::take(const Sight& sight, u32 level, u32 nx, u32 nz) {
    if (nx >= levels_[level].across || nz >= levels_[level].down) return;
    const Box b = box(level, nx, nz);
    const bool seen = b.reached_by(sight.camera);
    const bool lit = sight.light && b.reached_by(*sight.light);
    if (!seen && !lit) return;
    cover(level, nx, nz, static_cast<u8>(level));
    taken_[level].push_back({nx, nz, seen, lit});
}

void GroundDetail::visit(const Sight& sight, u32 level, u32 nx, u32 nz) {
    const auto& at = levels_[level];
    if (nx >= at.across || nz >= at.down) return;
    if (level > 0) {
        const Box b = box(level, nx, nz);
        const bool seen = b.reached_by(sight.camera);
        if (!seen && !(sight.light && b.reached_by(*sight.light))) return;
        // The view is narrowest at the corner nearest to the eye.
        const Look& look = sight.look;
        f32 width = look.width[3];
        for (int i = 0; i < 3; ++i)
            width += look.width[i] * (look.width[i] > 0.0f ? b.low : b.high)[i];
        if (!seen) width = std::max(width, look.least_width);
        const bool shore = look.water && *look.water >= b.low[1] &&
                           *look.water <= b.high[1];
        if (at.nodes[size_t{nz} * at.across + nx].error >=
            look.error * width * (shore ? look.shore_error : 1.0f)) {
            for (u32 i = 0; i < 4; ++i)
                visit(sight, level - 1, nx * 2 + i % 2, nz * 2 + i / 2);
            return;
        }
    }
    take(sight, level, nx, nz);
}

void GroundDetail::soften(const Sight& sight) {
    const u32 across = levels_[0].across, down = levels_[0].down;
    // From the finest up: what is divided here is coarser than what asks for it, and has its
    // own turn after it.
    for (u32 level = 0; level < levels(); ++level) {
        for (size_t i = 0; i < taken_[level].size(); ++i) {
            const auto [nx, nz, seen, lit] = taken_[level][i];
            const u32 x = nx << level, z = nz << level, blocks = 1u << level;
            if (drawn_[size_t{z} * across + x] != level) continue; // divided
            const auto ease = [&](bool there, u32 bx, u32 bz) {
                if (!there) return;
                const size_t block = size_t{bz} * across + bx;
                while (drawn_[block] != NOTHING &&
                       drawn_[block] > level + STEEPEST) {
                    const u32 coarse = drawn_[block];
                    const u32 cx = bx >> coarse, cz = bz >> coarse;
                    cover(coarse, cx, cz, NOTHING);
                    for (u32 k = 0; k < 4; ++k)
                        take(sight, coarse - 1, cx * 2 + k % 2, cz * 2 + k / 2);
                }
            };
            ease(x > 0, x - 1, z);
            ease(x + blocks < across, x + blocks, z);
            ease(z > 0, x, z - 1);
            ease(z + blocks < down, x, z + blocks);
        }
    }
}

GroundDetail::Piece GroundDetail::piece(u32 level, u32 x, u32 z) const {
    const u32 across = levels_[0].across, down = levels_[0].down;
    const u32 bx = x / SQUARES, bz = z / SQUARES, blocks = 1u << level;
    // Whatever is coarser beside a piece is so along its whole side.
    const auto beside = [&](bool there, u32 nx, u32 nz) {
        const u8 other = there ? drawn_[size_t{nz} * across + nx] : NOTHING;
        return other == NOTHING ? level : std::max<u32>(level, other);
    };
    return {x, z, level,
            {beside(bx > 0, bx - 1, bz),
             beside(bx + blocks < across, bx + blocks, bz),
             beside(bz > 0, bx, bz - 1),
             beside(bz + blocks < down, bx, bz + blocks)}};
}

void GroundDetail::choose(const Look& look, const Frustum& camera,
                          const Frustum* light) {
    seen_.clear();
    lit_.clear();
    if (levels_.empty()) return;
    std::fill(drawn_.begin(), drawn_.end(), NOTHING);
    taken_.resize(levels_.size());
    for (auto& list : taken_) list.clear();
    const Sight sight{look, camera, light};
    const auto& top = levels_.back();
    for (u32 z = 0; z < top.down; ++z)
        for (u32 x = 0; x < top.across; ++x) visit(sight, levels() - 1, x, z);
    soften(sight);
    for (u32 level = 0; level < levels(); ++level) {
        for (const auto& [nx, nz, seen, lit] : taken_[level]) {
            const u32 x = nx << level, z = nz << level;
            if (drawn_[size_t{z} * levels_[0].across + x] != level) continue;
            const Piece p = piece(level, x * SQUARES, z * SQUARES);
            if (seen) seen_.push_back(p);
            if (lit) lit_.push_back(p);
        }
    }
}

void GroundDetail::under(const map::DecalBounds& block,
                         std::vector<Quarter>& out) const {
    if (levels_.empty() || block.min_x >= block.max_x ||
        block.min_z >= block.max_z)
        return;
    const u32 across = levels_[0].across, down = levels_[0].down;
    const u32 x0 = static_cast<u32>(block.min_x) / SQUARES;
    const u32 z0 = static_cast<u32>(block.min_z) / SQUARES;
    const u32 x1 = std::min((static_cast<u32>(block.max_x) - 1) / SQUARES, across - 1);
    const u32 z1 = std::min((static_cast<u32>(block.max_z) - 1) / SQUARES, down - 1);
    for (u32 z = z0; z <= z1; ++z) {
        for (u32 x = x0; x <= x1; ++x) {
            const u8 level = drawn_[size_t{z} * across + x];
            if (level == NOTHING) continue;
            // Each piece once, at the first of its blocks inside.
            const u32 px = x >> level << level, pz = z >> level << level;
            if (x != std::max(px, x0) || z != std::max(pz, z0)) continue;
            const Piece found = piece(level, px * SQUARES, pz * SQUARES);
            // Beside ground three levels coarser there is no point in the middle of a side, and
            // the triangles there reach over from one quarter to the next.
            const bool whole = std::ranges::any_of(
                found.beside, [&](u32 other) { return other == level + STEEPEST; });
            const auto touches = [&](u32 from, i32 low, i32 high) {
                return static_cast<i32>(from) < high &&
                       static_cast<i32>(from + (HALF << level)) > low;
            };
            for (const u32 row : {0u, HALF})
                for (const u32 column : {0u, HALF})
                    if (whole ||
                        (touches(found.x + (column << level), block.min_x,
                                 block.max_x) &&
                         touches(found.z + (row << level), block.min_z,
                                 block.max_z)))
                        out.push_back({found, column, row});
        }
    }
}

} // namespace osc::renderer
