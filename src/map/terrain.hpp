#pragma once

#include "map/contour_map.hpp"
#include "map/heightmap.hpp"
#include "map/lighting.hpp"
#include "map/scmap_parser.hpp"
#include "map/sky.hpp"
#include "map/water_props.hpp"

#include <array>
#include <string>
#include <utility>
#include <vector>

namespace osc::map {

struct StratumInfo {
    std::string albedo_path;
    f32 albedo_scale = 10.0f;
    std::string normal_path;
    /// How often the normal map is repeated, which is not always as often as the texture.
    f32 normal_scale = 10.0f;
};

/// For drawing only.
struct DecalInfo {
    u32 decal_id = 0;
    u32 decal_type = 0;
    std::string texture_path;
    /// The second picture of a decal. With type 1 its alpha says how much the ground shines
    /// there.
    std::string texture2_path;
    f32 position_x = 0, position_y = 0, position_z = 0;
    f32 scale_x = 0, scale_y = 0, scale_z = 0;
    f32 rotation_x = 0, rotation_y = 0, rotation_z = 0;
    f32 cut_off_lod = 1000.0f;
    f32 near_cut_off_lod = 0.0f;
    u32 remove_tick = ~u32{0};
};

struct NormalDecalInfo {
    u32 decal_id = 0;
    u32 decal_type = 2;
    std::string texture_path;
    std::string texture2_path;
    f32 position_x = 0, position_y = 0, position_z = 0; // World-space centre
    f32 scale_x = 0, scale_z = 0;        // World-space footprint
    f32 rotation_y = 0;              // Y-axis rotation in radians
    f32 cut_off_lod = 1000.0f;
    f32 near_cut_off_lod = 0.0f;
    u32 remove_tick = ~u32{0};
};

/// The decals of a map in two lists: those of type 2 bend the light and are drawn apart, all
/// others are drawn by their type. Without a first picture there is none.
void split_scmap_decals(const std::vector<ScmapDecal>& decals,
                        std::vector<DecalInfo>& albedo_decals,
                        std::vector<NormalDecalInfo>& normal_decals);

/// The ground and the water.
class Terrain {
public:
    Terrain(Heightmap heightmap, f32 water_elevation, bool has_water = false);

    /// Also below water.
    f32 get_terrain_height(f32 x, f32 z) const;

    /// The ground or the water, whichever is higher.
    f32 get_surface_height(f32 x, f32 z) const;

    /// What a ray from above lands on, ground or water, whichever it meets first; beyond the
    /// map's edge the water goes on, or on a dry map a plain at the height of its lowest point.
    /// False when it goes over all of that (exe 0x0057e690).
    bool intersect_surface(const std::array<f32, 3>& from,
                           const std::array<f32, 3>& dir,
                           std::array<f32, 3>& hit) const;

    /// The part of the map that is under water, 0 to 1. Retail (exe 0x006342b0) looks at the
    /// height every eight ogrids, without the outer ring, and counts what is below the water. A
    /// look at every ogrid would be another number. Worked out again only when the ground has
    /// changed.
    f64 water_ratio() const;

    f32 water_elevation() const { return water_elevation_; }
    bool has_water() const { return has_water_; }

    const Heightmap& heightmap() const { return heightmap_; }
    u32 map_width() const { return heightmap_.map_width(); }
    u32 map_height() const { return heightmap_.map_height(); }

    /// See Heightmap::flatten_rect.
    bool flatten_rect(i32 x0, i32 z0, i32 x1, i32 z1, f32 elevation) {
        return heightmap_.flatten_rect(x0, z0, x1, z1, elevation);
    }

    void set_strata(std::vector<StratumInfo> strata,
                    std::vector<char> blend0, std::vector<char> blend1);

    const std::vector<StratumInfo>& strata() const { return strata_; }
    const std::vector<char>& blend_dds_0() const { return blend_dds_0_; }
    const std::vector<char>& blend_dds_1() const { return blend_dds_1_; }

    void set_decals(std::vector<DecalInfo> decals);
    const std::vector<DecalInfo>& decals() const { return decals_; }

    void set_normal_decals(std::vector<NormalDecalInfo> decals);
    const std::vector<NormalDecalInfo>& normal_decals() const { return normal_decals_; }

    /// The type of each ogrid, [z * map_width + x]. Empty if the map has none.
    void set_terrain_types(std::vector<u8> codes);
    const std::vector<u8>& terrain_types() const { return terrain_types_; }

    /// Which types of ground block (STIMap+0x1434, filled at exe 0x0057ed5d).
    void set_terrain_blocking(const std::array<bool, 256>& blocking);
    const std::array<bool, 256>& terrain_blocking() const {
        return terrain_blocking_;
    }
    bool has_terrain_blocking() const { return any_terrain_blocking_; }

    /// Does the ground block there? Outside the map it does (exe 0x0057e9f0). Asked before the
    /// slope and the depth of the water (0x0056b8c0).
    bool terrain_blocks_at(i32 cx, i32 cz) const;

    /// The type of ground, or -1 outside the map or when it has none (exe 0x007603a0). Rounded
    /// towards 0. The caller takes 1 for it, the 'Default' type, which is why scripts ask for
    /// (-1, -1).
    i32 terrain_type_code_at(f32 x, f32 z) const;

    /// Sun, ambient light and fog.
    void set_lighting(const ScmapLighting& lighting) { lighting_ = lighting; }
    const ScmapLighting& lighting() const { return lighting_; }

    /// The cartographic view's lines and colours, and where the deep begins.
    void set_contour_map(const ContourMap& contour, f32 deep_elevation) {
        contour_ = contour;
        deep_elevation_ = deep_elevation;
    }
    const ContourMap& contour_map() const { return contour_; }
    f32 deep_elevation() const { return deep_elevation_; }

    /// What is over the map and around it.
    void set_sky(Sky sky) { sky_ = std::move(sky); }
    const Sky& sky() const { return sky_; }

    /// Color and waves of the water.
    void set_water_props(const ScmapWaterProps& props) { water_props_ = props; }
    const ScmapWaterProps& water_props() const { return water_props_; }

    void set_water_masks(std::vector<u8> foam, std::vector<u8> flatness,
                         std::vector<u8> depth_bias) {
        water_foam_ = std::move(foam);
        water_flatness_ = std::move(flatness);
        water_depth_bias_ = std::move(depth_bias);
    }
    const std::vector<u8>& water_foam() const { return water_foam_; }
    const std::vector<u8>& water_flatness() const { return water_flatness_; }
    const std::vector<u8>& water_depth_bias() const { return water_depth_bias_; }

    /// By faction.
    void set_env_cubemaps(std::vector<std::pair<std::string, std::string>> c) {
        env_cubemaps_ = std::move(c);
    }
    const std::vector<std::pair<std::string, std::string>>& env_cubemaps() const {
        return env_cubemaps_;
    }
    /// Default environment cubemap path ("" when none).
    std::string default_env_cubemap() const {
        for (auto& [name, path] : env_cubemaps_) {
            if (name == "<default>") return path;
        }
        return env_cubemaps_.empty() ? std::string() : env_cubemaps_.front().second;
    }

    /// The terrain.fx technique the map names.
    void set_terrain_shader(std::string name) {
        terrain_shader_ = std::move(name);
    }
    const std::string& terrain_shader() const { return terrain_shader_; }

    /// The map's own props. They become entities when the scripts are there, which work out
    /// what each is worth (SimLoader::boot_sim).
    void set_map_props(std::vector<ScmapProp> props) {
        map_props_ = std::move(props);
    }
    const std::vector<ScmapProp>& map_props() const { return map_props_; }

private:
    Heightmap heightmap_;
    f32 water_elevation_;
    bool has_water_;
    mutable f64 water_ratio_ = 0;
    mutable u64 water_ratio_revision_ = ~u64{0};
    std::vector<StratumInfo> strata_;
    std::vector<char> blend_dds_0_;
    std::vector<char> blend_dds_1_;
    std::vector<DecalInfo> decals_;
    std::vector<NormalDecalInfo> normal_decals_;
    std::vector<u8> terrain_types_;
    std::array<bool, 256> terrain_blocking_{}; // retail STIMap+0x1434
    bool any_terrain_blocking_ = false;
    ScmapLighting lighting_;
    ContourMap contour_;
    f32 deep_elevation_ = 0.0f;
    ScmapWaterProps water_props_;
    Sky sky_;
    std::vector<u8> water_foam_;
    std::vector<u8> water_flatness_;
    std::vector<u8> water_depth_bias_;
    std::vector<std::pair<std::string, std::string>> env_cubemaps_;
    std::string terrain_shader_;
    std::vector<ScmapProp> map_props_;
};

} // namespace osc::map
