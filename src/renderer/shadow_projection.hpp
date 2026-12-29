#pragma once

#include "core/types.hpp"

#include <array>
#include <vulkan/vulkan_core.h>

namespace osc::renderer {

// The shadow's projection does not turn Y round as the scene's does, so its triangles go the
// other way. For all three pipelines that draw shadows.
inline constexpr VkFrontFace SHADOW_FRONT_FACE = VK_FRONT_FACE_CLOCKWISE;

// The view of the light. Without Vulkan, so that it can be tested.
struct ShadowProjection {
    std::array<f32, 16> matrix;
    std::array<f32, 3> eye, up, light_lo, light_hi;
};

// As it is in the map. The one of length one is only for a map without a light.
std::array<f32, 3> shadow_light_direction(
    const std::array<f32, 3>& map_sun, bool map_lighting_present,
    const std::array<f32, 3>& fallback);

ShadowProjection fit_shadow_projection(
    const std::array<f32, 3>& world_lo,
    const std::array<f32, 3>& world_hi,
    const std::array<f32, 3>& sun_direction,
    const std::array<f32, 3>& camera_direction);

} // namespace osc::renderer
