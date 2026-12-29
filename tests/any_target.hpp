#pragma once

#include "sim/weapon.hpp"

extern "C" {
#include <lua.h>
}

/// A weapon that takes every unit and looks at every tick. Others take only what their
/// TargetPriorities name.
inline void takes_any_unit(osc::sim::Weapon& weapon, lua_State* L) {
    lua_newtable(L);
    lua_pushstring(L, "ALLUNITS");
    lua_rawseti(L, -2, 1);
    weapon.set_targeting_priorities(L, lua_gettop(L));
    lua_pop(L, 1);
    weapon.target_check_interval = 0.1f;
}
