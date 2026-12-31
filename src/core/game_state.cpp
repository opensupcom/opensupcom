#include "core/game_state.hpp"

#include "core/frame_meter.hpp"
#include "core/game_profile.hpp"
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
        game_over_ = end_asked_ = false;
        set_game_speed(0);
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

int GameStateManager::fastest() { return faf_speed_without_end() ? 50 : 10; }

void GameStateManager::set_game_speed(int steps) {
    game_speed_ = kept_speed_ = steps;
    noted_seconds_ = 0;
    noted_played_ = noted_dropped_ = 0;
}

bool GameStateManager::ask_game_speed(int steps) {
    if (!speed_adjustable_) return false;
    set_game_speed(std::clamp(steps, -10, fastest()));
    spdlog::info("Game speed: {:+d}", game_speed_);
    return true;
}

void GameStateManager::set_speed_option(const std::string& option) {
    set_game_speed(option == "fast" ? 4 : 0);
    speed_adjustable_ = option == "adjustable";
}

void GameStateManager::note_ticks(f64 seconds, int played, int dropped) {
    noted_seconds_ += seconds;
    noted_played_ += played;
    noted_dropped_ += dropped;
    if (noted_seconds_ < 1) return;
    // Only what was dropped makes it less: a slow game has seconds without a tick.
    kept_speed_ = noted_dropped_ == 0
                      ? game_speed_
                      : static_cast<int>(std::floor(10 * std::log10(std::max(noted_played_, 1) /
                                                                    (noted_seconds_ * 10))));
    noted_seconds_ = 0;
    noted_played_ = noted_dropped_ = 0;
}

void GameStateManager::call_setup_ui(lua_State* ui_L) {
    // A function of the module, see call_uimain_fn in the header.
    core::call_setup_ui(ui_L);
}

} // namespace osc
