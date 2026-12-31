#pragma once

#include "core/result.hpp"
#include "core/types.hpp"
#include "map/contour_map.hpp"
#include "map/lighting.hpp"
#include "map/sky.hpp"
#include "map/water_props.hpp"

#include <string>
#include <utility>
#include <vector>

namespace osc::map {

/// One texture of the ground.
struct ScmapStratum {
    std::string albedo_path;   // VFS path e.g. "/env/evergreen/terrain/..."
    f32 albedo_scale = 10.0f;  // world units per texture tile
    std::string normal_path;
    f32 normal_scale = 10.0f;
};

/// A tree, a rock, a deposit and so on.
struct ScmapProp {
    std::string blueprint_path; // e.g. "/env/evergreen/props/trees/pine06_prop.bp"
    f32 px, py, pz;            // world position
    f32 rot[9];                // 3x3 rotation matrix (row-major: rotX, rotY, rotZ)
    f32 sx, sy, sz;            // scale
};

/// A picture on the ground: roads, craters, dirt.
struct ScmapDecal {
    u32 decal_id = 0;
    u32 decal_type = 0;
    std::string texture1_path;
    std::string texture2_path;
    f32 scale_x = 1, scale_y = 1, scale_z = 1;
    f32 position_x = 0, position_y = 0, position_z = 0;
    f32 rotation_x = 0, rotation_y = 0, rotation_z = 0;
    f32 cut_off_lod = 1000.0f;
    f32 near_cut_off_lod = 0.0f;
    u32 remove_tick = ~u32{0};
};

/// For the map editor; the game draws without it.
struct ScmapDecalGroup {
    u32 group_id = 0;
    std::string name;
    std::vector<u32> decal_ids;
};

struct ScmapData {
    u32 map_width = 0;
    u32 map_height = 0;
    f32 height_scale = 0.0f;
    std::vector<u16> heightmap; // (map_width+1)*(map_height+1) samples
    bool has_water = false;
    f32 water_elevation = 0.0f;
    f32 water_deep_elevation = 0.0f;
    f32 water_abyss_elevation = 0.0f;
    i32 version_minor = 0;
    std::vector<ScmapProp> props;   // map props from .scmap binary
    std::vector<ScmapDecal> decals; // terrain decals from .scmap binary
    std::vector<ScmapDecalGroup> decal_groups; // editor/ownership metadata
    std::vector<ScmapStratum> strata;   // up to 10 strata (0-9)
    std::vector<char> blend_dds_0;      // strata 1-4 blend weights (raw DDS)
    std::vector<char> blend_dds_1;      // strata 5-8 blend weights (raw DDS)
    /// The type of each ogrid, [z * map_width + x]: a TypeCode of /lua/TerrainTypes.lua. Empty
    /// if the file was damaged.
    std::vector<u8> terrain_types;
    std::vector<char> preview_dds;      // lobby preview image (raw DDS, may be empty)
    ScmapLighting lighting;             // sun/ambient/fill/fog constants
    ScmapWaterProps water_props;        // water surface/ramp/wave settings
    ContourMap contour;                 // colours of the cartographic view
    Sky sky;                            // dome, planets, clouds
    // Three masks for the water, half as wide and high as the map: foam, flatness, depth. Empty
    // if the file was damaged.
    std::vector<u8> water_foam;
    std::vector<u8> water_flatness;
    std::vector<u8> water_depth_bias;
    /// By faction, such as "<default>" and "<aeon>".
    std::vector<std::pair<std::string, std::string>> env_cubemaps;
    std::string terrain_shader;     // terrain.fx technique, e.g. "TTerrainXP"
    /// What was left of the file after the props. 0 if everything was read rightly, -1 if the
    /// props were not reached.
    i64 trailing_bytes = -1;
};

/// Parse a .scmap file and extract heightmap, water data, and props.
Result<ScmapData> parse_scmap(const std::vector<u8>& file_data);

} // namespace osc::map
