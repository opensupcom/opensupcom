#pragma once

#include "core/types.hpp"

struct lua_State;

namespace osc::lua {

/// {x, y, z, w} with a metatable for `*`: FAF multiplies orientations with it. The left one is
/// applied last.
void push_quaternion(lua_State* L, f32 x, f32 y, f32 z, f32 w);

/// In the registry under `osc_quaternion_mt`. push_quaternion calls it; safe to call again.
void install_quaternion_metatable(lua_State* L);

}  // namespace osc::lua
