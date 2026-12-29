#pragma once

#include "core/engine_stats.hpp"

struct lua_State;

namespace osc::lua {

/// What __EngineStats has, in every state of the interface from now on. Without it the
/// tree is empty.
void set_engine_stats(std::vector<EngineStatGroup> groups);

/// Makes the global __EngineStats.
void register_engine_stats(lua_State* L);

} // namespace osc::lua
