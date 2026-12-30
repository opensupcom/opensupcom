/// A match from its start to its end: `--faf-launch-test`, `--full-smoke-test`,
/// `--gameover-beat-test`, `--phantom-army-test`.

#include "diagnostics/answer.hpp"
#include "diagnostics/gates.hpp"
#include "diagnostics/lobby_gates.hpp"
#include "diagnostics/main_helpers.hpp"

#include "app/match_start.hpp"
#include "app/session_runtime.hpp"
#include "blueprints/blueprint_store.hpp"
#include "boot_context.hpp"
#include "core/front_end_data.hpp"
#include "core/game_state.hpp"
#include "core/types.hpp"
#include "diagnostics/integration_tests.hpp"
#include "lua/lua_state.hpp"
#include "lua/smoke_test.hpp"
#include "lua/sync_channel.hpp"
#include "sim/bone_cache.hpp"
#include "sim/entity.hpp"
#include "sim/sim_state.hpp"
#include "sim/unit.hpp"
#include "ui/ui_control.hpp"

extern "C" {
#include <lua.h>
}

#include <spdlog/spdlog.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <string>
#include <thread>

namespace osc::diagnostics {

static const int kPhantomPlayers = 2;
static const int kPhantomCivilians = 2; // SCMP_009's ARMY_9 + NEUTRAL_CIVILIAN

/// FAF's skirmish button, the lobby and the start of the match.
int run_faf_launch_test(const osc::BootContext& ctx) {
    auto& ui_lua_state = ctx.ui_lua_state;
    auto& ui_registry = ctx.ui_registry;
    auto& ui_thread_manager = ctx.ui_thread_manager;
    auto& ui_frame_count = ctx.ui_frame_count;
    auto& game_state_mgr = ctx.game_state_mgr;
    auto& sim_state = ctx.sim_state;
    auto& map_path = ctx.map_path;

    if (!map_path.empty()) {
        spdlog::error("--faf-launch-test runs from the no-map front-end boot; omit --map");
        return 1;
    }
    spdlog::info("=== FAF Lobby Launch Test ===");

    // 1: host a lobby.
    auto trigger = ui_lua_state.do_string(R"(
        import('/lua/user/prefs.lua').SetToCurrentProfile('MenuTutorialPrompt', true)
        import('/lua/ui/menus/main.lua').ButtonSkirmish()
    )");
    if (!trigger) {
        spdlog::error("[FAIL] ButtonSkirmish: {}", trigger.error().message);
        return 1;
    }
    pump_ui_frames_with_controls(ui_lua_state, ui_thread_manager,
                                 ui_registry, 180,
                                 ui_frame_count);
    {
        // With rawget, since reading an unknown global raises an error. It is there only when a
        // lobby has been hosted.
        const auto hosted_probe = ui_lua_state.do_string(
            "return rawget(_G, '__osc_lobby_hosting_callback_fired') == true");
        lua_State* uL = ui_lua_state.raw();
        bool hosted = false;
        if (hosted_probe) {
            hosted = lua_toboolean(uL, -1) != 0;
            lua_pop(uL, 1);
        } else {
            spdlog::error("[FAIL] hosted-state probe raised: {}",
                          hosted_probe.error().message);
        }
        if (!hosted) {
            spdlog::error("[FAIL] lobby never reached hosted state");
            return 1;
        }
        spdlog::info("[PASS] hosted lobby reached");
    }

    // 2: the launch button. FAF switches it off until everybody is ready, so its function is
    // called directly. Found by its label.
    bool launch_requested = false;
    lua_State* uL = ui_lua_state.raw();
    for (auto& p : ui_registry.all()) {
        auto* c = p.get();
        if (!c || c->destroyed() || c->lua_table_ref() < 0) continue;
        if (c->text_content().find("Launch Game") == std::string::npos)
            continue;
        lua_rawgeti(uL, LUA_REGISTRYINDEX, c->lua_table_ref());
        lua_setglobal(uL, "__launch_label");
        lua_pop(uL, 1);
        const Answer pressed = ask(uL, script::gate_press_launch);
        if (pressed.yes()) break;
        if (!pressed) spdlog::warn("launch fire error: {}", pressed.error);
    }
    pump_ui_frames_with_controls(ui_lua_state, ui_thread_manager,
                                 ui_registry, 30,
                                 ui_frame_count);
    lua_pushstring(uL, "__osc_launch_requested");
    lua_rawget(uL, LUA_REGISTRYINDEX);
    launch_requested = lua_toboolean(uL, -1) != 0;
    lua_pop(uL, 1);
    if (!launch_requested) {
        spdlog::error("[FAIL] Launch Game button click never requested "
                      "a launch (no __osc_launch_requested)");
        return 1;
    }
    spdlog::info("[PASS] Launch Game click → launch requested");

    // 3: the start of the match, as the main loop does it.
    std::string launch_scenario;
    {
        lua_pushstring(uL, "__osc_launch_scenario");
        lua_rawget(uL, LUA_REGISTRYINDEX);
        if (lua_isstring(uL, -1)) launch_scenario = lua_tostring(uL, -1);
        lua_pop(uL, 1);
        lua_pushstring(uL, "__osc_launch_requested");
        lua_pushnil(uL);
        lua_rawset(uL, LUA_REGISTRYINDEX);
    }
    if (launch_scenario.empty()) {
        spdlog::error("[FAIL] no __osc_launch_scenario stored");
        return 1;
    }
    spdlog::info("Launch scenario: {}", launch_scenario);
    game_state_mgr.transition_to(osc::GameState::LOADING,
                                 ui_lua_state.raw());
    const bool reload_ok = started(osc::launch_match(ctx, launch_scenario));
    if (!reload_ok) {
        spdlog::error("[FAIL] reload after FAF lobby launch failed");
        return 1;
    }
    if (!sim_state || sim_state->army_count() < 1) {
        spdlog::error("[FAIL] no sim armies after launch");
        return 1;
    }
    game_state_mgr.transition_to(osc::GameState::GAME, ui_lua_state.raw());
    spdlog::info("[PASS] FAF lobby launch reached game state "
                 "({} armies)", sim_state->army_count());
    return 0;
}

/// A whole game: the start, the menu, loading, the match, the score and the menu again.
int run_full_smoke_test(const osc::BootContext& ctx,
                               const std::string& ai_personality) {
    auto& vfs = ctx.vfs;
    auto& store = ctx.store;
    auto& ui_lua_state = ctx.ui_lua_state;
    auto& ui_registry = ctx.ui_registry;
    auto& ui_thread_manager = ctx.ui_thread_manager;
    auto& game_state_mgr = ctx.game_state_mgr;
    auto& sim_lua_state = ctx.sim_lua_state;
    auto& sim_state = ctx.sim_state;
    auto& map_path = ctx.map_path;

    // Static, because the state's functions point to it and are still called when the state is
    // closed.
    static osc::lua::SmokeTestHarness harness;
    harness.activate();
    osc::u32 ui_frame_counter = 0;

    harness.install_panic_handler(ui_lua_state.raw());
    harness.install_global_interceptor(ui_lua_state.raw());
    harness.install_all_method_interceptors(ui_lua_state.raw());

    spdlog::info("=== Phase 1: FRONT_END ===");
    harness.set_phase("FRONT_END");
    // There is none in the lobby.
    sim_state.reset();
    sim_lua_state.reset();
    store.rebind(nullptr); // Detach from destroyed sim Lua state
    game_state_mgr.transition_to(osc::GameState::FRONT_END, ui_lua_state.raw());
    osc::core::call_lua_global(ui_lua_state.raw(), "CreateUI");
    pump_ui_frames(ui_lua_state, ui_thread_manager, 10, ui_frame_counter);

    spdlog::info("=== Phase 2: LOBBY ===");
    harness.set_phase("LOBBY");
    {
        lua_State* uL = ui_lua_state.raw();
        spdlog::info("Full smoke: launching through lobby:LaunchGame");
        const Answer launch_result = ask(uL, script::gate_smoke_launch, map_path, ai_personality);
        if (!launch_result) {
            spdlog::warn("Full smoke lobby LaunchGame error: {}",
                         launch_result.error);
        }
    }
    pump_ui_frames(ui_lua_state, ui_thread_manager, 10, ui_frame_counter);

    spdlog::info("=== Phase 3: GAME (3000 ticks) ===");
    harness.set_phase("GAME");

    // The start of a match, without a picture.
    const bool reload_ok = started(osc::launch_match(ctx, map_path));

    if (!reload_ok) {
        spdlog::error("Phase 3: Reload failed — skipping remaining phases");
        harness.print_report(true);
        harness.write_report_to_file("smoke_report.txt");
        harness.deactivate();
        return 1;
    }

    if (sim_lua_state) {
        harness.install_panic_handler(sim_lua_state->raw());
        harness.install_global_interceptor(sim_lua_state->raw());
        harness.install_all_method_interceptors(sim_lua_state->raw());
    }

    if (sim_lua_state && sim_state) {
        osc::test::TestContext fs_ctx{*sim_state, *sim_lua_state,
                                      sim_lua_state->raw(), vfs, store};
        if (ctx.deathstats_probe)
            osc::test::test_deathstats(fs_ctx);
    }

    // OnFirstUpdate comes by itself with the first frame.
    for (int t = 0; t < 3000; t++) {
        if (sim_state) sim_state->tick();
        if ((t + 1) % 10 == 0) {
            pump_ui_frames_with_controls(ui_lua_state, ui_thread_manager,
                                         ui_registry, 1,
                                         ui_frame_counter);
        }
        if ((t + 1) % 250 == 0) {
            osc::i32 prop_count = 0;
            std::string army_summary;

            if (sim_state) {
                sim_state->entity_registry().for_each(
                    [&](const osc::sim::Entity& e) {
                        if (!e.destroyed() && !e.is_unit()) prop_count++;
                    });

                for (size_t a = 0; a < sim_state->army_count(); a++) {
                    auto* brain = sim_state->army_at(a);
                    if (!brain || brain->is_civilian()) continue;

                    osc::i32 units = 0, structures = 0;
                    sim_state->entity_registry().for_each(
                        [&](const osc::sim::Entity& e) {
                            if (e.army() == static_cast<osc::i32>(a) &&
                                !e.destroyed() && e.is_unit()) {
                                auto* u = static_cast<const osc::sim::Unit*>(&e);
                                if (u->has_category("STRUCTURE"))
                                    structures++;
                                else
                                    units++;
                            }
                        });

                    if (!army_summary.empty()) army_summary += ", ";
                    army_summary += "a" + std::to_string(a) + ": " +
                                   std::to_string(units) + "u/" +
                                   std::to_string(structures) + "s";
                }
            }

            spdlog::info("  tick {}/3000 — props:{} {}", t + 1, prop_count, army_summary);
        }
    }

    if (sim_state) {
        for (size_t a = 0; a < sim_state->army_count(); a++) {
            auto* brain = sim_state->army_at(a);
            if (!brain || brain->is_civilian()) continue;

            osc::i32 units = 0, structures = 0;
            sim_state->entity_registry().for_each(
                [&](const osc::sim::Entity& e) {
                    if (e.army() == static_cast<osc::i32>(a) &&
                        !e.destroyed() && e.is_unit()) {
                        auto* u = static_cast<const osc::sim::Unit*>(&e);
                        if (u->has_category("STRUCTURE"))
                            structures++;
                        else
                            units++;
                    }
                });

            spdlog::info("  Army {} ({}): {} units, {} structures, kills={:.0f} built={:.0f}",
                         a, brain->name(), units, structures,
                         brain->get_stat("Enemies_Killed"),
                         brain->get_stat("Units_Built"));
        }
    }

    spdlog::info("=== Phase 4: SCORE ===");
    harness.set_phase("SCORE");
    if (sim_state) {
        const osc::i32 result = play_to_the_end(*sim_state, false);
        spdlog::info("  the first army: {} (expected 1=Victory)", result);
        osc::core::call_lua_global(ui_lua_state.raw(), "NoteGameOver");
        game_state_mgr.set_game_over(true);
        game_state_mgr.transition_to(osc::GameState::SCORE, ui_lua_state.raw());
    }
    pump_ui_frames(ui_lua_state, ui_thread_manager, 10, ui_frame_counter);

    spdlog::info("=== Phase 5: RETURN ===");
    harness.set_phase("RETURN");
    osc::core::call_lua_global(ui_lua_state.raw(), "ExitGame");
    if (!osc::serve_exit_request(ctx, nullptr, nullptr)) {
        spdlog::error("  [FAIL] ExitGame() did not end the session");
        return 1;
    }
    pump_ui_frames(ui_lua_state, ui_thread_manager, 10, ui_frame_counter);

    spdlog::info("=== Full Smoke Test Complete ===");
    harness.print_report(true);
    harness.write_report_to_file("smoke_report.txt");
    spdlog::info("Report written to smoke_report.txt");
    harness.deactivate();
    return 0;
}

/// The beat goes on when the game is over and paused. The program pauses and makes the watched
/// army the observer's; avatars.lua hears of it with a beat, and without one it raises an error
/// for ever.
/// A. that error can happen, and does not;
/// B. a function behind it in the list of the beat still runs.
int run_gameover_beat_gate(const osc::BootContext& ctx) {
    auto& sim_lua_state = ctx.sim_lua_state;
    auto& sim_state = ctx.sim_state;
    auto& ui_lua_state = ctx.ui_lua_state;
    if (!sim_lua_state || !sim_state || !sim_state->terrain()) {
        spdlog::error("[FAIL] gameoverbeat: no sim/terrain");
        return 1;
    }
    lua_State* gL = sim_lua_state->raw();
    lua_State* uL = ui_lua_state.raw();
    int failures = 0;

    auto ui_str = [&](const std::string& chunk) {
        auto r = ui_lua_state.do_string(chunk.c_str());
        if (!r)
            spdlog::error("[gameoverbeat] ui probe raised: {}",
                          r.error().message);
        std::string v = (r && lua_isstring(uL, -1)) ? lua_tostring(uL, -1) : "";
        lua_settop(uL, 0);
        return v;
    };

    // One frame of the interface while the game is paused. The pause between two is real,
    // because gamemain.lua leaves out AvatarUpdate when less than 0.1 s have gone by the clock.
    // Time is a float in Lua, so its own steps are added.
    const double kSysTime = std::atof(
        ui_str("return tostring(GetSystemTimeSeconds())").c_str());
    const float kSysTimeF = static_cast<float>(kSysTime);
    const double kTimeUlp =
        static_cast<double>(std::nextafterf(kSysTimeF, HUGE_VALF) - kSysTimeF);
    const double kUnthrottled = std::max(0.11, 3.0 * kTimeUlp);
    spdlog::info("[gameoverbeat] clock: GetSystemTimeSeconds()={:.1f}, float32 "
                 "ULP={:.4f}s vs gamemain's 0.1s throttle window; unthrottled "
                 "probe sleep={:.3f}s", kSysTime, kTimeUlp, kUnthrottled);
    double beat_accum = 0.0;
    struct FrameResult { int beats; bool raised; std::string err;
                         bool dispatched = false; };
    // `beat_only`: OnBeat only with a beat, as the program does. A does without it, to show the
    // error.
    auto paused_frame = [&](double dt, bool run_pump, bool beat_only = false) {
        FrameResult fr{0, false, ""};
        if (dt > 0.0)
            std::this_thread::sleep_for(std::chrono::duration<double>(dt));
        if (run_pump) {
            fr.beats = osc::lua::beats_for_frame(beat_accum, dt);
            for (int i = 0; i < fr.beats; ++i) osc::lua::sync_beat(gL, uL);
        }
        if (beat_only && fr.beats == 0) return fr;
        fr.dispatched = true;
        auto r = ui_lua_state.do_string(
            "import('/lua/ui/game/gamemain.lua').OnBeat()");
        if (!r) { fr.raised = true; fr.err = r.error().message; }
        lua_settop(uL, 0);
        return fr;
    };
    auto is_avatar_raise = [](const std::string& m) {
        return m.find("avatars.lua") != std::string::npos &&
               m.find("faction") != std::string::npos;
    };

    // -- The list of the beat --
    // A probe before AvatarUpdate and one behind it: the first runs in any case, the second
    // only if nothing before it has raised.
    auto add_probe = [&](const char* key) {
        return static_cast<bool>(ask(uL, script::gate_count_beats, key));
    };
    auto probe_count = [&](const char* key) {
        return std::atoi(ui_str(std::string("return tostring(rawget(_G, '") +
                                key + "'))").c_str());
    };
    const bool lead_ok = add_probe("__osc_beat_lead");
    const std::string focus0 = ui_str("return tostring(GetFocusArmy())");
    {
        const int before = probe_count("__osc_beat_lead");
        const auto fr = paused_frame(kUnthrottled, false);
        const int fired = probe_count("__osc_beat_lead") - before;
        spdlog::info("[gameoverbeat] D0: focus army {} before game over; one "
                     "beat with the lead probe registered -> lead fired {} "
                     "time(s), raise='{}'", focus0, fired, fr.err);
        if (!lead_ok || fired != 1 || fr.raised) {
            spdlog::error("[FAIL] gameoverbeat D0: the shipped beat loop did "
                          "not run a registered beat function cleanly before "
                          "the game ended (probe registered={}, fired={}, "
                          "raise='{}'). Everything below would be vacuous.",
                          lead_ok, fired, fr.err);
            return 1;   // no denominator, no gate
        }
    }

    // -- AvatarUpdate is in the list --
    // It is not there by itself when there is no picture. Registered by the scripts' own way
    // and while an army is watched, because avatars.lua reads its faction when it is loaded.
    const std::string mod_before = ui_str(R"(
        local m = rawget(_G, '__modules')
        return (m and m['/lua/ui/game/avatars.lua']) and 'loaded' or 'not-loaded'
    )");
    const std::string reg_site = ui_str(R"(
        local avatars = import('/lua/ui/game/avatars.lua')
        local ok = pcall(avatars.CreateAvatarUI, GetFrame(0))
        if ok then return 'CreateAvatarUI' end
        local ok2, err = pcall(avatars.FocusArmyChanged)
        if ok2 then return 'FocusArmyChanged' end
        return 'NONE: ' .. tostring(err)
    )");
    const bool tail_ok = add_probe("__osc_beat_tail");
    {
        const int lead_before = probe_count("__osc_beat_lead");
        const int tail_before = probe_count("__osc_beat_tail");
        const auto fr = paused_frame(kUnthrottled, false);
        const int lead = probe_count("__osc_beat_lead") - lead_before;
        const int tail = probe_count("__osc_beat_tail") - tail_before;
        spdlog::info("[gameoverbeat] D1: avatars.lua was '{}' before this "
                     "part; avatar beat function registered via {}; one beat "
                     "at VALID focus -> raise='{}', lead fired {}, tail fired "
                     "{}", mod_before, reg_site, fr.err, lead, tail);
        if (reg_site.rfind("NONE", 0) == 0 || !tail_ok || fr.raised ||
            lead != 1 || tail != 1) {
            spdlog::error("[FAIL] gameoverbeat D1: could not get AvatarUpdate "
                          "into the beat loop cleanly with a probe behind it "
                          "(site='{}', raise='{}', lead={}, tail={}). Parts A "
                          "and B would be measuring an empty population.", reg_site, fr.err, lead, tail);
            return 1;   // no denominator, no gate
        }
    }

    // -- A --
    // One beat without the sync: it must raise, and the probe behind it must be silent.
    osc::lua::set_focus_army(uL, -1);
    const std::string focus_obs = ui_str("return tostring(GetFocusArmy())");
    const std::string sync_pending = [&] {
        auto r = sim_lua_state->do_string(
            "local S = rawget(_G, 'Sync')\n"
            "return tostring(S and S.FocusArmyChanged and 'set' or 'unset')");
        std::string v = (r && lua_isstring(gL, -1)) ? lua_tostring(gL, -1) : "";
        lua_settop(gL, 0);
        return v;
    }();
    {
        const int lead_before = probe_count("__osc_beat_lead");
        const int tail_before = probe_count("__osc_beat_tail");
        const auto fr = paused_frame(kUnthrottled, false);
        const int lead = probe_count("__osc_beat_lead") - lead_before;
        const int tail = probe_count("__osc_beat_tail") - tail_before;
        spdlog::info("[gameoverbeat] A: focus {} -> {}, "
                     "Sync.FocusArmyChanged={} (undelivered); one UNPUMPED "
                     "beat -> avatar raise={}, lead fired {}, tail fired {}",
                     focus0, focus_obs, sync_pending,
                     fr.raised && is_avatar_raise(fr.err), lead, tail);
        if (focus_obs != "-1") {
            spdlog::error("[FAIL] gameoverbeat A: GetFocusArmy() is '{}' after "
                          "set_focus_army(-1); avatars.lua:824 tests it "
                          "against -1 exactly.", focus_obs);
            failures++;
        }
        if (sync_pending != "set") {
            spdlog::error("[FAIL] gameoverbeat A: the focus flip did not leave "
                          "Sync.FocusArmyChanged set on the sim VM (got '{}'), "
                          "so there is no message for the beat to deliver and "
                          "part B measures nothing.", sync_pending);
            failures++;
        }
        if (!fr.raised || !is_avatar_raise(fr.err)) {
            spdlog::error("[FAIL] gameoverbeat A: an unpumped beat at observer "
                          "focus did NOT raise in avatars.lua (raise='{}'). "
                          "Either AvatarUpdate is not registered in this boot "
                          "or the shipped line changed — either way part B's "
                          "'0 raises' would prove nothing.",
                          fr.err);
            failures++;
        }
        if (lead != 1 || tail != 0) {
            spdlog::error("[FAIL] gameoverbeat A: through a raising beat loop "
                          "the lead probe fired {} time(s) and the tail probe "
                          "{}. Expected 1 and 0: gamemain.OnBeat has no pcall, "
                          "so the raise must let everything BEFORE "
                          "AvatarUpdate run and stop everything after it. Any "
                          "other pair means this instrument is not measuring "
                          "the blast radius.", lead, tail);
            failures++;
        }
    }

    // -- B --
    // A second of frames as the program runs them: none may raise.
    const int kFrames = 60;
    int raises = 0, other = 0, beats = 0, first_clean = -1;
    int first_beat_frame = -1, raises_after_first_beat = 0, dispatches = 0;
    std::string first_other;
    const int lead_before = probe_count("__osc_beat_lead");
    const int tail_before = probe_count("__osc_beat_tail");
    for (int i = 0; i < kFrames; ++i) {
        const auto fr = paused_frame(1.0 / 60.0, true, /*beat_only=*/true);
        beats += fr.beats;
        if (fr.dispatched) ++dispatches;
        if (first_beat_frame < 0 && fr.beats > 0) first_beat_frame = i;
        if (fr.raised) {
            if (is_avatar_raise(fr.err)) {
                ++raises;
                if (first_beat_frame >= 0) ++raises_after_first_beat;
            } else { ++other; if (first_other.empty()) first_other = fr.err; }
        } else if (first_clean < 0) {
            first_clean = i;
        }
    }
    const int lead_fired = probe_count("__osc_beat_lead") - lead_before;
    const int tail_fired = probe_count("__osc_beat_tail") - tail_before;
    // And once more after a pause, since a beat that comes too soon would leave AvatarUpdate
    // out.
    std::this_thread::sleep_for(std::chrono::duration<double>(kUnthrottled));
    const std::string still_registered = ui_str(R"(
        local ok = pcall(function()
            import('/lua/ui/game/gamemain.lua').OnBeat()
        end)
        return ok and 'removed' or 'still-raising'
    )");
    spdlog::info("[gameoverbeat] B: {} paused frames delivered {} beat(s) and "
                 "{} OnBeat dispatch(es), first beat at frame {}; avatar "
                 "raises={} of which {} at or after that beat; other raises={}, "
                 "lead fired {}, tail fired {}, first clean beat at frame {}, "
                 "AvatarUpdate {}",
                 kFrames, beats, dispatches, first_beat_frame, raises,
                 raises_after_first_beat, other, lead_fired, tail_fired,
                 first_clean, still_registered);
    if (!first_other.empty())
        spdlog::info("[gameoverbeat] B: (informational) a NON-avatar beat "
                     "function raised: {}", first_other);
    if (beats < 1) {
        spdlog::error("[FAIL] gameoverbeat B: the paused pump delivered {} "
                      "beats over {} frames. The scripts hear nothing while it is paused.", beats, kFrames);
        failures++;
    }
    if (still_registered != "removed") {
        spdlog::error("[FAIL] gameoverbeat B: avatars.lua still raises after "
                      "{} paused beats, so FocusArmyChanged never reached it "
                      "and RemoveBeatFunction never ran.", beats);
        failures++;
    }
    if (first_beat_frame < 0) {
        spdlog::error("[FAIL] gameoverbeat B: no beat was delivered in {} "
                      "paused frames, so 'raises after the first beat' has no "
                      "first beat to be measured against.", kFrames);
        failures++;
    }
    if (raises_after_first_beat != 0) {
        spdlog::error("[FAIL] gameoverbeat B: {} avatar raise(s) at or after "
                      "the first delivered beat (frame {}). The beat is "
                      "running and it is not carrying Sync.FocusArmyChanged "
                      "through to avatars.FocusArmyChanged().",
                      raises_after_first_beat, first_beat_frame);
        failures++;
    }
    // Not before the first beat either.
    if (raises != 0) {
        spdlog::error("[FAIL] gameoverbeat B: {} avatar raise(s) over {} OnBeat "
                      "dispatch(es) in {} paused frames. With OnBeat riding the "
                      "beat there is no frame left in which avatars.lua "
                      "can be called before FocusArmyChanged reaches it.",
                      raises, dispatches, kFrames);
        failures++;
    }
    // There must have been beats.
    if (dispatches < 1) {
        spdlog::error("[FAIL] gameoverbeat B: {} OnBeat dispatch(es) over {} "
                      "frames — every raise count above is over an empty "
                      "population.", dispatches, kFrames);
        failures++;
    }
    // What it has to be: the probe runs once for each beat without an error before it.
    const int tail_expected = dispatches - raises - other;
    if (lead_fired != dispatches || tail_fired != tail_expected) {
        spdlog::error("[FAIL] gameoverbeat B: over {} OnBeat dispatch(es) in {} "
                      "frames the lead probe fired {} time(s) (want {}) and the "
                      "tail probe {} (want {}, i.e. every dispatch that did not "
                      "raise). A beat function registered after AvatarUpdate is "
                      "still being skipped — the blast radius is not closed.",
                      dispatches, kFrames, lead_fired, dispatches, tail_fired,
                      tail_expected);
        failures++;
    }

    if (failures == 0) spdlog::info("[PASS] game-over beat gate");
    else spdlog::info("[FAIL] game-over beat gate ({} failure(s))", failures);
    return failures == 0 ? 0 : 1;
}

/// A match for two on a map for eight has two players and no more.
/// ScenarioUtils.InitializeArmies gives every army that ListArmies() names a commander.
/// SCMP_009 also has two civilian armies:
/// 1. the simulation has 2 + 2 armies, players and civilians counted apart;
/// 2. so do ListArmies() and ArmyBrains;
/// 3. there are exactly two COMMAND units;
/// 4. each commander's brain has the AIBrain class, and DoTakeDamage runs.
int run_phantom_army_test(const osc::BootContext& ctx) {
    auto& ui_lua_state = ctx.ui_lua_state;
    auto& sim_lua_state = ctx.sim_lua_state;
    auto& sim_state = ctx.sim_state;
    auto& map_path = ctx.map_path;

    if (!map_path.empty()) {
        spdlog::error("--phantom-army-test runs from the no-map front-end "
                      "boot; omit --map");
        return 1;
    }
    spdlog::info("=== Phantom Army Test ===");

    lua_State* uiL = ui_lua_state.raw();
    if (const auto error = osc::scripts::run(uiL, script::gate_phantom_session, 1)) {
        spdlog::error("[FAIL] could not build sessionConfig: {}",
                      *error);
        return 1;
    }
    {
        lua_pushstring(uiL, "__osc_front_end_data");
        lua_rawget(uiL, LUA_REGISTRYINDEX);
        auto* fed = static_cast<osc::FrontEndData*>(lua_touserdata(uiL, -1));
        lua_pop(uiL, 1);
        if (!fed) {
            spdlog::error("[FAIL] no FrontEndData on the UI state");
            return 1;
        }
        fed->set(uiL, "sessionConfig", lua_gettop(uiL));
        lua_pop(uiL, 1);
    }

    const bool reload_ok = started(osc::launch_match(ctx, "/maps/SCMP_009/SCMP_009_scenario.lua"));
    if (!reload_ok) {
        spdlog::error("[FAIL] reload sequence failed");
        return 1;
    }

    int failures = 0;

    // 1. Players and civilians apart, or one too many would hide one too few.
    const size_t sim_armies = sim_state->army_count();
    int sim_players = 0, sim_civilians = 0;
    for (size_t a = 0; a < sim_armies; ++a) {
        auto* b = sim_state->army_at(a);
        if (!b) continue;
        (b->is_civilian() ? sim_civilians : sim_players)++;
    }
    const int kPhantomTotal = kPhantomPlayers + kPhantomCivilians;
    if (sim_players != kPhantomPlayers ||
        sim_civilians != kPhantomCivilians) {
        spdlog::error("[FAIL] SimState has {} armies ({} player + {} "
                      "civilian), expected {} + {} — the session either "
                      "fields armies that have no players or drops "
                      "the map's ExtraArmies",
                      sim_armies, sim_players, sim_civilians,
                      kPhantomPlayers, kPhantomCivilians);
        failures++;
    } else {
        spdlog::info("[PASS] SimState army count == {} player + {} civilian "
                     "(session-sized, ExtraArmies created)",
                     sim_players, sim_civilians);
    }

    for (int i = 0; i < 30; ++i) sim_state->tick();

    lua_State* sL = sim_lua_state->raw();
    auto count = [&](const char* chunk) -> long {
        if (!sim_lua_state->do_string(chunk)) return -1;
        long v = lua_isnumber(sL, -1)
                     ? static_cast<long>(lua_tonumber(sL, -1))
                     : -1;
        lua_settop(sL, 0);
        return v;
    };

    // 2. What the scripts go through, and ArmySetup[name].Civilian, by which they tell.
    // 'ARMY_9' is a civilian although its name does not say so.
    const long listed = count("return table.getn(ListArmies())");
    const long brains = count(R"(
        local n = 0
        for _ in ArmyBrains do n = n + 1 end
        return n
    )");
    const long setup_civ = count(R"(
        local n = 0
        for _, a in ScenarioInfo.ArmySetup do
            if a.Civilian then n = n + 1 end
        end
        return n
    )");
    const long setup_army9_civ = count(R"(
        local a = ScenarioInfo.ArmySetup['ARMY_9']
        if not a then return -1 end
        if a.Civilian then return 1 end
        return 0
    )");
    if (listed != kPhantomTotal || brains != kPhantomTotal ||
        setup_civ != kPhantomCivilians || setup_army9_civ != 1) {
        spdlog::error("[FAIL] ListArmies()={} ArmyBrains={} ArmySetup "
                      "Civilian={} ARMY_9.Civilian={} (expected {}/{}/{}/1) "
                      "— shipped InitializeArmies iterates ListArmies() and "
                      "reads ArmySetup[name].Civilian off each entry",
                      listed, brains, setup_civ, setup_army9_civ,
                      kPhantomTotal, kPhantomTotal, kPhantomCivilians);
        failures++;
    } else {
        spdlog::info("[PASS] ListArmies()=={0}, ArmyBrains=={0}, {1} "
                     "ArmySetup entries carry Civilian=true, and ARMY_9 is "
                     "one of them (a name-substring rule misses it)",
                     kPhantomTotal, setup_civ);
    }

    // 3. All COMMAND units, counted in the registry, because an army too many has no brain in
    // Lua. Civilians have units but no commander.
    long command_units = 0;
    sim_state->entity_registry().for_each([&](osc::sim::Entity& e) {
        if (!e.is_unit() || e.destroyed()) return;
        if (static_cast<osc::sim::Unit&>(e).has_category("COMMAND"))
            ++command_units;
    });
    if (command_units != kPhantomPlayers) {
        spdlog::error("[FAIL] {} COMMAND units in a {}-player game with {} "
                      "civilian armies (expected {}) — phantom ACUs on "
                      "unused slots, or a civilian army that was handed a "
                      "commander",
                      command_units, kPhantomPlayers, kPhantomCivilians,
                      kPhantomPlayers);
        failures++;
    } else {
        spdlog::info("[PASS] exactly {} COMMAND units — no phantom ACUs and "
                     "no civilian commander", command_units);
    }

    // 4. Every commander can be hit.
    const Answer hit = ask(sim_lua_state->raw(), script::gate_damage_commanders);
    const int bad_damage = hit.whole(0);
    const int tested_damage = hit.whole(1);
    if (bad_damage != 0) {
        spdlog::error("[FAIL] {} ACUs lack a working "
                      "OnPlayCommanderUnderAttackVO / DoTakeDamage path — "
                      "the playtest's 706-error shape", bad_damage);
        failures++;
    } else {
        spdlog::info("[PASS] all {} ACUs carry AIBrain:"
                     "OnPlayCommanderUnderAttackVO and DoTakeDamage runs "
                     "clean", tested_damage);
    }

    if (failures > 0) {
        spdlog::error("[FAIL] phantom army test: {} assertion(s) failed",
                      failures);
        return 1;
    }
    spdlog::info("[PASS] phantom army test: a {}-player session on SCMP_009 "
                 "fields exactly {} player armies and the map's {} "
                 "ExtraArmies", kPhantomPlayers, kPhantomPlayers,
                 kPhantomCivilians);
    return 0;
}

} // namespace osc::diagnostics
