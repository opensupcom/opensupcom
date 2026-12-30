/// For the tests that give orders with the mouse: a match with its interface, a view of the world,
/// units and open ground.

#include "diagnostics/gates.hpp"
#include "diagnostics/main_helpers.hpp"

#include "app/match_start.hpp"
#include "boot_context.hpp"
#include "core/types.hpp"
#include "lua/lua_state.hpp"
#include "lua/session_config.hpp"
#include "map/footprint.hpp"
#include "map/pathfinder.hpp"
#include "map/pathfinding_grid.hpp"
#include "renderer/input_handler.hpp"
#include "sim/sim_state.hpp"
#include "sim/unit.hpp"
#include "sim/unit_command.hpp"
#include "ui/command_mode.hpp"
#include "ui/ui_control.hpp"
#include "ui/wld_ui_provider.hpp"
#include "ui/world_view.hpp"

extern "C" {
#include <lua.h>
}

#include <spdlog/spdlog.h>

#include <cstdio>
#include <string>

namespace osc::diagnostics {

/// The start of these tests, by launch_match for this scenario or this whole description. False
/// if it has failed, and the log says why.
template <typename Match>
static bool boot(const osc::BootContext& ctx, osc::renderer::InputHandler& input_handler,
                 const char* gate, const Match& match) {
    auto& ui_lua_state = ctx.ui_lua_state;
    auto& wld_provider = ctx.wld_provider;
    auto& sim_lua_state = ctx.sim_lua_state;

    input_handler.set_player_army(0);
    {
        lua_State* uL = ui_lua_state.raw();
        lua_pushstring(uL, "__osc_input_handler");
        lua_pushlightuserdata(uL, &input_handler);
        lua_rawset(uL, LUA_REGISTRYINDEX);
        if (sim_lua_state) {
            lua_State* sL = sim_lua_state->raw();
            lua_pushstring(sL, "__osc_input_handler");
            lua_pushlightuserdata(sL, &input_handler);
            lua_rawset(sL, LUA_REGISTRYINDEX);
        }
    }
    if (!started(osc::launch_match(ctx, match, {.input = &input_handler}))) {
        spdlog::error("[FAIL] {}: reload sequence failed", gate);
        return false;
    }
    wld_provider.create_game_interface(ui_lua_state.raw(), false);
    return order_path_reveal(ctx, input_handler, gate);
}

bool order_path_boot(const osc::BootContext& ctx, osc::renderer::InputHandler& input_handler,
                     const char* gate, const std::string& scenario) {
    return boot(ctx, input_handler, gate, scenario);
}

bool order_path_boot_endless(const osc::BootContext& ctx, osc::renderer::InputHandler& input_handler,
                             const char* gate) {
    osc::lua::SessionConfig config;
    config.scenario = "/maps/SCMP_039/SCMP_039_scenario.lua";
    config.ai_armies = {1};
    config.options.configured = true;
    config.options.set_string("Victory", "sandbox");
    return boot(ctx, input_handler, gate, config);
}

bool order_path_reveal(const osc::BootContext& ctx,
                       osc::renderer::InputHandler& input_handler,
                       const char* gate) {
    auto& ui_lua_state = ctx.ui_lua_state;
    auto& ui_registry = ctx.ui_registry;
    auto& ui_thread_manager = ctx.ui_thread_manager;
    auto& ui_frame_count = ctx.ui_frame_count;
    pump_ui_frames_with_controls(ui_lua_state, ui_thread_manager, ui_registry,
                                 480, ui_frame_count);
    auto ui_revealed = [&ui_lua_state]() {
        lua_State* uL = ui_lua_state.raw();
        int top = lua_gettop(uL);
        bool revealed = false;
        lua_pushstring(uL, "__modules");
        lua_rawget(uL, LUA_GLOBALSINDEX);
        if (lua_istable(uL, -1)) {
            lua_pushstring(uL, "/lua/ui/game/gamemain.lua");
            lua_rawget(uL, -2);
            if (lua_istable(uL, -1)) {
                lua_pushstring(uL, "gameUIHidden");
                lua_rawget(uL, -2);
                revealed = lua_isboolean(uL, -1) && !lua_toboolean(uL, -1);
            }
        }
        lua_settop(uL, top);
        return revealed;
    };
    auto load_complete = [&]() {
        return ui_revealed() && ui_registry.input_capture_top() == nullptr;
    };
    pump_ui_frames_realtime(ui_lua_state, ui_thread_manager, ui_registry, 10.0,
                            ui_frame_count, load_complete);
    if (!load_complete()) {
        spdlog::error("[FAIL] {}: UI never revealed", gate);
        return false;
    }
    if (!ctx.sim_state || !ctx.sim_lua_state) {
        spdlog::error("[FAIL] {}: no sim after reload (precondition)", gate);
        return false;
    }

    // About three seconds after the start a script selects the commander, which would undo our
    // own selection. That comes first.
    pump_ui_frames_realtime(ui_lua_state, ui_thread_manager, ui_registry, 20.0,
                            ui_frame_count, [&] {
                                return !input_handler.selected().empty();
                            });
    if (input_handler.selected().empty()) {
        spdlog::error("[FAIL] {}: the shipped start-up never selected the "
                      "commander", gate);
        return false;
    }
    input_handler.set_selected({});
    return true;
}

/// The world view that is not the minimap, with a camera that looks at (tx, tz).
osc::ui::WorldView* order_path_worldview(const osc::BootContext& ctx,
                                         osc::renderer::Camera& cam,
                                         osc::f32 tx, osc::f32 tz,
                                         const char* gate) {
    osc::ui::WorldView* wv = nullptr;
    for (auto& p : ctx.ui_registry.all()) {
        if (auto* c = dynamic_cast<osc::ui::WorldView*>(p.get())) {
            if (!c->is_minimap()) { wv = c; break; }
        }
    }
    if (!wv) {
        spdlog::error("[FAIL] {}: no WorldView control after "
                      "CreateGameInterface", gate);
        return nullptr;
    }
    cam.set_target(tx, tz);
    cam.set_distance(190.0f);
    cam.set_pitch(1.1f);
    wv->register_camera("WorldCamera", &cam);
    wv->set_viewport(1600, 900);
    if (ctx.sim_state->terrain()) wv->set_terrain(ctx.sim_state->terrain());
    return wv;
}

/// Create a unit for the focus army; 0 on failure.
osc::u32 order_path_spawn(osc::lua::LuaState& sim_lua_state, const char* bp,
                          osc::f32 x, osc::f32 z) {
    char chunk[512];
    std::snprintf(chunk, sizeof(chunk),
                  "local u = CreateUnit('%s', GetFocusArmy(), %f, "
                  "GetSurfaceHeight(%f, %f), %f, 0, 0, 0)\n"
                  "if not u then return 0 end\n"
                  "return u:GetEntityId()", bp, x, x, z, z);
    auto r = sim_lua_state.do_string(chunk);
    lua_State* sL = sim_lua_state.raw();
    osc::u32 id = (r && lua_isnumber(sL, -1))
                      ? static_cast<osc::u32>(lua_tonumber(sL, -1)) : 0;
    lua_settop(sL, 0);
    return id;
}

/// Open ground with `count` places in a row, or a row that ends in a lake would look like a
/// fault. The log says how many rows were tried.
bool order_path_open_row(osc::sim::SimState& sim, const char* bp, int count,
                         osc::f32& out_x0, osc::f32& out_z, int& tried) {
    tried = 0;
    for (osc::f32 z = 60.0f; z <= 460.0f; z += 8.0f) {
        for (osc::f32 x0 = 40.0f; x0 + count <= 460.0f; x0 += 4.0f) {
            ++tried;
            bool all = true;
            for (int i = 0; i < count && all; ++i)
                all = sim.can_build_at(bp, x0 + static_cast<osc::f32>(i) + 0.5f,
                                       z + 0.5f, 0, 0);
            if (all) { out_x0 = x0 + 0.5f; out_z = z + 0.5f; return true; }
        }
    }
    return false;
}

/// One place for a building, with 20 ogrids of open ground beside it.
bool order_path_open_site(osc::sim::SimState& sim, const char* bp,
                          osc::f32& out_x, osc::f32& out_z, int& tried) {
    tried = 0;
    for (osc::f32 z = 60.0f; z <= 460.0f; z += 8.0f) {
        for (osc::f32 x = 60.0f; x <= 460.0f; x += 4.0f) {
            ++tried;
            if (!sim.can_build_at(bp, x, z, 0, 0)) continue;
            bool approach = true;
            for (int i = 4; i <= 20 && approach; i += 4)
                approach = sim.can_build_at("ueb1101",
                                            x - static_cast<osc::f32>(i), z,
                                            0, 0);
            if (approach) { out_x = x; out_z = z; return true; }
        }
    }
    return false;
}

osc::sim::UnitCommand order_path_front(osc::sim::SimState& sim, osc::u32 id) {
    osc::sim::UnitCommand none;
    none.type = static_cast<osc::sim::CommandType>(0);
    auto* e = sim.entity_registry().find(id);
    if (!e || !e->is_unit()) return none;
    const auto& q = static_cast<osc::sim::Unit*>(e)->command_queue();
    return q.empty() ? none : q.front();
}

std::string order_path_cmd_name(osc::sim::CommandType t) {
    std::string n = osc::ui::command_type_name(t);
    return n.empty() ? std::string("<empty queue>") : n;
}

/// Could a tank stand there?
bool tank_ground(const osc::map::PathfindingGrid& grid, int x, int z) {
    osc::map::Footprint tank;
    tank.caps = osc::map::kLayerLand;
    tank.max_slope = 0.75f;
    tank.max_water_depth = 0.05f;
    return grid.may_stand(tank, {x, z});
}

} // namespace osc::diagnostics
