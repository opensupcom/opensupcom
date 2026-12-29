#pragma once

#include "core/types.hpp"

namespace osc::map {

/// The light of a map: 23 floats of the .scmap file, in the order they are there.
struct ScmapLighting {
    f32 lighting_multiplier = 1.0f;
    f32 sun_direction[3] = {0.0f, 1.0f, 0.0f};  // unit vector, toward sun
    f32 sun_ambience[3] = {0.0f, 0.0f, 0.0f};
    f32 sun_color[3] = {1.0f, 1.0f, 1.0f};
    f32 shadow_fill_color[3] = {0.0f, 0.0f, 0.0f};
    f32 specular_color[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    f32 bloom = 0.08f; // GlowCopyAdd: how much every surface glows
    f32 fog_color[3] = {0.55f, 0.62f, 0.72f};
    f32 fog_start = 0.0f;
    f32 fog_end = 0.0f;
    bool present = false;  // false when the block could not be read
};

} // namespace osc::map
