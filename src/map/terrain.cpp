#include "map/terrain.hpp"

#include <algorithm>

namespace osc::map {

void split_scmap_decals(const std::vector<ScmapDecal>& decals,
                        std::vector<DecalInfo>& albedo_decals,
                        std::vector<NormalDecalInfo>& normal_decals) {
    albedo_decals.reserve(albedo_decals.size() + decals.size());

    for (auto& d : decals) {
        if (d.texture1_path.empty()) continue;

        if (d.decal_type == 2) {
            normal_decals.push_back({
                d.decal_id,
                d.decal_type,
                d.texture1_path,
                d.texture2_path,
                d.position_x, d.position_y, d.position_z,
                d.scale_x, d.scale_z,
                d.rotation_y,
                d.cut_off_lod,
                d.near_cut_off_lod,
                d.remove_tick
            });
        } else {
            albedo_decals.push_back({
                d.decal_id,
                d.decal_type,
                d.texture1_path,
                d.texture2_path,
                d.position_x, d.position_y, d.position_z,
                d.scale_x, d.scale_y, d.scale_z,
                d.rotation_x, d.rotation_y, d.rotation_z,
                d.cut_off_lod,
                d.near_cut_off_lod,
                d.remove_tick
            });
        }
    }
}

Terrain::Terrain(Heightmap heightmap, f32 water_elevation, bool has_water)
    : heightmap_(std::move(heightmap)),
      water_elevation_(water_elevation),
      has_water_(has_water) {}

f32 Terrain::get_terrain_height(f32 x, f32 z) const {
    return heightmap_.get_height(x, z);
}

f64 Terrain::water_ratio() const {
    if (!has_water_) return 0;
    if (water_ratio_revision_ == heightmap_.revision()) return water_ratio_;
    u64 water = 0, total = 0;
    for (u32 x = 8; x + 8 < map_width(); x += 8)
        for (u32 z = 8; z + 8 < map_height(); z += 8) {
            ++total;
            if (heightmap_.get_height_at_grid(x, z) < water_elevation_) ++water;
        }
    water_ratio_ = total ? static_cast<f64>(water) / static_cast<f64>(total) : 0.0;
    water_ratio_revision_ = heightmap_.revision();
    return water_ratio_;
}

f32 Terrain::get_surface_height(f32 x, f32 z) const {
    return std::max(heightmap_.get_height(x, z), water_elevation_);
}

bool Terrain::intersect_surface(const std::array<f32, 3>& from,
                                const std::array<f32, 3>& dir,
                                std::array<f32, 3>& hit) const {
    const f32 floor = has_water_ ? water_elevation_
                                 : std::max(heightmap_.height_range().first,
                                            water_elevation_);
    const auto at = [&](f32 t) {
        for (int i = 0; i < 3; ++i) hit[i] = from[i] + dir[i] * t;
    };
    if (const auto t = heightmap_.intersect(from, dir)) {
        at(*t);
        if (hit[1] >= floor) return true;
    }
    if (dir[1] >= 0.0f || from[1] < floor) return false;
    at((floor - from[1]) / dir[1]);
    hit[1] = floor;
    return true;
}

void Terrain::set_strata(std::vector<StratumInfo> strata,
                         std::vector<char> blend0, std::vector<char> blend1) {
    fixed_->strata = std::move(strata);
    fixed_->blend_dds_0 = std::move(blend0);
    fixed_->blend_dds_1 = std::move(blend1);
}

void Terrain::set_decals(std::vector<DecalInfo> decals) {
    fixed_->decals = std::move(decals);
}

void Terrain::set_normal_decals(std::vector<NormalDecalInfo> decals) {
    fixed_->normal_decals = std::move(decals);
}

void Terrain::set_terrain_types(std::vector<u8> codes) {
    fixed_->terrain_types = std::move(codes);
}

void Terrain::set_terrain_blocking(const std::array<bool, 256>& blocking) {
    fixed_->terrain_blocking = blocking;
    fixed_->any_terrain_blocking = false;
    for (bool b : fixed_->terrain_blocking) {
        if (b) { fixed_->any_terrain_blocking = true; break; }
    }
}

bool Terrain::terrain_blocks_at(i32 cx, i32 cz) const {
    // Outside the map it blocks (exe 0x0057ea21).
    if (cx < 0 || cz < 0) return true;
    const u32 w = heightmap_.map_width();
    const u32 h = heightmap_.map_height();
    if (static_cast<u32>(cx) >= w || static_cast<u32>(cz) >= h) return true;

    // A map without types blocks nowhere.
    if (fixed_->terrain_types.empty()) return false;
    const size_t idx = static_cast<size_t>(cz) * w + static_cast<size_t>(cx);
    if (idx >= fixed_->terrain_types.size()) return false;
    return fixed_->terrain_blocking[fixed_->terrain_types[idx]];
}

i32 Terrain::terrain_type_code_at(f32 x, f32 z) const {
    if (fixed_->terrain_types.empty()) return -1;

    // Towards 0 and then without a sign, as retail does, so a negative number is outside.
    const f64 tx = static_cast<f64>(x);
    const f64 tz = static_cast<f64>(z);
    if (!(tx >= 0.0) || !(tz >= 0.0)) return -1; // also rejects NaN
    const u64 cx = static_cast<u64>(tx);
    const u64 cz = static_cast<u64>(tz);

    const u64 w = heightmap_.map_width();
    const u64 h = heightmap_.map_height();
    if (cx >= w || cz >= h) return -1;

    const size_t idx = static_cast<size_t>(cz * w + cx);
    if (idx >= fixed_->terrain_types.size()) return -1;
    return static_cast<i32>(fixed_->terrain_types[idx]);
}

} // namespace osc::map
