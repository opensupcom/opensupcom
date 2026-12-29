#pragma once

#include "core/types.hpp"

#include <string>

namespace osc::sim {
class INetTransport;
}

namespace osc::lua {

// What the host tells a guest so that both play the same: the map and the seed.
struct LanSessionConfig {
    std::string scenario;
    osc::u64 seed = 0;
};

// The host offers the settings, the guest answers READY, and the host sends LAUNCH. Then both
// start the same match.
class LanLobby {
public:
    enum class Role { Host, Client };
    enum class State { Idle, Configured, Ready, LaunchReady };

    LanLobby(Role role, osc::sim::INetTransport& channel);

    // Sent with every poll() until a guest is ready. Does nothing for a guest.
    void set_host_config(const LanSessionConfig& cfg);

    // Only when a guest is ready.
    void request_launch();

    // Reads the messages. The host repeats its offer while nobody has answered.
    void poll();

    Role role() const { return role_; }
    State state() const { return state_; }
    bool launch_ready() const { return state_ == State::LaunchReady; }
    const LanSessionConfig& config() const { return config_; }
    bool has_config() const { return have_config_; }

private:
    void send_config();
    void send_ready();
    void send_launch();

    Role role_;
    osc::sim::INetTransport& channel_;
    State state_ = State::Idle;
    LanSessionConfig config_;
    bool have_config_ = false; // host: config set; client: config received
};

} // namespace osc::lua
