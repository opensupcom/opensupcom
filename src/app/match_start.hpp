#pragma once
///
/// The start of a match, for whoever asks: the lobby, RestartSession(), a LAN
/// host, --map. Its end is teardown_match, in session_runtime.hpp.
///
#include "core/result.hpp"
#include "lua/session_config.hpp"

#include <functional>
#include <string>

namespace osc {

struct BootContext;
struct Replay;
namespace renderer {
class Renderer;
} // namespace renderer
namespace ui {
class InputHandler;
} // namespace ui

/// Where a match is seen and heard from. All of it may be missing.
struct MatchView {
    renderer::Renderer* renderer = nullptr;
    ui::InputHandler* input = nullptr;
    /// Draw a frame of the loading screen: the start is one long call.
    std::function<void()> progress = {};
    /// The new sim's Lua state is complete, and the interface not built yet.
    std::function<void(lua::LuaState&)> sim_ready = {};
};

/// The sim half: a SimState in ctx.sim_lua_state, which has the blueprints and
/// nothing else, the map, the armies, the shipped simInit.lua and the session.
/// With `replay` it is the match of that recording, whose head has `config` too: it has its
/// seed, whoever sits here only watches, and it is not recorded once more (app/replay.hpp).
Result<void> start_sim(const BootContext& ctx, const lua::SessionConfig& config,
                       const MatchView& view = {}, const Replay* replay = nullptr);

/// What the interface and the window have to know about the sim that has started.
void show_match(const BootContext& ctx, const lua::SessionConfig& config,
                const MatchView& view = {});

/// A new match in a new sim Lua state, after the old one is gone: both halves. `replay` as for
/// start_sim.
Result<void> launch_match(const BootContext& ctx, const lua::SessionConfig& config,
                          const MatchView& view = {}, const Replay* replay = nullptr);
/// The same on this map, with what a script has asked for last (LaunchSinglePlayerSession).
Result<void> launch_match(const BootContext& ctx, const std::string& scenario,
                          const MatchView& view = {});

/// From what is on the screen into this match, as a player sees it: that goes, the loading
/// screen, the match, its interface. If it does not start, the main menu, with the reason, and
/// false. `replay` as for start_sim.
bool enter_match(const BootContext& ctx, const lua::SessionConfig& config, const MatchView& view = {},
                 const Replay* replay = nullptr);

/// The frame loop's half of a LAN lobby, before the match: the handshake with the
/// other side and, when both are ready, the launch. Without a lobby, nothing.
void serve_lan_lobby(const BootContext& ctx);

/// The frame loop's half of LaunchSinglePlayerSession, RestartSession and LaunchReplaySession: tear
/// down what is there, start the match, build its interface. If that fails, or they
/// asked for a mission or for multiplayer, or have left the screen empty, the main menu,
/// with the reason. True when something was done.
bool serve_launch_request(const BootContext& ctx, const MatchView& view);

} // namespace osc
