#include "lua/mp_net_state.hpp"

#include "lua/lan_lobby.hpp"
#include "sim/lockstep_session.hpp"
#include "sim/mux_transport.hpp"
#include "sim/net_transport.hpp"
#include "sim/sim_state.hpp"
#include "sim/unit_command.hpp"

#include <spdlog/spdlog.h>

namespace osc::lua {

void MpNetState::reset() {
    role = Role::None;
    join_address = "127.0.0.1";
    port = 47624;
    local_source = 0;
    all_sources = {0, 1};
    seed = 0xC0FFEE1234567890ull;
    // First what uses the transport, then the transport.
    lobby.reset();
    session.reset();
    mux.reset();
    host_tcp = nullptr;
    transport_ready = false;
    launched = false;
}

MpNetState& mp_net_state() {
    static MpNetState s;
    return s;
}

bool mp_begin_host(osc::u16 port) {
    auto& s = mp_net_state();
    auto t = osc::sim::TcpTransport::host(port);
    if (!t || !t->ok()) {
        spdlog::error("[mp] HostGame: TCP bind failed on port {}", port);
        return false;
    }
    s.role = MpNetState::Role::Host;
    s.port = t->port();
    s.local_source = 0;
    s.host_tcp = t.get(); // non-owning alias for poll_connections()
    s.mux = std::make_unique<osc::sim::MuxTransport>(std::move(t));
    s.lobby = std::make_unique<LanLobby>(LanLobby::Role::Host,
                                         s.mux->lobby_channel());
    s.transport_ready = true;
    s.launched = false;
    spdlog::info("[mp] HostGame: TCP host listening on port {}", s.port);
    return true;
}

bool mp_begin_join(const std::string& address, osc::u16 port) {
    auto& s = mp_net_state();
    auto t = osc::sim::TcpTransport::join(address, port);
    if (!t || !t->ok()) {
        // Whose computer it is stays out of the log: players send that to strangers.
        spdlog::error("[mp] JoinGame: TCP connect to the given address failed, port {}", port);
        return false;
    }
    s.role = MpNetState::Role::Join;
    s.join_address = address;
    s.port = port;
    s.local_source = 1;
    s.mux = std::make_unique<osc::sim::MuxTransport>(std::move(t));
    s.lobby = std::make_unique<LanLobby>(LanLobby::Role::Client,
                                         s.mux->lobby_channel());
    s.transport_ready = true;
    s.launched = false;
    spdlog::info("[mp] JoinGame: TCP connected, port {}", port);
    return true;
}

int mp_poll_connections() {
    auto& s = mp_net_state();
    return s.host_tcp ? s.host_tcp->poll_connections() : 0;
}

void mp_pump() {
    auto& s = mp_net_state();
    if (s.mux) s.mux->pump();
    mp_poll_connections();
}

LanLobby* mp_lobby() { return mp_net_state().lobby.get(); }

bool mp_attach_session(osc::sim::SimState& sim) {
    auto& s = mp_net_state();
    if (!s.transport_ready || !s.mux) return false;
    s.session = std::make_unique<osc::sim::LockstepSession>(
        sim, s.mux->game_channel(), s.local_source, s.all_sources);
    auto* session = s.session.get();
    sim.set_network_sink([session](const osc::sim::SimInput& input) {
        const auto& order = std::get<osc::sim::SimInput::Order>(input.what);
        session->submit_local(input.unit_ids, order.command, order.clear_existing, order.count);
    });
    // The sim got the host's shared seed in start_session, before any script ran.
    spdlog::info("[mp] LockstepSession attached (local source {}, seed {:#018x})",
                 s.local_source, s.seed);
    return true;
}

void mp_end_match() { mp_net_state().session.reset(); }

void mp_teardown() {
    auto& s = mp_net_state();
    s.lobby.reset();     // holds a reference into the mux
    s.session.reset();   // holds a reference into the mux
    s.mux.reset();       // owns the transport
    s.host_tcp = nullptr;
    s.transport_ready = false;
    s.launched = false;
    s.role = MpNetState::Role::None;
}

} // namespace osc::lua
