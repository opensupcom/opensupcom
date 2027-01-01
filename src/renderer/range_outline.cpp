#include "renderer/range_outline.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <utility>

namespace osc::renderer {

namespace {

constexpr u32 SLICES = RangeOutline::SLICES;
constexpr f32 TAU = 6.28318530717958647692f;
constexpr u64 ALL = (u64{1} << SLICES) - 1;
constexpr u32 CELLS = 32; // a side
constexpr f32 EVERYWHERE[] = {-256.0f, 256.0f}; // range.fx's tube, 0xea2c0c and 0xea2c08

/// The corners and the middles of the sides, as directions.
struct Circle {
    std::array<f32, SLICES + 1> x, z; ///< the first corner again at the end
    std::array<f32, SLICES> side_x, side_z;
    f32 flat; ///< how near the middle of a side is, for a corner at 1
    f32 half; ///< half of a side
    Circle() {
        for (u32 i = 0; i < SLICES; ++i) {
            const f32 a = TAU * static_cast<f32>(i) / SLICES;
            x[i] = std::cos(a), z[i] = std::sin(a);
            const f32 b = TAU * (static_cast<f32>(i) + 0.5f) / SLICES;
            side_x[i] = std::cos(b), side_z[i] = std::sin(b);
        }
        x[SLICES] = x[0], z[SLICES] = z[0];
        flat = std::cos(TAU * 0.5f / SLICES);
        half = std::sin(TAU * 0.5f / SLICES);
    }
};
const Circle CIRCLE;

f32 square(f32 v) { return v * v; }

} // namespace

void RangeOutline::sort_into_cells(const std::vector<RangeRing>& rings, size_t count) {
    f32 right = rings[0].x, bottom = rings[0].z;
    left_ = right, top_ = bottom;
    for (size_t i = 0; i < count; ++i) {
        left_ = std::min(left_, rings[i].x), right = std::max(right, rings[i].x);
        top_ = std::min(top_, rings[i].z), bottom = std::max(bottom, rings[i].z);
    }
    const f32 w = right - left_, h = bottom - top_;
    cell_ = std::max({w / CELLS, h / CELLS, std::sqrt(w * h / static_cast<f32>(count)), 0.5f});
    across_ = static_cast<u32>(w / cell_) + 1;
    down_ = static_cast<u32>(h / cell_) + 1;
    const auto cell_of = [&](const RangeRing& r) {
        const u32 cx = std::min(across_ - 1, static_cast<u32>((r.x - left_) / cell_));
        const u32 cz = std::min(down_ - 1, static_cast<u32>((r.z - top_) / cell_));
        return cz * across_ + cx;
    };
    cells_.assign(size_t{across_} * down_ + 2, 0);
    for (size_t i = 0; i < count; ++i) ++cells_[cell_of(rings[i]) + 2];
    for (size_t c = 2; c < cells_.size(); ++c) cells_[c] += cells_[c - 1];
    for (auto* v : {&x_, &z_, &inner_, &outer_, &sure_, &hole_, &edge_}) v->resize(count);
    hits_.resize(count);
    widest_ = 0;
    for (size_t i = 0; i < count; ++i) {
        const auto& r = rings[i];
        const u32 at = cells_[cell_of(r) + 1]++;
        const f32 enclosed = r.outer - look_.outer_width;
        x_[at] = r.x, z_[at] = r.z;
        inner_[at] = r.inner, outer_[at] = r.outer;
        sure_[at] = std::max(0.0f, enclosed * CIRCLE.flat - look_.margin);
        hole_[at] = r.inner > 0 ? r.inner + look_.inner_width : 0;
        edge_[at] = enclosed + look_.margin;
        widest_ = std::max(widest_, edge_[at]);
    }
}

/// Does `other` enclose this whole piece of the line? A piece has straight sides, so its corners
/// say it.
bool RangeOutline::covers(u32 other, const Line& line, u32 slice) const {
    const f32 dx = line.x - x_[other], dz = line.z - z_[other], sure = square(sure_[other]);
    for (const u32 k : {slice, slice + 1})
        for (const f32 r : {line.upper, line.lower})
            if (square(dx + CIRCLE.x[k] * r) + square(dz + CIRCLE.z[k] * r) >= sure) return false;
    return hole_[other] <= 0 ||
           square(dx + CIRCLE.side_x[slice] * line.middle) + square(dz + CIRCLE.side_z[slice] * line.middle) >
               square(hole_[other] + look_.margin + line.reach);
}

/// The same for all pieces at once.
u64 RangeOutline::covered(u32 other, const Line& line) const {
    const f32 dx = line.x - x_[other], dz = line.z - z_[other], sure = square(sure_[other]);
    std::array<u8, SLICES + 1> in;
    const auto corners = [&](f32 r) {
        for (u32 k = 0; k <= SLICES; ++k)
            in[k] = square(dx + CIRCLE.x[k] * r) + square(dz + CIRCLE.z[k] * r) < sure;
        u64 out = 0;
        for (u32 k = 0; k <= SLICES; ++k) out |= u64{in[k]} << k;
        return out;
    };
    u64 inside = corners(line.upper);
    // With the middle of the ring inside, what lies nearer to it than a corner is so too.
    if (square(dx) + square(dz) >= sure) inside &= corners(line.lower);
    inside &= inside >> 1;
    if (hole_[other] > 0) {
        const f32 hole = square(hole_[other] + look_.margin + line.reach);
        for (u32 k = 0; k < SLICES; ++k)
            in[k] = square(dx + CIRCLE.side_x[k] * line.middle) + square(dz + CIRCLE.side_z[k] * line.middle) <= hole;
        for (u32 k = 0; k < SLICES; ++k) inside &= ~(u64{in[k]} << k);
    }
    return inside & ALL;
}

/// In a crowd a ring a little further in the direction of the piece covers it, or for the inner
/// line one in the other direction. Its number, or the line's own.
u32 RangeOutline::cover_ahead(const Line& line, u32 slice, bool outer) const {
    const f32 dx = CIRCLE.side_x[slice] * (outer ? 1.0f : -1.0f), dz = CIRCLE.side_z[slice] * (outer ? 1.0f : -1.0f);
    for (f32 t = cell_; t < 2 * line.upper + cell_; t *= 2) {
        const f32 cx = (line.x + dx * t - left_) / cell_, cz = (line.z + dz * t - top_) / cell_;
        if (cx < 0 || cz < 0 || cx >= static_cast<f32>(across_) || cz >= static_cast<f32>(down_)) break;
        const u32 cell = static_cast<u32>(cz) * across_ + static_cast<u32>(cx), other = cells_[cell];
        if (other != cells_[cell + 1] && other != line.ring && covers(other, line, slice)) return other;
    }
    return line.ring;
}

/// Any ring that covers this piece. Without one it is the line's own, and near_ has those that may
/// enclose some of it.
u32 RangeOutline::cover_near(const Line& line, u32 slice) {
    near_.clear();
    const f32 x = line.x + CIRCLE.side_x[slice] * line.middle, z = line.z + CIRCLE.side_z[slice] * line.middle;
    const f32 far = widest_ + line.reach;
    const auto cell = [&](f32 at, f32 from, u32 cells) {
        return static_cast<u32>(std::clamp((at - from) / cell_, 0.0f, static_cast<f32>(cells - 1)));
    };
    const u32 first = cell(x - far, left_, across_), last = cell(x + far, left_, across_);
    for (u32 row = cell(z - far, top_, down_), end = cell(z + far, top_, down_); row <= end; ++row) {
        const u32 from = cells_[row * across_ + first], count = cells_[row * across_ + last + 1] - from;
        const f32 *xs = x_.data() + from, *zs = z_.data() + from, *edge = edge_.data() + from, reach = line.reach;
        u8* const hit = hits_.data();
        for (u32 j = 0; j < count; ++j)
            hit[j] = square(x - xs[j]) + square(z - zs[j]) < square(edge[j] + reach);
        for (u32 j = 0; j < count; ++j)
            if (hit[j] && from + j != line.ring) near_.push_back(from + j);
    }
    const auto cover = std::find_if(near_.begin(), near_.end(), [&](u32 j) { return covers(j, line, slice); });
    return cover == near_.end() ? line.ring : *cover;
}

bool RangeOutline::ground(const Line& line, u32 slice, f32& low, f32& high) const {
    low = EVERYWHERE[0], high = EVERYWHERE[1];
    if (!look_.ground) return true;
    std::array<f32, 4> box{1e9f, 1e9f, -1e9f, -1e9f};
    for (const u32 k : {slice, slice + 1})
        for (const f32 r : {line.lower, line.upper}) {
            const f32 x = line.x + CIRCLE.x[k] * r, z = line.z + CIRCLE.z[k] * r;
            box = {std::min(box[0], x), std::min(box[1], z), std::max(box[2], x), std::max(box[3], z)};
        }
    if (!look_.ground(box, low, high)) return false;
    low -= look_.margin, high += look_.margin;
    return true;
}

/// Of this ring so many slices, from `begins` outwards, hide lines on ground of these heights.
void RangeOutline::hide(u32 ring, u64 slices, f32 begins, f32 low, f32 high) {
    auto& cover = covers_[ring];
    if (!cover.slices) {
        covering_.push_back(ring);
        cover.begins = outer_[ring];
    }
    cover.begins = std::min(cover.begins, begins);
    for (u64 left = slices; left; left &= left - 1) {
        auto& ground = cover.ground[static_cast<u32>(std::countr_zero(left))];
        const bool first = !(cover.slices & (left & ~(left - 1)));
        ground = first ? std::array{low, high}
                       : std::array{std::min(ground[0], low), std::max(ground[1], high)};
    }
    cover.slices |= slices;
}

/// The pieces of the rings in near_ that enclose something of this piece of a line.
void RangeOutline::hide_part(const Line& line, u32 slice, f32 low, f32 high) {
    const f32 x = line.x + CIRCLE.side_x[slice] * line.middle, z = line.z + CIRCLE.side_z[slice] * line.middle;
    const f32 reach = line.reach + look_.margin;
    for (const u32 j : near_) {
        const f32 dx = x - x_[j], dz = z - z_[j], d = std::sqrt(dx * dx + dz * dz);
        if (d + reach < hole_[j] * CIRCLE.flat) continue;
        u64 slices = ALL;
        if (const f32 share = reach / std::max(d, 1e-6f); share <= 0.5f) {
            // The arc sine, and a little more.
            const f32 half = (share + 0.25f * share * share * share) * (SLICES / TAU);
            const f32 at = std::atan2(dz, dx) * (SLICES / TAU) + 2 * SLICES;
            slices = 0;
            for (u32 s = static_cast<u32>(at - half), end = static_cast<u32>(at + half); s <= end; ++s)
                slices |= u64{1} << (s % SLICES);
        }
        hide(j, slices, d - reach, low, high);
    }
}

/// One of a ring's two lines, as far as it shows, and the pieces of all rings that hide
/// something of that.
void RangeOutline::line_of(u32 ring, bool outer) {
    const f32 lower = outer ? outer_[ring] - look_.outer_width : inner_[ring];
    const f32 upper = outer ? outer_[ring] : inner_[ring] + look_.inner_width;
    const Line line{ring, x_[ring], z_[ring], lower, upper,
                    std::hypot(upper * CIRCLE.half, (upper - lower) * 0.5f * CIRCLE.flat),
                    (lower + upper) * 0.5f * CIRCLE.flat};
    std::array<std::array<f32, 2>, SLICES> ground_under;
    u64 seen = 0;
    for (u64 open = ALL; open;) {
        const u32 k = static_cast<u32>(std::countr_zero(open));
        u32 cover = cover_ahead(line, k, outer);
        if (cover == ring) cover = cover_near(line, k);
        open &= open - 1;
        if (cover != ring) {
            open &= ~covered(cover, line);
            continue;
        }
        auto& [low, high] = ground_under[k];
        if (!ground(line, k, low, high)) continue;
        seen |= u64{1} << k;
        hide_part(line, k, low, high);
    }
    if (!seen) return;
    // And what the ring itself encloses beside its line. A wall that reaches behind the camera is
    // not met at quite the right depth, and that must not show there.
    Shape& out = outer ? parts_.outer : parts_.inner;
    if (seen == ALL && outer_[ring] <= look_.small) {
        f32 low = ground_under[0][0], high = ground_under[0][1];
        for (const auto& [l, h] : ground_under) low = std::min(low, l), high = std::max(high, h);
        add_whole(out, ring, inner_[ring], low, high);
        add_whole(parts_.enclosed, ring, hole_[ring], low, high);
        return;
    }
    add(out.pieces, ring, inner_[ring], seen, ground_under.data());
    for (u64 left = seen; left; left &= left - 1) {
        const u32 k = static_cast<u32>(std::countr_zero(left));
        const auto [low, high] = ground_under[k];
        const u64 beside = u64{1} << (k + SLICES - 1) % SLICES | u64{1} << k | u64{1} << (k + 1) % SLICES;
        hide(ring, beside, outer ? lower - 2 * (high - low) - 1 : 0, low, high);
    }
}

void RangeOutline::begin_ring(Part& part) const {
    if (part.rings++ < MOST) return;
    part.batches.push_back(static_cast<u32>(part.pieces.size()));
    part.rings = 1;
}

void RangeOutline::add(Part& part, u32 ring, f32 inner, u64 slices, const std::array<f32, 2>* ground) const {
    if (!slices) return;
    begin_ring(part);
    for (u64 left = slices; left; left &= left - 1) {
        const u32 k = static_cast<u32>(std::countr_zero(left));
        part.pieces.push_back({x_[ring], z_[ring], inner, outer_[ring], {CIRCLE.x[k], CIRCLE.z[k]},
                               {CIRCLE.x[k + 1], CIRCLE.z[k + 1]}, ground[k][0], ground[k][1]});
    }
}

void RangeOutline::add_whole(Shape& shape, u32 ring, f32 inner, f32 low, f32 high) const {
    begin_ring(shape.whole);
    shape.whole.pieces.push_back({x_[ring], z_[ring], inner, outer_[ring], {}, {}, low, high});
}

const RangeOutline::Parts& RangeOutline::find(const std::vector<RangeRing>& rings, size_t count, const Look& look) {
    for (auto* shape : {&parts_.enclosed, &parts_.inner, &parts_.outer})
        for (auto* part : {&shape->whole, &shape->pieces}) {
            part->pieces.clear();
            part->batches.clear();
            part->rings = 0;
        }
    if (count == 0) return parts_;
    look_ = look;
    sort_into_cells(rings, count);
    const u32 n = static_cast<u32>(count);
    // Where a line is wider than the ring has room for, the lines overlap and what they enclose is
    // counted backwards. Then nothing can be said about who hides whom.
    bool all = look.everything;
    for (u32 i = 0; i < n; ++i)
        all |= outer_[i] - look.outer_width <= std::max(inner_[i], 0.0f) + look.inner_width + look.margin;
    if (all) {
        for (u32 i = 0; i < n; ++i) {
            f32 low = EVERYWHERE[0], high = EVERYWHERE[1];
            const f32 r = std::max({outer_[i], inner_[i] + look.inner_width, look.outer_width - outer_[i]});
            if (look.ground && !look.ground({x_[i] - r, z_[i] - r, x_[i] + r, z_[i] + r}, low, high)) continue;
            low -= look.margin, high += look.margin;
            add_whole(parts_.enclosed, i, hole_[i], low, high);
            add_whole(parts_.inner, i, inner_[i], low, high);
            add_whole(parts_.outer, i, inner_[i], low, high);
        }
    } else {
        covers_.resize(std::max(covers_.size(), count));
        for (u32 i = 0; i < n; ++i) {
            line_of(i, true);
            // Without a hole the inner line is a speck in the middle of what the ring encloses.
            if (inner_[i] > 0) line_of(i, false);
        }
        for (const u32 i : covering_) {
            Cover& cover = covers_[i];
            // In steps, so that the program that mixes the two radii loses nothing of the outer.
            const f32 begins = std::max(hole_[i], std::floor(cover.begins * 64) / 64);
            add(parts_.enclosed.pieces, i, begins, std::exchange(cover.slices, 0), cover.ground.data());
        }
        covering_.clear();
    }
    for (auto* shape : {&parts_.enclosed, &parts_.inner, &parts_.outer})
        for (auto* part : {&shape->whole, &shape->pieces})
            if (!part->pieces.empty()) part->batches.push_back(static_cast<u32>(part->pieces.size()));
    return parts_;
}

} // namespace osc::renderer
