#pragma once

#include "core/types.hpp"

#include <string>
#include <vector>

struct lua_State;

namespace osc::renderer {

struct WorldBorderPlacement {
    f32 x = 0.0f;
    f32 y = 0.0f;
    f32 z = 0.0f;
    f32 scale = 1.0f;
};

/// The frame around the map: in the middle of it, as large as its width times the mesh's own
/// UniformScale (exe 0x007df7b0).
WorldBorderPlacement world_border_placement(f32 min_x, f32 min_y, f32 min_z,
                                             f32 max_x, f32 max_y, f32 max_z,
                                             f32 mesh_uniform_scale);

/// The meshes that uiutil.lua has chosen by MapBorderAdd.
std::vector<std::string> world_border_paths(lua_State* ui_L);

} // namespace osc::renderer
