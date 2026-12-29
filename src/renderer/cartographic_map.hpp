#pragma once

#include "core/types.hpp"

#include <array>
#include <vector>

namespace osc::map {
class Terrain;
}

namespace osc::renderer {

/// What cartographic.fx looks a map up in (exe 0x007d7c90, 0x007d8090). Retail makes it when a
/// view first needs it and not again when a building levels the ground.
struct CartographicMap {
    static constexpr u32 STEPS = 256;

    f32 map_width = 0, map_height = 0;
    /// The height of the one quad the map is drawn as: the water, or the lowest ground of a dry
    /// map.
    f32 plane_y = 0;

    /// Heights from the lowest (0) to the highest (1), a sample for every second ogrid.
    u32 width = 0, height = 0;
    std::vector<f32> elevation;

    /// The colour of each height, 0xAARRGGBB.
    std::array<u32, STEPS> color{};
    /// The height of the contour line above each height. The lines are where this changes from
    /// one pixel to the next.
    std::array<u8, STEPS> contour{};

    /// `elevation` in the red (high) and green (low) bytes of a texture, and `color` with
    /// `contour` as its alpha: what the shader samples.
    std::vector<u8> elevation_rgba() const;
    std::array<u8, STEPS * 4> lookup_rgba() const;
};

CartographicMap build_cartographic_map(const map::Terrain& terrain);

} // namespace osc::renderer
