#include "map/heightmap.hpp"

#include <algorithm>
#include <cmath>
#include <bit>
#include <limits>

namespace osc::map {

Heightmap::Heightmap(u32 map_width, u32 map_height, f32 scale,
                     std::vector<u16> raw_data)
    : grid_width_(map_width + 1),
      grid_height_(map_height + 1),
      scale_(scale),
      data_(std::move(raw_data)) {
    OSC_CHECK(map_width >= 1 && map_height >= 1, "a map without ground");
    OSC_CHECK(data_.size() == static_cast<size_t>(grid_width_) * grid_height_,
              "a map with too few heights");
}

f32 Heightmap::get_height_at_grid(u32 gx, u32 gz) const {
    return static_cast<f32>(data_[gz * grid_width_ + gx]) * scale_;
}

std::vector<GridRect> Heightmap::changed_since(u64 revision) const {
    if (revision == revision_) return {};
    // A revision ahead of ours was read from another map.
    const u64 wanted = revision_ - revision;
    if (revision > revision_ || wanted > writes_.size())
        return {{0, 0, grid_width_ - 1, grid_height_ - 1}};
    return {writes_.end() - static_cast<std::ptrdiff_t>(wanted), writes_.end()};
}

void Heightmap::update_maximum_tiers() const {
    // ceil(log2(the longer side)) tiers, each side divided by 2^level and at least 1 (Moho
    // 0x100727bd).
    const u32 levels=std::bit_width(std::max(map_width(),map_height())-1);
    std::vector<GridRect> changed;
    if (maximum_tiers_.empty()) {
        for (u32 level=1; level<=levels; ++level) {
            MaximumTier tier{std::max(1u,map_width()>>level),
                             std::max(1u,map_height()>>level),{}};
            tier.values.resize(static_cast<size_t>(tier.width)*tier.height);
            maximum_tiers_.push_back(std::move(tier));
        }
        changed.push_back({0,0,grid_width_-1,grid_height_-1});
    } else {
        changed=changed_since(maximum_revision_);
    }
    for (GridRect r : changed) for (u32 level=1; level<=levels; ++level) {
        auto& tier=maximum_tiers_[level-1];
        // The cells of this tier that read the block. A vertex on an even
        // coordinate also belongs to the cell before it.
        if (level==1) r={r.x0?(r.x0-1)/2:0,r.z0?(r.z0-1)/2:0,r.x1/2,r.z1/2};
        else r={r.x0/2,r.z0/2,r.x1/2,r.z1/2};
        r.x1=std::min(r.x1,tier.width-1); r.z1=std::min(r.z1,tier.height-1);
        r.x0=std::min(r.x0,r.x1); r.z0=std::min(r.z0,r.z1);
        for (u32 z=r.z0;z<=r.z1;++z) for (u32 x=r.x0;x<=r.x1;++x) {
            u16 maximum=0;
            if (level==1) {
                // 3x3 vertices, the far edge included (Moho 0x1007333f).
                for (u32 gz=z*2;gz<std::min(z*2+3,grid_height_);++gz)
                    for (u32 gx=x*2;gx<std::min(x*2+3,grid_width_);++gx)
                        maximum=std::max(maximum,data_[size_t(gz)*grid_width_+gx]);
            } else {
                // 2x2 entries of the tier before (Moho 0x100734e6).
                const auto& previous=maximum_tiers_[level-2];
                for (u32 gz=z*2;gz<std::min(z*2+2,previous.height);++gz)
                    for (u32 gx=x*2;gx<std::min(x*2+2,previous.width);++gx)
                        maximum=std::max(maximum,previous.values[size_t(gz)*previous.width+gx]);
            }
            tier.values[size_t(z)*tier.width+x]=maximum;
        }
    }
    maximum_revision_=revision_;
}

f32 Heightmap::get_air_lookahead_height(f32 x, f32 z, f32 radius) const {
    if (radius<1 || std::min(map_width(),map_height())<2) return get_height(x,z);
    if (maximum_revision_!=revision_) update_maximum_tiers();
    // To the nearest, halves to even, as the original.
    const auto rounded=static_cast<u32>(std::nearbyint(radius*.5f));
    const auto level=std::max(1,std::min(std::bit_width(rounded),
        std::bit_width(std::min(map_width(),map_height())-1)));
    const auto& tier=maximum_tiers_[level-1];
    const auto gx=std::clamp(static_cast<i32>(std::nearbyint(x))>>level,0,i32(tier.width)-1);
    const auto gz=std::clamp(static_cast<i32>(std::nearbyint(z))>>level,0,i32(tier.height)-1);
    return tier.values[size_t(gz)*tier.width+gx]*scale_;
}

bool Heightmap::flatten_rect(i32 x0, i32 z0, i32 x1, i32 z1, f32 elevation) {
    const i32 gx0 = std::max(x0, 0);
    const i32 gz0 = std::max(z0, 0);
    const i32 gx1 = std::min(x1 + 1, static_cast<i32>(grid_width_) - 1);
    const i32 gz1 = std::min(z1 + 1, static_cast<i32>(grid_height_) - 1);
    if (gx0 >= gx1 || gz0 >= gz1) return false;

    f32 v = elevation / scale_;
    if (std::isnan(v)) v = 65535.0f; // retail's comiss clamps land here on NaN
    v = std::min(std::max(v, 0.0f), 65535.0f);
    const u16 raw = static_cast<u16>(v); // truncation == cvttss2si on [0, 65535]

    for (i32 gz = gz0; gz < gz1; ++gz) {
        for (i32 gx = gx0; gx < gx1; ++gx) {
            data_[static_cast<size_t>(gz) * grid_width_ + gx] = raw;
        }
    }
    ++revision_;
    writes_.push_back({static_cast<u32>(gx0), static_cast<u32>(gz0),
                       static_cast<u32>(gx1 - 1), static_cast<u32>(gz1 - 1)});
    if (writes_.size() > MAX_WRITES) writes_.pop_front();
    return true;
}

void Heightmap::follow(const GridRect& where, const std::vector<u16>& heights) {
    const size_t columns = where.x1 - where.x0 + 1;
    GridRect other{~0u, ~0u, 0, 0};
    for (u32 z = where.z0; z <= where.z1; ++z) {
        const u16* from = heights.data() + (z - where.z0) * columns;
        u16* to = data_.data() + size_t{z} * grid_width_ + where.x0;
        for (u32 x = 0; x < columns; ++x) {
            if (to[x] == from[x]) continue;
            to[x] = from[x];
            other = {std::min(other.x0, where.x0 + x), std::min(other.z0, z), std::max(other.x1, where.x0 + x), z};
        }
    }
    if (other.x0 > other.x1) return;
    ++revision_;
    writes_.push_back(other);
    if (writes_.size() > MAX_WRITES) writes_.pop_front();
}

f32 Heightmap::get_height(f32 x, f32 z) const {
    f32 max_x = static_cast<f32>(grid_width_ - 1);
    f32 max_z = static_cast<f32>(grid_height_ - 1);
    x = std::clamp(x, 0.0f, max_x);
    z = std::clamp(z, 0.0f, max_z);

    u32 gx = static_cast<u32>(x);
    u32 gz = static_cast<u32>(z);

    if (gx >= grid_width_ - 1) gx = grid_width_ - 2;
    if (gz >= grid_height_ - 1) gz = grid_height_ - 2;

    f32 fx = x - static_cast<f32>(gx);
    f32 fz = z - static_cast<f32>(gz);

    f32 h00 = get_height_at_grid(gx, gz);
    f32 h10 = get_height_at_grid(gx + 1, gz);
    f32 h01 = get_height_at_grid(gx, gz + 1);
    f32 h11 = get_height_at_grid(gx + 1, gz + 1);

    f32 h0 = h00 + (h10 - h00) * fx;
    f32 h1 = h01 + (h11 - h01) * fx;
    return h0 + (h1 - h0) * fz;
}

std::pair<f32, f32> Heightmap::height_range() const {
    if (range_revision_ != revision_) {
        const auto [lo, hi] = std::minmax_element(data_.begin(), data_.end());
        range_ = {static_cast<f32>(*lo) * scale_, static_cast<f32>(*hi) * scale_};
        range_revision_ = revision_;
    }
    return range_;
}

/// The first t in [t0, t1] where the ray is at or below one cell's patch.
/// Along the ray the height above a bilinear patch is a quadratic in t.
static std::optional<f64> meet_patch(const std::array<f64, 3>& from,
                                     const std::array<f64, 3>& dir, f64 gx,
                                     f64 gz, f64 h00, f64 h10, f64 h01, f64 h11,
                                     f64 t0, f64 t1) {
    // Everything is measured from the point where the ray enters the cell.
    const f64 u = from[0] + dir[0] * t0 - gx, v = from[2] + dir[2] * t0 - gz;
    const f64 across = h10 - h00, along = h01 - h00, twist = h11 - h10 - h01 + h00;
    const f64 a = -twist * dir[0] * dir[2];
    const f64 b = dir[1] - across * dir[0] - along * dir[2] -
                  twist * (u * dir[2] + v * dir[0]);
    const f64 c = from[1] + dir[1] * t0 -
                  (h00 + across * u + along * v + twist * u * v);
    if (c <= 0.0) return t0;
    f64 s = -1.0;
    if (std::abs(a) < 1e-12) {
        if (b < 0.0) s = -c / b;
    } else if (const f64 d = b * b - 4.0 * a * c; d >= 0.0) {
        // The smaller positive root, without cancellation.
        const f64 q = -0.5 * (b + std::copysign(std::sqrt(d), b));
        const f64 r0 = q / a, r1 = q != 0.0 ? c / q : -1.0;
        s = std::min(r0, r1) > 0.0 ? std::min(r0, r1) : std::max(r0, r1);
    }
    return s >= 0.0 && s <= t1 - t0 ? std::optional<f64>(t0 + s) : std::nullopt;
}

std::optional<f32> Heightmap::intersect(const std::array<f32, 3>& origin,
                                        const std::array<f32, 3>& direction) const {
    const std::array<f64, 3> from{origin[0], origin[1], origin[2]};
    const std::array<f64, 3> dir{direction[0], direction[1], direction[2]};
    const f64 size[3] = {static_cast<f64>(map_width()), height_range().second,
                         static_cast<f64>(map_height())};

    // The stretch of the ray that is over the map and not above its top.
    f64 t0 = 0.0, t1 = std::numeric_limits<f64>::infinity();
    for (int axis = 0; axis < 3; ++axis) {
        const f64 lo = axis == 1 ? -std::numeric_limits<f64>::infinity() : 0.0;
        if (dir[axis] == 0.0) {
            if (from[axis] < lo || from[axis] > size[axis]) return std::nullopt;
            continue;
        }
        const f64 a = (lo - from[axis]) / dir[axis];
        const f64 b = (size[axis] - from[axis]) / dir[axis];
        t0 = std::max(t0, std::min(a, b));
        t1 = std::min(t1, std::max(a, b));
    }
    if (!(t0 <= t1)) return std::nullopt;

    const int last_x = static_cast<int>(map_width()) - 1;
    const int last_z = static_cast<int>(map_height()) - 1;
    int gx = std::clamp(static_cast<int>(from[0] + dir[0] * t0), 0, last_x);
    int gz = std::clamp(static_cast<int>(from[2] + dir[2] * t0), 0, last_z);
    const auto leaves_at = [&](int cell, int axis) {
        if (dir[axis] == 0.0) return std::numeric_limits<f64>::infinity();
        return (cell + (dir[axis] > 0.0 ? 1 : 0) - from[axis]) / dir[axis];
    };
    while (gx >= 0 && gx <= last_x && gz >= 0 && gz <= last_z) {
        const f64 out_x = leaves_at(gx, 0), out_z = leaves_at(gz, 2);
        const f64 out = std::min({out_x, out_z, t1}); // none for straight down
        const auto hit = meet_patch(
            from, dir, gx, gz, get_height_at_grid(gx, gz),
            get_height_at_grid(gx + 1, gz), get_height_at_grid(gx, gz + 1),
            get_height_at_grid(gx + 1, gz + 1), t0, std::max(out, t0));
        if (hit) return static_cast<f32>(*hit);
        if (out >= t1) return std::nullopt;
        t0 = std::max(t0, out);
        if (out_x <= out_z) gx += dir[0] > 0.0 ? 1 : -1;
        else gz += dir[2] > 0.0 ? 1 : -1;
    }
    return std::nullopt;
}

} // namespace osc::map
