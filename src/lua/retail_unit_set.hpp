#pragma once

#include <algorithm>
#include <cmath>

extern "C" {
#include <lua.h>
}

namespace osc::lua {

// How many units retail's Issue* functions see in a table (exe 0x006f58c0, 0x009736a0): the
// number .n if there is one, else the largest number that is a key. Only for these functions;
// table.getn is another matter.
inline int retail_unit_set_extent(lua_State* L, int index) {
    if (!lua_istable(L, index)) return 0;
    if (index < 0 && index > LUA_REGISTRYINDEX)
        index = lua_gettop(L) + index + 1;
    lua_pushliteral(L, "n");
    lua_rawget(L, index);
    const bool explicit_n = lua_type(L, -1) == LUA_TNUMBER;
    double count = explicit_n ? lua_tonumber(L, -1) : 0.0;
    lua_pop(L, 1);
    if (!explicit_n) {
        lua_pushnil(L);
        while (lua_next(L, index)) {
            if (lua_type(L, -2) == LUA_TNUMBER)
                count = std::max(count, static_cast<double>(lua_tonumber(L, -2)));
            lua_pop(L, 1);
        }
    }
    // Ours: nothing for a count that is no number or too large.
    if (!std::isfinite(count) || count < -2147483648.0 || count >= 2147483648.0)
        return 0;
    return static_cast<int>(count);
}

} // namespace osc::lua
