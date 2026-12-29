#pragma once

#include "core/types.hpp"

#include <string>

namespace osc::map {

/// How the water looks, from the .scmap file: 20 floats, two pictures, four numbers for the
/// waves and four pictures of waves.
struct ScmapWaterProps {
    f32 surface_color[3] = {0.0f, 0.7f, 1.5f};
    f32 color_lerp_min = 0.0f;
    f32 color_lerp_max = 0.3f;
    f32 refraction = 0.0f;
    f32 fresnel_bias = 0.1f;
    f32 fresnel_power = 1.5f;
    f32 reflection_unit = 0.5f;
    f32 reflection_sky = 1.0f;
    f32 sun_shininess = 0.0f;
    f32 sun_strength = 0.0f;
    f32 sun_direction[3] = {0.1f, -0.967f, 0.253f};
    f32 sun_color[3] = {1.0f, 1.0f, 1.0f};
    f32 reflection_sun = 0.0f;
    f32 sun_glow = 0.0f;

    std::string cubemap_path;
    std::string ramp_path;          // 256x4 water ramp (terrain shoreline blend)

    // The water's heights, for the colors by depth.
    f32 surface_elevation = 0.0f;
    f32 deep_elevation = 0.0f;
    f32 abyss_elevation = 0.0f;

    f32 wave_frequencies[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    struct WaveTexture {
        f32 scale_x = 0.0f;
        f32 scale_y = 0.0f;
        std::string path;
    } wave_textures[4];

    bool present = false;  // false when the map has no water / block unread
};

} // namespace osc::map
