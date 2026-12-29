#include "map/pathfinding_grid.hpp"
#include "map/heightmap.hpp"
#include "map/terrain.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>

namespace osc::map {

PathfindingGrid::PathfindingGrid(const Terrain& terrain)
    : terrain_(terrain), width_(terrain.map_width()), height_(terrain.map_height()) {}

u8 PathfindingGrid::ground_layers(const Footprint& body, Ogrid at) const {
    const i32 x1 = at.x + body.size_x, z1 = at.z + body.size_z; // vertices, included
    // The last row of vertices belongs to no ogrid: a body may not touch the
    // far edges of the map, though it may touch the near ones (0x0056b653).
    if (at.x < 0 || at.z < 0 || x1 >= static_cast<i32>(width_) || z1 >= static_cast<i32>(height_))
        return 0;
    const Heightmap& heights = terrain_.heightmap();
    const u32 pitch = heights.grid_width();
    const u16* rows = heights.samples().data();
    const bool any_blocking = terrain_.has_terrain_blocking();
    int lowest = 0xffff, highest = 0, step = 0;
    for (i32 z = at.z; z <= z1; ++z) {
        const u16* row = rows + static_cast<size_t>(z) * pitch;
        for (i32 x = at.x; x <= x1; ++x) {
            // Asked of the far row and column of vertices as well (0x0056b680).
            if (any_blocking && terrain_.terrain_blocks_at(x, z)) return 0;
            const int h = row[x];
            lowest = std::min(lowest, h);
            highest = std::max(highest, h);
            if (x < x1) step = std::max(step, std::abs(row[x + 1] - h));
            if (z < z1) step = std::max(step, std::abs(row[x + pitch] - h));
        }
    }
    const f32 scale = heights.scale();
    const f32 water = terrain_.has_water() ? terrain_.water_elevation() : -10000.f; // 0x00ea2ab0
    u8 layers = body.caps;
    if (body.min_water_depth > water - static_cast<f32>(highest) * scale)
        layers &= static_cast<u8>(~(kLayerSeabed | kLayerSub | kLayerWater));
    if (water - static_cast<f32>(lowest) * scale > body.max_water_depth)
        layers &= static_cast<u8>(~(kLayerLand | kLayerSeabed));
    if (body.max_slope != 0 && static_cast<f32>(step) * scale > body.max_slope)
        layers &= static_cast<u8>(~(kLayerLand | kLayerSeabed));
    return layers;
}

u8 PathfindingGrid::open_layers(const Footprint& body, Ogrid at) const {
    u8 layers = ground_layers(body, at);
    constexpr u8 kGround = kLayerLand | kLayerSeabed;
    if ((layers & kGround) && !body.ignores_structures() &&
        any_taken(ground_taken_, body.rect(at)))
        layers &= static_cast<u8>(~kGround);
    if ((layers & kLayerWater) && any_taken(water_taken_, body.rect(at)))
        layers &= static_cast<u8>(~kLayerWater);
    return layers;
}

bool PathfindingGrid::may_walk(const Footprint& body, Ogrid from, Ogrid to) const {
    const i32 dx = to.x - from.x, dz = to.z - from.z;
    if (std::abs(dx) + std::abs(dz) <= 1) return may_stand(body, to);
    // Every ogrid that a line from (from + offset) to (to + offset) passes
    // through (0x102f4370). The offsets are those of the two outer corners of
    // the ogrid that moves, a tenth in from its edges.
    const auto line = [&](f32 off_x, f32 off_z) {
        const i32 sx = dx < 0 ? -1 : 1, sz = dz < 0 ? -1 : 1;
        // Counted from the start in the direction of travel.
        const i32 nx = std::abs(dx), nz = std::abs(dz);
        const f32 ox = sx > 0 ? off_x : 1.f - off_x, oz = sz > 0 ? off_z : 1.f - off_z;
        i32 x = 0, z = 0;
        for (;;) {
            if (!may_stand(body, {from.x + sx * x, from.z + sz * z})) return false;
            if (x == nx && z == nz) return true;
            // Which edge does the line cross first? The next one along z at
            // (z + 1 - oz) / nz of the way, along x at (x + 1 - ox) / nx.
            const bool along_z = (static_cast<f32>(z + 1) - oz) * static_cast<f32>(nx) <=
                                 (static_cast<f32>(x + 1) - ox) * static_cast<f32>(nz);
            if (along_z ? z < nz : x >= nx) ++z;
            else ++x;
        }
    };
    if (dx == 0 || dz == 0) return line(.5f, .5f);
    return (dx > 0) == (dz > 0) ? line(.1f, .9f) && line(.9f, .1f)
                                : line(.1f, .1f) && line(.9f, .9f);
}

bool PathfindingGrid::any_taken(const std::vector<u8>& map, const OgridRect& rect) const {
    if (map.empty()) return false;
    for (i32 z = rect.z0; z < rect.z1; ++z)
        for (i32 x = rect.x0; x < rect.x1; ++x)
            if (at_ogrid(map, {x, z})) return true;
    return false;
}

void PathfindingGrid::change(std::vector<u8>& map, const OgridRect& rect, int delta) {
    const OgridRect r{std::max(rect.x0, 0), std::max(rect.z0, 0),
                      std::min(rect.x1, static_cast<i32>(width_)),
                      std::min(rect.z1, static_cast<i32>(height_))};
    if (r.empty()) return;
    if (map.empty()) map.assign(static_cast<size_t>(width_) * height_, 0);
    for (i32 z = r.z0; z < r.z1; ++z)
        for (i32 x = r.x0; x < r.x1; ++x) {
            u8& owners = map[static_cast<size_t>(z) * width_ + static_cast<size_t>(x)];
            if (delta > 0 ? owners != 0xff : owners != 0) owners = static_cast<u8>(owners + delta);
        }
}

void PathfindingGrid::change_ground(const OgridRect& rect, u8 caps, int delta) {
    if (caps & (kLayerLand | kLayerSeabed | kLayerSub)) change(ground_taken_, rect, delta);
    if (caps & kLayerWater) change(water_taken_, rect, delta);
}

namespace {
constexpr u32 kSiteSquare = 2; // ogrids along the side of what a site is judged by
constexpr f32 kSiteSlope = 0.75f;
} // namespace

CellPassability PathfindingGrid::site_cell(u32 gx, u32 gz) const {
    if (gx >= width_ / kSiteSquare || gz >= height_ / kSiteSquare) return CellPassability::Impassable;
    const u32 x0 = gx * kSiteSquare, z0 = gz * kSiteSquare;
    const u32 x1 = x0 + kSiteSquare, z1 = z0 + kSiteSquare;
    for (u32 z = z0; z < z1; ++z)
        for (u32 x = x0; x < x1; ++x)
            if (terrain_.has_terrain_blocking() && !terrain_.terrain_types().empty() &&
                terrain_.terrain_blocks_at(static_cast<i32>(x), static_cast<i32>(z)))
                return CellPassability::Blocked;
    const Heightmap& h = terrain_.heightmap();
    const f32 h00 = h.get_height_at_grid(x0, z0), h10 = h.get_height_at_grid(x1, z0);
    const f32 h01 = h.get_height_at_grid(x0, z1), h11 = h.get_height_at_grid(x1, z1);
    const f32 slope = std::max({std::fabs(h10 - h00), std::fabs(h01 - h00),
                                std::fabs(h11 - h10), std::fabs(h11 - h01)});
    if (slope > kSiteSlope * static_cast<f32>(kSiteSquare)) return CellPassability::Impassable;
    if (terrain_.has_water() && (h00 + h10 + h01 + h11) * 0.25f < terrain_.water_elevation())
        return CellPassability::Water;
    return CellPassability::Passable;
}

void PathfindingGrid::site_cells(f32 x0, f32 z0, f32 x1, f32 z1, u32& gx0, u32& gz0, u32& gx1,
                                 u32& gz1) const {
    const f32 last_x = static_cast<f32>(width_ / kSiteSquare - 1);
    const f32 last_z = static_cast<f32>(height_ / kSiteSquare - 1);
    const auto near_edge = [](f32 v, f32 last) {
        return static_cast<u32>(std::clamp(std::floor(v / static_cast<f32>(kSiteSquare)), 0.f, last));
    };
    const auto far_edge = [](f32 v, f32 last) {
        return static_cast<u32>(std::clamp(std::ceil(v / static_cast<f32>(kSiteSquare)) - 1.f, 0.f, last));
    };
    gx0 = near_edge(x0, last_x);
    gz0 = near_edge(z0, last_z);
    gx1 = std::max(gx0, far_edge(x1, last_x));
    gz1 = std::max(gz0, far_edge(z1, last_z));
}

} // namespace osc::map
