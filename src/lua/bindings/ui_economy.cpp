/// What economy.lua and the frame loop's scripts ask of the interface's state.
#include "lua/bindings/moho_internal.hpp"

#include "lua/lua_state.hpp"
#include "lua/moho_bindings.hpp"
#include "lua/sync_channel.hpp"
#include "sim/army_brain.hpp"
#include "sim/sim_state.hpp"

namespace osc::lua {

static int l_FlushEvents(lua_State*) { return 0; }

static int l_GetEconomyTotals(lua_State* L) {
    lua_pushstring(L, "osc_sim_state");
    lua_rawget(L, LUA_REGISTRYINDEX);
    auto* sim = static_cast<osc::sim::SimState*>(lua_touserdata(L, -1));
    lua_pop(L, 1);

    const int army = osc::lua::focus_army(L);

    lua_newtable(L); // result table
    auto* brain = sim ? sim->get_army(army) : nullptr;

    // For an observer the table is there with noughts, as in retail (exe 0x008453d0).
    // economy.lua reckons with every field, and an error there would end the beat.
    if (!brain) {
        auto push_zero_subtable = [&](const char* name) {
            lua_pushstring(L, name);
            lua_newtable(L);
            lua_pushstring(L, "MASS");
            lua_pushnumber(L, 0.0);
            lua_rawset(L, -3);
            lua_pushstring(L, "ENERGY");
            lua_pushnumber(L, 0.0);
            lua_rawset(L, -3);
            lua_rawset(L, -3);
        };
        push_zero_subtable("income");
        push_zero_subtable("lastUseActual");
        push_zero_subtable("lastUseRequested");
        push_zero_subtable("maxStorage");
        push_zero_subtable("stored");
        push_zero_subtable("reclaimed");
        return 1;
    }

    const auto& econ = brain->economy();

    // A table with MASS and ENERGY.
    auto push_resource_subtable = [&](const char* name, osc::f64 mass_val, osc::f64 energy_val) {
        lua_pushstring(L, name);
        lua_newtable(L);
        lua_pushstring(L, "MASS");
        lua_pushnumber(L, mass_val);
        lua_rawset(L, -3);
        lua_pushstring(L, "ENERGY");
        lua_pushnumber(L, energy_val);
        lua_rawset(L, -3);
        lua_rawset(L, -3); // set subtable on result
    };

    // For each tick: economy.lua multiplies by GetSimTicksPerSecond(). What is in store and how
    // much fits are plain amounts.
    const osc::f64 per_tick = osc::sim::SimState::SECONDS_PER_TICK;
    push_resource_subtable("income", econ.mass.income * per_tick,
                           econ.energy.income * per_tick);
    push_resource_subtable("lastUseActual",
        brain->get_economy_usage("MASS") * per_tick,
        brain->get_economy_usage("ENERGY") * per_tick);
    push_resource_subtable("lastUseRequested", econ.mass.requested * per_tick,
                           econ.energy.requested * per_tick);
    push_resource_subtable("maxStorage", econ.mass.max_storage, econ.energy.max_storage);
    push_resource_subtable("stored", econ.mass.stored, econ.energy.stored);
    push_resource_subtable("reclaimed", econ.mass.reclaimed, econ.energy.reclaimed); // so far

    return 1;
}

static int l_GetSimTicksPerSecond(lua_State* L) {
    lua_pushnumber(L, 10.0);
    return 1;
}

void register_economy_bindings(LuaState& state) {
    state.register_function("FlushEvents", l_FlushEvents);
    state.register_function("GetEconomyTotals", l_GetEconomyTotals);
    state.register_function("GetSimTicksPerSecond", l_GetSimTicksPerSecond);
}

} // namespace osc::lua
