#include "renderer/cartographic_map.hpp"

#include "map/terrain.hpp"

#include <algorithm>
#include <cmath>

namespace osc::renderer {

namespace {

/// One colour to the other, each byte cut off (exe 0x007d6a00).
u32 lerp_argb(u32 from, u32 to, f32 t) {
    u32 out = 0;
    for (int shift = 0; shift < 32; shift += 8) {
        const f32 a = static_cast<f32>((from >> shift) & 0xFF);
        const f32 b = static_cast<f32>((to >> shift) & 0xFF);
        out |= (static_cast<u32>(static_cast<i32>((b - a) * t + a)) & 0xFF)
               << shift;
    }
    return out;
}

} // namespace

CartographicMap build_cartographic_map(const map::Terrain& terrain) {
    const auto& heights = terrain.heightmap();
    const auto& contour = terrain.contour_map();
    CartographicMap out;
    out.map_width = static_cast<f32>(heights.map_width());
    out.map_height = static_cast<f32>(heights.map_height());
    out.width = std::max(heights.map_width() / 2, 2u);
    out.height = std::max(heights.map_height() / 2, 2u);

    const auto [lowest, highest] = heights.height_range();
    const f32 scale = highest > lowest ? 1.0f / (highest - lowest) : 1.0f;
    const bool water = terrain.has_water();
    out.plane_y = water ? terrain.water_elevation() : lowest;

    // Retail takes nine samples around each point with the weights 0 1 0, 1 3 1, 0 1 0, but
    // never moves on from the first: all nine are the one a step up and to the left (exe
    // 0x007d6b10).
    const f32 step_x = out.map_width / static_cast<f32>(out.width - 1);
    const f32 step_z = out.map_height / static_cast<f32>(out.height - 1);
    out.elevation.resize(size_t{out.width} * out.height);
    for (u32 z = 0; z < out.height; ++z) {
        const u32 gz = static_cast<u32>(std::clamp(
            static_cast<i32>(static_cast<f32>(z) * step_z) - 1, 0,
            static_cast<i32>(heights.grid_height()) - 1));
        for (u32 x = 0; x < out.width; ++x) {
            const u32 gx = static_cast<u32>(std::clamp(
                static_cast<i32>(static_cast<f32>(x) * step_x) - 1, 0,
                static_cast<i32>(heights.grid_width()) - 1));
            out.elevation[size_t{z} * out.width + x] =
                (heights.get_height_at_grid(gx, gz) - lowest) * scale;
        }
    }

    // The abyss is read from the same field as the deep (exe 0x007d7e29 and 0x007d7e54), so
    // everything below the deep gets the abyss's colour and no height the deep's own.
    const f32 surface = (out.plane_y - lowest) * scale;
    const f32 deep = water ? (terrain.deep_elevation() - lowest) * scale : 0.0f;
    const f32 abyss = deep;
    const auto& colors = contour.argb;
    const i32 lines = std::clamp(contour.lines, 1, 100);
    const f32 line_step = (1.0f - deep) / static_cast<f32>(lines);
    for (u32 i = 0; i < CartographicMap::STEPS; ++i) {
        const f32 h = static_cast<f32>(i) * 0.00392156886f;
        if (water && h <= abyss)
            out.color[i] = colors[map::ContourMap::Abyss];
        else if (water && h <= deep)
            out.color[i] = colors[map::ContourMap::Deep];
        else if (water && h <= surface)
            out.color[i] = colors[map::ContourMap::Shallows];
        else
            out.color[i] = lerp_argb(
                colors[map::ContourMap::LandLow],
                colors[map::ContourMap::LandHigh],
                surface < 1.0f ? (h - surface) / (1.0f - surface) : 1.0f);

        if (water && h <= deep) continue; // no lines down there
        f32 line = deep + line_step;
        for (i32 n = 1; n < lines && line < h; ++n) line += line_step;
        if (deep < 1.0f)
            out.contour[i] = static_cast<u8>(std::clamp(
                static_cast<i32>((line - deep) / (1.0f - deep) * 239.0f + 16.0f),
                16, 255));
    }
    return out;
}

std::vector<u8> CartographicMap::elevation_rgba() const {
    std::vector<u8> out(elevation.size() * 4, 0xFF);
    for (size_t i = 0; i < elevation.size(); ++i) {
        const u32 v = static_cast<u32>(
            std::clamp(elevation[i], 0.0f, 1.0f) * 65535.0f + 0.5f);
        out[i * 4] = static_cast<u8>(v >> 8);
        out[i * 4 + 1] = static_cast<u8>(v & 0xFF);
    }
    return out;
}

std::array<u8, CartographicMap::STEPS * 4> CartographicMap::lookup_rgba() const {
    std::array<u8, STEPS * 4> out{};
    for (size_t i = 0; i < STEPS; ++i) {
        out[i * 4] = static_cast<u8>(color[i] >> 16);
        out[i * 4 + 1] = static_cast<u8>(color[i] >> 8);
        out[i * 4 + 2] = static_cast<u8>(color[i]);
        out[i * 4 + 3] = contour[i];
    }
    return out;
}

} // namespace osc::renderer
