#pragma once
/// String functions both Lua states have, and how a binding reads a colour.

#include "core/types.hpp"

#include <array>

struct lua_State;

namespace osc::lua {

/// STR_Utf8Len and STR_Utf8SubString, the same in the sim and the UI.
int l_STR_Utf8Len(lua_State* L);
int l_STR_Utf8SubString(lua_State* L);

/// The colour string at `idx`; raises retail's errors for anything else
/// (EXE 0x4b9840).
u32 check_color(lua_State* L, int idx);
/// The same as {r, g, b, a} in 0..1.
std::array<f32, 4> check_color_components(lua_State* L, int idx);

} // namespace osc::lua
