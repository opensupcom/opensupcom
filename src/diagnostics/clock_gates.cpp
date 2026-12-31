/// Time: `--beatclock-test`, `--pump-cadence-test`, `--simrate-test`.

#include "diagnostics/answer.hpp"
#include "diagnostics/gates.hpp"
#include "diagnostics/main_helpers.hpp"

#include "boot_context.hpp"
#include "core/game_state.hpp"
#include "core/types.hpp"
#include "lua/lua_state.hpp"
#include "sim/sim_state.hpp"
#include "ui/console_command.hpp"

extern "C" {
#include <lua.h>
}

#include <spdlog/spdlog.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <thread>

namespace osc::diagnostics {

/// The interface's clock is fine enough for gamemain.lua, which compares it with 0.1 s. Numbers
/// in Lua are floats, so it has to count from the start of the program, as retail's do (exe
/// 0x008491c0, 0x008c3ff0, 0x00761f60).
///   CLOCK   more than one value in many samples, and how small the steps are;
///   WINDOW  real pauses of 50 ms, measured by the script's own subtraction;
///   PROFILE the same for the simulation's clock.
/// The steps may be a tenth of the 0.1 s.
int run_beat_clock_gate(const osc::BootContext& ctx) {
    auto& ui_lua_state = ctx.ui_lua_state;
    lua_State* uL = ui_lua_state.raw();
    int failures = 0;

    auto ui_str = [&](const std::string& chunk) {
        auto r = ui_lua_state.do_string(chunk.c_str());
        if (!r)
            spdlog::error("[beatclock] ui probe raised: {}",
                          r.error().message);
        std::string v = (r && lua_isstring(uL, -1)) ? lua_tostring(uL, -1) : "";
        lua_settop(uL, 0);
        return v;
    };

    // -- CLOCK --
    // The differences are taken in Lua, where the numbers are floats. The clock never goes
    // back, so each difference above 0 is a new value.
    constexpr int kSamples = 4000;
    const Answer clock = ask(uL, script::gate_clock_steps, kSamples).logged("beatclock");
    const int distinct = clock.whole(0);
    const double step = clock.number(1), first = clock.number(2);
    if (clock.values.size() != 3) {
        spdlog::error("[FAIL] beatclock CLOCK: the probe returned '{}', which "
                      "is not the three numbers this gate reads. Nothing was "
                      "measured.", clock.text());
        return 1;
    }
    const float first_f = static_cast<float>(first);
    const double ulp =
        static_cast<double>(std::nextafterf(first_f, HUGE_VALF) - first_f);
    spdlog::info("[beatclock] CLOCK: {} sample(s) of GetSystemTimeSeconds() -> "
                 "{} distinct value(s), smallest non-zero step {:.9f}s, "
                 "first value {:.6f}s (float32 ULP {:.9f}s) vs gamemain.lua's "
                 "0.1s window",
                 kSamples, distinct, step, first, ulp);
    if (distinct < 2) {
        spdlog::error("[FAIL] beatclock CLOCK: {} of {} samples were distinct "
                      "— the clock did not move at all during the probe, so "
                      "every resolution number above is vacuous.",
                      distinct, kSamples);
        ++failures;
    }
    if (ulp > 0.01) {
        spdlog::error("[FAIL] beatclock CLOCK: float32 ULP at {:.1f}s is "
                      "{:.6f}s. gamemain.lua:766 compares this clock against a "
                      "0.1s window, so the throttle is quantised to {:.1f}Hz "
                      "and depends on the epoch, not on time.",
                      first, ulp, 1.0 / ulp);
        ++failures;
    }
    if (step > 0.01) {
        spdlog::error("[FAIL] beatclock CLOCK: the smallest non-zero step the "
                      "clock took over {} samples was {:.6f}s — coarser than a "
                      "tenth of the 0.1s window it is compared against.",
                      kSamples, step);
        ++failures;
    }

    // -- WINDOW --
    // As gamemain.lua does it, in Lua.
    constexpr int kIntervals = 8;
    constexpr double kSleep = 0.05;   // half the window, so it MUST be resolved
    double worst = 0.0;
    int measured = 0;
    for (int i = 0; i < kIntervals; ++i) {
        ui_str("rawset(_G, '__osc_clk_last', GetSystemTimeSeconds()) "
               "return 'ok'");
        const auto t0 = std::chrono::steady_clock::now();
        std::this_thread::sleep_for(std::chrono::duration<double>(kSleep));
        const std::string d = ui_str(
            "return string.format('%.9f', GetSystemTimeSeconds() - "
            "rawget(_G, '__osc_clk_last'))");
        const double truth =
            std::chrono::duration<double>(std::chrono::steady_clock::now() - t0)
                .count();
        double lua_delta = 0.0;
        if (std::sscanf(d.c_str(), "%lf", &lua_delta) != 1) continue;
        ++measured;
        worst = std::max(worst, std::fabs(lua_delta - truth));
    }
    spdlog::info("[beatclock] WINDOW: {} of {} interval(s) measured; worst "
                 "disagreement between Lua's own `GetSystemTimeSeconds() - "
                 "last` and steady_clock over a {:.0f}ms sleep: {:.6f}s",
                 measured, kIntervals, kSleep * 1000.0, worst);
    if (measured < kIntervals) {
        spdlog::error("[FAIL] beatclock WINDOW: only {} of {} intervals "
                      "produced a reading — the worst-case above is over a "
                      "population this gate did not fully sample.",
                      measured, kIntervals);
        ++failures;
    }
    if (worst > 0.01) {
        spdlog::error("[FAIL] beatclock WINDOW: Lua's clock disagreed with real "
                      "time by {:.6f}s over a {:.0f}ms interval. A clock that "
                      "cannot represent half the window it is compared against "
                      "decides gamemain.lua:766 by quantisation.",
                      worst, kSleep * 1000.0);
        ++failures;
    }

    // -- PROFILE --
    // GetSystemTimeSecondsOnlyForProfileUse of the simulation goes by real time as well. No
    // tick runs here, so the time of the game stands still, and that is measured, too.
    auto& sim_lua_state = ctx.sim_lua_state;
    if (!sim_lua_state) {
        spdlog::error("[FAIL] beatclock PROFILE: no sim VM in this boot, so "
                      "the sim-side profiling clock was never asked.");
        ++failures;
    } else {
        lua_State* gL = sim_lua_state->raw();
        auto sim_str = [&](const std::string& chunk) {
            auto r = sim_lua_state->do_string(chunk.c_str());
            if (!r)
                spdlog::error("[beatclock] sim probe raised: {}",
                              r.error().message);
            std::string v = (r && lua_isstring(gL, -1)) ? lua_tostring(gL, -1)
                                                        : "";
            lua_settop(gL, 0);
            return v;
        };

        // 1. The function is there; without it everything below would look like 0.
        const std::string present = sim_str(
            "return type(rawget(_G, "
            "'GetSystemTimeSecondsOnlyForProfileUse'))");
        if (present != "function") {
            spdlog::error("[FAIL] beatclock PROFILE: the sim VM's "
                          "GetSystemTimeSecondsOnlyForProfileUse is '{}', not "
                          "'function'. 22 of 3777 shipped .lua entries call "
                          "it.", present);
            ++failures;
        } else {
            constexpr double kProfSleep = 0.20;
            const std::string before = sim_str(
                "return string.format('%.9f %.9f', "
                "GetSystemTimeSecondsOnlyForProfileUse(), GetGameTimeSeconds())");
            const auto t0 = std::chrono::steady_clock::now();
            std::this_thread::sleep_for(
                std::chrono::duration<double>(kProfSleep));
            const std::string after = sim_str(
                "return string.format('%.9f %.9f', "
                "GetSystemTimeSecondsOnlyForProfileUse(), GetGameTimeSeconds())");
            const double truth =
                std::chrono::duration<double>(
                    std::chrono::steady_clock::now() - t0).count();

            double p0 = 0.0, g0 = 0.0, p1 = 0.0, g1 = 0.0;
            const bool parsed =
                std::sscanf(before.c_str(), "%lf %lf", &p0, &g0) == 2 &&
                std::sscanf(after.c_str(), "%lf %lf", &p1, &g1) == 2;
            if (!parsed) {
                spdlog::error("[FAIL] beatclock PROFILE: the probe returned "
                              "'{}' / '{}', which are not the pairs this gate "
                              "reads. Nothing was measured.", before, after);
                ++failures;
            } else {
                const double d_prof = p1 - p0;
                const double d_game = g1 - g0;
                spdlog::info("[beatclock] PROFILE: over a {:.0f}ms real sleep "
                             "with the sim NOT pumped, the sim VM's "
                             "GetSystemTimeSecondsOnlyForProfileUse advanced "
                             "{:.6f}s and GetGameTimeSeconds advanced {:.6f}s "
                             "(steady_clock: {:.6f}s; profile clock read "
                             "{:.6f} -> {:.6f}s since app start)",
                             kProfSleep * 1000.0, d_prof, d_game, truth,
                             p0, p1);
                if (d_game != 0.0) {
                    spdlog::warn("[beatclock] PROFILE: game time moved by "
                                 "{:.6f}s during the probe, so the "
                                 "wall-vs-game discriminator below is weaker "
                                 "than a frozen-sim one. It is still valid "
                                 "while d_game << d_prof.", d_game);
                }
                if (std::fabs(d_prof - truth) > 0.01) {
                    spdlog::error("[FAIL] beatclock PROFILE: the sim's "
                                  "profiling clock advanced {:.6f}s over a "
                                  "{:.6f}s real sleep. Retail's 0x00761f60 is "
                                  "CurrentTime's own body and counts from "
                                  "application start; a clock bound to game "
                                  "time answers 0 here and makes "
                                  "ScenarioUtilities.lua's \"Time to spawn\" "
                                  "report 0 for a spawn that took seconds.", d_prof, truth);
                    ++failures;
                }
                if (d_prof <= d_game) {
                    spdlog::error("[FAIL] beatclock PROFILE: the profiling "
                                  "clock advanced {:.6f}s and game time "
                                  "advanced {:.6f}s — it is not distinguishable "
                                  "from game time.", d_prof, d_game);
                    ++failures;
                }
            }
        }

        // 2. This name is in none of the programs, so we must not have it.
        const std::string invented = sim_str(
            "return type(rawget(_G, "
            "'GetSystemTimeSecondsOnlyUseForProfileUseRealClock'))");
        spdlog::info("[beatclock] PROFILE: sim-VM type of "
                     "GetSystemTimeSecondsOnlyUseForProfileUseRealClock is "
                     "'{}' (retail images containing that name: 0 of 3; "
                     "shipped .lua entries calling it: 0 of 3777)", invented);
        if (invented != "nil") {
            spdlog::error("[FAIL] beatclock PROFILE: the sim VM still provides "
                          "GetSystemTimeSecondsOnlyUseForProfileUseRealClock "
                          "('{}'). It fails the ownership test on its own "
                          "name.", invented);
            ++failures;
        }
    }

    if (failures == 0) spdlog::info("[PASS] beat clock gate");
    else spdlog::info("[FAIL] beat clock gate ({} failure(s))", failures);
    return failures == 0 ? 0 : 1;
}

/// The loops of the tests have as many beats as the game's own: one for each SECONDS_PER_TICK,
/// not one for each frame. Counted by harness_beat itself. One beat may be left over.
int run_pump_cadence_gate(const osc::BootContext& ctx) {
    auto& ui_lua_state = ctx.ui_lua_state;
    auto& ui_thread_manager = ctx.ui_thread_manager;
    auto& ui_registry = ctx.ui_registry;
    osc::u32 frames = ctx.ui_frame_count;
    int failures = 0;

    const auto before = harness_beat_stats();

    // 600 frames are 10 s and so 100 beats. Not those that go by the clock, whose number
    // depends on the machine.
    pump_ui_frames(ui_lua_state, ui_thread_manager, 600, frames);
    pump_ui_frames_with_controls(ui_lua_state, ui_thread_manager, ui_registry,
                                 600, frames);

    const long pumped_frames = harness_beat_stats().frames - before.frames;
    const long pumped_beats  = harness_beat_stats().beats  - before.beats;

    // The time of the frames / SECONDS_PER_TICK.
    const double nominal_seconds = pumped_frames * (1.0 / 60.0);
    const long   expect =
        static_cast<long>(nominal_seconds / osc::sim::SimState::SECONDS_PER_TICK);

    spdlog::info("[pumpcadence] pump frames={} beats={} expect={} "
                 "(SECONDS_PER_TICK={:.2f}s, nominal frame 1/60 s)",
                 pumped_frames, pumped_beats, expect,
                 osc::sim::SimState::SECONDS_PER_TICK);

    // There must have been any.
    if (pumped_frames < 1) {
        spdlog::error("[FAIL] pumpcadence: the pumps ran {} frame(s) — every "
                      "number below is over an empty run.", pumped_frames);
        failures++;
    }
    if (pumped_beats < 1) {
        spdlog::error("[FAIL] pumpcadence: {} beat(s) over {} pumped frame(s). "
                      "A pump that never beats passes a ratio test by "
                      "vacuity, and no beat function would ever run in a "
                      "harness again.", pumped_beats, pumped_frames);
        failures++;
    }
    if (pumped_frames <= pumped_beats) {
        spdlog::error("[FAIL] pumpcadence: frames={} is not greater than "
                      "beats={}. At 1/60 s a frame against a {:.2f}s beat the "
                      "pumps must out-run the beat 6:1; equality IS the "
                      "per-frame defect.",
                      pumped_frames, pumped_beats,
                      osc::sim::SimState::SECONDS_PER_TICK);
        failures++;
    }
    if (std::labs(pumped_beats - expect) > 1) {
        spdlog::error("[FAIL] pumpcadence: {} beat(s) over {} pumped frame(s) "
                      "= {:.2f}s of nominal frame time, where the production "
                      "rule (osc::lua::beats_for_frame) gives {}. A harness "
                      "pump has drifted off the cadence main() runs.",
                      pumped_beats, pumped_frames, nominal_seconds, expect);
        failures++;
    }

    if (failures) {
        spdlog::error("[pumpcadence] PUMP FAILED — {} assertion(s)", failures);
        return 1;
    }
    spdlog::info("[pumpcadence] PUMP PASS — {} beat(s) over {} pumped frame(s) "
                 "({:.2f} frames per beat), matching the production rule",
                 pumped_beats, pumped_frames,
                 static_cast<double>(pumped_frames) / pumped_beats);
    return 0;
}

/// The speed of the game, set as the panel and the keys do, and what the scripts read then:
/// whole steps, 0 is normal, and ten of them are ten times as fast.
int run_sim_rate_gate(const osc::BootContext& ctx) {
    auto& ui = ctx.ui_lua_state;
    auto& mgr = ctx.game_state_mgr;
    lua_State* L = ui.raw();
    int failures = 0;
    const auto check = [&](bool ok, const std::string& what) {
        if (ok) spdlog::info("[simrate] [PASS] {}", what);
        else spdlog::error("[FAIL] simrate RATE: {}", what);
        failures += !ok;
    };
    // GetGameSpeed, GetSimRate and what NoteGameSpeedChanged last heard.
    if (!ui.do_string("local m = import('/lua/ui/uimain.lua')\n"
                      "local shipped = m.NoteGameSpeedChanged\n"
                      "rawset(_G, '__heard', '')\n"
                      "rawset(m, 'NoteGameSpeedChanged', function(who, speed)\n"
                      "  rawset(_G, '__heard', __heard .. string.format('%d:%+d ', who, speed))\n"
                      "  return shipped(who, speed)\n"
                      "end)")) {
        spdlog::error("[FAIL] simrate RATE: uimain.lua has no NoteGameSpeedChanged");
        return 1;
    }
    const auto told = [&] {
        auto r = ui.do_string("local heard = __heard rawset(_G, '__heard', '')\n"
                              "return string.format('%+d %+d ', GetGameSpeed(), GetSimRate()) .. heard");
        const std::string s = r && lua_isstring(L, -1) ? lua_tostring(L, -1) : "raised";
        lua_settop(L, 0);
        return s;
    };
    const auto after = [&](const char* command) {
        osc::ui::console_execute(L, command);
        return told();
    };
    const auto is = [&](const std::string& got, const std::string& want, const std::string& what) {
        check(got == want, what + ": '" + got + "', want '" + want + "'");
    };
    mgr.set_speed_option("adjustable");
    is(told(), "+0 +0 ", "a match begins at the normal speed");
    const double normal = mgr.speed();
    is(after("WLD_IncreaseSimRate"), "+1 +1 1:+1 ", "one step up");
    is(after("WLD_GameSpeed 10"), "+10 +10 1:+10 ", "ten steps up");
    check(normal == 1.0 && std::abs(mgr.speed() - 10.0) < 1e-9, "which is ten times as fast: " + std::to_string(mgr.speed()));
    if (osc::game_profile() == osc::GameProfile::FafExe) {
        is(after("WLD_IncreaseSimRate"), "+11 +11 1:+11 ", "and one more in FAF");
        is(after("WLD_GameSpeed 99"), "+50 +50 1:+50 ", "up to fifty");
        is(after("WLD_IncreaseSimRate"), "+50 +50 ", "and not a step more");
        is(after("WLD_GameSpeed 10"), "+10 +10 1:+10 ", "ten steps up again");
    } else {
        is(after("WLD_IncreaseSimRate"), "+10 +10 ", "and not a step more");
        is(after("WLD_GameSpeed 25"), "+10 +10 1:+10 ", "also when more is asked for");
    }
    mgr.note_ticks(1, 25, 40);
    is(told(), "+10 +3 ", "25 ticks of 65 in a second is what a speed of 3 has");
    mgr.note_ticks(1, 100, 0);
    is(told(), "+10 +10 ", "and nothing is missing any more");
    is(after("WLD_ResetSimRate"), "+0 +0 1:+0 ", "back to normal");
    is(after("WLD_ResetSimRate"), "+0 +0 ", "which it is already");
    is(after("WLD_DecreaseSimRate"), "-1 -1 1:-1 ", "one step down");
    mgr.set_speed_option("fast");
    is(after("WLD_IncreaseSimRate"), "+4 +4 ", "a fast match stays at four");
    mgr.set_speed_option("normal");
    is(after("WLD_GameSpeed 3"), "+0 +0 ", "and a normal one at none");
    mgr.set_speed_option("adjustable");
    if (failures == 0) spdlog::info("[simrate] [PASS] sim rate gate");
    return failures == 0 ? 0 : 1;
}

} // namespace osc::diagnostics
