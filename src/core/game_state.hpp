#pragma once

#include <algorithm>
#include <functional>
#include <string>
#include <utility>

#include "core/types.hpp"
#include "lua/smoke_test.hpp"
#include <spdlog/spdlog.h>

extern "C" {
#include <lua.h>
#include <lauxlib.h>
}

namespace osc {

enum class GameState : u8 {
    INIT,
    FRONT_END,
    LOADING,
    GAME,
    SCORE,
};

const char* game_state_to_string(GameState s);

class GameStateManager {
public:
    GameState current() const { return state_; }
    bool transition_to(GameState new_state, lua_State* ui_L);

    /// The simulation's state hears of the phase too. A function and not a pointer, because
    /// that state is made anew for each match; null when there is none.
    void set_sim_state_resolver(std::function<lua_State*()> resolver) {
        sim_L_resolver_ = std::move(resolver);
    }
    /// The match stands, by a player's pause or because it is over.
    bool paused() const { return paused_; }
    void set_paused(bool p);
    /// SessionRequestPause of the player with that number among those who give orders, from 1; 0 is
    /// somebody who watches a replay. Nothing happens in a pause, and without a timeout left
    /// (exe 0x0074fd20).
    void ask_pause(int source);
    /// Who has paused, 0 for nobody (exe 0x0074ee8f). A pause while a replay is watched is nobody's: it
    /// does not reach the original's simulation (exe 0x0089a0f7).
    int paused_by() const { return paused_ ? paused_by_ : 0; }
    /// How often the player here may pause yet, -1 for as often as they like.
    int timeouts() const { return timeouts_; }
    void set_timeouts(int timeouts) { timeouts_ = timeouts; }
    /// The game speed as the original counts it: whole steps from -10 to fastest(), and ten steps
    /// are ten times as fast (Moho 0x1014a3d0).
    int game_speed() const { return game_speed_; }
    f64 speed() const;
    /// 10, and in FAF 50.
    static int fastest();
    /// False: this match has its one speed (the client manager's request, exe 0x00545064).
    bool ask_game_speed(int steps);
    /// What this machine has kept of game_speed() in the last second, in the same steps.
    int kept_speed() const { return std::min(kept_speed_, game_speed_); }
    /// Tells it: in `seconds` so many ticks were played, and so many more would have been due.
    void note_ticks(f64 seconds, int played, int dropped);
    /// The lobby's option GameSpeed: "fast" is four steps up, and only "adjustable" can be
    /// changed (Moho 0x1038cca2).
    void set_speed_option(const std::string& option);
    /// SessionEndGame. The frame loop asks for it once.
    void ask_to_end() { end_asked_ = true; }
    bool take_end() { return std::exchange(end_asked_, false); }
    bool game_over() const { return game_over_; }
    void set_game_over(bool v) { game_over_ = v; }

private:
    GameState state_ = GameState::INIT;
    std::function<lua_State*()> sim_L_resolver_;  // see set_sim_state_resolver
    bool paused_ = false;
    int paused_by_ = 0;
    int timeouts_ = -1;
    bool game_over_ = false;
    bool end_asked_ = false;
    void set_game_speed(int steps);
    int game_speed_ = 0;
    int kept_speed_ = 0;
    f64 noted_seconds_ = 0;
    int noted_played_ = 0, noted_dropped_ = 0;
    bool speed_adjustable_ = true; // until a lobby says otherwise
    /// Tells both Lua states the phase for the log of old bindings. Safe to call again, which
    /// is how a new state gets it.
    void stamp_phase(lua_State* ui_L) const;
    static void call_setup_ui(lua_State* ui_L);
};

} // namespace osc

// For main.cpp.
namespace osc::core {

// The module of the match's interface. Its functions are not in _G but in the module, so the
// engine calls them there.
inline constexpr const char* kGameMainModule = "/lua/ui/game/gamemain.lua";

// __modules[module_path][name]. False and nothing pushed without that module.
inline bool push_module_value(lua_State* L, const char* module_path,
                              const char* name) {
    lua_pushstring(L, "__modules");
    lua_rawget(L, LUA_GLOBALSINDEX);          // __modules (or nil)
    if (!lua_istable(L, -1)) { lua_pop(L, 1); return false; }
    lua_pushstring(L, module_path);
    lua_rawget(L, -2);                         // module env (or nil)
    lua_remove(L, -2);                         // drop __modules
    if (!lua_istable(L, -1)) { lua_pop(L, 1); return false; }
    lua_pushstring(L, name);
    lua_rawget(L, -2);                         // module[name]
    lua_remove(L, -2);                         // drop module env
    return true;
}

// The same, and false as well if it is no function.
inline bool push_module_fn(lua_State* L, const char* module_path,
                           const char* name) {
    if (!push_module_value(L, module_path, name)) return false;
    if (lua_isfunction(L, -1)) return true;
    lua_pop(L, 1);
    return false;
}

// A function of gamemain.lua, else a global one of that name.
inline bool push_gamemain_or_global(lua_State* L, const char* name) {
    if (push_module_fn(L, kGameMainModule, name)) return true;
    lua_pushstring(L, name);
    lua_rawget(L, LUA_GLOBALSINDEX);
    if (lua_isfunction(L, -1)) return true;
    lua_pop(L, 1);
    return false;
}

// The module where the interface begins. Retail loads it and calls SetupUI and StartGameUI on
// what it returns (Moho 0x10403560).
inline constexpr const char* kUIMainModule = "/lua/ui/uimain.lua";

// Loads the module if it is not there yet, as retail does at each such call (exe 0x004d9d50).
inline bool push_imported_fn(lua_State* L, const char* module_path, const char* name) {
    if (push_module_fn(L, module_path, name)) return true;
    lua_pushstring(L, "import");
    lua_rawget(L, LUA_GLOBALSINDEX);
    if (!lua_isfunction(L, -1)) {
        lua_pop(L, 1);
        return false;
    }
    lua_pushstring(L, module_path);
    if (lua_pcall(L, 1, 0, 0) != 0) {
        const char* raw = lua_tostring(L, -1);
        spdlog::warn("import('{}') error: {}", module_path,
                     raw ? raw : "(unknown error)");
        lua_pop(L, 1);
        return false;
    }
    return push_module_fn(L, module_path, name);
}

// A match from --map has no menu that would have loaded it.
inline bool push_uimain_module_fn(lua_State* L, const char* name) {
    return push_imported_fn(L, kUIMainModule, name);
}

// Calls a function of uimain.lua, or a global one of that name. Without SetupUI there would be
// no skin and no picture would be found.
inline void call_uimain_fn(lua_State* L, const char* name);

inline void call_lua_global(lua_State* L, const char* name) {
    lua_pushstring(L, name);
    lua_rawget(L, LUA_GLOBALSINDEX);
    if (lua_isfunction(L, -1)) {
        if (lua_pcall(L, 0, 0, 0) != 0) {
            const char* raw = lua_tostring(L, -1);
            std::string err = raw ? raw : "(unknown error)";
            spdlog::warn("{} error: {}", name, err);
            auto* harness = osc::lua::SmokeTestHarness::active_instance();
            if (harness) {
                harness->record(osc::lua::SmokeCategory::PcallError, err, name);
            }
            lua_pop(L, 1);
        }
    } else {
        lua_pop(L, 1);
    }
}

inline void call_setup_ui(lua_State* L) { call_uimain_fn(L, "SetupUI"); }
inline void call_start_game_ui(lua_State* L) {
    call_uimain_fn(L, "StartGameUI");
}

inline void call_uimain_fn(lua_State* L, const char* name) {
    if (push_uimain_module_fn(L, name)) {
        if (lua_pcall(L, 0, 0, 0) != 0) {
            const char* raw = lua_tostring(L, -1);
            std::string err = raw ? raw : "(unknown error)";
            spdlog::warn("Error running '{}:{}': {}", kUIMainModule, name,
                         err);
            auto* harness = osc::lua::SmokeTestHarness::active_instance();
            if (harness) {
                harness->record(osc::lua::SmokeCategory::PcallError, err,
                                name);
            }
            lua_pop(L, 1);
        }
        return;
    }
    call_lua_global(L, name);
}

// It switches on the sounds of the world and the music, builds the score panel, and selects the
// commander.
inline void call_on_first_update(lua_State* L) {
    if (!push_gamemain_or_global(L, "OnFirstUpdate")) return;
    if (lua_pcall(L, 0, 0, 0) != 0) {
        const char* raw = lua_tostring(L, -1);
        std::string err = raw ? raw : "(unknown error)";
        spdlog::warn("OnFirstUpdate error: {}", err);
        auto* harness = osc::lua::SmokeTestHarness::active_instance();
        if (harness)
            harness->record(osc::lua::SmokeCategory::PcallError, err,
                            "OnFirstUpdate");
        lua_pop(L, 1);
    }
}

/// OnBeat of gamemain.lua. False if there is none, as in the menu.
inline bool call_on_beat(lua_State* L, f64 dt) {
    // It runs what other scripts have registered with AddBeatFunction. Small tests may have a
    // global one.
    if (!push_gamemain_or_global(L, "OnBeat")) return false;
    lua_pushnumber(L, dt);
    if (lua_pcall(L, 1, 0, 0) != 0) {
        const char* raw = lua_tostring(L, -1);
        std::string err = raw ? raw : "(unknown error)";
        spdlog::warn("OnBeat error: {}", err);
        auto* harness = osc::lua::SmokeTestHarness::active_instance();
        if (harness) {
            harness->record(osc::lua::SmokeCategory::PcallError, err, "OnBeat");
        }
        lua_pop(L, 1);
    }
    return true;
}

} // namespace osc::core
