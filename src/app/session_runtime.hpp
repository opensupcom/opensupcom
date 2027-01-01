#pragma once
/// What lives as long as a match: the simulation's Lua state, its blueprints, the simulation
/// and what the map says. Everything that lives longer is in AppRuntime. The store has to be
/// destroyed before the Lua state, hence the order of the members.
#include <memory>
#include <string>

#include "blueprints/blueprint_store.hpp"
#include "core/types.hpp"
#include "lua/lua_state.hpp"
#include "lua/scenario_loader.hpp"
#include "sim/sim_state.hpp"

namespace osc {

struct BootContext;
namespace renderer {
class Renderer;
} // namespace renderer
namespace ui {
class InputHandler;
} // namespace ui

// ---- one match, from start to end ------------------------------------------
//
// Retail ends a match in one place, WLD_Teardown (exe 0x00892470), and reaches
// it from three: the launch of a new one (0x00891b2a), a restart (0x008925e0)
// and ExitGame(). ExitGame() itself only sets the session state to 8
// (0x00844e41); the next frame finds it there and runs WLD_Teardown, then
// UI_StartFrontEnd (0x00892787). These are those pieces.

/// Remember the user Lua state as userInit.lua leaves it. Once, at boot.
///
/// Retail gives every match a user state of its own (SessionInit.lua) and throws
/// it away with the match. We have one for everything, so when a match ends its
/// globals, modules and threads have to be taken out again.
void remember_fresh_user_state(lua_State* ui_L);

/// A match has begun in the user state; teardown_match has something to undo.
void begin_user_session(lua_State* ui_L);

/// Import uimain.lua and put its functions where the engine calls them.
/// Importing once keeps its relative imports and its callback lists whole: a
/// later import('/lua/ui/uimain.lua') is the same module.
void publish_uimain(lua::LuaState& ui);

/// Free what belongs to the match: renderer scene, lockstep session, sim, sim
/// Lua state, and every pointer to them in the user state. Safe when there is
/// none. `renderer` and `input` may be null (headless).
void release_match(std::unique_ptr<lua::LuaState>& sim_lua_state,
                   std::unique_ptr<sim::SimState>& sim_state,
                   blueprints::BlueprintStore& store, lua_State* ui_L,
                   renderer::Renderer* renderer, ui::InputHandler* input);

/// WLD_Teardown: the match and its interface are gone, the network transport
/// and the lobby's data are not.
void teardown_match(const BootContext& ctx, renderer::Renderer* renderer,
                    ui::InputHandler* input);

/// WLD_Teardown and UI_StartFrontEnd: back to the main menu.
void end_session(const BootContext& ctx, renderer::Renderer* renderer,
                 ui::InputHandler* input);

/// The frame loop's half of ExitGame(). True when a script had asked and the
/// session has been ended.
bool serve_exit_request(const BootContext& ctx, renderer::Renderer* renderer,
                        ui::InputHandler* input);

class SessionRuntime {
public:
    /// The state and its blueprints. The simulation comes later, because it needs the map.
    SessionRuntime();

    lua::LuaState& sim_lua_state() { return *sim_lua_state_; }
    lua::LuaState* sim_lua_state_ptr() { return sim_lua_state_.get(); }

    /// The pointer itself, because a new match puts another state there.
    std::unique_ptr<lua::LuaState>& sim_lua_state_owner() {
        return sim_lua_state_;
    }

    blueprints::BlueprintStore& store() { return *store_; }

    std::unique_ptr<sim::SimState>& sim_state_owner() { return sim_state_; }
    sim::SimState* sim_state() { return sim_state_.get(); }

    lua::ScenarioMetadata& scenario_meta() { return scenario_meta_; }

private:
    // Destroyed in the reverse order: store_ before the state.
    std::unique_ptr<lua::LuaState> sim_lua_state_;
    std::unique_ptr<blueprints::BlueprintStore> store_;
    std::unique_ptr<sim::SimState> sim_state_;
    lua::ScenarioMetadata scenario_meta_;
};

} // namespace osc
