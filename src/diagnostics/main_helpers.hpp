#pragma once

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#endif

#include "bootstrap/bootstrap_audio.hpp"
#include "bootstrap/bootstrap_host.hpp"
#include "bootstrap/bootstrap_resources.hpp"
#include "bootstrap/fa_path_record.hpp"
#include "bootstrap/renderer_painter.hpp"
#include "bootstrap/setup_shell.hpp"
#include "bootstrap/shell_input.hpp"
#include "config/config_file.hpp"
#include "config/host_config.hpp"
#include "config/resolver.hpp"
#include "config/validation.hpp"
#include "content/content_validation.hpp"
#include "content/discovery.hpp"
#include "platform/platform_paths.hpp"
#include "core/app_clock.hpp"
#include "core/front_end_data.hpp"
#include "core/game_profile.hpp"
#include "core/game_state.hpp"
#include "core/log.hpp"
#include "core/profiler.hpp"
#include "core/types.hpp"
#include "diagnostics/integration_tests.hpp"
#include "diagnostics/keymap_gate.hpp"
#include "diagnostics/deshadow_gate.hpp"
#include "diagnostics/hudui_gate.hpp"
#include "lua/lua_state.hpp"
#include "lua/lua_stubs.hpp"
#include "lua/contract_runner.hpp"
#include "lua/loader_trace.hpp"
#include "lua/deprecated_bindings.hpp"
#include "lua/lua_profiler.hpp"

#include "lua/init_loader.hpp"
#include "lua/session_manager.hpp"
#include "lua/sim_loader.hpp"
#include "lua/scenario_loader.hpp"
#include "vfs/directory_mount.hpp"
#include "vfs/virtual_file_system.hpp"
#include "blueprints/blueprint_store.hpp"
#include "sim/coverage_audit.hpp"
#include "sim/aa_stats.hpp"
#include "sim/prop_ledger.hpp"
#include "sim/collision_beam.hpp"
#include "sim/formation_instance.hpp"
#include "sim/sim_state.hpp"
#include "sim/bone_cache.hpp"
#include "sim/anim_cache.hpp"
#include "map/terrain.hpp"
#include "map/pathfinder.hpp"        // B10/B7b headless gate
#include "map/pathfinding_grid.hpp"  // B10/B7b headless gate
#include "audio/sound_manager.hpp"
#include "core/localization.hpp"
#include "core/preferences.hpp"
#include "lua/engine_bindings.hpp"
#include "lua/moho_bindings.hpp"
#include "lua/sim_bindings.hpp"
#include "lua/blueprint_bindings.hpp"
#include "lua/sim_callbacks.hpp"
#include "lua/sync_channel.hpp"
#include "lua/factory_queue.hpp"
#include "ui/command_mode.hpp"
#include "ui/console_command.hpp"
#include "ui/ui_control.hpp"
#include "ui/ui_dispatch.hpp"
#include "ui/world_view.hpp"
#include "ui/keymap.hpp"
#include "ui/wld_ui_provider.hpp"
#include "renderer/renderer.hpp"
#include "renderer/frame_capture.hpp"
#include "boot_context.hpp"
#include "app/app_runtime.hpp"
#include "app/match_start.hpp"
#include "app/session_runtime.hpp"
#include "renderer/input_handler.hpp"
#include "renderer/shader_utils.hpp"
#include "map/heightmap.hpp"
#include "map/pathfinding_grid.hpp"
#include "map/visibility_grid.hpp"
#include "sim/sim_callback_queue.hpp"
#include "sim/command_names.hpp"
#include "sim/unit.hpp"
#include "sim/unit_command.hpp"
#include "sim/manipulator.hpp"
#include "sim/projectile.hpp"
#include "sim/shield.hpp"
#include "sim/net_transport.hpp"
#include "sim/lockstep_session.hpp"
#include "lua/mp_net_state.hpp"
#include "lua/lan_lobby.hpp"
#include "lua/lan_dialog_ui.hpp"
#include "lua/smoke_test.hpp"
#include <lua.h>
#include <GLFW/glfw3.h>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <memory>
#include <set>
#include <sstream>
#include <thread>
#include <vector>
#include <spdlog/spdlog.h>
#include <spdlog/fmt/ranges.h>

// Functions of main.cpp that the tests use. They stay there because the program itself needs
// them. Without default arguments, which are at the definitions.

struct HarnessBeatStats { long frames = 0; long beats = 0; };

double& harness_beat_accumulator();
HarnessBeatStats& harness_beat_stats();
/// Say why a match did not start, for a harness that only needs to know whether.
inline bool started(const osc::Result<void>& launch) {
    if (!launch) spdlog::error("the match did not start: {}", launch.error().message);
    return launch.ok();
}
void pump_ui_frames( osc::lua::LuaState& ui_lua_state, osc::sim::ThreadManager& ui_thread_manager, int count, osc::u32& ui_frame_counter);
void pump_ui_frames_with_controls( osc::lua::LuaState& ui_lua_state, osc::sim::ThreadManager& ui_thread_manager, osc::ui::UIControlRegistry& ui_registry, int count, osc::u32& ui_frame_counter);
int pump_ui_frames_realtime( osc::lua::LuaState& ui_lua_state, osc::sim::ThreadManager& ui_thread_manager, osc::ui::UIControlRegistry& ui_registry, double seconds_budget, osc::u32& ui_frame_counter, const std::function<bool()>& done);
int harness_beat(lua_State* uL, double frame_dt);
