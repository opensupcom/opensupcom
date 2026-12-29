#include "lua/quaternion_lua.hpp"

extern "C" {
#include "lauxlib.h"
#include "lua.h"
}

namespace osc::lua {
namespace {

constexpr const char* kRegistryKey = "osc_quaternion_mt";

// {x, y, z, w}, by a raw read.
f32 component(lua_State* L, int idx, int slot) {
    lua_pushnumber(L, slot);
    lua_rawget(L, idx);
    const f32 v = static_cast<f32>(lua_tonumber(L, -1));
    lua_pop(L, 1);
    return v;
}

bool is_quaternion(lua_State* L, int idx) {
    if (!lua_istable(L, idx)) return false;
    lua_pushnumber(L, 4);
    lua_rawget(L, idx);
    const bool ok = lua_isnumber(L, -1) != 0;
    lua_pop(L, 1);
    return ok;
}

// The left one is applied last, as the scripts expect it. The order of the cross terms matters.
int quaternion_mul(lua_State* L) {
    if (!is_quaternion(L, 1) || !is_quaternion(L, 2)) {
        // Names both sides, for the error is hard to find otherwise.
        return luaL_error(L,
                          "quaternion __mul: both operands must be "
                          "{x,y,z,w} quaternions (got %s and %s)",
                          lua_typename(L, lua_type(L, 1)),
                          lua_typename(L, lua_type(L, 2)));
    }
    const f32 ax = component(L, 1, 1), ay = component(L, 1, 2);
    const f32 az = component(L, 1, 3), aw = component(L, 1, 4);
    const f32 bx = component(L, 2, 1), by = component(L, 2, 2);
    const f32 bz = component(L, 2, 3), bw = component(L, 2, 4);

    push_quaternion(L,
                    aw * bx + ax * bw + ay * bz - az * by,
                    aw * by - ax * bz + ay * bw + az * bx,
                    aw * bz + ax * by - ay * bx + az * bw,
                    aw * bw - ax * bx - ay * by - az * bz);
    return 1;
}

}  // namespace

void install_quaternion_metatable(lua_State* L) {
    lua_pushstring(L, kRegistryKey);
    lua_rawget(L, LUA_REGISTRYINDEX);
    if (lua_istable(L, -1)) { lua_pop(L, 1); return; }  // already installed
    lua_pop(L, 1);

    lua_newtable(L);
    lua_pushstring(L, "__mul");
    lua_pushcfunction(L, quaternion_mul);
    lua_rawset(L, -3);

    lua_pushstring(L, kRegistryKey);
    lua_pushvalue(L, -2);
    lua_rawset(L, LUA_REGISTRYINDEX);
    lua_pop(L, 1);
}

void push_quaternion(lua_State* L, f32 x, f32 y, f32 z, f32 w) {
    install_quaternion_metatable(L);

    lua_newtable(L);
    lua_pushnumber(L, 1); lua_pushnumber(L, x); lua_rawset(L, -3);
    lua_pushnumber(L, 2); lua_pushnumber(L, y); lua_rawset(L, -3);
    lua_pushnumber(L, 3); lua_pushnumber(L, z); lua_rawset(L, -3);
    lua_pushnumber(L, 4); lua_pushnumber(L, w); lua_rawset(L, -3);

    lua_pushstring(L, kRegistryKey);
    lua_rawget(L, LUA_REGISTRYINDEX);
    lua_setmetatable(L, -2);
}

}  // namespace osc::lua
