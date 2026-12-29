#pragma once

#include <nlohmann/json.hpp>

struct lua_State;

namespace osc::lua {

/// How deep tables may be nested.
inline constexpr int kLuaJsonMaxDepth = 32;

/// Whole numbers stay whole. A table with the keys 1 to n becomes a list, any other an object
/// with its keys as text. Functions and the like are left out of objects and are null in lists;
/// so is what is nested too deep or in itself.
nlohmann::json lua_value_to_json(lua_State* L, int idx);

/// The way back. Keys that look like whole numbers become numbers; lists count from 1.
void push_json_value(lua_State* L, const nlohmann::json& value);

} // namespace osc::lua
