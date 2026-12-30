#pragma once
/// What the tests that run inside the program get from main(): references only, it owns
/// nothing. The renderer is not among them, since most of these runs have none.
#include <memory>
#include <optional>
#include <string>

#include "blueprints/blueprint_store.hpp"
#include "core/game_state.hpp"
#include "core/types.hpp"
#include "lua/init_loader.hpp"
#include "lua/lua_state.hpp"
#include "lua/scenario_loader.hpp"
#include "lua/session_config.hpp"
#include "sim/sim_state.hpp"
#include "sim/thread_manager.hpp"
#include "ui/ui_control.hpp"
#include "ui/wld_ui_provider.hpp"
#include "vfs/virtual_file_system.hpp"

namespace osc::audio { class SoundManager; }

namespace osc {

struct NextStart;
struct ReplayScreen;

struct BootContext {
    // -- As long as the program --
    const lua::InitConfig& config;
    vfs::VirtualFileSystem& vfs;
    lua::InitLoader& loader;

    /// Two of them, one for each Lua state.
    blueprints::BlueprintStore& store;
    blueprints::BlueprintStore& ui_store;

    /// The interface's state, which stays for all matches.
    lua::LuaState& ui_lua_state;
    ui::UIControlRegistry& ui_registry;
    ui::WldUIProvider& wld_provider;
    sim::ThreadManager& ui_thread_manager;
    u32& ui_frame_count;
    GameStateManager& game_state_mgr;

    // -- As long as a match --

    /// The pointers themselves, because a new match puts others there.
    std::unique_ptr<lua::LuaState>& sim_lua_state;
    std::unique_ptr<sim::SimState>& sim_state;
    lua::ScenarioMetadata& scenario_meta;
    const std::string& map_path;
    u32 tick_count;
    /// For the log: how kills are counted.
    bool deathstats_probe = false;

    // -- The same for every match of this run --
    std::optional<u64> seed = {}; // --seed
    bool fog_on = true;           // no --no-fow
    bool lan = false;             // --lan: the menu leads to multiplayer
    /// What --map has started, for RestartSession(): it has no lobby to ask.
    const lua::SessionConfig* command_line_match = nullptr;
    audio::SoundManager* sound_manager = nullptr;
    std::string game = {};        // whose files are played, "FAF 3836"
    std::string record_file = {}; // --record
    ReplayScreen* replays = nullptr; // what a window plays from files (app/replay.hpp)
    NextStart* next_start = nullptr; // what comes after this run (app/next_start.hpp)
};

} // namespace osc
