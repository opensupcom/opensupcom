/// The circles of ranges, the border around the map and the icons' colours by friend and foe, as
/// the scripts set them up. Kept in the registry of the interface's state:
///   __osc_overlay_filters[overlay] = {categories, normal = {a,r,g,b}, select, rollover, inner = {2}, outer = {2}}
///   __osc_active_overlays = {"AllMilitary", ...}
///   __osc_map_border = {"/meshes/...", ...}
///   __osc_team_colors = true, __osc_army_team_colors = "aarrggbb,aarrggbb,..."
/// RangeOverlays, WorldBorder and StrategicIconRenderer draw by them.
#include "lua/bindings/moho_internal.hpp"

#include "core/color.hpp"
#include "core/game_profile.hpp"
#include "lua/lua_state.hpp"

#include <cstdlib>
#include <cstring>

namespace osc::lua {

namespace {

void registry_table(lua_State* L, const char* key) {
    lua_pushstring(L, key);
    lua_rawget(L, LUA_REGISTRYINDEX);
    if (!lua_istable(L, -1)) {
        lua_pop(L, 1);
        lua_newtable(L);
        lua_pushstring(L, key);
        lua_pushvalue(L, -2);
        lua_rawset(L, LUA_REGISTRYINDEX);
    }
}

/// "AARRGGBB" as four numbers from 0 to 1. Noughts for a malformed one, and no error.
void push_color(lua_State* L, int idx) {
    lua_newtable(L);
    const int t = lua_gettop(L);
    const char* text = lua_isstring(L, idx) ? lua_tostring(L, idx) : "";
    const auto [r, g, b, a] =
        core::color_components(core::decode_color(text).value_or(0));
    const f32 rgba[4] = {a, r, g, b};
    const char* keys[4] = {"a", "r", "g", "b"};
    for (int i = 0; i < 4; ++i) {
        lua_pushstring(L, keys[i]);
        lua_pushnumber(L, rgba[i]);
        lua_rawset(L, t);
    }
}

void push_pair(lua_State* L, f32 v0, f32 v1) {
    lua_newtable(L);
    const int t = lua_gettop(L);
    lua_pushnumber(L, v0);
    lua_rawseti(L, t, 1);
    lua_pushnumber(L, v1);
    lua_rawseti(L, t, 2);
}

} // namespace

// SetOverlayFilter(overlay, categories, normalColor, selectColor, rolloverColor, inner1,
// inner2, outer1, outer2). The numbers are the thicknesses of the lines, near and far.
int l_ui_SetOverlayFilter(lua_State* L) {
    const char* overlay = luaL_checkstring(L, 1);
    registry_table(L, "__osc_overlay_filters");

    lua_pushstring(L, overlay);
    lua_newtable(L);
    const int t = lua_gettop(L);

    // Kept as it is; whoever draws evaluates it.
    lua_pushstring(L, "categories");
    lua_pushvalue(L, 2);
    lua_rawset(L, t);

    lua_pushstring(L, "normal");
    push_color(L, 3);
    lua_rawset(L, t);
    lua_pushstring(L, "select");
    push_color(L, 4);
    lua_rawset(L, t);
    lua_pushstring(L, "rollover");
    push_color(L, 5);
    lua_rawset(L, t);

    lua_pushstring(L, "inner");
    push_pair(L, static_cast<f32>(lua_tonumber(L, 6)),
              static_cast<f32>(lua_tonumber(L, 7)));
    lua_rawset(L, t);
    lua_pushstring(L, "outer");
    push_pair(L, static_cast<f32>(lua_tonumber(L, 8)),
              static_cast<f32>(lua_tonumber(L, 9)));
    lua_rawset(L, t);

    lua_rawset(L, -3); // filters[overlay] = config
    lua_pop(L, 1);     // filters table
    return 0;
}

// SetOverlayFilters(list): the names of those that are shown; empty for none.
int l_ui_SetOverlayFilters(lua_State* L) {
    luaL_checktype(L, 1, LUA_TTABLE);
    registry_table(L, "__osc_active_overlays");

    lua_newtable(L);          // fresh copy on top
    const int copy = lua_gettop(L);
    const int n = luaL_getn(L, 1);
    int out = 1;
    for (int i = 1; i <= n; ++i) {
        lua_rawgeti(L, 1, i);
        if (lua_isstring(L, -1)) {
            lua_rawseti(L, copy, out++);
        } else {
            lua_pop(L, 1);
        }
    }
    lua_pushvalue(L, LUA_REGISTRYINDEX);       // [holder, copy, registry]
    lua_pushstring(L, "__osc_active_overlays");// [holder, copy, registry, key]
    lua_pushvalue(L, copy);                    // [.., registry, key, copy]
    lua_rawset(L, -3);                         // registry[key] = copy
    lua_pop(L, 2);                             // holder + copy
    return 0;
}

// MapBorderAdd(blueprint): one more mesh around the map.
int l_ui_MapBorderAdd(lua_State* L) {
    const char* id = luaL_checkstring(L, 1);
    registry_table(L, "__osc_map_border");
    const int t = lua_gettop(L);
    const int n = luaL_getn(L, t);
    lua_pushstring(L, id);
    lua_rawseti(L, t, n + 1);
    lua_pop(L, 1);
    return 0;
}

// MapBorderClear(): none of them.
int l_ui_MapBorderClear(lua_State* L) {
    registry_table(L, "__osc_map_border");      // [border]
    lua_pushvalue(L, LUA_REGISTRYINDEX);        // [border, registry]
    lua_pushstring(L, "__osc_map_border");      // [border, registry, key]
    lua_pushnil(L);                             // [border, registry, key, nil]
    lua_rawset(L, -3);                          // registry[key] = nil
    lua_pop(L, 2);                              // border + registry
    return 0;
}

/// TeamColorMode(on): the icons in the colours of friend and foe (exe 0x0084d960). FAF's first
/// passes a text with a colour for each army, which alone switches nothing on (0x00847e51).
/// Nothing without a match, whose switch it is.
int l_ui_TeamColorMode(lua_State* L) {
    if (lua_gettop(L) != 1) return luaL_error(L, "TeamColorMode expects one argument");
    if (!get_sim(L)) return 0;
    const bool colors = faf_team_color_for_each_army() && lua_type(L, 1) == LUA_TSTRING;
    lua_pushstring(L, colors ? "__osc_army_team_colors" : "__osc_team_colors");
    if (colors) lua_pushvalue(L, 1);
    else lua_pushboolean(L, lua_toboolean(L, 1));
    lua_rawset(L, LUA_REGISTRYINDEX);
    return 0;
}

} // namespace osc::lua
