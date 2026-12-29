/// `--uipanels-test`: the build queue and the bars for mass and energy.

#include "diagnostics/answer.hpp"
#include "diagnostics/gates.hpp"
#include "diagnostics/main_helpers.hpp"

#include "app/match_start.hpp"
#include "boot_context.hpp"
#include "core/game_state.hpp"
#include "core/types.hpp"
#include "lua/factory_queue.hpp"
#include "lua/lua_state.hpp"
#include "lua/moho_bindings.hpp"
#include "lua/sim_callbacks.hpp"
#include "lua/sync_channel.hpp"
#include "renderer/input_handler.hpp"
#include "sim/sim_callback_queue.hpp"
#include "sim/sim_state.hpp"
#include "sim/unit.hpp"
#include "sim/unit_command.hpp"
#include "ui/ui_control.hpp"
#include "ui/wld_ui_provider.hpp"

extern "C" {
#include <lua.h>
}

#include <spdlog/fmt/fmt.h>
#include <spdlog/spdlog.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <string>
#include <thread>
#include <vector>

namespace osc::diagnostics {

/// --uipanels-test: the list of what a factory builds, and the bars for mass and energy, as the
/// shipped panels show them.
/// Q1 SetCurrentFactoryForQueueDisplay(unit) has one entry for each run of the same unit, and
/// the counts add up to what the factory has to build;
/// Q2 so do the rows of construction.lua;
/// Q3 DecreaseBuildCountInQueue(index, n) takes exactly n away;
/// Q4 the panel follows while the factory builds;
/// E1 GetEconomyTotals() has all twelve numbers;
/// E2 maxStorage rises by exactly the StorageMass of a store that is built;
/// E3 the bar has those numbers;
/// E4 and its picture is as long;
/// E5 `reclaimed` is what the army has reclaimed since the match began. It goes up in the tick
/// of the reclaim and the income a tick later;
/// E6 so FAF's bar tells the two apart. Vanilla's shows both as income.
int run_uipanels_test(const osc::BootContext& ctx) {
    auto& ui_lua_state = ctx.ui_lua_state;
    auto& ui_registry = ctx.ui_registry;
    auto& wld_provider = ctx.wld_provider;
    auto& ui_thread_manager = ctx.ui_thread_manager;
    auto& ui_frame_count = ctx.ui_frame_count;
    auto& sim_lua_state = ctx.sim_lua_state;
    auto& sim_state = ctx.sim_state;
    auto& map_path = ctx.map_path;

    if (!map_path.empty()) {
        spdlog::error("--uipanels-test runs from the no-map front-end boot; "
                      "omit --map");
        return 1;
    }
    spdlog::info("=== UI Panels Gate (build queue and economy bars) ===");

    int failures = 0;

    // The same start as --build-click-test.
    osc::renderer::InputHandler input_handler;
    input_handler.set_player_army(0);
    {
        lua_State* uL0 = ui_lua_state.raw();
        lua_pushstring(uL0, "__osc_input_handler");
        lua_pushlightuserdata(uL0, &input_handler);
        lua_rawset(uL0, LUA_REGISTRYINDEX);
        lua_State* sL0 = sim_lua_state->raw();
        lua_pushstring(sL0, "__osc_input_handler");
        lua_pushlightuserdata(sL0, &input_handler);
        lua_rawset(sL0, LUA_REGISTRYINDEX);
    }
    if (!started(osc::launch_match(ctx, "/maps/SCMP_039/SCMP_039_scenario.lua",
                                   {.input = &input_handler}))) {
        spdlog::error("[FAIL] uipanels: reload sequence failed");
        return 1;
    }
    wld_provider.create_game_interface(ui_lua_state.raw(), false);
    pump_ui_frames_with_controls(ui_lua_state, ui_thread_manager, ui_registry,
                                 480, ui_frame_count);
    {
        auto ui_revealed = [&ui_lua_state]() {
            lua_State* u = ui_lua_state.raw();
            int top = lua_gettop(u);
            bool revealed = false;
            lua_pushstring(u, "__modules");
            lua_rawget(u, LUA_GLOBALSINDEX);
            if (lua_istable(u, -1)) {
                lua_pushstring(u, "/lua/ui/game/gamemain.lua");
                lua_rawget(u, -2);
                if (lua_istable(u, -1)) {
                    lua_pushstring(u, "gameUIHidden");
                    lua_rawget(u, -2);
                    revealed = lua_isboolean(u, -1) && !lua_toboolean(u, -1);
                }
            }
            lua_settop(u, top);
            return revealed;
        };
        auto load_complete = [&]() {
            return ui_revealed() && ui_registry.input_capture_top() == nullptr;
        };
        pump_ui_frames_realtime(ui_lua_state, ui_thread_manager, ui_registry,
                                10.0, ui_frame_count, load_complete);
        if (!load_complete()) {
            spdlog::error("[FAIL] uipanels: UI never revealed — nothing after "
                          "this point would be measuring the player's HUD");
            return 1;
        }
    }
    if (!sim_state || !sim_lua_state) {
        spdlog::error("[FAIL] uipanels: no sim after reload (precondition)");
        return 1;
    }
    lua_State* uL = ui_lua_state.raw();
    lua_State* sL = sim_lua_state->raw();

    // Changes of the list go this way.
    osc::sim::SimCallbackQueue ui_queue;
    lua_pushstring(uL, "__osc_sim_callback_queue");
    lua_pushlightuserdata(uL, &ui_queue);
    lua_rawset(uL, LUA_REGISTRYINDEX);

    // The main loop puts this there in a real game; without it the lists are empty.
    osc::lua::FactoryQueueDisplay factory_queue;
    lua_pushstring(uL, "__osc_factory_queue");
    lua_pushlightuserdata(uL, &factory_queue);
    lua_rawset(uL, LUA_REGISTRYINDEX);

    // == The list of what is built ==
    // A UEF T3 air factory with something to do.
    auto mk = sim_lua_state->do_string(R"(
        local fac = CreateUnit('ueb0302', GetFocusArmy(),
                               40, GetSurfaceHeight(40, 140), 140, 0, 0, 0)
        if not fac then return 0 end
        IssueBuildFactory({fac}, 'uea0101', 3)
        IssueBuildFactory({fac}, 'uea0103', 2)
        return fac:GetEntityId()
    )");
    const osc::u32 fac_id = (mk && lua_isnumber(sL, -1))
        ? static_cast<osc::u32>(lua_tonumber(sL, -1)) : 0;
    if (mk) lua_pop(sL, 1);
    auto* fac_e = fac_id ? sim_state->entity_registry().find(fac_id) : nullptr;
    if (!fac_e || !fac_e->is_unit()) {
        spdlog::error("[FAIL] uipanels: could not create the ueb0302 fixture "
                      "({})",
                      mk ? "CreateUnit returned nil" : mk.error().message);
        return 1;
    }
    auto* fac_u = static_cast<osc::sim::Unit*>(fac_e);

    // From the factory itself.
    auto sim_build_commands = [&](const char* bp) {
        int n = 0;
        for (const auto& c : fac_u->command_queue())
            if ((c.type == osc::sim::CommandType::BuildFactory ||
                 c.type == osc::sim::CommandType::BuildMobile ||
                 c.type == osc::sim::CommandType::Upgrade) &&
                (!bp || c.blueprint_id == bp))
                ++n;
        return n;
    };
    const int sim_total = sim_build_commands(nullptr);
    if (sim_total == 0) {
        spdlog::error("[FAIL] uipanels: the fixture queued 0 build commands "
                      "on the factory — the queue probe would be VACUOUS");
        return 1;
    }
    spdlog::info("[uipanels] fixture: factory #{} holds {} queued build "
                 "command(s) ({} uea0101, {} uea0103)",
                 fac_id, sim_total, sim_build_commands("uea0101"),
                 sim_build_commands("uea0103"));

    // By the interface's own way, which fills the panel.
    input_handler.set_selected({fac_id});
    if (osc::core::push_gamemain_or_global(uL, "OnSelectionChanged")) {
        lua_newtable(uL);                          // old = {}
        osc::lua::push_selected_units_for_ui(uL);  // new (the factory)
        lua_pushvalue(uL, -1);                     // added = new
        lua_newtable(uL);                          // removed = {}
        if (lua_pcall(uL, 4, 0, 0) != 0) {
            spdlog::error("[FAIL] uipanels: OnSelectionChanged(factory) "
                          "errored: {}", lua_tostring(uL, -1));
            lua_pop(uL, 1);
            return 1;
        }
    } else {
        spdlog::error("[FAIL] uipanels: OnSelectionChanged not resolvable");
        lua_pop(uL, 1);
        return 1;
    }
    pump_ui_frames_with_controls(ui_lua_state, ui_thread_manager, ui_registry,
                                 10, ui_frame_count);

    // -- Q1 --
    const Answer q1 = ask(uL, script::gate_panel_factory_queue);
    if (!q1) {
        spdlog::error("[FAIL] uipanels Q1: probe raised: {}",
                      q1.error);
        return 1;
    }
    const int nsel = q1.whole(0);
    const int q1_rows = q1.whole(1);
    const int q1_total = q1.whole(2);
    const std::string q1_ids = q1.text(3);
    if (nsel != 1) {
        spdlog::error("[FAIL] uipanels Q1: GetSelectedUnits() returned {} "
                      "unit(s), expected the 1 factory — the probe has no "
                      "subject", nsel);
        return 1;
    }
    if (q1_total != sim_total) {
        spdlog::error("[FAIL] uipanels Q1: "
                      "SetCurrentFactoryForQueueDisplay returned {} row(s) "
                      "totalling {} unit(s) ({}), but the factory holds {} "
                      "queued build command(s). construction.lua:2510 assigns "
                      "this straight to currentCommandQueue, so the panel can "
                      "only show what this returns.",
                      q1_rows, q1_total,
                      q1_ids.empty() ? "<empty>" : q1_ids, sim_total);
        ++failures;
    } else {
        spdlog::info("[PASS] uipanels Q1: "
                     "SetCurrentFactoryForQueueDisplay returned {} row(s) "
                     "totalling {} of {} queued build command(s) ({} )",
                     q1_rows, q1_total, sim_total, q1_ids);
    }

    // -- Q2 --
    const Answer q2 = ask(uL, script::gate_panel_queue_rows);
    if (!q2) {
        spdlog::error("[FAIL] uipanels Q2: probe raised: {}",
                      q2.error);
        return 1;
    }
    const int q2_rows = q2.whole(0);
    const int q2_stacks = q2.whole(1);
    const int q2_total = q2.whole(2);
    if (q2_rows < 0) {
        spdlog::error("[FAIL] uipanels Q2: construction.lua's "
                      "secondaryChoices grid does not exist — the queue "
                      "display was never built");
        ++failures;
    } else if (q2_total != sim_total) {
        spdlog::error("[FAIL] uipanels Q2: the shipped queue panel "
                      "holds {} row(s), {} of them queuestacks, totalling {} "
                      "unit(s) — the factory holds {}. THIS IS WHAT THE "
                      "PLAYER SEES.",
                      q2_rows, q2_stacks, q2_total, sim_total);
        ++failures;
    } else {
        spdlog::info("[PASS] uipanels Q2: the shipped queue panel "
                     "shows {} queuestack row(s) totalling {} of {} queued "
                     "build command(s)", q2_stacks, q2_total, sim_total);
    }

    // -- Q3 --
    auto q3 = ui_lua_state.do_string(R"(
        DecreaseBuildCountInQueue(1, 1)
        return true
    )");
    if (!q3) {
        spdlog::error("[FAIL] uipanels Q3: DecreaseBuildCountInQueue raised: "
                      "{}", q3.error().message);
        ++failures;
    } else {
        lua_pop(uL, 1);
        osc::lua::drain_sim_callbacks(ui_queue, *sim_state, sL);
        const int after = sim_build_commands(nullptr);
        if (after != sim_total - 1) {
            spdlog::error("[FAIL] uipanels Q3: "
                          "DecreaseBuildCountInQueue(1,1) left {} build "
                          "command(s) on the factory, expected {} — the "
                          "right-click on a queue icon and the queue DISPLAY "
                          "must read the same queue",
                          after, sim_total - 1);
            ++failures;
        } else {
            spdlog::info("[PASS] uipanels Q3: "
                         "DecreaseBuildCountInQueue(1,1) removed exactly one "
                         "build command ({} -> {})", sim_total, after);
        }
    }

    // == The bars ==
    // -- E1 --
    const Answer e1 = ask(uL, script::gate_economy_fields);
    if (!e1) {
        spdlog::error("[FAIL] uipanels E1: GetEconomyTotals probe raised: {}",
                      e1.error);
        ++failures;
    } else {
        const int e1_ok = e1.whole(0);
        if (e1_ok != 12) {
            spdlog::error("[FAIL] uipanels E1: GetEconomyTotals() "
                          "answered {} of 12 named fields with numbers; "
                          "missing:{}", e1_ok, e1.text(1));
            ++failures;
        } else {
            spdlog::info("[PASS] uipanels E1: GetEconomyTotals() "
                         "answers 12 of 12 named fields with numbers");
        }
    }

    // -- E2 --
    // By the blueprint's StorageMass. Some ticks first, because the numbers are only worked out
    // then.
    for (int i = 0; i < 10; ++i) sim_state->tick();
    {
        auto before = ui_lua_state.do_string(
            "return GetEconomyTotals().maxStorage.MASS");
        double max0 = (before && lua_isnumber(uL, -1)) ? lua_tonumber(uL, -1)
                                                       : -1.0;
        if (before) lua_pop(uL, 1);

        auto add = sim_lua_state->do_string(R"(
            local s = CreateUnit('ueb1106', GetFocusArmy(),
                                 60, GetSurfaceHeight(60, 140), 140, 0, 0, 0)
            if not s then return -1 end
            return s:GetBlueprint().Economy.StorageMass or -1
        )");
        double bp_storage = (add && lua_isnumber(sL, -1)) ? lua_tonumber(sL, -1)
                                                          : -1.0;
        if (add) lua_pop(sL, 1);
        for (int i = 0; i < 4; ++i) sim_state->tick();

        auto after = ui_lua_state.do_string(
            "return GetEconomyTotals().maxStorage.MASS");
        double max1 = (after && lua_isnumber(uL, -1)) ? lua_tonumber(uL, -1)
                                                      : -1.0;
        if (after) lua_pop(uL, 1);

        if (bp_storage <= 0.0) {
            spdlog::error("[FAIL] uipanels E2: could not read "
                          "ueb1106's Economy.StorageMass from the mounted "
                          "corpus ({}) — the relation has no right-hand side",
                          bp_storage);
            ++failures;
        } else if (max0 <= 0.0) {
            spdlog::error("[FAIL] uipanels E2: maxStorage.MASS is {} "
                          "BEFORE the storage structure. economy.lua divides "
                          "stored/maxStorage every beat, so a zero maximum "
                          "pins the bar (0/0) with no error raised.", max0);
            ++failures;
        } else if (std::fabs((max1 - max0) - bp_storage) > 0.5) {
            spdlog::error("[FAIL] uipanels E2: maxStorage.MASS went "
                          "{:.1f} -> {:.1f} (delta {:.1f}) when a ueb1106 "
                          "whose Economy.StorageMass is {:.1f} was built — "
                          "THE BAR'S MAXIMUM DOES NOT TRACK STORAGE",
                          max0, max1, max1 - max0, bp_storage);
            ++failures;
        } else {
            spdlog::info("[PASS] uipanels E2: maxStorage.MASS {:.1f} "
                         "-> {:.1f}, exactly the corpus's own "
                         "ueb1106.Economy.StorageMass ({:.1f})",
                         max0, max1, bp_storage);
        }
    }

    // -- E3 --
    // After real beats. gamemain.OnBeat leaves out the bars when less than 0.1 s have gone by
    // the clock, so the frames take their real time.
    {
        double beat_acc = 0.0;
        for (int f = 0; f < 30; ++f) {
            const int beats = osc::lua::beats_for_frame(beat_acc, 1.0 / 60.0);
            for (int i = 0; i < beats; ++i) {
                osc::core::call_on_beat(
                    uL, osc::sim::SimState::SECONDS_PER_TICK);
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
        }
        const Answer e3 = ask(uL, script::gate_storage_bar);
        if (!e3) {
            spdlog::error("[FAIL] uipanels E3: probe raised: {}",
                          e3.error);
            ++failures;
        } else {
            const std::string beat_err = e3.text(0);
            if (!beat_err.empty()) {
                spdlog::error("[FAIL] uipanels E3: gamemain.OnBeat "
                              "raised — FAF's OnBeat has no pcall, so every "
                              "beat function after the raise (economy's "
                              "included) never runs: {}", beat_err);
                ++failures;
            }
            if (!e3.yes(1)) {
                spdlog::error("[FAIL] uipanels E3: economy.lua's mass "
                              "storageBar does not exist — the economy bar "
                              "was never built");
                ++failures;
            } else {
                const double bmax = e3.number(2);
                const double bval = e3.number(3);
                const double bpct = e3.number(4);
                const double emax = e3.number(5);
                const double estored = e3.number(6);
                if (std::fabs(bmax - emax) > 0.5) {
                    spdlog::error("[FAIL] uipanels E3: the shipped "
                                  "StatusBar's range maximum is {:.1f} but "
                                  "GetEconomyTotals().maxStorage.MASS is "
                                  "{:.1f} — the bar is not scaled to the "
                                  "available storage", bmax, emax);
                    ++failures;
                } else if (std::fabs(bval - std::min(estored, emax)) > 0.5) {
                    spdlog::error("[FAIL] uipanels E3: the shipped "
                                  "StatusBar's value is {:.1f} but "
                                  "GetEconomyTotals().stored.MASS is {:.1f}",
                                  bval, estored);
                    ++failures;
                } else if (bpct < 0.0 || bpct > 1.0) {
                    spdlog::error("[FAIL] uipanels E3: the bar's fill "
                                  "fraction is {} — statusbar.lua computes "
                                  "(value-min)/(max-min), so this is a zero "
                                  "or negative range", bpct);
                    ++failures;
                } else {
                    spdlog::info("[PASS] uipanels E3: the shipped "
                                 "StatusBar reads range 0..{:.1f} value "
                                 "{:.1f} fill {:.3f}, matching "
                                 "GetEconomyTotals() ({:.1f}/{:.1f})",
                                 bmax, bval, bpct, estored, emax);
                }

                const double track = e3.number(7);
                const double fill = e3.number(8);
                if (track <= 0.0) {
                    spdlog::error("[FAIL] uipanels E4: the storage "
                                  "bar's track measures {:.1f} px wide — "
                                  "nothing can be drawn in it", track);
                    ++failures;
                } else if (std::fabs(fill / track - bpct) > 0.02) {
                    spdlog::error("[FAIL] uipanels E4: the fill bitmap "
                                  "spans {:.1f} of {:.1f} px ({:.3f}) but the "
                                  "bar's fill fraction is {:.3f} — the number "
                                  "is right and the BAR DOES NOT MOVE WITH IT",
                                  fill, track, fill / track, bpct);
                    ++failures;
                } else {
                    spdlog::info("[PASS] uipanels E4: the fill bitmap "
                                 "spans {:.1f} of {:.1f} px ({:.3f}), the "
                                 "fill fraction the numbers imply ({:.3f})",
                                 fill, track, fill / track, bpct);
                }
            }
        }
    }

    // -- E5 and E6 --
    // The commander has to have arrived, and the factory rests, because what it gives back is
    // income as well.
    {
        const auto* brain = sim_state->get_army(osc::lua::focus_army(uL));
        const bool was_paused = fac_u->is_paused();
        fac_u->set_paused(true);
        for (int i = 0; i < 100; ++i) sim_state->tick();
        const Answer made = ask(sL, script::gate_put_rock);
        const double whole = made.number(0, 0);
        if (!made) spdlog::error("[FAIL] uipanels E5: no rock: {}", made.error), ++failures;
        struct Beat {
            double total[2], income[2], stat[2], delta, sum, shown;
        };
        std::vector<Beat> beats;
        const auto beat = [&] {
            sim_state->tick();
            const Answer r = ask(uL, script::gate_reclaim_beat);
            if (!r) spdlog::error("[FAIL] uipanels E5: {}", r.error), ++failures;
            beats.push_back({{r.number(0), r.number(1)},
                             {r.number(2), r.number(3)},
                             {brain->get_stat("Economy_Reclaimed_Mass"), brain->get_stat("Economy_Reclaimed_Energy")},
                             r.number(4), r.number(5), r.number(6)});
        };
        for (int i = 0; i < 5; ++i) beat();
        auto sent = sim_lua_state->do_string(
            "local u, rock = unpack(__up_e5) IssueClearCommands({u}) IssueReclaim({u}, rock)");
        if (!sent) spdlog::error("[FAIL] uipanels E5: no order: {}", sent.error().message), ++failures;
        const auto reclaiming = [&] { return beats.back().total[0] - beats[beats.size() - 2].total[0] > 0; };
        for (int i = 0; i < 100 && !reclaiming(); ++i) beat();
        const size_t begun = beats.size() - 1;
        for (int i = 0; i < 400 && reclaiming(); ++i) beat();
        const size_t over = beats.size() - 1;
        for (int i = 0; i < 6; ++i) beat();

        const double worth[2] = {30 * whole, 15 * whole};
        for (int r = 0; r < 2; ++r) {
            double apart = 0, late = 0, most = 0;
            for (size_t i = 1; i + 1 < beats.size(); ++i) {
                const double got = beats[i].total[r] - beats[i - 1].total[r];
                most = std::max(most, got);
                apart = std::max(apart, std::fabs(got - (beats[i + 1].income[r] - beats[0].income[r])));
                late = std::max(late, std::fabs(beats[i].total[r] - beats[i + 1].stat[r]));
            }
            const double rise = beats.back().total[r] - beats[0].total[r];
            const bool still = beats[begun - 1].total[r] == beats[0].total[r] &&
                               beats[over].total[r] == beats.back().total[r];
            const bool ok = over > begun + 5 && still && most > 0 && apart < 0.001 && late < 0.001 &&
                            std::fabs(rise - worth[r]) < 0.01;
            const auto text = fmt::format("[{}] uipanels E5: {} reclaimed goes from {:.3f} to {:.3f} in {} "
                                          "beats, of a rock worth {:.3f}, from what comes in a beat later it is "
                                          "{:.4f} away at most, from the army's account {:.4f}, still before and "
                                          "after: {}", ok ? "PASS" : "FAIL", r ? "energy" : "mass",
                                          beats[0].total[r], beats.back().total[r], over - begun, worth[r],
                                          apart, late, still);
            ok ? spdlog::info("{}", text) : spdlog::error("{}", text);
            failures += !ok;
        }
        const bool column = beats[0].delta >= 0;
        double wrong = 0, moved = 0, most = 0;
        for (size_t i = 1; i < beats.size(); ++i) {
            const Beat& b = beats[i];
            most = std::max(most, b.delta);
            moved = std::max(moved, std::fabs(b.shown - beats[0].shown));
            if (column) wrong = std::max({wrong, std::fabs(b.delta - 10 * (b.total[0] - beats[i - 1].total[0])),
                                          std::fabs(b.sum - b.total[0])});
            else wrong = std::max(wrong, std::fabs(b.shown - 10 * b.income[0]));
        }
        const bool ok = column ? wrong < 0.51 && moved == 0 && most > 1 && beats.back().delta == 0
                               : wrong < 1.01 && moved > 1 && beats.back().shown == beats[0].shown;
        const auto text = fmt::format("[{}] uipanels E6: the bar shows {} made, which moves by {} during the "
                                      "reclaim, its column of the reclaimed {}, off by {:.2f} at most",
                                      ok ? "PASS" : "FAIL", beats[0].shown, moved,
                                      column ? fmt::format("goes to +{} and back to +{}, {} in all", most,
                                                           beats.back().delta, beats.back().sum)
                                             : std::string("does not exist here"), wrong);
        ok ? spdlog::info("{}", text) : spdlog::error("{}", text);
        failures += !ok;
        fac_u->set_paused(was_paused);
    }

    // -- Q4 --
    // Last, because it takes minutes and uses up what is in store. By the function that the
    // main loop calls, and what counts is what the panel shows.
    {
        auto count_rows = [&]() { return ask(uL, script::gate_panel_queue_rows).whole(2); };
        const int sim_before = sim_build_commands(nullptr);

        // First what Q3 has taken away; after that only the factory can have changed the list.
        osc::u32 watch_fid = 0;
        std::vector<osc::sim::BuildQueueEntry> watch_rows;
        const bool seeded = osc::lua::dispatch_queue_changed(
            uL, *sim_state, factory_queue, watch_fid, watch_rows);
        const int panel_before = count_rows();
        if (!seeded)
            spdlog::warn("[uipanels] Q4: the seed dispatch did not fire");

        int dispatches = 0;
        for (int i = 0; i < 4000 && sim_build_commands(nullptr) >= sim_before;
             ++i) {
            sim_state->tick();
            if (osc::lua::dispatch_queue_changed(uL, *sim_state, factory_queue,
                                                 watch_fid, watch_rows))
                ++dispatches;
        }
        const int sim_after = sim_build_commands(nullptr);
        const int panel_after = count_rows();

        if (sim_after >= sim_before) {
            spdlog::error("[FAIL] uipanels Q4: the factory still holds "
                          "{} build command(s) after 4000 ticks — nothing "
                          "was produced, so the refresh claim is VACUOUS",
                          sim_after);
            ++failures;
        } else if (panel_before != sim_before) {
            spdlog::error("[FAIL] uipanels Q4: after the edit in Q3 the "
                          "panel shows {} where the factory holds {}, and one "
                          "OnQueueChanged dispatch did not correct it — the "
                          "queue icons go stale the moment anything but a "
                          "selection changes them", panel_before, sim_before);
            ++failures;
        } else if (panel_after != sim_after) {
            spdlog::error("[FAIL] uipanels Q4: production took the "
                          "factory from {} to {} queued build(s) and the "
                          "shipped panel still shows {}. The queue is drawn "
                          "once at selection and never refreshed "
                          "({} OnQueueChanged dispatch(es)).",
                          sim_before, sim_after, panel_after, dispatches);
            ++failures;
        } else {
            spdlog::info("[PASS] uipanels Q4: production took the "
                         "factory from {} to {} queued build(s) and the "
                         "shipped panel followed ({} OnQueueChanged "
                         "dispatch(es))",
                         sim_before, sim_after, dispatches);
        }
    }

    lua_pushstring(uL, "__osc_sim_callback_queue");
    lua_pushnil(uL);
    lua_rawset(uL, LUA_REGISTRYINDEX); // ui_queue is stack-local
    lua_pushstring(uL, "__osc_factory_queue");
    lua_pushnil(uL);
    lua_rawset(uL, LUA_REGISTRYINDEX); // factory_queue is stack-local
    spdlog::info("[uipanels] RESULT: {} failure(s)", failures);
    return failures == 0 ? 0 : 1;
}

} // namespace osc::diagnostics
