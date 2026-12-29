#pragma once

#include "core/types.hpp"

#include <vector>

namespace osc::renderer {

/// A picture of a map from its heights, (map_width+1) * (map_height+1) of them. RGBA,
/// output_size * output_size pixels.
std::vector<u8> generate_terrain_preview(
    const u16* heightmap, u32 map_width, u32 map_height,
    f32 height_scale, f32 water_elevation, bool has_water,
    u32 output_size = 512);

} // namespace osc::renderer
