#include "lua/string_bindings.hpp"

#include "core/color.hpp"
#include "core/utf8.hpp"

extern "C" {
#include <lua.h>
#include <lauxlib.h>
}

namespace osc::lua {

/// STR_Utf8Len(string) -> number of characters
int l_STR_Utf8Len(lua_State* L) {
    lua_pushnumber(L, utf8::length(luaL_checkstring(L, 1)));
    return 1;
}

/// STR_Utf8SubString(string, start, count) -> `count` characters from the
/// `start`th, which is 1 for the first; fewer where the string ends. A start
/// past the end is an error, the place just after the last character is not
/// (EXE 0x4da390, 0x96ec70).
int l_STR_Utf8SubString(lua_State* L) {
    const char* str = luaL_checkstring(L, 1);
    const int start = static_cast<int>(luaL_checknumber(L, 2));
    const int count = static_cast<int>(luaL_checknumber(L, 3));
    if (start < 1 || start > utf8::length(str) + 1)
        return luaL_error(L, "STR_Utf8SubString: invalid string position %d", start);
    lua_pushstring(L, utf8::substr(str, start - 1, count).c_str());
    return 1;
}

u32 check_color(lua_State* L, int idx) {
    if (lua_type(L, idx) != LUA_TSTRING)
        luaL_error(L, "a color must be a string");
    const char* text = lua_tostring(L, idx);
    const auto color = core::decode_color(text);
    if (!color) luaL_error(L, "Unknown color: %s", text);
    return *color;
}

std::array<f32, 4> check_color_components(lua_State* L, int idx) {
    return core::color_components(check_color(L, idx));
}

} // namespace osc::lua
