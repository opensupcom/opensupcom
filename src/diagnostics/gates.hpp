#pragma once

#include "boot_context.hpp"
#include <string>

// The tests that run inside the program, by the file they stand in.

namespace osc::lua {
class SmokeTestHarness;
} // namespace osc::lua
namespace osc::map {
class PathfindingGrid;
} // namespace osc::map
namespace osc::renderer {
class Camera;
class InputHandler;
class Renderer;
} // namespace osc::renderer
namespace osc::ui {
class WorldView;
} // namespace osc::ui

namespace osc::diagnostics {

// aim_gates.cpp
int run_aim_gate(const osc::BootContext& ctx);
int run_lead_gate(const osc::BootContext& ctx);

// air_gates.cpp
int run_aa_gate(const osc::BootContext& ctx);
int run_airbuild_gate(const osc::BootContext& ctx);
int run_aircrash_gate(const osc::BootContext& ctx);
int run_collider_gate(const osc::BootContext& ctx);

// artillery_gate.cpp
int run_artillery_gates(const osc::BootContext& ctx);

// boot_blocks.cpp
int run_dump_deprecated_block(void);
int run_first_run_missing_content_block(osc::lua::InitConfig& config);
void run_first_run_setup_log_block(void);
void run_builder_debug_block(void);
void run_boot_renderer_map_block(const char*& g_loading_message,
                                 osc::renderer::Renderer*& boot_renderer);
void run_boot_renderer_interface_block(const char*& g_loading_message,
                                       osc::renderer::Renderer*& boot_renderer);
int run_ownership_report_block(osc::lua::LuaState& ui_lua_state);
void run_instrument_block(std::unique_ptr<osc::lua::SmokeTestHarness>& instrument_harness,
                          osc::lua::LuaState& ui_lua_state,
                          std::unique_ptr<osc::lua::LuaState>& sim_lua_state);

// build_restriction_gate.cpp
int run_build_restriction_gate(const osc::BootContext& ctx);

// building_site_gates.cpp
int run_flatten_gate(const osc::BootContext& ctx);
int run_placement_validity_gate(const osc::BootContext& ctx);
int run_tarmac_gate(const osc::BootContext& ctx);

// campaign_flow_gate.cpp
int run_campaign_flow_gate(const osc::BootContext& ctx);

// clicks_gate.cpp
int run_clicks_gate(const osc::BootContext& ctx);

// clock_gates.cpp
int run_beat_clock_gate(const osc::BootContext& ctx);
int run_pump_cadence_gate(const osc::BootContext& ctx);
int run_sim_rate_gate(const osc::BootContext& ctx);

// construction_gates.cpp
int run_buildaim_gate(const osc::BootContext& ctx);
int run_construction_gate(const osc::BootContext& ctx);
int run_factory_requeue_gate(const osc::BootContext& ctx);
int run_work_replacement_gate(const osc::BootContext& ctx);

// damage_gates.cpp
int run_death_weapon_chain_gate(const osc::BootContext& ctx);
int run_weapon_class_gates(const osc::BootContext& ctx);

// live_units_gate.cpp
int run_live_units_gate(const osc::BootContext& ctx);

// match_gates.cpp
int run_faf_launch_test(const osc::BootContext& ctx);
int run_full_smoke_test(const osc::BootContext& ctx, const std::string& ai_personality);
int run_gameover_beat_gate(const osc::BootContext& ctx);
int run_phantom_army_test(const osc::BootContext& ctx);

// mission_gate.cpp
int run_mission_gate(const osc::BootContext& ctx);

// mission_play_gate.cpp
int run_mission_play_gate(const osc::BootContext& ctx);

// missile_gates.cpp
int run_silo_fire_gate(const osc::BootContext& ctx);
int run_tmd_gate(const osc::BootContext& ctx);

// mouse_order_gates.cpp
int run_build_click_test(const osc::BootContext& ctx);
int run_assist_gate(const osc::BootContext& ctx);
int run_linebuild_gate(const osc::BootContext& ctx);

// movement_gates.cpp
int run_naval_gate(const osc::BootContext& ctx);
int run_pathfinding_separation_gate(const osc::BootContext& ctx);

// orders_gate.cpp
int run_orders_gate(const osc::BootContext& ctx);

// panels_gate.cpp
int run_uipanels_test(const osc::BootContext& ctx);

// reload_select_gate.cpp
int run_reload_select_test(const osc::BootContext& ctx);

// session_gate.cpp
int run_session_gate(const osc::BootContext& ctx);

// start_gate.cpp
int run_start_gate(const osc::BootContext& ctx);

// unit_gates.cpp
bool b5_blueprint_lookup_gate( const char* where, osc::blueprints::BlueprintStore& sim_store, lua_State* simL, osc::blueprints::BlueprintStore& ui_store, lua_State* uiL, osc::sim::SimState* sim_state);
int run_createunit_crash_gate(const osc::BootContext& ctx);
int run_destroy_vfx_gate(const osc::BootContext& ctx);
int run_typeclass_gate(const osc::BootContext& ctx);

// upgrade_gates.cpp
int run_acu_upgrade_gate(const osc::BootContext& ctx);
int run_enhance_gate(const osc::BootContext& ctx);

// vision_gate.cpp
int run_vision_gate(const osc::BootContext& ctx);

// weapon_gates.cpp
int run_beam_damage_gate(const osc::BootContext& ctx);
int run_magazine_gate(const osc::BootContext& ctx);
int run_overcharge_gate(const osc::BootContext& ctx);

// order_path.cpp
// For the tests that give orders with the mouse: a match from the lobby with the shipped
// interface, a world view without a window to click through, and units of the player's army.
bool order_path_boot(const osc::BootContext& ctx,
                     osc::renderer::InputHandler& input_handler,
                     const char* gate,
                     const std::string& scenario =
                         "/maps/SCMP_039/SCMP_039_scenario.lua");
/// The same with a match that no commander's death ends: who has lost, and in FAF who has won,
/// commands nobody any more.
bool order_path_boot_endless(const osc::BootContext& ctx, osc::renderer::InputHandler& input_handler,
                             const char* gate);
/// The rest of that, for a match that has just been started another way: wait until
/// its HUD is shown and its start-up has selected the commander.
bool order_path_reveal(const osc::BootContext& ctx,
                       osc::renderer::InputHandler& input_handler,
                       const char* gate);
osc::ui::WorldView* order_path_worldview(const osc::BootContext& ctx,
                                         osc::renderer::Camera& cam,
                                         osc::f32 tx, osc::f32 tz,
                                         const char* gate);
osc::u32 order_path_spawn(osc::lua::LuaState& sim_lua_state, const char* bp,
                          osc::f32 x, osc::f32 z);
bool order_path_open_row(osc::sim::SimState& sim, const char* bp, int count,
                         osc::f32& out_x0, osc::f32& out_z, int& tried);
bool order_path_open_site(osc::sim::SimState& sim, const char* bp,
                          osc::f32& out_x, osc::f32& out_z, int& tried);
osc::sim::UnitCommand order_path_front(osc::sim::SimState& sim, osc::u32 id);
std::string order_path_cmd_name(osc::sim::CommandType t);
/// Could a tank stand there?
bool tank_ground(const osc::map::PathfindingGrid& grid, int x, int z);

} // namespace osc::diagnostics
