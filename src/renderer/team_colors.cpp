#include "renderer/team_colors.hpp"

#include "core/color.hpp"

#include <string_view>

extern "C" {
#include <lua.h>
}

namespace osc::renderer {

TeamColors TeamColors::current(lua_State* L) {
    TeamColors out;
    if (!L) return out;
    const int top = lua_gettop(L);
    lua_pushstring(L, "__osc_team_colors");
    lua_rawget(L, LUA_REGISTRYINDEX);
    out.on = lua_toboolean(L, -1) != 0;
    lua_pushstring(L, "__osc_army_team_colors");
    lua_rawget(L, LUA_REGISTRYINDEX);
    if (out.on && lua_type(L, -1) == LUA_TSTRING) {
        for (std::string_view rest = lua_tostring(L, -1); !rest.empty();) {
            const size_t end = rest.find(',');
            const auto c = core::color_components(core::decode_color(rest.substr(0, end)).value_or(0));
            out.by_army.push_back({c[0], c[1], c[2]});
            rest = end == std::string_view::npos ? std::string_view{} : rest.substr(end + 1);
        }
    }
    lua_settop(L, top);
    return out;
}

} // namespace osc::renderer
