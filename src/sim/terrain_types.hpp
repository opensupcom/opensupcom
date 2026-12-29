#pragma once

#include "core/types.hpp"

struct lua_State;

namespace osc::sim {

/// The registry key of the 256 tables of /lua/TerrainTypes.lua, by TypeCode.
inline constexpr char kTerrainTypesKey[] = "osc.terrain_types";

/// nil for a code without a table.
void push_terrain_type(lua_State* L, i32 code);

} // namespace osc::sim
