#include "renderer/world_border.hpp"

extern "C" {
#include <lua.h>
#include <lauxlib.h>
}

namespace osc::renderer {

WorldBorderPlacement world_border_placement(f32 min_x, f32 min_y, f32 min_z,
                                             f32 max_x, f32 max_y, f32 max_z,
                                             f32 mesh_uniform_scale) {
    WorldBorderPlacement out;
    out.x = (min_x + max_x) * 0.5f;
    out.y = (min_y + max_y) * 0.5f;
    out.z = (min_z + max_z) * 0.5f;
    out.scale = (max_x - min_x) * mesh_uniform_scale;
    return out;
}

std::vector<std::string> world_border_paths(lua_State* ui_L) {
    std::vector<std::string> paths;
    if (!ui_L) return paths;

    const int top = lua_gettop(ui_L);
    lua_pushstring(ui_L, "__osc_map_border");
    lua_rawget(ui_L, LUA_REGISTRYINDEX);
    if (lua_istable(ui_L, -1)) {
        const int count = luaL_getn(ui_L, -1);
        paths.reserve(static_cast<size_t>(count));
        for (int i = 1; i <= count; ++i) {
            lua_rawgeti(ui_L, -1, i);
            if (lua_isstring(ui_L, -1))
                paths.emplace_back(lua_tostring(ui_L, -1));
            lua_pop(ui_L, 1);
        }
    }
    lua_settop(ui_L, top);
    return paths;
}

} // namespace osc::renderer
