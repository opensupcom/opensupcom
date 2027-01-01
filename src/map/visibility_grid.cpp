#include "map/visibility_grid.hpp"

#include <algorithm>
#include <bit>
#include <cmath>

namespace osc::map {

IntelGrid::IntelGrid(u32 map_width, u32 map_height, u32 cell_size)
    : cell_size_(cell_size), width_(std::max(1u, map_width / cell_size)),
      height_(std::max(1u, map_height / cell_size)) {}

namespace {

/// The cell a place is in (exe 0x0050d920).
i32 cell_of(f32 world, u32 cell_size) {
    return static_cast<i32>(
        std::floor(world * (1.0f / static_cast<f32>(cell_size))));
}

} // namespace

template <typename Cell>
void IntelGrid::each_cell(f32 x, f32 z, u32 radius, Cell&& cell) {
    const i32 r = static_cast<i32>(radius / cell_size_);
    if (r == 0 || width_ == 0 || !std::isfinite(x) || !std::isfinite(z)) return;
    if (cells_.empty()) cells_.resize(static_cast<size_t>(width_) * height_, 0);
    const i32 cx = cell_of(x, cell_size_);
    const i32 cz = cell_of(z, cell_size_);

    // Retail takes the columns [cx - r, cx + r) and in each the cells
    // [cz - h, cz + h) with h = trunc(sqrt(r*r - dx*dx)). These are the same
    // cells row by row.
    const i32 first = std::max(cz - r, 0);
    const i32 last = std::min(cz + r, static_cast<i32>(height_));
    for (i32 row = first; row < last; ++row) {
        const i32 dz = row - cz;
        const f64 k = dz >= 0 ? dz + 1 : -dz;
        const i32 half =
            static_cast<i32>(std::sqrt(static_cast<f64>(r) * r - k * k));
        const i32 from = std::max(cx - half, 0);
        const i32 to = std::min(cx + half + 1, static_cast<i32>(width_));
        u8* cells = cells_.data() + static_cast<size_t>(row) * width_;
        for (i32 column = from; column < to; ++column) cell(cells[column]);
    }
}

void IntelGrid::note_painted(f32 x, f32 z, u32 radius) {
    const i32 r = static_cast<i32>(radius / cell_size_);
    if (r == 0 || cells_.empty() || !std::isfinite(x) || !std::isfinite(z)) return;
    if (painted_.empty()) painted_.resize(squares(), 0);
    constexpr i32 kSide = SQUARE;
    const i32 cx = cell_of(x, cell_size_), cz = cell_of(z, cell_size_);
    const i32 x0 = std::max(cx - r, 0), x1 = std::min(cx + r, static_cast<i32>(width_));
    const i32 z0 = std::max(cz - r, 0), z1 = std::min(cz + r, static_cast<i32>(height_));
    if (x0 >= x1 || z0 >= z1) return;
    ++clock_;
    for (i32 down = z0 / kSide; down <= (z1 - 1) / kSide; ++down)
        for (i32 across = x0 / kSide; across <= (x1 - 1) / kSide; ++across)
            painted_[static_cast<size_t>(down) * squares_across() + static_cast<size_t>(across)] = clock_;
}

void IntelGrid::raster(f32 x, f32 z, u32 radius, bool add) {
    const u8 delta = add ? 1 : 0xff;
    each_cell(x, z, radius,
              [delta](u8& cell) { cell = static_cast<u8>(cell + delta); });
    note_painted(x, z, radius);
}

void IntelGrid::mark(f32 x, f32 z, u32 radius) {
    u8 all = 1;
    each_cell(x, z, radius, [&all](u8& cell) {
        all &= cell;
        cell = 1;
    });
    if (!all) note_painted(x, z, radius); // mostly it has all been seen before
}

bool IntelGrid::is_visible(f32 x, f32 z) const {
    if (cells_.empty() || !std::isfinite(x) || !std::isfinite(z)) return false;
    const u32 cx = static_cast<u32>(cell_of(x, cell_size_));
    const u32 cz = static_cast<u32>(cell_of(z, cell_size_));
    return cx < width_ && cz < height_ &&
           cells_[static_cast<size_t>(cz) * width_ + cx] != 0;
}

bool IntelGrid::is_any_visible(i32 x0, i32 z0, i32 x1, i32 z1) const {
    if (cells_.empty()) return false;
    const i32 size = static_cast<i32>(cell_size_);
    const auto last = [size](i32 end, u32 cells) { return std::min((end + size - 1) / size, static_cast<i32>(cells)); };
    const i32 from = std::max(x0, 0) / size, to = last(x1, width_);
    for (i32 row = std::max(z0, 0) / size; row < last(z1, height_); ++row) {
        const u8* cells = cells_.data() + static_cast<size_t>(row) * width_;
        for (i32 column = from; column < to; ++column)
            if (cells[column]) return true;
    }
    return false;
}

VisibilityGrid::VisibilityGrid(u32 map_width, u32 map_height)
    : grid_width_(std::max(1u, map_width / CELL_SIZE)),
      grid_height_(std::max(1u, map_height / CELL_SIZE)) {
    for (u32 army = 0; army < MAX_ARMIES; ++army) {
        for (u32 layer = 0; layer < kIntelLayers; ++layer)
            grids_[army][layer] = IntelGrid(
                map_width, map_height,
                layer == static_cast<u32>(IntelLayer::Vision) ? FOG_CELL_SIZE
                                                              : CELL_SIZE);
        seen_[army] = IntelGrid(map_width, map_height, FOG_CELL_SIZE);
        sharing_[army] = 1u << army;
    }
}

void VisibilityGrid::world_to_grid(f32 wx, f32 wz, u32& gx, u32& gz) const {
    const auto clamped = [](f32 world, u32 cells) {
        return static_cast<u32>(std::clamp(
            world / static_cast<f32>(CELL_SIZE), 0.0f,
            static_cast<f32>(cells - 1)));
    };
    gx = clamped(wx, grid_width_);
    gz = clamped(wz, grid_height_);
}

void VisibilityGrid::raster(u32 army, IntelLayer layer, f32 x, f32 z,
                            u32 radius, bool add) {
    if (army >= MAX_ARMIES) return;
    grid(army, layer).raster(x, z, radius, add);
    painters_[static_cast<u32>(layer)] |= 1u << army;
    // Ours: the exe knows no unexplored map.
    if (add && !explored_ &&
        (layer == IntelLayer::Vision || layer == IntelLayer::WaterVision)) {
        seen_[army].mark(x, z, radius);
    }
}

void VisibilityGrid::paint_circle(u32 army, f32 wx, f32 wz, f32 radius,
                                  VisFlag flags) {
    if (radius <= 0.0f) return;
    const u32 r = static_cast<u32>(radius);
    const auto paint = [&](VisFlag flag, IntelLayer layer) {
        if (has_flag(flags, flag)) raster(army, layer, wx, wz, r, true);
    };
    paint(VisFlag::Vision | VisFlag::SurfaceVision, IntelLayer::Vision);
    paint(VisFlag::WaterVision, IntelLayer::WaterVision);
    paint(VisFlag::Radar, IntelLayer::Radar);
    paint(VisFlag::Sonar, IntelLayer::Sonar);
    paint(VisFlag::Omni, IntelLayer::Omni);
}

void VisibilityGrid::set_sharing(u32 viewer, u32 armies) {
    if (viewer < MAX_ARMIES) sharing_[viewer] = armies | (1u << viewer);
}

bool VisibilityGrid::seen_by(f32 wx, f32 wz, u32 army, IntelLayer layer) const {
    if (army >= MAX_ARMIES) return false;
    for (u32 left = sharing_[army] & painters_[static_cast<u32>(layer)]; left;
         left &= left - 1) {
        if (grid(static_cast<u32>(std::countr_zero(left)), layer)
                .is_visible(wx, wz))
            return true;
    }
    return false;
}

bool VisibilityGrid::has_vision(f32 wx, f32 wz, u32 army) const {
    return has_layer_vision(wx, wz, army, false) ||
           has_layer_vision(wx, wz, army, true);
}

bool VisibilityGrid::has_layer_vision(f32 wx, f32 wz, u32 army,
                                      bool underwater) const {
    if (!fog_) return true;
    return seen_by(wx, wz, army,
                   underwater ? IntelLayer::WaterVision : IntelLayer::Vision);
}

bool VisibilityGrid::has_layer_vision_in(i32 x0, i32 z0, i32 x1, i32 z1, u32 army, bool underwater) const {
    if (!fog_) return true;
    if (army >= MAX_ARMIES) return false;
    const auto layer = underwater ? IntelLayer::WaterVision : IntelLayer::Vision;
    for (u32 left = sharing_[army] & painters_[static_cast<u32>(layer)]; left; left &= left - 1)
        if (grid(static_cast<u32>(std::countr_zero(left)), layer).is_any_visible(x0, z0, x1, z1)) return true;
    return false;
}

bool VisibilityGrid::has_radar(f32 wx, f32 wz, u32 army) const {
    return seen_by(wx, wz, army, IntelLayer::Radar);
}

bool VisibilityGrid::has_sonar(f32 wx, f32 wz, u32 army) const {
    return seen_by(wx, wz, army, IntelLayer::Sonar);
}

bool VisibilityGrid::has_omni(f32 wx, f32 wz, u32 army) const {
    return seen_by(wx, wz, army, IntelLayer::Omni);
}

bool VisibilityGrid::in_foreign_field(f32 wx, f32 wz, u32 army,
                                      IntelLayer field) const {
    if (army >= MAX_ARMIES) return false;
    for (u32 left = painters_[static_cast<u32>(field)] & ~(1u << army); left;
         left &= left - 1) {
        if (grid(static_cast<u32>(std::countr_zero(left)), field)
                .is_visible(wx, wz))
            return true;
    }
    return false;
}

bool VisibilityGrid::ever_seen(f32 wx, f32 wz, u32 army) const {
    if (explored_ || !fog_) return true;
    if (army >= MAX_ARMIES) return false;
    for (u32 left = sharing_[army]; left; left &= left - 1) {
        if (seen_[static_cast<u32>(std::countr_zero(left))].is_visible(wx, wz))
            return true;
    }
    return false;
}

VisFlag VisibilityGrid::get(u32 gx, u32 gz, u32 army) const {
    if (army >= MAX_ARMIES || gx >= grid_width_ || gz >= grid_height_)
        return VisFlag::None;
    const f32 x = (static_cast<f32>(gx) + 0.5f) * static_cast<f32>(CELL_SIZE);
    const f32 z = (static_cast<f32>(gz) + 0.5f) * static_cast<f32>(CELL_SIZE);
    VisFlag flags = VisFlag::None;
    if (has_layer_vision(x, z, army, false))
        flags |= VisFlag::Vision | VisFlag::SurfaceVision;
    if (has_layer_vision(x, z, army, true))
        flags |= VisFlag::Vision | VisFlag::WaterVision;
    if (has_radar(x, z, army)) flags |= VisFlag::Radar;
    if (has_sonar(x, z, army)) flags |= VisFlag::Sonar;
    if (has_omni(x, z, army)) flags |= VisFlag::Omni;
    if (ever_seen(x, z, army)) flags |= VisFlag::EverSeen;
    return flags;
}

} // namespace osc::map
