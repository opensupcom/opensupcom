/// Bindings that FAF's patched program has and the original has not. A vanilla game never asks
/// for them. What FAF does differently in a binding that both have is decided at that binding,
/// by the profile.
#include "lua/bindings/moho_internal.hpp"

#include "lua/lua_state.hpp"
#include "lua/moho_bindings.hpp"
#include "sim/sim_state.hpp"

#include <cmath>
#include <utility>

namespace osc::lua {

namespace {

/// GetDepositsAroundPoint(x, z, radius, type) -> {{X1, X2, Z1, Z2, Type, Dist}, ...}. `type` 0
/// asks for all, 1 for mass, 2 for hydrocarbon, and Type answers the same way; our own numbers
/// begin at 0. FAF asks on every mouse move over the map, to build an extractor where one
/// belongs.
int l_GetDepositsAroundPoint(lua_State* L) {
    const f64 px = luaL_checknumber(L, 1);
    const f64 pz = luaL_checknumber(L, 2);
    const f64 radius = luaL_checknumber(L, 3);
    const int want = lua_isnumber(L, 4) ? static_cast<int>(lua_tonumber(L, 4)) : 0;

    lua_newtable(L);
    auto* sim = get_sim(L);
    if (!sim) return 1;   // no session: an empty list, not an error

    int n = 0;
    for (const auto& d : sim->resource_deposits()) {
        const int faf_type = static_cast<int>(d.type) + 1;
        if (want != 0 && want != faf_type) continue;

        const f64 dx = d.x - px, dz = d.z - pz;
        const f64 dist = std::sqrt(dx * dx + dz * dz);
        if (dist > radius + d.size * 0.5) continue;

        lua_newtable(L);
        const f64 half = d.size * 0.5;
        auto set = [&](const char* k, f64 v) {
            lua_pushstring(L, k); lua_pushnumber(L, v); lua_rawset(L, -3);
        };
        set("X1", d.x - half);
        set("X2", d.x + half);
        set("Z1", d.z - half);
        set("Z2", d.z + half);
        set("Type", faf_type);
        set("Dist", dist);
        lua_rawseti(L, -2, ++n);
    }
    return 1;
}

} // namespace

/// SetInvertMidMouseButton(flag): dragging the map with the middle button goes the other way
/// (FAF 0x0086e01f). UIDispatch reads it.
int l_SetInvertMidMouseButton(lua_State* L) {
    lua_pushstring(L, "__osc_invert_mid_mouse");
    lua_pushboolean(L, lua_toboolean(L, 1));
    lua_rawset(L, LUA_REGISTRYINDEX);
    return 0;
}

void register_faf_extensions(LuaState& state) {
    state.register_function("GetDepositsAroundPoint", l_GetDepositsAroundPoint);
}

} // namespace osc::lua
