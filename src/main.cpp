#include "app/app_runtime.hpp"
#include "app/command_line_match.hpp"
#include "app/engine_stats.hpp"
#include "app/host_settings.hpp"
#include "app/match_start.hpp"
#include "app/menu_corner.hpp"
#include "app/next_start.hpp"
#include "app/overlay_context.hpp"
#include "app/preferences_dir.hpp"
#include "app/replay.hpp"
#include "app/session_runtime.hpp"
#include "audio/sound_manager.hpp"
#include "blueprints/blueprint_store.hpp"
#include "boot_context.hpp"
#include "config/command_line.hpp"
#include "config/host_config.hpp"
#include "config/validation.hpp"
#include "content/content_validation.hpp"
#include "content/game_version.hpp"
#include "core/app_clock.hpp"
#include "core/front_end_data.hpp"
#include "core/game_profile.hpp"
#include "core/game_state.hpp"
#include "core/localization.hpp"
#include "core/log.hpp"
#include "core/preferences.hpp"
#include "core/profiler.hpp"
#include "diagnostics/deshadow_gate.hpp"
#include "diagnostics/binding_report.hpp"
#include "diagnostics/gates.hpp"
#include "diagnostics/lobby_gates.hpp"
#include "diagnostics/profile_run.hpp"
#include "diagnostics/skirmish.hpp"
#include "diagnostics/smoke_run.hpp"
#include "diagnostics/hudui_gate.hpp"
#include "diagnostics/integration_tests.hpp"
#include "diagnostics/keymap_gate.hpp"
#include "lua/deprecated_bindings.hpp"
#include "lua/engine_bindings.hpp"
#include "lua/engine_stats.hpp"
#include "lua/init_loader.hpp"
#include "lua/lan_dialog_ui.hpp"
#include "lua/loader_trace.hpp"
#include "lua/lua_state.hpp"
#include "lua/moho_bindings.hpp"
#include "lua/session_config.hpp"
#include "lua/smoke_test.hpp"
#include "lua/sync_channel.hpp"
#include "map/terrain.hpp"
#include "platform/notice.hpp"
#include "platform/platform_paths.hpp"
#include "platform/start_again.hpp"
#include "platform/system_facts.hpp"
#include "renderer/renderer.hpp"
#include "scripts/diagnostics.hpp"
#include "scripts/game.hpp"
#include "setup_screen.hpp"
#include "sim/sim_state.hpp"
#include "start_notice.hpp"
#include "ui/keymap.hpp"
#include "ui/saved_options.hpp"
#include "ui/ui_control.hpp"
#include "ui/wld_ui_provider.hpp"
#include "vfs/virtual_file_system.hpp"
#include "windowed_session.hpp"

extern "C" {
#include <lua.h>
}

#include <GLFW/glfw3.h>

#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <memory>
#include <optional>
#include <set>
#include <spdlog/spdlog.h>
#include <string>
#include <string_view>
#include <utility>

// Last, because it makes `near` and `far` macros, which our headers use as names.
#ifdef _WIN32
#include <windows.h>
#endif

// The tests that run inside the program, see src/diagnostics.
using namespace osc::diagnostics;

#ifdef _WIN32
static LONG WINAPI crash_handler(EXCEPTION_POINTERS* ep) {
    spdlog::critical("CRASH: code={:#x} addr={:#x}",
        ep->ExceptionRecord->ExceptionCode,
        reinterpret_cast<uintptr_t>(ep->ExceptionRecord->ExceptionAddress));
    spdlog::default_logger()->flush();
    return EXCEPTION_EXECUTE_HANDLER;
}
#endif

/// Starts the interface's scripts with /lua/userInit.lua, as retail does; that runs
/// globalInit.lua and defines WaitSeconds and others. Retail's SessionInit.lua would do it all
/// again for each match in a new state. Ours has one state, so for a match only UserSync.lua is
/// loaded.
static void load_user_init(osc::lua::LuaState& ui_lua_state,
                           osc::vfs::VirtualFileSystem& vfs) {
        // Simple answers for functions that we do not have. Before the scripts, which ask some
        // of them at once. Nothing that is there already is replaced.
        osc::lua::register_front_end_fallback_bindings(ui_lua_state);
        {
            // For the log of loads. globalInit.lua comes from within this one.
            osc::lua::set_next_load_role(osc::lua::LoadRole::Root,
                                         "/lua/userInit.lua");
            auto ui_data = vfs.read_file("/lua/userInit.lua");
            if (ui_data) {
                auto r = ui_lua_state.do_buffer(ui_data->data(), ui_data->size(),
                                                "@/lua/userInit.lua");
                if (r) {
                    spdlog::info("Loaded /lua/userInit.lua on ui_L");
                    // Its hook file, which doscript would have run.
                    osc::lua::set_next_parent_span(
                        osc::lua::last_finalized_span());
                    osc::lua::run_schook_hooks(ui_lua_state.raw(),
                                               "/lua/userInit.lua", 0);
                } else {
                    spdlog::error("userInit.lua error: {}", r.error().message);
                }
            } else {
                spdlog::error("/lua/userInit.lua not found in VFS — the user "
                              "state has no WaitFrames, WaitSeconds, "
                              "FrontEndData or Prefetcher");
            }
        }

        // Now there are classes, so the root frame can get its own.
        osc::lua::bind_root_frame_class(ui_lua_state);
        osc::remember_fresh_user_state(ui_lua_state.raw());
}

namespace {

// Our names for spdlog's levels.
spdlog::level::level_enum spdlog_level_for(osc::config::LogLevel level) {
    switch (level) {
        case osc::config::LogLevel::Trace: return spdlog::level::trace;
        case osc::config::LogLevel::Debug: return spdlog::level::debug;
        case osc::config::LogLevel::Info:  return spdlog::level::info;
        case osc::config::LogLevel::Warn:  return spdlog::level::warn;
        case osc::config::LogLevel::Error: return spdlog::level::err;
        case osc::config::LogLevel::Unknown: break;
    }
    return spdlog::level::info;
}

}  // namespace

// -- The tests --
// What each one needs is in the option table (config/command_line.cpp); a run that cannot give
// it ends with exit code 2 before the test is reached. tools/gate_census.py reads these two
// tables.

struct Gate {
    const char* flag;
    int (*run)(const osc::BootContext&);
};
static const Gate kGates[] = {
    {"--lobby-flow-test", [](const osc::BootContext& c) {
         return run_lobby_flow_test(c.ui_lua_state, c.ui_registry, c.map_path, c.ui_frame_count, c.ui_thread_manager); }},
    {"--faf-launch-test", run_faf_launch_test},
    {"--combo-test", [](const osc::BootContext& c) {
         return run_combo_test(c.ui_lua_state, c.ui_registry, c.map_path); }},
    {"--dialog-skin-test", [](const osc::BootContext& c) {
         return run_dialog_skin_test(c.ui_lua_state, c.ui_registry, c.map_path); }},
    {"--uiutil-restart-test", [](const osc::BootContext& c) {
         return run_uiutil_restart_test(c.ui_lua_state, c.ui_registry, c.map_path); }},
    {"--dispatch-test", [](const osc::BootContext& c) {
         return run_dispatch_test(c.ui_lua_state, c.ui_registry, c.map_path); }},
    {"--gameui-test", [](const osc::BootContext& c) {
         return run_gameui_test(c.ui_lua_state, c.ui_registry, c.map_path, c.wld_provider); }},
    {"--lobby-ai-test", [](const osc::BootContext& c) {
         return run_lobby_ai_test(c.ui_lua_state, c.ui_registry, c.map_path, c.ui_frame_count, c.ui_thread_manager); }},
    {"--reload-select-test", run_reload_select_test},
    {"--phantom-army-test", run_phantom_army_test},
    {"--build-click-test", run_build_click_test},
    {"--uipanels-test", run_uipanels_test},
    {"--assist-test", osc::diagnostics::run_assist_gate},
    {"--linebuild-test", osc::diagnostics::run_linebuild_gate},
    {"--liveunits-test", osc::diagnostics::run_live_units_gate},
    {"--clicks-test", osc::diagnostics::run_clicks_gate},
    {"--orders-test", osc::diagnostics::run_orders_gate},
    {"--session-test", osc::diagnostics::run_session_gate},
    {"--start-test", osc::diagnostics::run_start_gate},
    {"--mission-test", osc::diagnostics::run_mission_gate},
    {"--campaign-flow-test", osc::diagnostics::run_campaign_flow_gate},
    {"--mission-play-test", osc::diagnostics::run_mission_play_gate},
    {"--deathweapon-test", run_death_weapon_chain_gate},
    {"--weaponclass-test", run_weapon_class_gates},
    {"--destroyvfx-test", run_destroy_vfx_gate},
    {"--overcharge-test", run_overcharge_gate},
    {"--typeclass-test", run_typeclass_gate},
    {"--silo-fire-test", run_silo_fire_gate},
    {"--magazine-test", run_magazine_gate},
    {"--aim-test", run_aim_gate},
    {"--buildaim-test", run_buildaim_gate},
    {"--aa-test", run_aa_gate},
    {"--lead-test", run_lead_gate},
    {"--keymap-test", osc::run_keymap_gate},
    {"--deshadow-test", osc::run_deshadow_gate},
    {"--hudui-test", osc::run_hudui_gate},
    {"--vision-test", run_vision_gate},
    {"--factory-requeue-test", run_factory_requeue_gate},
    {"--work-replacement-test", run_work_replacement_gate},
    {"--airbuild-test", run_airbuild_gate},
    {"--aircrash-test", run_aircrash_gate},
    {"--collider-test", run_collider_gate},
    {"--tmd-test", run_tmd_gate},
    {"--beam-damage-test", run_beam_damage_gate},
    {"--artillery-test", run_artillery_gates},
    {"--naval-test", run_naval_gate},
    {"--construction-test", run_construction_gate},
    {"--buildrestrict-test", run_build_restriction_gate},
    {"--createunit-crash-test", run_createunit_crash_gate},
    {"--flatten-test", run_flatten_gate},
    {"--tarmac-test", run_tarmac_gate},
    {"--acuupgrade-test", run_acu_upgrade_gate},
    {"--gameover-beat-test", run_gameover_beat_gate},
    {"--beatclock-test", run_beat_clock_gate},
    {"--simrate-test", run_sim_rate_gate},
    {"--pump-cadence-test", run_pump_cadence_gate},
    {"--enhance-test", run_enhance_gate},
};

/// Suites run one after another, behind --ticks. The number that failed.
struct Suite {
    const char* flag;
    int (*run)(osc::test::TestContext&);
};
static const Suite kSuites[] = {
    {"--threat-test", osc::test::test_threat},
    {"--platoon-test", osc::test::test_platoon},
    {"--path-test", osc::test::test_path},
    {"--airwreck-test", osc::test::test_airwreck},
    {"--airmove-test", osc::test::test_airmove},
    {"--buildsite-test", osc::test::test_buildsite},
    {"--mapbounds-test", osc::test::test_mapbounds},
    {"--buildbeam-test", osc::test::test_buildbeam},
    {"--kennel-test", osc::test::test_kennel},
    {"--buildperm-test", osc::test::test_buildperm},
    {"--cargovet-test", osc::test::test_cargo_vet},
    {"--carrierstorage-test", osc::test::test_carrier_storage},
    {"--vetfeed-test", osc::test::test_vetfeed},
    {"--deathstats-probe", osc::test::test_deathstats},
    {"--meshpath-test", osc::test::test_meshpath},
    {"--meshscale-test", osc::test::test_meshscale},
    {"--unitsound-test", osc::test::test_unitsound},
};

int main(int argc, char* argv[]) {
    osc::NextStart next_start;     // first, so last: when this run is gone,
    osc::StartNotice start_notice; // and before it: the log is closed when it speaks

    // The first thing in main(), so that it is destroyed last: everything else may still log.
    osc::log::ShutdownGuard log_shutdown_guard;

    // The scripts' clock counts from here.
    osc::core::prime_app_clock();

    // A command line that means something else than it says is refused here,
    // before it can start a run whose result would be believed.
    const char* no_window = std::getenv("OSC_NO_WINDOW");
    const osc::cli::CommandLine args(argc, argv, no_window && *no_window);
    if (args.has("--help") || args.has("--help-tests")) {
        std::cout << osc::cli::usage(args.has("--help-tests"));
        return 0;
    }
    if (!args.errors().empty()) {
        for (const auto& error : args.errors())
            std::cerr << "opensupcom: " << error << '\n';
        std::cerr << "opensupcom: --help lists the options\n";
        return 2;
    }

    // --dump-bindings, before anything else starts.
    if (args.has("--dump-bindings")) {
        return dump_bindings_and_exit();
    }
    // Which of them are not real.
    if (args.has("--dump-stubs")) {
        return dump_bindings_and_exit(/*stub_mode=*/true);
    }
    // For a test that compares it with the list of bindings.
    if (args.has("--dump-deprecated")) return run_dump_deprecated_block();
    // --contract-selftest: does the check of bindings tell its faults apart? With rows made for
    // that, and without a game. The real ones are checked below, with --contract-test.
    if (args.has("--contract-selftest")) {
        std::string file = args.text(
            "--contract-file", "refs/binding-contracts-selftest.tsv");
        return run_contracts_and_exit(file, /*selftest=*/true);
    }
    // Every function with bad arguments, for crashes.
    if (args.has("--conformance")) {
        return dump_bindings_and_exit(/*stub_mode=*/false, /*conformance=*/true);
    }

    // The log goes where the system's users look for it, not into the working directory. Before
    // --config, which does not move it.
    std::unique_ptr<osc::platform::PlatformPaths> host_paths =
        osc::platform::make_native_paths();
    // How much is logged, from the command line only: the settings are read further below, and
    // reading them logs something already.
    spdlog::level::level_enum early_log_level = spdlog::level::info;
    {
        const osc::config::CommandLineLayer early_cli(argc, argv);
        const auto early_level = early_cli.lookup("log.level");
        if (early_level.has_value()) {
            const auto parsed =
                osc::config::log_level_from_name(*early_level);
            if (parsed != osc::config::LogLevel::Unknown) {
                early_log_level = spdlog_level_for(parsed);
            }
        }
    }
    const bool watched = args.screen() == osc::cli::Screen::Shown;
    osc::log::start(host_paths->user_log_dir(), watched, early_log_level,
                    osc::platform::system_facts(), osc::platform::home_folders());
    if (watched) {
        start_notice.log = host_paths->user_log_dir() / "opensupcom.log";
        osc::lua::set_trash(osc::platform::move_to_trash); // no test's files go there
        next_start.start = osc::platform::start_again;     // and none starts another program
    }
    if (osc::platform::keep_no_windows()) spdlog::info("macOS brings back no windows after a crash");

#ifdef _WIN32
    SetUnhandledExceptionFilter(crash_handler);
#endif

    auto config = osc::parse_args(args);

    // The settings, and where they are, by the system's own ways.
    {
        const std::string config_override = args.text("--config");
        if (!config_override.empty()) {
            host_paths = osc::with_config_file(std::move(host_paths),
                                               osc::fs::path(config_override));
        }
    }

    // The Vulkan driver in the bundle, if the environment names none. The loader looks there by
    // itself, but takes every other driver on the computer as well, and this names one alone.
    // Both variables, because older and newer loaders read different ones.
#ifdef __APPLE__ // the bundle is macOS's, and so is setenv() as written here
    // Another program can upset the graphics chip, and everybody's pictures of that moment
    // are gone. With this MoltenVK goes on after such a one; without it the device counts as
    // lost, and the match with it. A chip that is really gone still does.
    ::setenv("MVK_CONFIG_RESUME_LOST_DEVICE", "1", 0);
    {
        const char* had_icd = std::getenv("VK_ICD_FILENAMES");
        const char* had_drv = std::getenv("VK_DRIVER_FILES");
        const bool env_names_a_driver =
            (had_icd != nullptr && *had_icd != '\0') ||
            (had_drv != nullptr && *had_drv != '\0');
        if (!env_names_a_driver) {
            const osc::fs::path icd =
                host_paths->resource_dir() / "vulkan" / "icd.d" / "MoltenVK_icd.json";
            std::error_code ec;
            if (osc::fs::exists(icd, ec)) {
                ::setenv("VK_ICD_FILENAMES", icd.string().c_str(), 0);
                ::setenv("VK_DRIVER_FILES", icd.string().c_str(), 0);
                spdlog::info("vulkan: using the bundled driver at {}",
                             icd.string());
            }
        }
    }
#endif

    osc::config::ValidationReport host_report;
    osc::HostConfigResolution host_resolution = // the setup screen may change it
        osc::resolve_host_config(argc, argv, *host_paths, host_report);
    const osc::config::HostConfig& host_config = host_resolution.config;
    config.fa_path = host_config.content.fa_path.value;
    config.faf_data_path = host_config.content.faf_path.value.empty()
                               ? osc::content::usual_faf_folder()
                               : osc::fs::path(host_config.content.faf_path.value);

    // --mp-host and --mp-join: two programs over a real connection. Needs no game and no
    // window.
    {
        bool mp_host = args.has("--mp-host");
        std::string mp_join = args.text("--mp-join");
        if (mp_host || !mp_join.empty()) {
            bool inject_desync = args.has("--mp-desync");
            auto port = static_cast<osc::u16>(args.integer("--mp-port", 47624));
            auto frames = static_cast<osc::u32>(args.integer("--mp-frames", 60));
            return run_mp_lan_test(mp_host, mp_join, port, frames, inject_desync);
        }

        // --lan-host and --lan-join: the same with the lobby.
        bool lan_host = args.has("--lan-host");
        std::string lan_join = args.text("--lan-join");
        if (lan_host || !lan_join.empty()) {
            auto port = static_cast<osc::u16>(args.integer("--mp-port", 47624));
            auto frames = static_cast<osc::u32>(args.integer("--mp-frames", 40));
            auto drop_at = static_cast<osc::u32>(args.integer("--mp-drop-at", 0));
            return run_lan_lobby_test(lan_host, lan_join, port, frames, drop_at);
        }

    }

    // A recording is played as --map plays a match, but for its start and what is sent into it.
    std::optional<osc::Replay> replay;
    if (!osc::replay_from(args, replay)) return 2;
    const std::string map_path = replay ? replay->head.config.scenario : args.text("--map");
    const auto tick_count = static_cast<osc::u32>(args.integer("--ticks", 0));
    const bool baseline_mode = args.has("--baseline");
    const bool sync_digest_mode = args.has("--sync-digest");
    // --dump-bindings-live <file>: the states as this start has made them. Into a file, because
    // stdout has the log.
    const std::string dump_live_path = args.text("--dump-bindings-live");
    const bool dump_live_bindings = !dump_live_path.empty();

    // --contract-test: the bindings against what they have to do.
    const bool contract_test = args.has("--contract-test");
    const std::string contract_file =
        args.text("--contract-file", "refs/binding-contracts.tsv");
    // A wrapper is a function of Lua and would give the wrong answer.
    if (args.has("--ownership-report"))
        osc::lua::set_deprecation_wrappers_enabled(false);

    // What this run is, for the lines that it writes.
    std::string scenario_for_artifacts = "session";
    for (const auto* test : args.tests()) {
        if (!test->name.ends_with("-test")) continue;
        scenario_for_artifacts = test->name.substr(2);
        break;
    }
    osc::lua::set_deprecation_scenario_default(scenario_for_artifacts.c_str());

    // --loader-manifest: what was loaded.
    const std::string loader_manifest_path =
        args.text("--loader-manifest");
    if (!loader_manifest_path.empty()) {
        // The same name, and which game, since the same path can be another file there.
        osc::lua::set_loader_trace(true, scenario_for_artifacts.c_str(),
                                   args.text("--init")
                                           .find("faf") != std::string::npos
                                       ? "faf" : "retail");
    }
    struct LoaderManifestFlush {
        const std::string& path;
        ~LoaderManifestFlush() {
            // Not logged, because the logger may be gone.
            if (!path.empty())
                osc::lua::write_loader_manifest(path.c_str(), false);
        }
    } loader_manifest_flush{loader_manifest_path};

    // Empty for the log only.
    const std::string deprecation_evidence_path =
        args.text("--deprecation-evidence");
    // However main() ends.
    struct EvidenceFlush {
        const std::string& path;
        ~EvidenceFlush() {
            // Not logged, because the logger may be gone.
            if (!path.empty())
                osc::lua::write_deprecation_evidence(path.c_str(), false);
        }
    } evidence_flush{deprecation_evidence_path};
    const bool no_decals = args.has("--no-decals");
    const bool profile_enabled = args.has("--profile");
    const bool ai_skirmish = args.has("--ai-skirmish");
    const bool builder_debug = args.has("--builder-debug");
    const std::string ai_personality = args.text("--ai-personality", "adaptive");
    // One for all, or a list ("turtle,eco").
    const osc::i32 ai_army_count = args.integer("--ai-armies", 2);

    // Without --seed a run that nobody watches has always the same.
    const bool sim_seed_set = args.has("--seed");
    const osc::u64 sim_seed = args.seed("--seed");

    std::set<std::string> cmdline_args;
    for (int i = 1; i < argc; ++i) {
        cmdline_args.insert(argv[i]);
    }

    // The option table says so.
    const bool unattended = args.unattended();
    const bool headless = tick_count > 0 || unattended;

    // Every lookup of a blueprint is checked, in tests only.
    if (unattended) osc::blueprints::set_blueprint_lookup_audit(true);

    // A wrong value that somebody has typed is reported by its name.
    if (!host_report.ok()) {
        spdlog::error("Configuration is not usable:\n{}", host_report.summary());
        return 1;
    }

    // Where each value came from, before anything is refused.
    spdlog::info("FA path:   {} [{}{}]", config.fa_path.string(),
                 osc::config::source_name(host_config.content.fa_path.source),
                 host_config.content.fa_path.origin.empty()
                     ? std::string{}
                     : " " + host_config.content.fa_path.origin);

    // Not having the game, or not any more, is no error: with a window the setup screen comes.
    // Without one the run ends here with a message. The folder is checked in the same way as on
    // that screen.
    osc::content::GameVersions game_versions;
    bool needs_first_run_setup = config.fa_path.empty();
    const auto usable = [](osc::content::RootKind kind, const osc::fs::path& root) {
        const auto check = osc::content::validate_root(kind, root);
        if (check.usable) return true;
        std::string why;
        for (const auto& d : check.diagnoses)
            if (why.empty() && d.severity == osc::config::Severity::Error) why = d.message;
        spdlog::warn("first run: the configured {} folder is no longer usable ({}): {} — "
                     "reopening setup", osc::content::root_kind_name(kind), root.string(), why);
        return false;
    };
    if (!needs_first_run_setup)
        needs_first_run_setup = !usable(osc::content::RootKind::ForgedAlliance, config.fa_path);
    // FAF's folder can be gone, too. Without a window it is said below which file is missing.
    if (!needs_first_run_setup && !headless && !args.has("--init") &&
        host_config.content.profile.value == osc::config::ContentProfile::Faf &&
        !host_config.content.faf_path.value.empty())
        needs_first_run_setup = !usable(osc::content::RootKind::FafData, config.faf_data_path);
    // Somebody new chooses what to play, also when the game was found.
    if (osc::is_first_start(args, host_resolution)) {
        needs_first_run_setup = true;
        osc::fill_in_what_is_found(host_resolution.config.content, osc::content::discover);
    }
    // Or the player wants to choose anew.
    const bool setup_asked_for = !needs_first_run_setup && osc::setup_asked_for(args);
    needs_first_run_setup |= setup_asked_for;
    // Without a window there is no setup screen, unless a test is the player. Then it needs one all
    // the same, though a hidden one.
    const bool plays_itself = osc::setup_plays_itself(args);
    const bool setup_needs_window = needs_first_run_setup && plays_itself;
    // The same for a hidden window: nobody can click in it.
    const bool nobody_there = headless || (args.screen() == osc::cli::Screen::Hidden &&
                                           !args.has("--first-run-frames"));
    if (needs_first_run_setup && nobody_there && !plays_itself) return run_first_run_missing_content_block(config);
    if (setup_asked_for) spdlog::info("The setup screen is asked for");
    else if (needs_first_run_setup) run_first_run_setup_log_block();

    // Before it is logged. Not while the setup is still to come.
    if (!needs_first_run_setup) {
        const auto derived = osc::derive_init_file(args, host_config,
                                                   host_paths->resource_dir());
        if (!derived.empty()) config.init_file = derived;
    }

    spdlog::info("Init file: {}", needs_first_run_setup ? "not known before the setup screen is through"
                                                        : config.init_file.string());
    spdlog::info("FAF data:  {} [{}]", config.faf_data_path.empty() ? "none" : config.faf_data_path.string(),
                 osc::config::source_name(host_config.content.faf_path.source));
    if (!needs_first_run_setup)
        game_versions = osc::content::log_game_versions(config.fa_path, config.faf_data_path);

    // Nor this check.
    if (!needs_first_run_setup && !osc::fs::exists(config.init_file)) {
        spdlog::error("Init file not found: {}", config.init_file.string());
        return 1;
    }

    if (builder_debug) run_builder_debug_block();

    // Now from all places. --log-level counts more than --builder-debug.
    if (!builder_debug || host_config.log.level.is_explicit()) {
        spdlog::set_level(spdlog_level_for(host_config.log.level.value));
    }

    // Before anybody can open a window: GLFW alone would bring the program to the front on
    // macOS.
    using osc::cli::Screen;
    osc::renderer::set_headless(args.screen() == Screen::None && !setup_needs_window);
    osc::renderer::set_hidden_window(args.screen() != Screen::Shown);

    // -- The window --
    // First of all, because loading the game takes a while. It needs neither the files nor the
    // blueprints. `app` owns what lives as long as the program; the names below only refer to
    // it.
    osc::AppRuntime app{config};

    // In the size that the settings say.
    const osc::WindowOptions window_options{host_config.display.width.value, host_config.display.height.value};
    if (!headless)
        spdlog::info("window: {}x{} [{}]", window_options.width, window_options.height,
                     osc::config::source_name(host_config.display.width.source));

    if (app.open_window(headless && !setup_needs_window, window_options)) {
        // Several frames, until macOS really shows it.
        for (int i = 0; i < 3; ++i)
            app.renderer()->present_loading_frame(nullptr);
    }
    osc::renderer::Renderer* boot_renderer = app.renderer();

    // -- The setup screen --
    // Only with a window and without the game. It is gone before the interface is made.
    if (needs_first_run_setup)
        if (const auto ended = osc::run_setup_screen(args, setup_asked_for, host_paths, host_resolution, host_report,
                                                     boot_renderer, start_notice, app, config, game_versions))
            return *ended;
    if (osc::starts_in_full_screen(args, host_config)) app.fill_screen(); // not the setup screen itself
    if (boot_renderer) boot_renderer->set_ground_error_scale(osc::ground_error_scale(host_config));

    // -- The files and the simulation's Lua state --
    // `session_rt` owns what lives as long as a match.
    osc::SessionRuntime session_rt;
    auto& sim_lua_state = session_rt.sim_lua_state_owner();
    // From `app`, under its old name.
    auto& vfs = app.vfs();
    auto& loader = app.loader();

    // For the settings, and for what the init file takes for the system's folder. Nobody plays
    // without a window. A folder that --config names is taken in any case.
    const bool nobody_plays = !args.has("--config") &&
                              (headless || osc::renderer::hidden_window() || args.has("--capture-frames"));
    config.user_dir = osc::preferences_dir(host_paths->user_config_dir(), nobody_plays);

    // The init file has a state of its own, as in retail (exe 0x00459de0), because it is the
    // only script that needs `io` and `os`. All that is kept of it is what it mounts.
    {
        osc::lua::LuaState init_vm(osc::lua::StandardLibraries::OsIo);
        osc::lua::set_vm_name(init_vm.raw(), "init");
        osc::lua::set_vm_instance(init_vm.raw(), "init#1");
        auto init_result = loader.execute_init(init_vm, config, vfs);
        if (!init_result) {
            spdlog::error("Init failed: {}", init_result.error().message);
            return 1;
        }
    }

    osc::mount_own_pictures(vfs, host_paths->resource_dir());
    // Now it can be told which game this is.
    osc::adopt_game_profile(
        [&vfs](std::string_view p) { return vfs.file_exists(p); });

    // There are fonts now, so the window can say what is going on. Static, because the hook is
    // a plain function. It is taken away before the frame loop begins.
    static osc::renderer::Renderer* g_loading_renderer = nullptr;
    static const char* g_loading_message = "starting";
    if (boot_renderer) {
        boot_renderer->init_ui_caches(&vfs);

        const std::filesystem::path exe_dir =
            std::filesystem::path(argv[0]).parent_path();
        for (const auto& cand :
             {  // the installed program's own folder comes first
              // The one picture is used for the setup screen and the icon as well.
              host_paths->resource_dir() / "bootstrap" / "assets" /
                  "opensupcom-logo.png",
              exe_dir / "bootstrap" / "assets" / "opensupcom-logo.png",
              std::filesystem::path(
                  "src/bootstrap/assets/opensupcom-logo.png")}) {
            if (std::filesystem::exists(cand)) {
                boot_renderer->load_splash(cand.string());
                break;
            }
        }
        g_loading_renderer = boot_renderer;
        // Blueprints.lua calls this for each file it loads.
        osc::lua::set_blueprint_progress_hook([] {
            if (g_loading_renderer)
                g_loading_renderer->present_loading_frame(g_loading_message);
        });
        g_loading_message = "blueprints";
        boot_renderer->present_loading_frame(g_loading_message);
    }

    auto& store = session_rt.store();

    auto bp_result = loader.load_blueprints(*sim_lua_state, vfs, store);
    if (!bp_result) {
        spdlog::error("Blueprint loading failed: {}",
                       bp_result.error().message);
        return 1;
    }

    auto* acu = store.find("uel0001");
    if (acu) {
        auto desc = store.get_string_field(*acu, "Description");
        spdlog::info("Spot check: uel0001 found ({})",
                     desc.value_or("no description"));
    } else {
        spdlog::warn("Spot check: uel0001 (UEF ACU) not found");
    }

    spdlog::info("OpenSupcom initialization complete.");

    if (boot_renderer) run_boot_renderer_map_block(g_loading_message, boot_renderer);

    auto& sim_state = session_rt.sim_state_owner();
    auto& scenario_meta = session_rt.scenario_meta();

    // The sound, for the menu too. Not without a window, where nobody listens, except in the
    // test of sounds, which is silent and does everything.
    const bool sound_test = args.has("--unitsound-test");
    app.create_sound_manager(headless && !sound_test,
                             sound_test ? osc::audio::SoundManager::Output::Memory
                                        : osc::audio::SoundManager::Output::Device);
    osc::audio::SoundManager* sound_mgr_raw = app.sound_manager();

    // Silent in tests.
    if (unattended && sound_mgr_raw) sound_mgr_raw->set_muted(true);

    app.create_ui_state();
    auto& ui_lua_state = app.ui_lua_state();
    // Its name, before the first script is loaded.
    osc::lua::set_vm_name(ui_lua_state.raw(), "user");
    osc::lua::set_vm_instance(ui_lua_state.raw(), "user#1");
    ui_lua_state.set_vfs(&vfs);
    ui_lua_state.set_blueprint_store(&store);

    // The menu plays sounds as well.
    {
        lua_State* uL = ui_lua_state.raw();
        lua_pushstring(uL, "osc_sound_manager");
        lua_pushlightuserdata(uL, sound_mgr_raw);
        lua_rawset(uL, LUA_REGISTRYINDEX);
    }

    // With a store of its own, because references belong to one state.
    app.create_ui_store();
    auto& ui_store = app.ui_store();
    if (boot_renderer) run_boot_renderer_interface_block(g_loading_message, boot_renderer);
    auto ui_bp_result = loader.load_blueprints(ui_lua_state, vfs, ui_store);
    if (!ui_bp_result) {
        spdlog::warn("UI blueprint load: {}", ui_bp_result.error().message);
    }

    // The method tables, for this state
    osc::lua::register_moho_bindings(ui_lua_state);

    // The texts of the game's language
    auto& loc_cache = app.localization();
    loc_cache.load_from_vfs(ui_lua_state.raw(), &vfs);
    {
        lua_State* uL = ui_lua_state.raw();
        lua_pushstring(uL, "__osc_loc_cache");
        lua_pushlightuserdata(uL, &loc_cache);
        lua_rawset(uL, LUA_REGISTRYINDEX);
    }

    // The player's settings, Game.prefs, beside config.json. The first is the scripts' and the
    // second the program's own.
    auto& prefs = app.preferences();
    std::string prefs_path;
    {
        const std::filesystem::path& dir = config.user_dir;
        std::error_code ec;
        std::filesystem::create_directories(dir, ec);
        if (ec) {
            // Nothing could be saved then.
            spdlog::warn("preferences: cannot create {} ({}) — settings will "
                         "not persist",
                         dir.string(), ec.message());
        }
        prefs_path = (dir / "Game.prefs").string();
    }
    prefs.load(prefs_path);
    {
        lua_State* uL = ui_lua_state.raw();
        lua_pushstring(uL, "__osc_preferences");
        lua_pushlightuserdata(uL, &prefs);
        lua_rawset(uL, LUA_REGISTRYINDEX);
        lua_pushstring(uL, "__osc_preferences_path");
        lua_pushstring(uL, prefs_path.c_str());
        lua_rawset(uL, LUA_REGISTRYINDEX);
    }

    // For InternalCreateWldUIProvider
    auto& wld_provider = app.wld_provider();
    {
        lua_State* uL = ui_lua_state.raw();
        lua_pushstring(uL, "__osc_wld_ui_provider");
        lua_pushlightuserdata(uL, &wld_provider);
        lua_rawset(uL, LUA_REGISTRYINDEX);
    }

    auto& ui_registry = app.ui_registry();

    // After load_blueprints(), which has registered simpler ones.

    osc::lua::register_ui_bindings(ui_lua_state, ui_registry);

    // After all others: calls of bindings that the scripts define themselves are logged.
    if (const int n = osc::lua::install_deprecation_wrappers(ui_lua_state.raw(), "user"))
        spdlog::info("Instrumented {} deprecated UI bindings", n);

    // The root frame gets its size before CreateUI(), because everything is laid out from it.
    osc::scripts::call(ui_lua_state.raw(), osc::scripts::game::root_frame_size, 0, 1600, 900);

    // The interface's threads, which count frames and not ticks
    auto& ui_thread_manager = app.ui_thread_manager();
    ui_thread_manager.register_in_registry(ui_lua_state.raw());
    auto& ui_frame_count = app.ui_frame_count();

    // Under two names, for ForkThread and for Destroy().
    {
        lua_State* uL = ui_lua_state.raw();
        lua_pushstring(uL, "__osc_ui_thread_manager");
        lua_pushlightuserdata(uL, &ui_thread_manager);
        lua_rawset(uL, LUA_REGISTRYINDEX);
    }

    // -- Menu, loading, match --
    // For GetCurrentUIState.
    {
        lua_State* uL = ui_lua_state.raw();
        lua_pushstring(uL, "__osc_game_state");
        lua_pushstring(uL, "game");
        lua_rawset(uL, LUA_REGISTRYINDEX);
    }

    // 0 is ARMY_1
    osc::lua::set_focus_army(ui_lua_state.raw(), 0);

    osc::lua::register_economy_bindings(ui_lua_state);

    // What the interface's scripts may ask for is there before the first of them runs,
    // whichever way the match starts.
    auto& keymap_registry = app.keymap_registry();
    auto& front_end_data = app.front_end_data();
    auto& game_state_mgr = app.game_state_mgr();
    // A function and not a pointer, because each match has a state of its own.
    game_state_mgr.set_sim_state_resolver(
        [&sim_lua_state]() -> lua_State* {
            return sim_lua_state ? sim_lua_state->raw() : nullptr;
        });
    for (const auto& [key, service] :
         std::initializer_list<std::pair<const char*, void*>>{
             {"__osc_keymap_registry", &keymap_registry},
             {"__osc_front_end_data", &front_end_data},
             {"__osc_cmdline_args", &cmdline_args},
             {"__osc_game_state_mgr", &game_state_mgr}}) {
        lua_State* uL = ui_lua_state.raw();
        lua_pushstring(uL, key);
        lua_pushlightuserdata(uL, service);
        lua_rawset(uL, LUA_REGISTRYINDEX);
    }

    // For the tests, see boot_context.hpp.
    osc::lua::SessionConfig command_line_match =
        replay ? replay->head.config : osc::command_line_match(args);
    const std::string game = osc::game_profile() == osc::GameProfile::FafExe
                                 ? "FAF " + game_versions.faf
                                 : "Forged Alliance " + game_versions.game;
    osc::ReplayScreen replay_screen;
    const osc::BootContext boot_ctx{
        config, vfs, loader, store, ui_store,
        ui_lua_state, ui_registry, wld_provider, ui_thread_manager,
        ui_frame_count, game_state_mgr,
        sim_lua_state, sim_state, scenario_meta, map_path, tick_count,
        args.has("--deathstats-probe"),
        sim_seed_set ? std::optional(sim_seed) : std::nullopt,
        args.fog_of_war(),
        args.has("--lan"),
        map_path.empty() ? nullptr : &command_line_match,
        sound_mgr_raw, game, osc::record_file(args), &replay_screen, &next_start,
    };

    // A match at once, or the menu
    if (!map_path.empty()) {
        // What the interface is told of the match, before any of its scripts asks.
        osc::lua::prepare_ui_scenario_info(ui_lua_state.raw(), vfs, command_line_match);
        load_user_init(ui_lua_state, vfs);
        if (auto asked = osc::make_it_a_mission(command_line_match, args, ui_lua_state, vfs); !asked) {
            spdlog::error("The match did not start: {}", asked.error().message);
            return 2;
        }
        osc::begin_user_session(ui_lua_state.raw());
        osc::ui::load_user_sync(ui_lua_state.raw()); // SessionInit.lua:18
        // As from the lobby, but without a loading screen and without the interface: --map
        // shows the world alone.
        if (auto started = osc::start_sim(boot_ctx, command_line_match, {}, replay ? &*replay : nullptr);
            !started) {
            spdlog::error("The match did not start: {}", started.error().message);
            return replay ? 2 : 1;
        }
        osc::show_match(boot_ctx, command_line_match);
        osc::lua::sync_beat(sim_lua_state->raw(), ui_lua_state.raw());
    } else {
        load_user_init(ui_lua_state, vfs);

        // uimain.lua, for the engine's own calls
        osc::publish_uimain(ui_lua_state);
        // SetupUI() makes the cursor and chooses the skin
        osc::core::call_setup_ui(ui_lua_state.raw());
        // A profile, or the game would ask for one. Only if there is none. The scripts count
        // from 1.
        {
            ui_lua_state.do_string(R"(
                if GetPreference('profile') == nil then
                    SetPreference('profile', {
                        current = 1,
                        profiles = {
                            { Name = 'Player', MenuTutorialPrompt = true }
                        }
                    })
                    SavePreferences()
                    LOG('Default profile created: Player')
                end
            )");
        }
        // The menu
        {
            auto r = ui_lua_state.do_string(
                "import('/lua/ui/menus/main.lua').CreateUI()");
            if (r) {
                spdlog::info("Front-end menu CreateUI() succeeded");
            } else {
                spdlog::warn("Front-end CreateUI error: {}", r.error().message);
            }
            // Our own button for a LAN game
            if (boot_ctx.lan) osc::lua::show_lan_dialog(ui_lua_state.raw());
        }
        // --auto-skirmish: a match at once, without the lobby
        if (args.has("--auto-skirmish"))
            osc::scripts::run(ui_lua_state.raw(), osc::scripts::diagnostics::start_auto_skirmish);
        // --auto-lobby: by the menu's own button
        if (args.has("--auto-lobby")) {
            ui_lua_state.do_string(R"(
                ForkThread(function()
                    WaitSeconds(2.0)
                    LOG('Auto-lobby: triggering ButtonSkirmish...')
                    import('/lua/ui/menus/main.lua').ButtonSkirmish()
                end)
            )");
        }
        spdlog::info("Front-end UI initialized (no --map)");
    }

    spdlog::info("Dual Lua states initialized (sim_L + ui_L)");

    if (contract_test && tick_count == 0) return run_contract_test_frontend(sim_lua_state.get(), ui_lua_state, map_path, contract_file);

    if (dump_live_bindings) {
        return write_live_bindings(dump_live_path, args.text("--init", "?"), map_path,
                                   sim_lua_state.get(), ui_lua_state);
    }

    // For the log: is there ground?
    if (sim_state && sim_state->terrain()) {
        auto* t = sim_state->terrain();
        osc::f32 cx = static_cast<osc::f32>(t->map_width()) / 2;
        osc::f32 cz = static_cast<osc::f32>(t->map_height()) / 2;
        spdlog::info("Terrain test:");
        spdlog::info("  Center ({}, {}): terrain={:.1f}, surface={:.1f}",
                     cx, cz,
                     t->get_terrain_height(cx, cz),
                     t->get_surface_height(cx, cz));
    }

    // From here on
    if (profile_enabled) osc::diagnostics::begin_profile(boot_ctx);

    {
        lua_State* uL = ui_lua_state.raw();
        // The names of the keys, which retail's engine reads itself as well.
        keymap_registry.load_key_names(uL);

        // Which letters are on them. Without a window there is no layout to ask.
        keymap_registry.refresh_layout_names(
            headless ? nullptr : +[](int key, int scancode) -> const char* {
                return glfwGetKeyName(key, scancode);
            });
        if (spdlog::should_log(spdlog::level::debug)) {
            for (const auto& line : keymap_registry.describe_key_names())
                spdlog::debug("[keynames] {}", line);
        }

        // The game's own key map. The engine installs it, because no script of vanilla does.
        keymap_registry.install_default_key_map(uL);
    }

    if (map_path.empty()) {
        game_state_mgr.transition_to(osc::GameState::FRONT_END, ui_lua_state.raw());
    }
    if (boot_renderer) osc::ui::offer_samples(ui_lua_state.raw(), boot_renderer->sample_counts());
    osc::ui::apply_saved_options(ui_lua_state.raw());

    // A test that nobody runs is an error.
    std::set<std::string_view> not_run;
    for (const auto* test : args.tests()) not_run.insert(test->name);
    const auto asked = [&](std::string_view flag) {
        not_run.erase(flag);
        return args.has(flag);
    };
    const auto finish = [&](int code) {
        if (code != 0 || not_run.empty()) return code;
        for (const auto name : not_run)
            spdlog::error("[GATE] {} was asked for and nothing ran it", name);
        return 2;
    };
    for (const auto* test : args.tests()) {
        if (test->needs != osc::cli::Needs::Map) continue;
        if (sim_state && sim_lua_state && sim_state->terrain() &&
            sim_state->pathfinding_grid())
            continue;
        spdlog::error("[GATE] {} cannot run: {} gave no ground to stand on",
                      test->name, map_path);
        return 2;
    }

    if (args.has("--ownership-report")) return run_ownership_report_block(ui_lua_state);
    for (const auto& gate : kGates)
        if (asked(gate.flag)) return finish(gate.run(boot_ctx));

    // --instrument: everything unknown that scripts ask for is noted while somebody plays
    std::unique_ptr<osc::lua::SmokeTestHarness> instrument_harness;
    if (args.has("--instrument")) run_instrument_block(instrument_harness, ui_lua_state, sim_lua_state);

    // With a window, or a number of ticks without
    if (!headless && boot_renderer) {
        const auto log = std::exchange(start_notice.log, {});
        const std::string build = osc::log::build_stamp();
        const std::string about =
            fmt::format("OpenSupcom {} ({}), {}", osc::log::version(),
                        build.substr(0, 8) + (build.ends_with("-dirty") ? "-dirty" : ""), game);
        boot_renderer->performance_overlay().set_context(
            [&] { return osc::overlay_context(*boot_renderer, about); }, [&] { return osc::match_lines(boot_ctx); });
        osc::lua::set_engine_stats(osc::engine_stats(boot_ctx, *boot_renderer));
        const auto& match = host_config.match;
        const osc::MatchWay way{
            .on = match.own_thread.value && !instrument_harness, // that one counts in both states without a lock
            .begin_later = match.begin_later.value / 1000.0,
            .also_for_pictures = match.own_thread.source == osc::config::ValueSource::CommandLine ||
                                 match.own_thread.source == osc::config::ValueSource::Environment};
        bool ended_well = false, fault = false;
        try {
            ended_well = osc::run_windowed_session(boot_ctx, boot_renderer, instrument_harness, args,
                                                   no_decals, profile_enabled, way);
        } catch (const std::exception& e) {
            // The last error there is: the player is told it.
            spdlog::error("The game could not go on: {}", e.what());
            fault = true;
        }
        osc::lua::set_engine_stats({}); // it asks the match and the renderer
        boot_renderer->performance_overlay().closed();
        boot_renderer->performance_overlay().set_context({});
        if (!ended_well) {
            if (fault || boot_renderer->device_lost()) {
                start_notice.title = osc::kHadToEnd;
                start_notice.log = log;
            }
            return 1;
        }
    }

    if (replay) return finish(osc::play_replay(boot_ctx, *replay));

    // By itself, so that the part above can stand alone.
    if (!headless && !boot_renderer) {
        // The window could not be opened.
        if (args.has("--capture-frames")) {
            spdlog::error("[capture] no window, so no frame to save");
            return 2;
        }
        if (watched) { // 100 ticks that nobody sees help no player
            spdlog::error("{}", osc::no_window());
            return 1;
        }
        spdlog::warn("Vulkan init failed — falling back to headless "
                     "(100 ticks)");
        if (sim_state) {
            for (osc::u32 i = 0; i < 100; i++)
                sim_state->tick();
        }

        // What --instrument has noted
        if (instrument_harness) {
            instrument_harness->print_report(false);
            instrument_harness->write_report_to_file("smoke_report.txt", false);
            spdlog::info("Instrument report written to smoke_report.txt");
        }
    }

    // The whole life of a match
    if (asked("--full-smoke-test")) {
        asked("--deathstats-probe"); // counts in the game this one plays
        return finish(run_full_smoke_test(boot_ctx, ai_personality));
    }

    const bool smoke_test = asked("--smoke-test");
    if (smoke_test) {
        const int rc = run_smoke_test_harness(boot_ctx);
        if (rc != 0) return rc;
    }

    // -- --smoke-test: two tests --
    // Both run, and the result is that of the first that has failed.
    int smoke_pair_rc = 0;

    // With a Pathfinder of its own, so that the match's searches do not count.
    if (smoke_test) {
        const int rc = run_pathfinding_separation_gate(boot_ctx);
        if (rc != 0 && smoke_pair_rc == 0) smoke_pair_rc = rc;
    }

    // Bad places are refused and a good one is not.
    if (smoke_test) {
        const int rc = run_placement_validity_gate(boot_ctx);
        if (rc != 0 && smoke_pair_rc == 0) smoke_pair_rc = rc;
    }

    if (smoke_pair_rc != 0) return smoke_pair_rc;

    if (ai_skirmish) {
        asked("--acu-path-test");
        return finish(run_ai_skirmish(boot_ctx, {.armies = ai_army_count,
                                                 .print_baseline = baseline_mode,
                                                 .print_digest = sync_digest_mode,
                                                 .pictures = args.has("--pictures"),
                                                 .upgrade_commander = args.has("--acu-path-test")}));
    }

    if (asked("--draw-test")) return finish(run_draw_test(sim_state.get()));

    if (asked("--stress-test")) return finish(run_stress_test(sim_state.get()));

    if (!map_path.empty() && tick_count > 0) {
        spdlog::info("Running {} sim ticks ({:.1f}s game time)...",
                     tick_count,
                     tick_count * osc::sim::SimState::SECONDS_PER_TICK);
        for (osc::u32 i = 0; i < tick_count; i++) {
            osc::Profiler::instance().begin_frame();
            sim_state->tick();
            osc::Profiler::instance().end_frame();
        }
    }

    // With --ticks, when there are units to ask.
    if (asked("--contract-test"))
        return finish(run_contract_test_after_ticks(sim_lua_state.get(), ui_lua_state, contract_file));

    int failures = 0;

    if (sim_state && sim_lua_state) {
    osc::test::TestContext test_ctx{*sim_state, *sim_lua_state, sim_lua_state->raw(), vfs, store,
                                    sound_mgr_raw};

    for (const auto& suite : kSuites)
        if (asked(suite.flag)) failures += suite.run(test_ctx);

    } // end if (sim_state && sim_lua_state) — integration tests

    // If anything has failed so has the run.
    if (failures > 0) {
        spdlog::error("[GATE] {} gated-suite failure(s) — failing the run", failures);
        return 1;
    }

    if (sim_state) {
        spdlog::info("Sim: {} armies, {} entities, {} active threads, "
                     "{} ticks ({:.1f}s game time)",
                     sim_state->army_count(),
                     sim_state->entity_registry().count(),
                     sim_state->thread_manager().active_count(),
                     sim_state->tick_count(),
                     sim_state->game_time());
    }

    if (profile_enabled) osc::diagnostics::report_profile();

    // The guard at the top of main() closes the log when everything else is gone.
    return finish(0);
}
