#include "ui/selection_events.hpp"

#include "core/game_state.hpp"
#include "lua/lua_handles.hpp"
#include "lua/moho_bindings.hpp" // push_selected_units_for_ui

#include <spdlog/spdlog.h>

#include <utility>

extern "C" {
#include <lauxlib.h>
#include <lua.h>
}

namespace osc::ui {
namespace {

const char* error_text(lua_State* L) {
    const char* text = lua_tostring(L, -1);
    return text ? text : "(unknown)";
}

/// The tables of the units announced last, by entity id: a unit that has died since has none
/// any more, and the scripts are told of it.
constexpr const char* kAnnounced = "__osc_announced_units";

/// Push a list of the tables `units` (a stack index) has for `ids`.
template <typename Ids, typename Wanted>
void push_list(lua_State* L, int units, const Ids& ids, Wanted&& wanted) {
    lua_newtable(L);
    int n = 0;
    for (const u32 id : ids) {
        if (!wanted(id)) continue;
        lua_rawgeti(L, units, static_cast<int>(id));
        if (lua_istable(L, -1)) lua_rawseti(L, -2, ++n);
        else lua_pop(L, 1);
    }
}

} // namespace

void announce_selection(lua_State* L, const std::set<u32>& selected,
                        bool refresh, std::set<u32>& announced) {
    if (selected == announced && !refresh) return;
    const std::set<u32> before = std::exchange(announced, selected);

    // A function of the module. Without it the panels stay empty, so the log says so.
    if (!core::push_gamemain_or_global(L, "OnSelectionChanged")) {
        static bool warned = false;
        if (!warned)
            spdlog::warn("HUD selection dispatch INERT: OnSelectionChanged "
                         "resolves on neither __modules['{}'] nor _G. The "
                         "build, enhancement and order panels will stay empty.",
                         core::kGameMainModule);
        warned = true;
        return;
    }
    // What was selected, what is, and the difference both ways (Moho 0x10458840). If nothing
    // changed the first two are equal, which is how gamemain.lua knows that it was only a
    // refresh.
    const int function = lua_gettop(L);
    lua_pushstring(L, kAnnounced);
    lua_rawget(L, LUA_REGISTRYINDEX);
    if (!lua_istable(L, -1)) {
        lua_pop(L, 1);
        lua_newtable(L);
    }
    const int old_units = function + 1, new_units = function + 2;
    lua_newtable(L);
    lua::push_selected_units_for_ui(L);
    const int list = lua_gettop(L);
    for (int i = 1, n = luaL_getn(L, list); i <= n; ++i) {
        lua_rawgeti(L, list, i);
        lua_rawseti(L, new_units, static_cast<int>(lua::handle_entity_id(L, -1)));
    }
    lua_pushstring(L, kAnnounced);
    lua_pushvalue(L, new_units);
    lua_rawset(L, LUA_REGISTRYINDEX);

    const auto any = [](u32) { return true; };
    const auto not_in = [](const std::set<u32>& ids) {
        return [&ids](u32 id) { return ids.count(id) == 0; };
    };
    lua_pushvalue(L, function);
    push_list(L, old_units, before, any);
    lua_pushvalue(L, list);
    push_list(L, new_units, selected, not_in(before));
    push_list(L, old_units, before, not_in(selected));
    const bool failed = lua_pcall(L, 4, 0, 0) != 0;
    if (failed) spdlog::warn("HUD OnSelectionChanged error: {}", error_text(L));
    lua_settop(L, function - 1);
    if (failed) return;
    static bool said = false;
    if (!said)
        spdlog::info("HUD selection dispatch OK (gamemain.OnSelectionChanged "
                     "ran for {} unit(s))", selected.size());
    said = true;
}

} // namespace osc::ui
