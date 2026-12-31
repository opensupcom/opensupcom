#pragma once

struct lua_State;

namespace osc::audio { class SoundManager; }
namespace osc::sim { class SimState; }
namespace osc::lua { class LuaState; }
namespace osc::ui { class UIControlRegistry; }
namespace osc::vfs { class VirtualFileSystem; }
namespace osc::blueprints { class BlueprintStore; }

namespace osc::test {

/// What all of them get.
struct TestContext {
    sim::SimState& sim;
    lua::LuaState& lua_state;
    lua_State* L;
    vfs::VirtualFileSystem& vfs;
    blueprints::BlueprintStore& store;
    audio::SoundManager* sound = nullptr;
};

// diagnostics/suite_tools.cpp
/// Fails if a thread of the scripts has died since the last time, and counts from 0 again.
/// Returns how many. The game itself goes on without them.
int check_thread_errors(sim::SimState& sim, const char* label);
/// Weapons and the AI's queries go by what an army knows of. A test about
/// something else gives the army a marker that finds everything on the map.
void watch_everything(sim::SimState& sim, int army, const char* sense = "Omni");

// diagnostics/path_suite.cpp
/// Paths, and a wall to walk round. Returns the number of failures, like all below.
int test_path(TestContext& ctx);
/// Every unit has the footprint that retail would choose. A part of --path-test
/// (OSC_FOOTPRINT_CENSUS).
int test_footprints(TestContext& ctx);
/// Units on land and water stay on the map.
int test_mapbounds(TestContext& ctx);

// diagnostics/sim_script_suite.cpp
/// Runs one Lua file of tests/sim_scripts. A part of --path-test (OSC_SIM_SCRIPT).
int test_sim_script(TestContext& ctx, const char* path);

// diagnostics/ai_suite.cpp
/// Threats, as the AI asks for them.
int test_threat(TestContext& ctx);
int test_platoon(TestContext& ctx);
/// The AI builds only where it may, and when it is there.
int test_buildsite(TestContext& ctx);

// diagnostics/aircraft_suite.cpp
// The wrecks of aircraft.
int test_airwreck(TestContext& ctx);
/// No aircraft stands still in the air.
int test_airmove(TestContext& ctx);

// diagnostics/building_suite.cpp
/// The beams of building end with it.
int test_buildbeam(TestContext& ctx);
/// FAF's kennel builds its drone again.
int test_kennel(TestContext& ctx);
/// Who takes an order to build.
int test_buildperm(TestContext& ctx);

// diagnostics/cargo_suite.cpp
/// What a transport carries can be asked for its worth.
int test_cargo_vet(TestContext& ctx);
/// How many units a carrier takes.
int test_carrier_storage(TestContext& ctx);

// diagnostics/kills_suite.cpp
/// Kills are counted once, and only the scripts give experience.
int test_vetfeed(TestContext& ctx);
/// The brain hears of kills.
int test_deathstats(TestContext& ctx);

// diagnostics/mesh_suite.cpp
int test_meshpath(TestContext& ctx);
int test_meshscale(TestContext& ctx);

// diagnostics/sound_suite.cpp
/// The sounds of units.
int test_unitsound(TestContext& ctx);

// diagnostics/ui_combo_suite.cpp
/// The game's drop-down list, in the menu.
int test_combo(lua::LuaState& ui_lua_state, ui::UIControlRegistry& registry);

// diagnostics/ui_events_suite.cpp
int test_dispatch_parity(lua::LuaState& ui_lua_state,
                          ui::UIControlRegistry& registry);

/// What a script drags has the mouse, with a real button of the game. In the menu.
int test_dragger_retail(lua::LuaState& ui_lua_state,
                         ui::UIControlRegistry& registry);

/// Captured input goes to one control and what is below it. In the menu.
int test_input_capture(lua::LuaState& ui_lua_state,
                        ui::UIControlRegistry& registry);

/// The focus of the keyboard, and whom a key goes to. In the menu.
int test_keyboard_focus(lua::LuaState& ui_lua_state,
                         ui::UIControlRegistry& registry);

} // namespace osc::test
