// The two sides of a LAN lobby, without a network.

#include <catch2/catch_test_macros.hpp>

#include "lua/lan_lobby.hpp"
#include "lua/lua_state.hpp"
#include "lua/moho_bindings.hpp"
#include "lua/mp_net_state.hpp"
#include "sim/mux_transport.hpp"
#include "sim/net_transport.hpp"

#include <memory>

extern "C" {
#include <lua.h>
}

using namespace osc;
using osc::lua::LanLobby;
using osc::lua::LanSessionConfig;
using osc::sim::LoopbackHub;
using osc::sim::LoopbackTransport;
using osc::sim::MuxTransport;

TEST_CASE("LanLobby host/client reach launch with a synced config", "[lanlobby]") {
    LoopbackHub hub;
    int ih = hub.add_endpoint();
    int ic = hub.add_endpoint();
    MuxTransport hm(std::make_unique<LoopbackTransport>(hub, ih));
    MuxTransport cm(std::make_unique<LoopbackTransport>(hub, ic));

    LanLobby host(LanLobby::Role::Host, hm.lobby_channel());
    LanLobby client(LanLobby::Role::Client, cm.lobby_channel());
    host.set_host_config(LanSessionConfig{"/maps/x/x_scenario.lua", 0xABCDEF12u});

    for (int r = 0; r < 20 && !(host.launch_ready() && client.launch_ready()); ++r) {
        hm.pump();
        cm.pump();
        host.poll();
        client.poll();
        if (host.state() == LanLobby::State::Ready) host.request_launch();
    }

    REQUIRE(host.launch_ready());
    REQUIRE(client.launch_ready());
    CHECK(client.config().scenario == "/maps/x/x_scenario.lua");
    CHECK(client.config().seed == 0xABCDEF12u);
    // It has the host's settings.
    CHECK(client.role() == LanLobby::Role::Client);
}

TEST_CASE("LanLobby client ignores a truncated config", "[lanlobby]") {
    LoopbackHub hub;
    int is = hub.add_endpoint();
    int ic = hub.add_endpoint();
    MuxTransport sm(std::make_unique<LoopbackTransport>(hub, is));
    MuxTransport cm(std::make_unique<LoopbackTransport>(hub, ic));
    LanLobby client(LanLobby::Role::Client, cm.lobby_channel());

    // A message that is cut off.
    sm.lobby_channel().broadcast(std::vector<u8>{1, 0xAA, 0xBB});
    cm.pump();
    client.poll();
    CHECK(client.state() == LanLobby::State::Idle); // malformed → not applied
}

TEST_CASE("LanJoin without an address joins nothing", "[lanlobby]") {
    osc::lua::LuaState lua;
    osc::lua::register_lan_ui_bindings(lua);
    osc::lua::mp_net_state().reset();
    REQUIRE(lua.do_string("joined = LanJoin('')").ok());
    lua_getglobal(lua.raw(), "joined");
    CHECK_FALSE(lua_toboolean(lua.raw(), -1));
    CHECK_FALSE(osc::lua::mp_net_state().transport_ready);
    osc::lua::mp_teardown();
}
