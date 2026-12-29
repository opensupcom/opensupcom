#include "lua/session_chat.hpp"

#include "core/game_state.hpp"
#include "core/types.hpp"
#include "lua/moho_bindings.hpp"

#include <cstring>
#include <string>

#include <spdlog/spdlog.h>

extern "C" {
#include <lauxlib.h>
#include <lua.h>
}

namespace osc::lua {
namespace {

constexpr const char* kWaiting = "__osc_chat_waiting";
constexpr size_t kMostBytes = 1024; // exe 0x008939c4
/// GetSessionClients knows the player alone.
constexpr int kClients = 1;

/// Leaves a copy of the value on the stack and adds the bytes that it takes on its way: one for the
/// kind, and a number as f32. False for what cannot be sent (exe 0x004d9780).
bool copy_for_sending(lua_State* L, int value, size_t& bytes) {
    luaL_checkstack(L, 6, "chat message");
    ++bytes;
    switch (lua_type(L, value)) {
    case LUA_TNUMBER:
        bytes += sizeof(f32);
        lua_pushnumber(L, static_cast<f32>(lua_tonumber(L, value)));
        return true;
    case LUA_TSTRING: // up to its first zero, as in the original
        bytes += std::strlen(lua_tostring(L, value)) + 1;
        lua_pushstring(L, lua_tostring(L, value));
        return true;
    case LUA_TNIL:
        lua_pushnil(L);
        return true;
    case LUA_TBOOLEAN:
        ++bytes;
        lua_pushboolean(L, lua_toboolean(L, value));
        return true;
    case LUA_TTABLE: break;
    default: return false;
    }
    lua_newtable(L);
    const int copy = lua_gettop(L);
    lua_pushnil(L);
    while (lua_next(L, value) != 0) {
        const int field = lua_gettop(L);
        if (!copy_for_sending(L, field - 1, bytes) || !copy_for_sending(L, field, bytes)) return false;
        lua_rawset(L, copy);
        lua_settop(L, field - 1);
        // Also the end of a table that holds itself.
        if (bytes > kMostBytes) {
            lua_settop(L, copy);
            return true;
        }
    }
    ++bytes; // the end of the table
    return true;
}

/// Is it the player's own machine that is named? Raises if there is no such client.
bool names_the_player(lua_State* L, int value) {
    const int client = static_cast<int>(lua_tonumber(L, value));
    if (client < 1 || client > kClients)
        luaL_error(L, "there is no client %d, only 1 to %d", client, kClients);
    return client == 1;
}

} // namespace

int l_SessionSendChatMessage(lua_State* L) {
    const int message = lua_gettop(L);
    if (message < 1 || message > 2)
        return luaL_error(L, "SessionSendChatMessage takes a message, and before it the clients it is for");
    bool for_player = message == 1;
    if (message == 2 && lua_type(L, 1) == LUA_TNUMBER) {
        for_player = names_the_player(L, 1);
    } else if (message == 2) {
        if (!lua_istable(L, 1)) return luaL_error(L, "clients are a number or a table of numbers");
        lua_pushnil(L);
        while (lua_next(L, 1) != 0) {
            if (lua_type(L, -1) != LUA_TNUMBER)
                return luaL_error(L, "clients are a number or a table of numbers");
            for_player = names_the_player(L, lua_gettop(L)) || for_player;
            lua_pop(L, 1);
        }
    }

    size_t bytes = 0;
    if (!copy_for_sending(L, message, bytes))
        return luaL_error(L, "a chat message holds text, numbers, true, false and tables, and nothing else");
    if (bytes > kMostBytes)
        return luaL_error(L, "a chat message may have %d bytes", static_cast<int>(kMostBytes));
    if (!for_player) return 0;

    const int copy = lua_gettop(L);
    lua_pushstring(L, kWaiting);
    lua_rawget(L, LUA_REGISTRYINDEX);
    if (!lua_istable(L, -1)) {
        lua_pop(L, 1);
        lua_newtable(L);
        lua_pushstring(L, kWaiting);
        lua_pushvalue(L, -2);
        lua_rawset(L, LUA_REGISTRYINDEX);
    }
    lua_pushvalue(L, copy);
    lua_rawseti(L, -2, luaL_getn(L, -2) + 1);
    return 0;
}

void deliver_chat(lua_State* L) {
    const int top = lua_gettop(L);
    lua_pushstring(L, kWaiting);
    lua_rawget(L, LUA_REGISTRYINDEX);
    if (lua_istable(L, -1)) {
        // An answer to one of them comes with the next frame.
        forget_chat(L);
        const std::string sender = local_client_name(L);
        const int waiting = lua_gettop(L), count = luaL_getn(L, waiting);
        for (int i = 1; i <= count; ++i) {
            if (!core::push_gamemain_or_global(L, "ReceiveChat")) break;
            lua_pushstring(L, sender.c_str());
            lua_rawgeti(L, waiting, i);
            if (lua_pcall(L, 2, 0, 0) != 0)
                spdlog::warn("ReceiveChat error: {}", lua_tostring(L, -1) ? lua_tostring(L, -1) : "?");
            lua_settop(L, waiting);
        }
    }
    lua_settop(L, top);
}

void forget_chat(lua_State* L) {
    lua_pushstring(L, kWaiting);
    lua_pushnil(L);
    lua_rawset(L, LUA_REGISTRYINDEX);
}

} // namespace osc::lua
