#include "app/session_runtime.hpp"

#include "app/app_runtime.hpp"
#include "app/memory_census.hpp"
#include "app/replay.hpp"
#include "boot_context.hpp"
#include "lua/deprecated_bindings.hpp"   // set_vm_name
#include "lua/lan_dialog_ui.hpp"
#include "lua/loader_trace.hpp"          // set_vm_instance
#include "lua/moho_bindings.hpp"
#include "lua/mp_net_state.hpp"
#include "renderer/emitter_blueprint.hpp"
#include "sim/sim_callback_queue.hpp"
#include "ui/build_in_hand.hpp"
#include "ui/saved_options.hpp"

#include <spdlog/spdlog.h>

extern "C" {
#include <lua.h>
#include <lauxlib.h>
}

namespace osc {
namespace {

constexpr const char* kFreshGlobals = "__osc_fresh_globals";
constexpr const char* kFreshFields = "__osc_fresh_fields";
constexpr const char* kUserSession = "__osc_user_session";

template <typename T>
T* registry_pointer(lua_State* L, const char* key) {
    lua_pushstring(L, key);
    lua_rawget(L, LUA_REGISTRYINDEX);
    auto* p = static_cast<T*>(lua_touserdata(L, -1));
    lua_pop(L, 1);
    return p;
}

void set_registry_nil(lua_State* L, const char* key) {
    lua_pushstring(L, key);
    lua_pushnil(L);
    lua_rawset(L, LUA_REGISTRYINDEX);
}

/// The tables of fields that the values of a type share (luaT_shared in the vendored
/// ltm.c), one after another. The scripts of a match write there: vanilla's
/// commandmode.lua into `false`, multifunction.lua into a function.
constexpr int kSharedTables = 7;
void push_shared_table(lua_State* L, int which) {
    switch (which) {
    case 0: lua_pushnil(L); break;
    case 1: lua_pushboolean(L, 0); break;
    case 2: lua_pushnumber(L, 0); break;
    case 3: lua_pushstring(L, ""); break;
    case 4: lua_pushlightuserdata(L, nullptr); break;
    case 5: lua_pushcfunction(L, [](lua_State*) { return 0; }); break;
    default: luaL_loadbuffer(L, "", 0, "=nothing"); break;
    }
    lua_getmetatable(L, -1);
    lua_remove(L, -2);
}

void push_copy(lua_State* L, int table) {
    lua_newtable(L);
    const int copy = lua_gettop(L);
    for (lua_pushnil(L); lua_next(L, table) != 0;) {
        lua_pushvalue(L, -2);
        lua_insert(L, -2);
        lua_rawset(L, copy);
    }
}

/// Drop the fields that were added, then put the changed ones back.
void put_back(lua_State* L, int table, int fresh) {
    for (lua_pushnil(L); lua_next(L, table) != 0;) {
        lua_pop(L, 1);
        lua_pushvalue(L, -1);
        lua_rawget(L, fresh);
        const bool added = lua_isnil(L, -1);
        lua_pop(L, 1);
        if (added) {
            lua_pushvalue(L, -1); // clearing a visited field is allowed
            lua_pushnil(L);
            lua_rawset(L, table);
        }
    }
    for (lua_pushnil(L); lua_next(L, fresh) != 0;) {
        lua_pushvalue(L, -2);
        lua_insert(L, -2);
        lua_rawset(L, table);
    }
}

/// The other end of begin_user_session: the user state is as userInit.lua left
/// it. False when no match had begun, and nothing was touched.
bool end_user_session(lua_State* L) {
    const int top = lua_gettop(L);
    lua_pushstring(L, kUserSession);
    lua_rawget(L, LUA_REGISTRYINDEX);
    lua_pushstring(L, kFreshGlobals);
    lua_rawget(L, LUA_REGISTRYINDEX);
    const int fresh = lua_gettop(L);
    if (!lua_toboolean(L, fresh - 1) || !lua_istable(L, fresh)) {
        lua_settop(L, top);
        return false;
    }
    if (auto* threads = registry_pointer<sim::ThreadManager>(
            L, "__osc_ui_thread_manager"))
        threads->kill_forked_since(0);

    // Every module, the menu's included. Modules keep lists of each other's
    // callbacks (uiutil.lua's layout functions are one), so dropping only what
    // the match imported leaves the menu calling into it.
    lua_pushstring(L, "__modules");
    lua_rawget(L, LUA_GLOBALSINDEX);
    if (lua_istable(L, -1)) {
        const int modules = lua_gettop(L);
        for (lua_pushnil(L); lua_next(L, modules) != 0;) {
            lua_pop(L, 1);
            lua_pushvalue(L, -1); // clearing a visited field is allowed
            lua_pushnil(L);
            lua_rawset(L, modules);
        }
    }
    lua_settop(L, fresh);

    put_back(L, LUA_GLOBALSINDEX, fresh);
    lua_pushstring(L, kFreshFields);
    lua_rawget(L, LUA_REGISTRYINDEX);
    const int fields = lua_gettop(L);
    for (int i = 0; lua_istable(L, fields) && i < kSharedTables; ++i) {
        push_shared_table(L, i);
        lua_rawgeti(L, fields, i + 1);
        put_back(L, fields + 1, fields + 2);
        lua_settop(L, fields);
    }

    // What the engine itself holds for those scripts.
    for (const char* key :
         {kUserSession, "__osc_chat_waiting", "__osc_extra_select", "__osc_build_template",
          "__osc_console_receivers", "__osc_team_colors", "__osc_army_team_colors"})
        set_registry_nil(L, key);
    lua_settop(L, top);
    return true;
}

} // namespace

void remember_fresh_user_state(lua_State* L) {
    lua_pushstring(L, kFreshGlobals);
    push_copy(L, LUA_GLOBALSINDEX);
    lua_rawset(L, LUA_REGISTRYINDEX);
    lua_pushstring(L, kFreshFields);
    lua_newtable(L);
    const int fields = lua_gettop(L);
    for (int i = 0; i < kSharedTables; ++i) {
        push_shared_table(L, i);
        push_copy(L, fields + 1);
        lua_rawseti(L, fields, i + 1);
        lua_settop(L, fields);
    }
    lua_rawset(L, LUA_REGISTRYINDEX);
}

void begin_user_session(lua_State* L) {
    lua_pushstring(L, kUserSession);
    lua_pushboolean(L, 1);
    lua_rawset(L, LUA_REGISTRYINDEX);
}

void publish_uimain(lua::LuaState& ui) {
    auto r = ui.do_string(R"(
        local uimain = import('/lua/ui/uimain.lua')
        for k, v in pairs(uimain) do
            if type(v) == 'function' and k ~= 'import' then
                rawset(_G, k, v)
            end
        end
    )");
    if (r) spdlog::info("Loaded /lua/ui/uimain.lua via import");
    else spdlog::warn("uimain.lua error: {}", r.error().message);
}

void release_match(std::unique_ptr<lua::LuaState>& sim_lua_state,
                   std::unique_ptr<sim::SimState>& sim_state,
                   blueprints::BlueprintStore& store, lua_State* ui_L,
                   renderer::Renderer* renderer, ui::InputHandler* input) {
    if (renderer) renderer->clear_scene(); // waits for the GPU
    lua::mp_end_match();
    // Everything that could still name the sim lets go before it goes.
    set_registry_nil(ui_L, "osc_sim_state");
    lua_pushstring(ui_L, "__osc_hover_entity_id");
    lua_pushnumber(ui_L, 0);
    lua_rawset(ui_L, LUA_REGISTRYINDEX);
    if (input) input->set_selected({});
    ui::build_in_hand(ui_L) = {};
    // The mixer outlives this match; the loops its units were playing do not.
    if (auto* sound = registry_pointer<audio::SoundManager>(ui_L, "osc_sound_manager")) sound->end_match();
    sim_state.reset();
    sim_lua_state.reset();
    renderer::match_emitter_blueprints().clear();
    // The store keeps references into the state that just closed.
    store.rebind(nullptr);
}

void teardown_match(const BootContext& ctx, renderer::Renderer* renderer,
                    ui::InputHandler* input) {
    lua_State* L = ctx.ui_lua_state.raw();
    const bool played = ctx.sim_state != nullptr;
    if (played) log_memory(ctx, renderer, "at the end of a match");
    // Retail's order: the interface first, while the sim it reads is there.
    ctx.wld_provider.destroy_game_interface(L);
    ui::clear_screens(L);
    ctx.wld_provider.reset_for_restart(L);
    if (end_user_session(L)) {
        lua::bind_root_frame_class(ctx.ui_lua_state); // with the new modules
        publish_uimain(ctx.ui_lua_state);
        ui::offer_device_options(L);
    }
    if (auto* sound =
            registry_pointer<audio::SoundManager>(L, "osc_sound_manager")) {
        sound->stop_all();
        // What gamemain.lua has stopped with the pause, for its OnResume does not come any more.
        if (ctx.game_state_mgr.paused_by() != 0)
            for (const char* category : {"World", "Music", "VO"}) sound->set_category_paused(category, false);
    }
    if (ctx.replays) ctx.replays->player.reset();
    lua::reset_ui_scenario_info(L, true);
    ctx.ui_registry.set_playable_rect(std::nullopt);
    release_match(ctx.sim_lua_state, ctx.sim_state, ctx.store, L, renderer,
                  input);
    // Orders to units that are gone. What the next match's interface sends while it
    // is built stays for the new sim.
    if (auto* queue = registry_pointer<sim::SimCallbackQueue>(L, "__osc_sim_callback_queue"))
        (void)queue->drain();
    ctx.game_state_mgr.set_game_over(false);
    ctx.game_state_mgr.set_paused(false);
    if (played) log_memory(ctx, renderer, "after a match");
}

void end_session(const BootContext& ctx, renderer::Renderer* renderer,
                 ui::InputHandler* input) {
    spdlog::info("Ending the session...");
    lua_State* L = ctx.ui_lua_state.raw();
    teardown_match(ctx, renderer, input);
    lua::mp_teardown();
    // The state first: SetupUI picks the skin, and uiutil.lua asks
    // SessionIsActive() before it draws a world border.
    ctx.game_state_mgr.transition_to(GameState::FRONT_END, nullptr);
    core::call_setup_ui(L);
    core::call_uimain_fn(L, "StartFrontEndUI");
    if (ctx.lan) lua::show_lan_dialog(L);
    spdlog::info("=== Back in the main menu ===");
}

bool serve_exit_request(const BootContext& ctx, renderer::Renderer* renderer,
                        ui::InputHandler* input) {
    lua_State* L = ctx.ui_lua_state.raw();
    lua_pushstring(L, "__osc_exit_game_requested");
    lua_rawget(L, LUA_REGISTRYINDEX);
    const bool asked = lua_toboolean(L, -1) != 0;
    lua_pop(L, 1);
    if (!asked) return false;
    set_registry_nil(L, "__osc_exit_game_requested");
    end_session(ctx, renderer, input);
    return true;
}

SessionRuntime::SessionRuntime()
    : sim_lua_state_(std::make_unique<lua::LuaState>()) {
    lua::set_vm_name(sim_lua_state_->raw(), "sim");
    // Each has modules of its own, so each has a name in the log of loads.
    lua::set_vm_instance(sim_lua_state_->raw(), "sim#1");
    store_ = std::make_unique<blueprints::BlueprintStore>(sim_lua_state_->raw());
}

} // namespace osc
