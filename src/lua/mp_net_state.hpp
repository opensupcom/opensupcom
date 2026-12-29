#pragma once

#include "core/types.hpp"

#include <memory>
#include <string>
#include <vector>

namespace osc::sim {
class INetTransport;
class TcpTransport;
class MuxTransport;
class LockstepSession;
class SimState;
} // namespace osc::sim

namespace osc::lua {

class LanLobby;

// The network of a match, one at a time: the lobby's bindings make the connection, the lobby
// agrees on the settings, and at the start the LockstepSession takes over the same connection.
// Without one the match is for a single player.
struct MpNetState {
    enum class Role { None, Host, Join };
    Role role = Role::None;
    std::string join_address = "127.0.0.1";
    osc::u16 port = 47624;
    osc::u32 local_source = 0;                 // host = 0, first client = 1
    std::vector<osc::u32> all_sources{0, 1};
    osc::u64 seed = 0xC0FFEE1234567890ull;      // shared RNG seed (host chooses)
    std::unique_ptr<osc::sim::MuxTransport> mux; // owns the TcpTransport
    osc::sim::TcpTransport* host_tcp = nullptr;  // non-owning alias; host only
    std::unique_ptr<LanLobby> lobby;             // lobby-phase handshake
    std::unique_ptr<osc::sim::LockstepSession> session; // built at game launch
    bool transport_ready = false;              // a transport exists, awaiting launch
    bool launched = false;                     // the lobby's match has been asked for

    bool active() const { return session != nullptr; }
    void reset();
};

MpNetState& mp_net_state();

// For the lobby. False when it fails.
bool mp_begin_host(osc::u16 port);
bool mp_begin_join(const std::string& address, osc::u16 port);

// The host: lets in who is waiting, and returns how many are connected.
int mp_poll_connections();

// Reads the network once. Once a frame.
void mp_pump();

LanLobby* mp_lobby();

// At the start of a match: the simulation runs in step with the others from now on. True if
// there is a network.
bool mp_attach_session(osc::sim::SimState& sim);

// Drop the lockstep session, which holds a reference to the sim, and keep the
// transport: a relaunch attaches a new session to it.
void mp_end_match();

// Back to the menu.
void mp_teardown();

} // namespace osc::lua
