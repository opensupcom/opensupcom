/// LAN games. Our own functions, for retail's go through a service that is not there any more.
#include "lua/bindings/moho_internal.hpp"

#include "lua/lan_dialog_ui.hpp"
#include "lua/lua_state.hpp"
#include "lua/moho_bindings.hpp"
#include "lua/mp_net_state.hpp"
#include "scripts/game.hpp"

namespace osc::lua {

void show_lan_dialog(lua_State* L) {
    if (auto error = scripts::run(L, scripts::game::lan_dialog)) spdlog::warn("LAN dialog UI error: {}", *error);
}

// A port, limited to 0..65535: a script may pass anything.
u16 lan_port_arg(lua_State* L, int idx, u16 dflt) {
    if (!lua_isnumber(L, idx)) return dflt;
    double p = lua_tonumber(L, idx);
    if (p < 0.0) p = 0.0;
    if (p > 65535.0) p = 65535.0;
    return static_cast<u16>(p);
}

// LanHost([port]) -> bool. The port is 47624 if none is given.
int l_LanHost(lua_State* L) {
    if (mp_net_state().transport_ready) { lua_pushboolean(L, 0); return 1; }
    bool ok = mp_begin_host(lan_port_arg(L, 1, 47624));
    lua_pushboolean(L, ok ? 1 : 0);
    return 1;
}

// LanJoin(ip[, port]) -> bool
int l_LanJoin(lua_State* L) {
    if (mp_net_state().transport_ready) { lua_pushboolean(L, 0); return 1; }
    if (lua_type(L, 1) != LUA_TSTRING) { lua_pushboolean(L, 0); return 1; }
    std::string ip = lua_tostring(L, 1);
    size_t a = ip.find_first_not_of(" \t");
    size_t b = ip.find_last_not_of(" \t");
    ip = (a == std::string::npos) ? std::string() : ip.substr(a, b - a + 1);
    if (ip.empty()) { lua_pushboolean(L, 0); return 1; }
    bool ok = mp_begin_join(ip, lan_port_arg(L, 2, 47624));
    lua_pushboolean(L, ok ? 1 : 0);
    return 1;
}

// LanNetStatus(): one line for the dialog.
int l_LanNetStatus(lua_State* L) {
    auto& s = mp_net_state();
    const char* status;
    if (s.session) status = "in game";
    else if (!s.transport_ready) status = "idle";
    else if (s.role == MpNetState::Role::Host)
        status = "hosting: waiting for player";
    else status = "connecting";
    lua_pushstring(L, status);
    return 1;
}

void register_lan_ui_bindings(LuaState& state) {
    state.register_function("LanHost", l_LanHost);
    state.register_function("LanJoin", l_LanJoin);
    state.register_function("LanNetStatus", l_LanNetStatus);
}

} // namespace osc::lua
