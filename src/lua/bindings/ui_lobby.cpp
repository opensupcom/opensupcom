/// The lobby, and looking for games in the local network.
#include "lua/bindings/moho_internal.hpp"

#include "ui/ui_control.hpp"
#include "lua/lan_lobby.hpp"
#include "lua/mp_net_state.hpp"
#include "lua/moho_bindings.hpp"
#include "lua/lua_state.hpp"
#include "scripts/game.hpp"

#include <sstream>

namespace osc::lua {

static void ensure_table_field(lua_State* L, int table_idx, const char* key) {
    if (table_idx < 0) table_idx = lua_gettop(L) + table_idx + 1;
    lua_pushstring(L, key);
    lua_rawget(L, table_idx);
    if (!lua_istable(L, -1)) {
        lua_pop(L, 1);
        lua_newtable(L);
        lua_pushstring(L, key);
        lua_pushvalue(L, -2);
        lua_rawset(L, table_idx);
    }
}

/// No game is ever found: the search is not made, see InternalCreateDiscoveryService.
static int discovery_GetGameCount(lua_State* L) {
    lua_pushnumber(L, 0);
    return 1;
}

static int discovery_Reset(lua_State* /*L*/) { return 0; }

static int discovery_Destroy(lua_State* L) {
    if (lua_istable(L, 1)) {
        lua_pushstring(L, "__osc_destroyed");
        lua_pushboolean(L, 1);
        lua_rawset(L, 1);
    }
    return 0;
}

const MethodEntry ui_discovery_methods[] = {
    {"GetGameCount", discovery_GetGameCount},
    {"Reset",        discovery_Reset},
    {"Destroy",      discovery_Destroy},
    {nullptr, nullptr},
};

void ask_for_unsupported(lua_State* L, const char* what) {
    lua_pushstring(L, "__osc_unsupported");
    lua_pushstring(L, what);
    lua_rawset(L, LUA_REGISTRYINDEX);
}

/// InternalCreateDiscoveryService(serviceClass) -> instance
///
/// Only the menu's Multiplayer LAN asks for one (gameselect.lua:168). From there one
/// could host a lobby that nobody can find, and search for games for ever.
int l_InternalCreateDiscoveryService(lua_State* L) {
    if (!lua_istable(L, 1))
        return luaL_error(L, "InternalCreateDiscoveryService: arg 1 must be class table");
    ask_for_unsupported(L, "multiplayer");

    lua_newtable(L);

    lua_newtable(L); // mt
    lua_pushstring(L, "__index");
    lua_pushvalue(L, 1); // class
    lua_rawset(L, -3);   // mt.__index = class
    lua_setmetatable(L, -2); // setmetatable(instance, mt)

    lua_pushstring(L, "_c_object");
    lua_pushlightuserdata(L, reinterpret_cast<void*>(static_cast<uintptr_t>(0x2)));
    lua_rawset(L, -3);

    spdlog::debug("InternalCreateDiscoveryService: created");
    return 1; // return instance
}

/// IsSignedInToSteam() -> bool (SupremeCommander.exe 0x007ca050; the exe of the FAF
/// client does not have it). There is no Steam in here, so nobody is signed in. Only the
/// menu's Matchmaking button asks (main.lua:900). Its own dialog tells the player to
/// sign in, which would change nothing.
int l_IsSignedInToSteam(lua_State* L) {
    ask_for_unsupported(L, "multiplayer");
    lua_pushboolean(L, 0);
    return 1;
}

/// InternalStartSteamDiscoveryService() (0x007c02d0): nothing to look for either. The
/// LAN screen ends with this call too (gameselect.lua:949), and raised there.
int l_InternalStartSteamDiscoveryService(lua_State*) { return 0; }

static int lobby_BroadcastData(lua_State* L);

static const char* lobby_arg_string(lua_State* L, int idx, const char* fallback) {
    return lua_type(L, idx) == LUA_TSTRING ? lua_tostring(L, idx) : fallback;
}

static std::string lobby_arg_id(lua_State* L, int idx, const char* fallback) {
    if (lua_type(L, idx) == LUA_TSTRING) return lua_tostring(L, idx);
    if (lua_type(L, idx) == LUA_TNUMBER) {
        std::ostringstream ss;
        ss << static_cast<int>(lua_tonumber(L, idx));
        return ss.str();
    }
    return fallback;
}

static int lua_abs_index(lua_State* L, int idx) {
    return idx > 0 ? idx : lua_gettop(L) + idx + 1;
}

static void lobby_default_number_field(lua_State* L, int table_idx,
                                       const char* key, double value) {
    table_idx = lua_abs_index(L, table_idx);
    lua_pushstring(L, key);
    lua_rawget(L, table_idx);
    const bool missing = lua_isnil(L, -1);
    lua_pop(L, 1);
    if (missing) {
        lua_pushstring(L, key);
        lua_pushnumber(L, value);
        lua_rawset(L, table_idx);
    }
}

static void lobby_default_string_field(lua_State* L, int table_idx,
                                       const char* key, const char* value) {
    table_idx = lua_abs_index(L, table_idx);
    lua_pushstring(L, key);
    lua_rawget(L, table_idx);
    const bool missing = lua_isnil(L, -1);
    lua_pop(L, 1);
    if (missing) {
        lua_pushstring(L, key);
        lua_pushstring(L, value);
        lua_rawset(L, table_idx);
    }
}

static void lobby_sanitize_peer_table(lua_State* L, int idx) {
    if (!lua_istable(L, idx)) return;
    lobby_default_number_field(L, idx, "quiet", 0);
    lobby_default_number_field(L, idx, "ping", 0);
    lobby_default_string_field(L, idx, "status", "Established");
}

static void lobby_push_peers(lua_State* L, int lobby_idx) {
    ensure_table_field(L, lobby_idx, "__osc_peers");
}

static void lobby_store_peer(lua_State* L, int lobby_idx, const char* id,
                             const char* name, double port) {
    lobby_push_peers(L, lobby_idx);
    lua_newtable(L);
    lua_pushstring(L, "ID"); lua_pushstring(L, id); lua_rawset(L, -3);
    lua_pushstring(L, "id"); lua_pushstring(L, id); lua_rawset(L, -3);
    lua_pushstring(L, "Name"); lua_pushstring(L, name); lua_rawset(L, -3);
    lua_pushstring(L, "name"); lua_pushstring(L, name); lua_rawset(L, -3);
    lua_pushstring(L, "Port"); lua_pushnumber(L, port); lua_rawset(L, -3);
    lua_pushstring(L, "port"); lua_pushnumber(L, port); lua_rawset(L, -3);
    lua_pushstring(L, "Connected"); lua_pushboolean(L, 1); lua_rawset(L, -3);
    lua_pushstring(L, "quiet"); lua_pushnumber(L, 0); lua_rawset(L, -3);
    lua_pushstring(L, "ping"); lua_pushnumber(L, 0); lua_rawset(L, -3);
    lua_pushstring(L, "status"); lua_pushstring(L, "Established"); lua_rawset(L, -3);
    lua_pushstring(L, "establishedPeers");
    lua_newtable(L);
    lua_pushnumber(L, 1);
    lua_pushstring(L, "1");
    lua_rawset(L, -3);
    lua_rawset(L, -3);
    lua_pushstring(L, id);
    lua_pushvalue(L, -2);
    lua_rawset(L, -4);
    lua_pop(L, 2);
}

static int lobby_ConnectToPeer(lua_State* L) {
    if (!lua_istable(L, 1)) {
        lua_pushboolean(L, 0);
        return 1;
    }

    std::string id_storage = lobby_arg_id(L, 2, "1");
    const char* id = id_storage.c_str();
    const char* name = lobby_arg_string(L, 3, id);
    double port = lua_type(L, 4) == LUA_TNUMBER ? lua_tonumber(L, 4) : 0.0;

    lobby_store_peer(L, 1, id, name, port);

    lua_pushboolean(L, 1);
    return 1;
}

static int lobby_DebugDump(lua_State* L) {
    if (!lua_istable(L, 1)) return 0;
    lobby_push_peers(L, 1);
    spdlog::debug("Lobby peers: {}", luaL_getn(L, -1));
    lua_pop(L, 1);
    return 0;
}

static int lobby_Destroy(lua_State* L) {
    if (lua_istable(L, 1)) {
        lua_pushstring(L, "__osc_destroyed");
        lua_pushboolean(L, 1);
        lua_rawset(L, 1);
        lua_pushstring(L, "__osc_peers");
        lua_newtable(L);
        lua_rawset(L, 1);
    }
    return 0;
}

static int lobby_DisconnectFromPeer(lua_State* L) {
    if (!lua_istable(L, 1)) {
        lua_pushboolean(L, 0);
        return 1;
    }
    std::string id_storage = lobby_arg_id(L, 2, "");
    const char* id = id_storage.c_str();
    lobby_push_peers(L, 1);
    lua_pushstring(L, id);
    lua_rawget(L, -2);
    bool existed = !lua_isnil(L, -1);
    lua_pop(L, 1);
    lua_pushstring(L, id);
    lua_pushnil(L);
    lua_rawset(L, -3);
    lua_pop(L, 1);
    lua_pushboolean(L, existed ? 1 : 0);
    return 1;
}

static int lobby_EjectPeer(lua_State* L) {
    return lobby_DisconnectFromPeer(L);
}

static int lobby_GetLocalPlayerID(lua_State* L) {
    // "1", for the numbers of clients begin there. FAF looks for the host by it.
    lua_pushstring(L, "1");
    return 1;
}

static int lobby_GetLocalPlayerName(lua_State* L) {
    // The name that the lobby was created with (exe 0x007c3bc0).
    lua_pushstring(L, kLobbyPlayerName);
    lua_rawget(L, 1);
    if (lua_type(L, -1) != LUA_TSTRING) lua_pushstring(L, "Player");
    return 1;
}

static int lobby_GetLocalPort(lua_State* L) {
    lua_pushnumber(L, 0);
    return 1;
}

static int lobby_GetPeer(lua_State* L) {
    if (!lua_istable(L, 1)) {
        lua_pushnil(L);
        return 1;
    }
    std::string id_storage = lobby_arg_id(L, 2, "");
    const char* id = id_storage.c_str();
    lobby_push_peers(L, 1);
    lua_pushstring(L, id);
    lua_rawget(L, -2);
    if (lua_isnil(L, -1) && std::string(id) == "1") {
        lua_pop(L, 1);
        lua_pop(L, 1);
        lobby_store_peer(L, 1, "1", "Player", 0.0);
        lobby_push_peers(L, 1);
        lua_pushstring(L, id);
        lua_rawget(L, -2);
    }
    lobby_sanitize_peer_table(L, -1);
    lua_remove(L, -2);
    return 1;
}

static int lobby_GetPeers(lua_State* L) {
    if (!lua_istable(L, 1)) {
        lua_newtable(L);
        return 1;
    }
    lobby_push_peers(L, 1);
    return 1;
}

/// lobby:HostGame(). ConnectionToHostEstablished comes a frame later, so that the scripts have
/// finished setting up.
static int lobby_HostGame(lua_State* L) {
    if (!lua_istable(L, 1)) return 0;

    lua_pushstring(L, "__osc_lobby_host_game_called");
    lua_pushboolean(L, 1);
    lua_rawset(L, LUA_GLOBALSINDEX);
    spdlog::info("lobby:HostGame invoked");

    // With a port the network begins now, so that others can come in while the lobby is open.
    {
        lua_pushstring(L, "__osc_mp_host_port");
        lua_rawget(L, LUA_GLOBALSINDEX);
        if (lua_type(L, -1) == LUA_TNUMBER && !mp_net_state().transport_ready) {
            mp_begin_host(static_cast<u16>(lua_tonumber(L, -1)));
        }
        lua_pop(L, 1);
    }

    // A raw write, because the scripts lock the globals.
    lua_pushstring(L, "__osc_pending_host_comm");
    lua_pushvalue(L, 1);
    lua_rawset(L, LUA_GLOBALSINDEX);

    std::string player_name = "Player";
    lua_pushstring(L, "GetLocalPlayerName");
    lua_gettable(L, 1);
    if (lua_isfunction(L, -1)) {
        lua_pushvalue(L, 1);
        if (lua_pcall(L, 1, 1, 0) == 0 && lua_type(L, -1) == LUA_TSTRING)
            player_name = lua_tostring(L, -1);
        lua_pop(L, 1);
    } else {
        lua_pop(L, 1);
    }
    lua_pushstring(L, "__osc_pending_host_name");
    lua_pushstring(L, player_name.c_str());
    lua_rawset(L, LUA_GLOBALSINDEX);
    lobby_store_peer(L, 1, "1", player_name.c_str(), 0.0);

    if (auto error = scripts::run(L, scripts::game::lobby_host_game))
        spdlog::warn("lobby HostGame deferred error: {}", *error);
    return 0;
}

static int lobby_IsHost(lua_State* L) {
    lua_pushboolean(L, 1); // always host in our engine
    return 1;
}

/// lobby:JoinGame(...): connects to the host if an address was given.
static int lobby_JoinGame(lua_State* L) {
    lua_pushstring(L, "__osc_mp_join_address");
    lua_rawget(L, LUA_GLOBALSINDEX);
    std::string addr =
        lua_type(L, -1) == LUA_TSTRING ? lua_tostring(L, -1) : std::string();
    lua_pop(L, 1);
    if (!addr.empty() && !mp_net_state().transport_ready) {
        lua_pushstring(L, "__osc_mp_join_port");
        lua_rawget(L, LUA_GLOBALSINDEX);
        u16 port = lua_type(L, -1) == LUA_TNUMBER
                       ? static_cast<u16>(lua_tonumber(L, -1))
                       : static_cast<u16>(47624);
        lua_pop(L, 1);
        mp_begin_join(addr, port);
    }
    return 0;
}
/// lobby:LaunchGame(config): starts the match and calls GameLaunched, with which the lobby
/// takes itself down (exe 0x007c5ebc). Otherwise it would go on in the background and start the
/// match a second time.
static int lobby_LaunchGame(lua_State* L) {
    if (lua_istable(L, 1)) {
        lua_pushstring(L, "GameLaunched");
        lua_gettable(L, 1);
        if (lua_isfunction(L, -1)) {
            lua_pushvalue(L, 1); // self
            if (lua_pcall(L, 1, 0, 0) != 0) {
                spdlog::warn("lobby GameLaunched error: {}",
                             lua_tostring(L, -1));
                lua_pop(L, 1);
            } else {
                // A test looks for this line.
                spdlog::info("[lobbylaunch] GameLaunched fired (lobby "
                             "teardown before session launch)");
            }
        } else {
            lua_pop(L, 1);
        }
    }

    lua_pushstring(L, "LaunchSinglePlayerSession");
    lua_rawget(L, LUA_GLOBALSINDEX);
    if (lua_isfunction(L, -1)) {
        lua_pushvalue(L, 2); // push config arg
        if (lua_pcall(L, 1, 0, 0) != 0) {
            spdlog::warn("lobby LaunchGame error: {}", lua_tostring(L, -1));
            lua_pop(L, 1);
        }
    } else {
        lua_pop(L, 1);
    }
    return 0;
}

static int lobby_MakeValidGameName(lua_State* L) {
    if (lua_type(L, 2) == LUA_TSTRING)
        lua_pushvalue(L, 2);
    else
        lua_pushstring(L, "Game");
    return 1;
}

static int lobby_MakeValidPlayerName(lua_State* L) {
    if (lua_type(L, 3) == LUA_TSTRING)
        lua_pushvalue(L, 3);
    else
        lua_pushstring(L, "Player");
    return 1;
}

/// What the network would add to a message.
static void lobby_inject_sender(lua_State* L, int self_idx, int data_idx) {
    if (!lua_istable(L, self_idx) || !lua_istable(L, data_idx)) return;

    lua_pushstring(L, "SenderID");
    lua_pushstring(L, "1");
    lua_rawset(L, data_idx);

    lua_pushstring(L, "SenderName");
    lua_pushstring(L, "GetLocalPlayerName");
    lua_gettable(L, self_idx);
    if (lua_isfunction(L, -1)) {
        lua_pushvalue(L, self_idx);
        if (lua_pcall(L, 1, 1, 0) == 0 && lua_type(L, -1) == LUA_TSTRING) {
            lua_rawset(L, data_idx);
        } else {
            lua_pop(L, 1);
            lua_pushstring(L, "Player");
            lua_rawset(L, data_idx);
        }
    } else {
        lua_pop(L, 1);
        lua_pushstring(L, "Player");
        lua_rawset(L, data_idx);
    }
}

static int lobby_SendData(lua_State* L) {
    // Alone, the message goes straight to DataReceived.
    if (!lua_istable(L, 1)) return 0;
    int data_idx = lua_istable(L, 3) ? 3 : (lua_istable(L, 2) ? 2 : 0);
    if (data_idx == 0) return 0;

    lobby_inject_sender(L, 1, data_idx);

    lua_pushstring(L, "DataReceived");
    lua_gettable(L, 1);
    if (lua_isfunction(L, -1)) {
        lua_pushvalue(L, 1);
        lua_pushvalue(L, data_idx);
        if (lua_pcall(L, 2, 0, 0) != 0) {
            const char* dtype = "?";
            lua_pushstring(L, "Type");
            lua_rawget(L, data_idx);
            if (lua_type(L, -1) == LUA_TSTRING) dtype = lua_tostring(L, -1);
            spdlog::warn("SendData loopback error: {} (type={})",
                         lua_tostring(L, -2), dtype);
            lua_pop(L, 2);
        }
    } else {
        lua_pop(L, 1);
    }
    return 0;
}

static int lobby_BroadcastData(lua_State* L) {
    // Not at once: retail's comes back over the network a little later, when the lobby's window
    // is there. SendData, for one receiver, is at once.
    if (!lua_istable(L, 1)) return 0;
    int data_idx = lua_istable(L, 2) ? 2 : 0;
    if (data_idx == 0) return 0;

    lobby_inject_sender(L, 1, data_idx);

    if (auto error = scripts::call(L, scripts::game::lobby_broadcast, 0, scripts::OnStack{1},
                                   scripts::OnStack{data_idx}))
        spdlog::warn("lobby BroadcastData defer error: {}", *error);
    return 0;
}

/// There is no Steam here.
static int lobby_UpdateSteamLobby(lua_State* L) {
    return 0;
}

const MethodEntry ui_lobby_methods[] = {
    {"BroadcastData",       lobby_BroadcastData},
    {"ConnectToPeer",       lobby_ConnectToPeer},
    {"DebugDump",           lobby_DebugDump},
    {"Destroy",             lobby_Destroy},
    {"DisconnectFromPeer",  lobby_DisconnectFromPeer},
    {"EjectPeer",           lobby_EjectPeer},
    {"GetLocalPlayerID",    lobby_GetLocalPlayerID},
    {"GetLocalPlayerName",  lobby_GetLocalPlayerName},
    {"GetLocalPort",        lobby_GetLocalPort},
    {"GetPeer",             lobby_GetPeer},
    {"GetPeers",            lobby_GetPeers},
    {"HostGame",            lobby_HostGame},
    {"IsHost",              lobby_IsHost},
    {"JoinGame",            lobby_JoinGame},
    {"LaunchGame",          lobby_LaunchGame},
    {"MakeValidGameName",   lobby_MakeValidGameName},
    {"MakeValidPlayerName", lobby_MakeValidPlayerName},
    {"SendData",            lobby_SendData},
    {"UpdateSteamLobby",    lobby_UpdateSteamLobby},
    {nullptr, nullptr},
};

} // namespace osc::lua
