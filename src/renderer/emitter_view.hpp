#pragma once

#include "core/types.hpp"
#include "renderer/frustum.hpp"

#include <array>

namespace osc::renderer {

/// The camera as the effects manager asks about it (exe 0x00662ef0): is an effect in the
/// frustum, and is the view narrow enough at that depth for its LODCutoff?
struct EmitterView {
    Frustum frustum;
    /// Camera::lod_plane(): dot with (x, y, z, 1) gives the LOD metric.
    std::array<f32, 4> lod_plane{};
};

} // namespace osc::renderer
