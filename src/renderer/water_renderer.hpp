#pragma once

#include "renderer/vk_types.hpp"
#include "core/types.hpp"

#include <string>
#include <vector>

namespace osc::map {
class Heightmap;
class Terrain;
}

namespace osc::renderer {

/// The water of a map: its surface, the shore, and the tables for the shader (water2.fx).
class WaterRenderer {
public:
    /// A corner of the shore. The same as one of the water, so that both can use one program.
    /// Retail has only X and Z and sets the height in the shader.
    struct ShorelineVertex {
        f32 x, y, z;
        f32 depth;
    };

    struct ShorelineCensus {
        u32 cells = 0;
        u32 fully_submerged = 0;
        u32 mixed = 0;
        u32 fully_dry = 0;
        u32 ambiguous_diagonal = 0;
        u32 triangles = 0;
    };

    void build(const osc::map::Terrain& terrain,
               VkDevice device, VmaAllocator allocator,
               VkCommandPool cmd_pool, VkQueue queue);

    void destroy(VkDevice device, VmaAllocator allocator);

    VkBuffer vertex_buffer() const { return vertex_buf_.buffer; }
    VkBuffer index_buffer() const { return index_buf_.buffer; }
    u32 index_count() const { return index_count_; }
    VkBuffer shoreline_vertex_buffer() const {
        return shoreline_vertex_buf_.buffer;
    }
    u32 shoreline_vertex_count() const { return shoreline_vertex_count_; }
    bool has_water() const { return has_water_; }
    f32 water_elevation() const { return water_elevation_; }

    /// What the shader has to know of the map, 128 bytes, which every device allows. View, time
    /// and fog are in the scene's block.
    struct WaterPushConstants {
        f32 surface_color[4];       // xyz waterColor; w SunShininess
        f32 water_params[4];        // colorLerp.xy, refractionScale, unitReflection
        f32 reflection_map[4];      // skyReflection, map width, map height, reserved
        f32 sun_direction[4];       // xyz map SunDirection
        f32 sun_color[4];           // xyz = map SunColor * SunReflection
        f32 normal_repeat[4];       // normalRepeatRate
        f32 normal_movement_01[4];  // normal1Movement.xy, normal2Movement.xy
        f32 normal_movement_23[4];  // normal3Movement.xy, normal4Movement.xy
    };

    static constexpr u32 PUSH_CONSTANT_SIZE = sizeof(WaterPushConstants);
    static_assert(PUSH_CONSTANT_SIZE == 128,
                  "water push constants must match eight GLSL vec4s");

    /// The map's water.
    const f32* surface_color() const { return surface_color_; }
    f32 fresnel_bias() const { return fresnel_bias_; }
    f32 fresnel_power() const { return fresnel_power_; }
    f32 color_lerp_min() const { return color_lerp_min_; }
    f32 color_lerp_max() const { return color_lerp_max_; }
    f32 refraction_scale() const { return refraction_scale_; }
    f32 unit_reflection() const { return unit_reflection_; }
    f32 sky_reflection() const { return sky_reflection_; }
    const f32* sun_color() const { return sun_color_; }
    const f32* sun_direction() const { return sun_direction_; }
    f32 sun_shininess() const { return sun_shininess_; }
    f32 sun_reflection() const { return sun_reflection_; }
    f32 map_width() const { return map_width_; }
    f32 map_height() const { return map_height_; }
    const f32* normal_repeat() const { return normal_repeat_; }
    const f32* normal_movement(u32 i) const { return normal_movement_[i]; }
    const std::string& cubemap_path() const { return cubemap_path_; }
    VkImageView utility_view() const { return utility_image_.view; }
    VkImageView fresnel_view() const { return fresnel_image_.view; }

    /// The table for the light, 128x128: how much is mirrored, and the sun's glint. Public for
    /// the tests.
    static std::vector<f32> build_fresnel_lut(f32 bias, f32 power,
                                               f32 sun_shininess,
                                               f32 sun_reflection);
    /// The time for the waves: tick and part of a tick. So they follow the speed of the game
    /// and stop when it is paused.
    static f32 animation_time(u32 sim_tick, f32 blend_fraction);
    /// The table for the water, RGBA8: flatness, depth, land, foam. The second and the third
    /// come from the heights.
    static std::vector<u8> build_utility_texture(
        const std::vector<u8>& foam, const std::vector<u8>& flatness,
        const osc::map::Heightmap& heightmap, f32 surface_elevation,
        f32 abyss_elevation);
    /// The triangles along the shore: for each cell of 2x2 heights the part under water. Its
    /// corners go 0.1 outwards, and the points on the shore are exact.
    static std::vector<ShorelineVertex> build_shoreline_geometry(
        const osc::map::Heightmap& heightmap, f32 surface_elevation,
        ShorelineCensus* census = nullptr);
    /// The four textures of the waves (water2.fx NormalMap0-3), empty if the map names none.
    const std::string* wave_texture_paths() const { return wave_texture_paths_; }

private:
    /// A place, and how deep the water is there
    struct WaterVertex {
        f32 x, y, z;
        f32 depth;  // 0 at the shore
    };

    static constexpr u32 GRID_STEP = 8; // tessellation step in world units

    AllocatedBuffer vertex_buf_{};
    AllocatedBuffer index_buf_{};
    AllocatedBuffer shoreline_vertex_buf_{};
    u32 index_count_ = 0;
    u32 shoreline_vertex_count_ = 0;
    f32 water_elevation_ = 0;
    bool has_water_ = false;
    f32 surface_color_[3] = {0.0f, 0.7f, 1.5f};
    f32 fresnel_bias_ = 0.1f;
    f32 fresnel_power_ = 1.5f;
    f32 color_lerp_min_ = 0.0f;
    f32 color_lerp_max_ = 0.3f;
    f32 refraction_scale_ = 0.015f;
    f32 unit_reflection_ = 0.5f;
    f32 sky_reflection_ = 1.5f;
    // The sun on the water (SunColor, SunShininess), if the map says nothing.
    f32 sun_color_[3] = {1.0f, 0.95f, 0.85f};
    f32 sun_direction_[3] = {0.1f, -0.967f, 0.253f};
    f32 sun_shininess_ = 50.0f;
    f32 sun_reflection_ = 5.0f;
    f32 map_width_ = 1.0f;
    f32 map_height_ = 1.0f;
    f32 normal_repeat_[4] = {0.0009f, 0.009f, 0.05f, 0.5f};
    f32 normal_movement_[4][2] = {
        {0.5f, -0.95f}, {0.05f, -0.095f},
        {0.01f, 0.03f}, {0.0005f, 0.0009f}
    };
    std::string cubemap_path_;
    std::string wave_texture_paths_[4];
    AllocatedImage utility_image_{};
    AllocatedImage fresnel_image_{};
};

} // namespace osc::renderer
