#include "lua/sync_channel.hpp"

#include "core/game_state.hpp"
#include "lua/bindings/moho_internal.hpp"
#include "lua/lua_state.hpp"
#include "lua/lua_value.hpp"
#include "lua/moho_bindings.hpp"
#include "sim/sim_state.hpp"

#include <spdlog/spdlog.h>

extern "C" {
#include <lua.h>
}

namespace osc::lua {

namespace {

/// Where the watched army was kept before there was one value for both states. Still written,
/// and read in the menu, where there is no match.
constexpr const char* kFocusArmyKey = "__osc_focus_army";

sim::SimState* session_of(lua_State* L) {
    if (!L) return nullptr;
    lua_pushstring(L, REG_SIM_STATE);
    lua_rawget(L, LUA_REGISTRYINDEX);
    auto* sim = static_cast<sim::SimState*>(lua_touserdata(L, -1));
    lua_pop(L, 1);
    return sim;
}

void store_registry_focus(lua_State* L, int army) {
    if (!L) return;
    lua_pushstring(L, kFocusArmyKey);
    lua_pushnumber(L, army);
    lua_rawset(L, LUA_REGISTRYINDEX);
}

/// Sync.PausedBy and TimeoutsRemaining, in every beat of a pause (exe 0x0074ee8f): the interface says
/// "Game Paused" when they come and "Game Resumed" when they are gone. The original writes them into the
/// simulation's own table; no script reads them there, and so a match with a pause stays the same match.
void add_pause(lua_State* ui_L, int sync) {
    const auto* state = get_game_state_mgr(ui_L);
    if (!state || state->paused_by() == 0) return;
    lua_pushstring(ui_L, "PausedBy");
    lua_pushnumber(ui_L, state->paused_by());
    lua_rawset(ui_L, sync);
    lua_pushstring(ui_L, "TimeoutsRemaining");
    lua_pushnumber(ui_L, state->timeouts());
    lua_rawset(ui_L, sync);
}

} // namespace

int focus_army(lua_State* L) {
    if (auto* sim = session_of(L)) return static_cast<int>(sim->focus_army());
    if (!L) return 0;
    lua_pushstring(L, kFocusArmyKey);
    lua_rawget(L, LUA_REGISTRYINDEX);
    const int v = lua_isnumber(L, -1) ? static_cast<int>(lua_tonumber(L, -1)) : 0;
    lua_pop(L, 1);
    return v;
}

void set_focus_army(lua_State* L, int army) {
    const int old = focus_army(L);
    store_registry_focus(L, army);

    auto* sim = session_of(L);
    if (!sim) return;                       // front end: nothing to dispatch to
    sim->set_focus_army(static_cast<i32>(army));
    lua_State* sim_L = sim->lua_state();
    if (sim_L && sim_L != L) store_registry_focus(sim_L, army);
    if (army == old || !sim_L) return;

    // A global function, because SimSync.lua is run and not imported; importing it would make a
    // second copy.
    lua_pushstring(sim_L, "NoteFocusArmyChanged");
    lua_rawget(sim_L, LUA_GLOBALSINDEX);
    if (!lua_isfunction(sim_L, -1)) {
        // Before SimSync.lua has run there is nothing to call.
        lua_pop(sim_L, 1);
        return;
    }
    // Counted from 1 like GetFocusArmy's answer, because the script compares the two. -1 stays
    // -1.
    lua_pushnumber(sim_L, army >= 0 ? army + 1 : -1);
    lua_pushnumber(sim_L, old >= 0 ? old + 1 : -1);
    if (lua_pcall(sim_L, 2, 0, 0) != 0) {
        spdlog::warn("NoteFocusArmyChanged raised: {}",
                     lua_isstring(sim_L, -1) ? lua_tostring(sim_L, -1)
                                             : "(unknown)");
        lua_pop(sim_L, 1);
    }
}

void ask_focus_army(lua_State* L, int army) {
    const auto* sim = session_of(L);
    if (!sim || sim->may_watch(army)) return set_focus_army(L, army);
    spdlog::debug("Army {} may not be watched from here", army);
}

int beats_for_frame(double& accumulator, double dt) {
    constexpr double kBeat = sim::SimState::SECONDS_PER_TICK;
    constexpr double kMaxCatchUp = kBeat * 4.0;
    if (dt > 0.0) accumulator += dt;
    if (accumulator > kMaxCatchUp) accumulator = kMaxCatchUp;
    int beats = 0;
    while (accumulator >= kBeat) {
        accumulator -= kBeat;
        ++beats;
    }
    return beats;
}

std::optional<LuaValue> gather_sync(lua_State* sim_L) {
    if (!sim_L) return std::nullopt;
    lua_pushstring(sim_L, "Sync");
    lua_rawget(sim_L, LUA_GLOBALSINDEX);
    // It is none while the simulation is not fully booted yet.
    auto copy = lua_istable(sim_L, -1) ? read_lua_value(sim_L, lua_gettop(sim_L)) : std::nullopt;
    lua_pop(sim_L, 1);
    if (copy) reset_sync(sim_L);
    return copy;
}

void sync_beat(lua_State* sim_L, lua_State* ui_L) {
    if (!ui_L) return;
    if (const auto sync = gather_sync(sim_L)) deliver_sync(ui_L, *sync);
}

void deliver_sync(lua_State* ui_L, const LuaValue& sync) {
    push_lua_value(ui_L, sync);
    int copy_idx = lua_gettop(ui_L);
    add_pause(ui_L, copy_idx);

    // PreviousSync = Sync, Sync = the copy.
    lua_pushstring(ui_L, "PreviousSync");
    lua_pushstring(ui_L, "Sync");
    lua_rawget(ui_L, LUA_GLOBALSINDEX);
    lua_rawset(ui_L, LUA_GLOBALSINDEX);
    lua_pushstring(ui_L, "Sync");
    lua_pushvalue(ui_L, copy_idx);
    lua_rawset(ui_L, LUA_GLOBALSINDEX);
    lua_pop(ui_L, 1); // the copy

    // The units that died since the last beat go before any script looks: the
    // original removes its UserUnits while it takes in the sync, ahead of this.
    release_dead_user_units(ui_L);

    lua_pushstring(ui_L, "OnSync");
    lua_rawget(ui_L, LUA_GLOBALSINDEX);
    if (lua_isfunction(ui_L, -1)) {
        if (lua_pcall(ui_L, 0, 0, 0) != 0) {
            spdlog::warn("OnSync error: {}",
                         lua_tostring(ui_L, -1) ? lua_tostring(ui_L, -1)
                                                : "(unknown)");
            lua_pop(ui_L, 1);
        }
    } else {
        lua_pop(ui_L, 1); // not loaded yet
    }
}

void reset_sync(lua_State* sim_L) {
    lua_pushstring(sim_L, "ResetSyncTable");
    lua_rawget(sim_L, LUA_GLOBALSINDEX);
    if (lua_isfunction(sim_L, -1)) {
        if (lua_pcall(sim_L, 0, 0, 0) != 0) {
            spdlog::warn("ResetSyncTable error: {}",
                         lua_tostring(sim_L, -1) ? lua_tostring(sim_L, -1)
                                                 : "(unknown)");
            lua_pop(sim_L, 1);
        }
    } else {
        lua_pop(sim_L, 1);
    }
}

} // namespace osc::lua
