#include "ui/build_in_hand.hpp"

extern "C" {
#include <lua.h>
}

#include <memory>
#include <new>

namespace osc::ui {

BuildInHand& build_in_hand(lua_State* L) {
    constexpr const char* kKey = "osc_build_in_hand";
    lua_pushstring(L, kKey);
    lua_rawget(L, LUA_REGISTRYINDEX);
    auto* there = static_cast<BuildInHand*>(lua_touserdata(L, -1));
    lua_pop(L, 1);
    if (there) return *there;

    lua_pushstring(L, kKey);
    there = new (lua_newuserdata(L, sizeof(BuildInHand))) BuildInHand;
    lua_newtable(L);
    lua_pushstring(L, "__gc");
    lua_pushcfunction(L, [](lua_State* state) {
        std::destroy_at(static_cast<BuildInHand*>(lua_touserdata(state, 1)));
        return 0;
    });
    lua_rawset(L, -3);
    lua_setmetatable(L, -2);
    lua_rawset(L, LUA_REGISTRYINDEX);
    return *there;
}

} // namespace osc::ui
