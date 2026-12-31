#pragma once

#include "core/check.hpp"
#include "core/types.hpp"

#include <array>
#include <deque>
#include <optional>
#include <utility>
#include <vector>

namespace osc::map {

/// A block of height samples, both ends included.
struct GridRect {
    u32 x0 = 0, z0 = 0, x1 = 0, z1 = 0;
};

/// The heights of the map, (map_width + 1) x (map_height + 1) of them, one at each corner of an
/// ogrid.
class Heightmap {
public:
    Heightmap(u32 map_width, u32 map_height, f32 scale,
              std::vector<u16> raw_data);

    /// Between the four corners. Beyond the map it is the edge's height.
    f32 get_height(f32 x, f32 z) const;

    f32 get_height_at_grid(u32 gx, u32 gz) const;

    /// The lowest and highest vertex of the map.
    std::pair<f32, f32> height_range() const;

    /// Where a ray first meets the ground, as a distance along it in units of `dir`; nothing if
    /// it never does (the ground ends with the map). Exact: it walks the cells under the ray
    /// and solves each one's bilinear patch, so a ridge hides what is behind it (exe
    /// 0x00476f30).
    std::optional<f32> intersect(const std::array<f32, 3>& from,
                                 const std::array<f32, 3>& dir) const;

    /// How high an aircraft takes the ground ahead to be: the highest point of the block of
    /// cells that the place is in, whose size goes by the radius (Moho 0x10217370). Below a
    /// radius of 1 it is the height itself.
    f32 get_air_lookahead_height(f32 x, f32 z, f32 radius) const;

    /// Sets every corner in [x0, x1+1) x [z0, z1+1) to `elevation`, but never the outermost
    /// ones of the map (exe 0x007524e0, 0x00477e10). Stored in steps of the map's scale, 1/128
    /// in every shipped map, rounded towards 0. NaN gives the highest value there is, as in
    /// retail; FAF's scripts do pass it, for buildings beyond the map's edge. False if all of
    /// it is outside the map, and then nothing is changed.
    bool flatten_rect(i32 x0, i32 z0, i32 x1, i32 z1, f32 elevation);

    /// Another map's stored heights in that block, a row at a time: how a copy follows it. Only the
    /// part in which some are others counts as written.
    void follow(const GridRect& where, const std::vector<u16>& heights);

    u32 grid_width() const { return grid_width_; }
    u32 grid_height() const { return grid_height_; }
    u32 map_width() const { return grid_width_ - 1; }
    u32 map_height() const { return grid_height_ - 1; }
    f32 scale() const { return scale_; }
    /// The stored heights, a row of grid_width() at a time.
    const std::vector<u16>& samples() const { return data_; }
    u64 revision() const { return revision_; }
    /// The blocks written since the map was at `revision`, oldest first, so a
    /// reader that keeps a copy need not go through the whole map for each
    /// building. The whole map as one block when that is too long ago to know.
    std::vector<GridRect> changed_since(u64 revision) const;

private:
    u32 grid_width_;   // map_width + 1
    u32 grid_height_;  // map_height + 1
    f32 scale_;        // raw_value * scale = world height
    std::vector<u16> data_; // row-major [gz * grid_width + gx]
    u64 revision_ = 0;
    std::deque<GridRect> writes_; // the last ones; back() made revision_
    static constexpr size_t MAX_WRITES = 1024;
    struct MaximumTier {
        u32 width, height;
        std::vector<u16> values;
    };
    mutable std::vector<MaximumTier> maximum_tiers_;
    mutable u64 maximum_revision_ = ~u64{0};
    mutable std::pair<f32, f32> range_{};
    mutable u64 range_revision_ = ~u64{0};
    void update_maximum_tiers() const;
};

} // namespace osc::map
