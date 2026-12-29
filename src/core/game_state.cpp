#include "core/game_state.hpp"

#include "core/frame_meter.hpp"
#include "lua/deprecated_bindings.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <cmath>

extern "C" {
#include <lua.h>
#include <lauxlib.h>
}

namespace osc {

const char* game_state_to_string(GameState s) {
    switch (s) {
    case GameState::INIT:      return "init";
    case GameState::FRONT_END: return "front-end";
    case GameState::LOADING:   return "loading";
    case GameState::GAME:      return "game";
    case GameState::SCORE:     return "score";
    }
    return "unknown";
}

void GameStateManager::stamp_phase(lua_State* ui_L) const {
    // So that the log of old bindings tells the start from a match.
    const char* name = game_state_to_string(state_);
    if (ui_L) lua::set_deprecation_phase(ui_L, name);
    if (sim_L_resolver_) {
        if (lua_State* sim_L = sim_L_resolver_())
            lua::set_deprecation_phase(sim_L, name);
    }
}

bool GameStateManager::transition_to(GameState new_state, lua_State* ui_L) {
    if (new_state == state_) {
        // Also when the state is the same: a new Lua state has to get it as well.
        stamp_phase(ui_L);
        return true;
    }
    spdlog::info("GameState: {} -> {}", game_state_to_string(state_),
                 game_state_to_string(new_state));
    if (ui_L) call_setup_ui(ui_L);
    // The performance overlay belongs to the match, as the original's lists do.
    if (new_state == GameState::FRONT_END || new_state == GameState::LOADING)
        FrameMeter::instance().show(FrameMeter::Show::Nothing);
    state_ = new_state;
    stamp_phase(ui_L);
    if (new_state == GameState::GAME) {
        paused_ = false;
        game_over_ = false;
        game_speed_ = 0;
        speed_adjustable_ = true;
    }
    return true;
}

void GameStateManager::set_paused(bool p, lua_State* ui_L) {
    if (paused_ == p) return;
    paused_ = p;
    if (ui_L) {
        lua_pushstring(ui_L, p ? "OnPause" : "OnResume");
        lua_rawget(ui_L, LUA_GLOBALSINDEX);
        if (lua_isfunction(ui_L, -1)) {
            if (lua_pcall(ui_L, 0, 0, 0) != 0) {
                spdlog::warn("{} error: {}", p ? "OnPause" : "OnResume",
                             lua_tostring(ui_L, -1));
                lua_pop(ui_L, 1);
            }
        } else {
            lua_pop(ui_L, 1);
        }
    }
}

f64 GameStateManager::speed() const { return std::pow(10.0, game_speed_ / 10.0); }

bool GameStateManager::ask_game_speed(int steps) {
    if (!speed_adjustable_) return false;
    game_speed_ = std::clamp(steps, -10, 10);
    spdlog::info("Game speed: {:+d}", game_speed_);
    return true;
}

void GameStateManager::set_speed_option(const std::string& option) {
    game_speed_ = option == "fast" ? 4 : 0;
    speed_adjustable_ = option == "adjustable";
}

void GameStateManager::call_setup_ui(lua_State* ui_L) {
    // A function of the module, see call_uimain_fn in the header.
    core::call_setup_ui(ui_L);
}

} // namespace osc
