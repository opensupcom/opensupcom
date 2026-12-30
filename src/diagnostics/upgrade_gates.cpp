/// Upgrades of commanders: `--acuupgrade-test` by the panel, `--enhance-test` by the AI's order.

#include "diagnostics/answer.hpp"
#include "diagnostics/gates.hpp"

#include "boot_context.hpp"
#include "core/types.hpp"
#include "lua/lua_state.hpp"
#include "lua/moho_bindings.hpp"
#include "lua/sync_channel.hpp"
#include "sim/sim_state.hpp"
#include "sim/unit.hpp"
#include "sim/unit_command.hpp"
#include "ui/wld_ui_provider.hpp"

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
#include <utility>
#include <vector>

namespace osc::diagnostics {

/// Upgrades of a commander through the panel. That needs the blueprint's Enhancements, the
/// restrictions of EnhanceCommon, the table that the simulation sends, and the tier that a
/// finished one opens. Without any of them the panel is empty and nothing says why.
/// D: when the watched army changes the engine calls SimSync.NoteFocusArmyChanged(new, old).
/// Otherwise avatars.lua goes on for an observer and raises an error at every beat, and nothing
/// behind it in the list of the beat runs.
int run_acu_upgrade_gate(const osc::BootContext& ctx) {
    auto& sim_lua_state = ctx.sim_lua_state;
    auto& sim_state = ctx.sim_state;
    auto& ui_lua_state = ctx.ui_lua_state;
    if (!sim_lua_state || !sim_state || !sim_state->terrain()) {
        spdlog::error("[FAIL] acuupgrade: no sim/terrain");
        return 1;
    }
    lua_State* gL = sim_lua_state->raw();
    lua_State* uL = ui_lua_state.raw();
    int failures = 0;

    auto sim_str = [&](const std::string& chunk) {
        auto r = sim_lua_state->do_string(chunk.c_str());
        if (!r)
            spdlog::error("[acuupgrade] sim probe raised: {}",
                          r.error().message);
        std::string v = (r && lua_isstring(gL, -1)) ? lua_tostring(gL, -1) : "";
        lua_settop(gL, 0);
        return v;
    };
    auto ui_str = [&](const std::string& chunk) {
        auto r = ui_lua_state.do_string(chunk.c_str());
        if (!r)
            spdlog::error("[acuupgrade] ui probe raised: {}",
                          r.error().message);
        std::string v = (r && lua_isstring(uL, -1)) ? lua_tostring(uL, -1) : "";
        lua_settop(uL, 0);
        return v;
    };
    auto count_of = [](const std::string& csv) {
        if (csv.empty()) return 0;
        int n = 1;
        for (char c : csv) if (c == ',') n++;
        return n;
    };

    // The UEF commander, which is the same in both games.
    const char* kACU = "uel0001";
    const char* kEnh = "AdvancedEngineering";

    const osc::f32 ax = 260.0f, az = 380.0f;
    const osc::u32 acu_id =
        ask(gL, script::gate_put_unit, "__osc_acu", kACU, 1, ax, az, 1e7).logged("acuupgrade").id();
    if (acu_id == 0) {
        spdlog::error("[FAIL] acuupgrade: could not create '{}'", kACU);
        return 1;
    }
    for (int t = 0; t < 10; ++t) sim_state->tick();

    auto* acu_e = sim_state->entity_registry().find(acu_id);
    if (!acu_e || !acu_e->is_unit() || acu_e->destroyed()) {
        spdlog::error("[FAIL] acuupgrade: commander #{} is not in the registry "
                      "— nothing was measured", acu_id);
        return 1;
    }
    auto* acu = static_cast<osc::sim::Unit*>(acu_e);

    lua_settop(uL, 0);
    osc::lua::push_unit_for_ui(uL, acu);
    lua_setglobal(uL, "__osc_acu_ui");

    // -- What the blueprint offers --
    // Everything below is counted against this.
    const Answer census = ask(gL, script::gate_count_enhancements, kACU).logged("acuupgrade");
    const int bp_slots = census.whole(0, 0);
    const int bp_enh = census.whole(1, 0);
    spdlog::info("[acuupgrade] denominator: '{}' blueprint declares {} "
                 "enhancement slot(s) and {} enhancement(s)",
                 kACU, bp_slots, bp_enh);
    if (bp_slots == 0 || bp_enh == 0) {
        spdlog::error("[FAIL] acuupgrade: the loaded corpus gives '{}' no "
                      "enhancements at all, so every count below would be "
                      "vacuous. This gate measured nothing.", kACU);
        return 1;
    }

    // -- A. What the panel offers --
    // As construction.lua works it out, in the interface's state.
    const std::string offered_0 = ask(uL, script::gate_offered_enhancements).logged("acuupgrade").text();
    spdlog::info("[acuupgrade] A: the enhancement panel offers {} of {} "
                 "upgrade(s) for a fresh '{}': [{}]",
                 count_of(offered_0), bp_enh, kACU, offered_0);
    if (offered_0.empty()) {
        spdlog::error("[FAIL] acuupgrade A: the enhancement panel offers a "
                      "fresh commander NOTHING, against a blueprint that "
                      "declares {} enhancement(s) in {} slot(s). The "
                      "tab draws no icons and nothing raises.",
                      bp_enh, bp_slots);
        failures++;
    }
    // For each slot, not only in total.
    {
        const std::string slots_seen = ask(uL, script::gate_enhancements_by_slot).logged("acuupgrade").text();
        spdlog::info("[acuupgrade] A: per-slot option counts: [{}]", slots_seen);
        if (slots_seen.find("=0") != std::string::npos) {
            spdlog::error("[FAIL] acuupgrade A: a declared enhancement slot "
                          "offers zero options — [{}]", slots_seen);
            failures++;
        }
    }

    // -- B. An order is carried out --
    // As from a click: it begins, goes on and ends, and HasEnhancement is true. It may take as
    // long as the blueprint's BuildTime and BuildRate say. The log has the cost beside what was
    // in store, because an upgrade that never begins and one that uses up everything look alike
    // to a player.
    const std::string stores_pre = sim_str(
        "local b = GetArmyBrain(1) "
        "return string.format('m=%.0f e=%.0f', b:GetEconomyStored('MASS'), "
        "b:GetEconomyStored('ENERGY'))");
    const std::string had_before =
        sim_str(std::string("return tostring(__osc_acu:HasEnhancement('") +
                kEnh + "') and 1 or 0)");
    if (had_before != "0") {
        spdlog::error("[FAIL] acuupgrade B: the commander ALREADY has '{}' "
                      "before it was ordered, so completing it would prove "
                      "nothing.", kEnh);
        failures++;
    }
    // The order as the AI's scripts give it: IssueScript({unit}, {TaskName='EnhanceTask',
    // Enhancement=<name>}).
    sim_str(std::string(
        "IssueScript({__osc_acu}, {TaskName = 'EnhanceTask', Enhancement = '") +
        kEnh + "'}) return 'ok'");
    // BuildTime / BuildRate in ticks, and a good deal more.
    const int budget = ask(gL, script::gate_enhancement_ticks, kACU, kEnh).logged("acuupgrade").whole(0, 0);
    const int tick_budget = budget > 0 ? budget : 4000;
    int ticks_used = 0;
    for (; ticks_used < tick_budget; ++ticks_used) {
        // Mass and energy again and again, or the upgrade would starve near its end.
        if (ticks_used % 50 == 0)
            sim_str("local b = GetArmyBrain(1) "
                    "b:GiveResource('MASS', 100000) "
                    "b:GiveResource('ENERGY', 100000) return 'ok'");
        sim_state->tick();
        if (!acu->is_enhancing() && ticks_used > 20) break;
    }
    const std::string had_after =
        sim_str(std::string("return tostring(__osc_acu:HasEnhancement('") +
                kEnh + "') and 1 or 0)");
    // For the log: did it begin, did it end, or did it starve?
    const std::string work = sim_str(
        "local b = GetArmyBrain(1) "
        "return string.format('%.3f m=%.0f e=%.0f enhancing=%s', "
        "  __osc_acu.WorkProgress or -1, b:GetEconomyStored('MASS'), "
        "  b:GetEconomyStored('ENERGY'), tostring(__osc_acu:IsUnitState('Enhancing')))");
    spdlog::info("[acuupgrade] B: ordered '{}' — HasEnhancement before|after = "
                 "{}|{} after {} of {} tick(s); stores at order [{}], at end "
                 "[{}]",
                 kEnh, had_before, had_after, ticks_used, tick_budget,
                 stores_pre, work);
    if (had_after != "1") {
        spdlog::error("[FAIL] acuupgrade B: '{}' was ordered on a commander "
                      "with unlimited resources and never completed in {} "
                      "ticks. The upgrade path is broken between the order and "
                      "finish_enhance.", kEnh, ticks_used);
        failures++;
    }

    // -- C. The panel offers more afterwards --
    // The upgrade opens a tier (BuildableCategoryAdds), so the list has to have grown, and
    // nothing may be gone from it.
    {
        const char* kBuildables = R"(
            local unit = rawget(_G, '__osc_acu_ui')
            if not unit then return '<no unit>' end
            local _, _, buildable = GetUnitCommandData({unit})
            local list = EntityCategoryGetUnitList(buildable)
            local out = {}
            for i = 1, table.getn(list) do out[i] = list[i] end
            table.sort(out)
            return table.concat(out, ',')
        )";
        const std::string after = ui_str(kBuildables);
        // By the blueprint's tier, so that no unit is named here.
        const std::string t2_after = ui_str(R"(
            local unit = rawget(_G, '__osc_acu_ui')
            local _, _, buildable = GetUnitCommandData({unit})
            local list = EntityCategoryGetUnitList(buildable)
            local t2 = EntityCategoryFilterDown(categories.TECH2, list)
            local out = {}
            for i = 1, table.getn(t2) do out[i] = t2[i] end
            table.sort(out)
            return table.concat(out, ',')
        )");
        spdlog::info("[acuupgrade] C: after '{}' the commander is offered {} "
                     "unit(s), {} of them TECH2: [{}]",
                     kEnh, count_of(after), count_of(t2_after), t2_after);
        if (had_after == "1" && t2_after.empty()) {
            spdlog::error("[FAIL] acuupgrade C: '{}' completed and the "
                          "commander is still offered no TECH2 structure. "
                          "Enhancements.{}.BuildableCategoryAdds is the tech "
                          "gate and it did not reach GetUnitCommandData.",
                          kEnh, kEnh);
            failures++;
        }
    }

    // -- D. The watched army changes --
    // Seen by what the scripts leave behind, Sync.FocusArmyChanged. The interface is built
    // first, because CreateAvatars only registers its function while an army is watched.
    ctx.wld_provider.create_game_interface(uL, false);
    {
        const std::string before = sim_str(
            "return tostring(rawget(_G, 'Sync') and Sync.FocusArmyChanged "
            "and 'set' or 'unset')");
        if (before != "unset") {
            spdlog::error("[FAIL] acuupgrade D: Sync.FocusArmyChanged was "
                          "ALREADY set before the focus army moved, so this "
                          "measured nothing.");
            failures++;
        }
        // A player may not leave their own army, but with cheats (SimState::may_watch).
        sim_state->set_cheats_enabled(true);
        ui_lua_state.do_string("SetFocusArmy(-1)");
        lua_settop(uL, 0);

        const std::string got = sim_str(R"(
            local S = rawget(_G, 'Sync')
            local f = S and S.FocusArmyChanged
            if not f then return 'ABSENT' end
            return tostring(f.new) .. '|' .. tostring(f.old)
        )");
        spdlog::info("[acuupgrade] D: SetFocusArmy(-1) -> "
                     "Sync.FocusArmyChanged = {}", got);
        if (got == "ABSENT") {
            spdlog::error("[FAIL] acuupgrade D: SetFocusArmy did not dispatch "
                          "SimSync.NoteFocusArmyChanged, so Sync."
                          "FocusArmyChanged is unset. The original engine calls "
                          "it and no shipped script does. Without it "
                          "avatars.lua never drops its beat function, "
                          "avatars.lua:746 raises on every beat, and "
                          "gamemain.lua:773's un-pcalled OnBeat loop stops "
                          "every beat function registered after it.");
            failures++;
        } else if (got != "-1|1") {
            // Counted from 1, and -1 for the observer, as GetFocusArmy does: SimSync.lua
            // compares both with the same field.
            spdlog::error("[FAIL] acuupgrade D: expected new|old of '-1|1' "
                          "from SetFocusArmy(-1) on a game focused on army 1, "
                          "got '{}'. avatars.lua:824 tests `GetFocusArmy() == "
                          "-1` exactly.", got);
            failures++;
        }
        // The interface has to give the same answer.
        const std::string ui_focus = ui_str("return tostring(GetFocusArmy())");
        const std::string sim_focus = sim_str("return tostring(GetFocusArmy())");
        spdlog::info("[acuupgrade] D: GetFocusArmy() ui|sim = {}|{}",
                     ui_focus, sim_focus);
        if (ui_focus != "-1" || sim_focus != "-1") {
            spdlog::error("[FAIL] acuupgrade D: the two VMs disagree about the "
                          "focus army after SetFocusArmy(-1) — ui={} sim={}. "
                          "Retail has ONE focus army; SimSync.lua:130 and "
                          "avatars.lua:824 both read it and would take "
                          "different branches.", ui_focus, sim_focus);
            failures++;
        }
    }

    // -- E. A unit that has died --
    // Unit.lua leaves UnitData[id] = false for it, and SimSync.lua reads `data.OwnerArmy` of
    // every entry. In this Lua that is nil and no error. If it raised, the interface would
    // never hear that the army has changed, and avatars.lua would raise at every beat. So: the
    // walk comes to its end, `faction` is there for an army, and in a series of beats
    // avatars.lua raises nothing.
    {
        const std::string victim = sim_str(
            "local u = CreateUnit('uel0101', 1, 262, "
            "GetSurfaceHeight(262, 382), 382)\n"
            "local id = u:GetEntityId()\n"
            "u:Kill()\n"
            "return tostring(id)");
        const auto victim_id = static_cast<osc::u32>(std::atoi(victim.c_str()));
        for (int t = 0; t < 30; ++t) sim_state->tick();

        // E1. There are entries, and at least one of them is false.
        const std::string census = sim_str(R"(
            local n, tomb = 0, 0
            for _, data in UnitData do
                n = n + 1
                if data == false then tomb = tomb + 1 end
            end
            return tostring(n) .. '|' .. tostring(tomb)
        )");
        const auto ebar = census.find('|');
        const int ud_entries = ebar == std::string::npos
                                   ? 0 : std::atoi(census.substr(0, ebar).c_str());
        const int ud_tombstones = ebar == std::string::npos
                                   ? 0 : std::atoi(census.substr(ebar + 1).c_str());
        spdlog::info("[acuupgrade] E1: UnitData has {} entr{} of which {} "
                     "tombstone(s) (victim #{})",
                     ud_entries, ud_entries == 1 ? "y" : "ies",
                     ud_tombstones, victim_id);
        // Only the false ones are asked for: vanilla fills the table when something has been
        // set, so there may be no others.
        if (ud_tombstones < 1) {
            spdlog::error("[FAIL] acuupgrade E1: the tombstone walk needs a "
                          "UnitData with live entries and at least one false "
                          "tombstone; got {} entries, {} tombstones. Nothing "
                          "below measured anything.",
                          ud_entries, ud_tombstones);
            failures++;
        }

        // E2. The walk, back to the first army.
        ui_lua_state.do_string("SetFocusArmy(1)");
        lua_settop(uL, 0);
        const std::string walk = sim_str(R"(
            local S = rawget(_G, 'Sync')
            local f = S and S.FocusArmyChanged
            if not f then return 'ABSENT' end
            return tostring(f.new) .. '|' .. tostring(f.old)
        )");
        spdlog::info("[acuupgrade] E2: SetFocusArmy(1) across tombstones -> "
                     "Sync.FocusArmyChanged = {}", walk);
        if (walk == "ABSENT" || walk != "1|-1") {
            spdlog::error("[FAIL] acuupgrade E2: NoteFocusArmyChanged did not "
                          "COMPLETE across the tombstones (Sync.FocusArmy"
                          "Changed = '{}', want '1|-1'): "
                          "the walk aborts on `false.OwnerArmy` at "
                          "SimSync.lua's first tombstone and never reaches "
                          "the line that sets Sync.",
                          walk);
            failures++;
        }

        // E3. avatars.lua reads `faction` of the watched army.
        const std::string faction = ui_str(R"(
            local army = GetArmiesTable().armiesTable[GetFocusArmy()]
            if not army then return 'NO-ARMY' end
            if type(army.faction) ~= 'number' then return 'NO-FACTION' end
            return tostring(army.faction)
        )");
        spdlog::info("[acuupgrade] E3: armiesTable[GetFocusArmy()].faction = "
                     "{}", faction);
        if (faction == "NO-ARMY" || faction == "NO-FACTION") {
            spdlog::error("[FAIL] acuupgrade E3: avatars.lua:746 reads "
                          "armiesTable[GetFocusArmy()].faction and adds 1 to "
                          "it; on focus army 1 it came back {}.",
                          faction == "NO-ARMY"
                              ? "no army at all (GetFocusArmy mis-based?)"
                              : "non-number");
            failures++;
        }

        // E4. A series of beats, as the program runs them: sync_beat once a tick, and OnBeat
        // with it.
        //   D  AvatarUpdate is in the list of the beat, with a probe behind it;
        //   A  without the sync it raises, and the probe behind it does not run;
        //   B  with it nothing raises after the first beat.
        sim_str("ResetSyncTable()");

        // FAF calls AvatarUpdate at most every 0.1 s by the clock (gamemain.lua), so a beat
        // that comes sooner would say nothing. Time is a float in Lua, so its own steps are
        // added.
        const double e4_systime = std::atof(
            ui_str("return tostring(GetSystemTimeSeconds())").c_str());
        const float e4_systime_f = static_cast<float>(e4_systime);
        const double e4_ulp = static_cast<double>(
            std::nextafterf(e4_systime_f, HUGE_VALF) - e4_systime_f);
        const double e4_unthrottled = std::max(0.11, 3.0 * e4_ulp);
        auto e4_probe_count = [&](const char* key) {
            return std::atoi(ui_str(std::string("return tostring(rawget(_G, '")
                                    + key + "'))").c_str());
        };
        auto e4_add_probe = [&](const char* key) {
            return static_cast<bool>(ask(uL, script::gate_count_beats, key));
        };
        auto e4_is_avatar_raise = [](const std::string& m) {
            return m.find("avatars.lua") != std::string::npos &&
                   m.find("faction") != std::string::npos;
        };
        // One frame. `pump` says whether the simulation runs and its table is sent.
        double e4_sim_accum = 0.0;
        struct E4Frame { int beats; bool raised; std::string err; };
        auto e4_frame = [&](double dt, bool pump) {
            E4Frame fr{0, false, ""};
            if (dt > 0.0)
                std::this_thread::sleep_for(std::chrono::duration<double>(dt));
            if (pump) {
                e4_sim_accum += dt;
                while (e4_sim_accum >= osc::sim::SimState::SECONDS_PER_TICK) {
                    e4_sim_accum -= osc::sim::SimState::SECONDS_PER_TICK;
                    sim_state->tick();
                    osc::lua::sync_beat(gL, uL);
                    ++fr.beats;
                }
            }
            auto r = ui_lua_state.do_string(
                "import('/lua/ui/game/gamemain.lua').OnBeat()");
            if (!r) { fr.raised = true; fr.err = r.error().message; }
            lua_settop(uL, 0);
            return fr;
        };

        // -- D: is AvatarUpdate in the list? --
        // Asked by a beat without the sync, which must raise. It is only registered when it is
        // not there: a second one would stay, because RemoveBeatFunction takes away only the
        // first.
        ui_lua_state.do_string("SetFocusArmy(-1)");
        lua_settop(uL, 0);
        const std::string to_obs = sim_str(R"(
            local S = rawget(_G, 'Sync')
            return tostring(S and S.FocusArmyChanged and 'set' or 'unset')
        )");
        if (to_obs != "set") {
            spdlog::error("[FAIL] acuupgrade E4 D: the second observer flip "
                          "did not set Sync.FocusArmyChanged (got '{}') — "
                          "there is no message for the beat to deliver and "
                          "the window below would measure nothing.", to_obs);
            failures++;
        }
        const std::string e4_mod_before = ui_str(R"(
            local m = rawget(_G, '__modules')
            return (m and m['/lua/ui/game/avatars.lua']) and 'loaded'
                                                        or 'not-loaded'
        )");
        auto e4_probe_raise = [&]() {
            const auto fr = e4_frame(e4_unthrottled, false);
            return std::pair<bool, std::string>(
                fr.raised && e4_is_avatar_raise(fr.err), fr.err);
        };
        auto [e4_reachable, e4_first_raise] = e4_probe_raise();
        std::string e4_source = "this boot's own registration";
        if (!e4_reachable) {
            // By the scripts' own way. An army has to be watched, because avatars.lua reads its
            // faction when it is loaded.
            ui_lua_state.do_string("SetFocusArmy(1)");
            lua_settop(uL, 0);
            sim_str("ResetSyncTable()");
            e4_source = ui_str(R"(
                local avatars = import('/lua/ui/game/avatars.lua')
                local ok = pcall(avatars.CreateAvatarUI, GetFrame(0))
                if ok then return 'CreateAvatarUI' end
                local ok2, err = pcall(avatars.FocusArmyChanged)
                if ok2 then return 'FocusArmyChanged' end
                return 'NONE: ' .. tostring(err)
            )");
            ui_lua_state.do_string("SetFocusArmy(-1)");
            lua_settop(uL, 0);
            auto again = e4_probe_raise();
            e4_reachable = again.first;
            e4_first_raise = again.second;
        }
        spdlog::info("[acuupgrade] E4 D: avatars.lua was '{}'; AvatarUpdate "
                     "came from {}; one UNPUMPED beat at observer focus with "
                     "Sync.FocusArmyChanged {} -> avatar raise={} ('{}')",
                     e4_mod_before, e4_source, to_obs, e4_reachable,
                     e4_first_raise);
        const bool e4_have_population = e4_reachable;
        if (!e4_have_population) {
            spdlog::error("[FAIL] acuupgrade E4 D: an unpumped beat at "
                          "observer focus did NOT raise in avatars.lua "
                          "(source='{}', raise='{}'). AvatarUpdate is not in "
                          "this boot's beat loop, so every count below would "
                          "be a count of nothing.",
                          e4_source, e4_first_raise);
            failures++;
        }

        // -- A: nothing behind it runs --
        // The loop of gamemain.OnBeat ends with an error, so a probe behind AvatarUpdate must
        // be silent.
        const bool e4_tail_ok = e4_add_probe("__osc_acu_beat_tail");
        if (e4_have_population) {
            const int tail0 = e4_probe_count("__osc_acu_beat_tail");
            const auto fr = e4_frame(e4_unthrottled, false);
            const int tail = e4_probe_count("__osc_acu_beat_tail") - tail0;
            const bool avatar = fr.raised && e4_is_avatar_raise(fr.err);
            spdlog::info("[acuupgrade] E4 A: one more UNPUMPED beat -> avatar "
                         "raise={}, tail probe fired {} ('{}')",
                         avatar, tail, fr.err);
            if (!e4_tail_ok || !avatar || tail != 0) {
                spdlog::error("[FAIL] acuupgrade E4 A: expected a raising beat "
                              "loop with a SILENT tail probe (registered={}, "
                              "avatar raise={}, tail fired {}, want 1/true/0). "
                              "gamemain.OnBeat has no pcall, so the raise must "
                              "stop every beat function registered after "
                              "AvatarUpdate — that is the blast radius B then "
                              "requires to close.",
                              e4_tail_ok, avatar, tail);
                failures++;
            }
        }

        // -- B: sixty frames --
        // Of 1/60 s each and by the clock. The sync comes with every sixth. Until the first one
        // there may be errors, afterwards none.
        const int kE4Frames = 60;
        int e4_raises = 0, e4_other = 0, e4_beats = 0;
        int e4_first_beat_frame = -1, e4_raises_after_beat = 0;
        std::string e4_first_other;
        const int e4_tail_before = e4_probe_count("__osc_acu_beat_tail");
        for (int i = 0; i < kE4Frames; ++i) {
            const auto fr = e4_frame(1.0 / 60.0, true);
            e4_beats += fr.beats;
            if (e4_first_beat_frame < 0 && fr.beats > 0)
                e4_first_beat_frame = i;
            if (fr.raised) {
                if (e4_is_avatar_raise(fr.err)) {
                    ++e4_raises;
                    if (e4_first_beat_frame >= 0) ++e4_raises_after_beat;
                } else {
                    ++e4_other;
                    if (e4_first_other.empty()) e4_first_other = fr.err;
                }
            }
        }
        const int e4_tail_fired =
            e4_probe_count("__osc_acu_beat_tail") - e4_tail_before;
        // And once more after a pause, since a beat that comes too soon would leave
        // AvatarUpdate out.
        std::this_thread::sleep_for(
            std::chrono::duration<double>(e4_unthrottled));
        const std::string e4_still = ui_str(R"(
            local ok = pcall(function()
                import('/lua/ui/game/gamemain.lua').OnBeat()
            end)
            return ok and 'removed' or 'still-raising'
        )");
        spdlog::info("[acuupgrade] E4 B: {} production frames over a "
                     "tombstoned UnitData delivered {} beat(s), first at "
                     "frame {}; avatar raises={} of which {} at or after that "
                     "beat; other raises={}, tail probe fired {}, "
                     "AvatarUpdate {}",
                     kE4Frames, e4_beats, e4_first_beat_frame, e4_raises,
                     e4_raises_after_beat, e4_other, e4_tail_fired,
                     e4_still);
        if (!e4_first_other.empty())
            spdlog::info("[acuupgrade] E4 B: (informational) a NON-avatar "
                         "beat function raised: {}", e4_first_other);
        if (!e4_have_population) {
            // The numbers of B say nothing then.
            spdlog::error("[FAIL] acuupgrade E4 B: the numbers above are a "
                          "count over an empty population — see E4 D.");
        } else {
            if (e4_beats < 1 || e4_first_beat_frame < 0) {
                spdlog::error("[FAIL] acuupgrade E4 B: {} frames of the "
                              "running pump delivered {} beat(s) — there is "
                              "no first beat for 'raises after the first "
                              "beat' to be measured against.",
                              kE4Frames, e4_beats);
                failures++;
            }
            if (e4_raises_after_beat != 0) {
                spdlog::error("[FAIL] acuupgrade E4 B: {} avatar raise(s) at "
                              "or after the first delivered beat (frame {}). "
                              "NoteFocusArmyChanged's walk over the tombstones "
                              "is not reaching avatars.FocusArmyChanged, so "
                              "RemoveBeatFunction never runs.",
                              e4_raises_after_beat, e4_first_beat_frame);
                failures++;
            }
            if (e4_still != "removed") {
                spdlog::error("[FAIL] acuupgrade E4 B: avatars.lua still "
                              "raises after {} delivered beat(s) — the "
                              "removal message never arrived.", e4_beats);
                failures++;
            }
            if (e4_raises > (e4_first_beat_frame < 0
                                 ? kE4Frames : e4_first_beat_frame + 1)) {
                spdlog::error("[FAIL] acuupgrade E4 B: {} avatar raise(s) but "
                              "only {} frame(s) before the first delivered "
                              "beat — raises are outliving the delivery "
                              "window.", e4_raises, e4_first_beat_frame + 1);
                failures++;
            }
            // What it has to be: the probe runs once for each beat without an error before it.
            const int e4_tail_expected = kE4Frames - e4_raises - e4_other;
            if (e4_tail_fired != e4_tail_expected) {
                spdlog::error("[FAIL] acuupgrade E4 B: over {} frames the tail "
                              "probe fired {} time(s), want {} — every frame "
                              "that did not raise. A beat function registered "
                              "after AvatarUpdate is still being skipped, so "
                              "the blast radius is not closed.",
                              kE4Frames, e4_tail_fired, e4_tail_expected);
                failures++;
            }
        }
    }

    if (failures == 0) spdlog::info("[PASS] acu upgrade gates");
    else spdlog::info("[FAIL] acu upgrade gates ({} failure(s))", failures);
    return failures == 0 ? 0 : 1;
}

/// IssueScript, by which the AI upgrades its commander:
/// A the blueprint has both upgrades and the unit has neither;
/// B one order is carried out;
/// C IsUnitState('Upgrading') while it runs and not after, which vanilla's platoon.lua waits
/// for;
/// D HasEnhancement is true then, which FAF's platoon.lua waits for;
/// E of two orders in a row both are carried out, so the second goes behind the first;
/// F SimUnitEnhancements has both;
/// G another TaskName is not taken for EnhanceTask.
int run_enhance_gate(const osc::BootContext& ctx) {
    auto& sim_lua_state = ctx.sim_lua_state;
    auto& sim_state = ctx.sim_state;
    if (!sim_lua_state || !sim_state || !sim_state->terrain()) {
        spdlog::error("[FAIL] enhance: no sim/terrain");
        return 1;
    }
    lua_State* gL = sim_lua_state->raw();

    int passed = 0, total = 0;
    auto check = [&](bool ok, const char* part, const std::string& detail) {
        ++total;
        if (ok) {
            ++passed;
            spdlog::info("[enhance] {}: PASS — {}", part, detail);
        } else {
            spdlog::error("[FAIL] enhance {}: {}", part, detail);
        }
    };
    auto sim_str = [&](const std::string& chunk) {
        auto r = sim_lua_state->do_string(chunk.c_str());
        if (!r)
            spdlog::error("[enhance] sim probe raised: {}", r.error().message);
        std::string v = (r && lua_isstring(gL, -1)) ? lua_tostring(gL, -1) : "";
        lua_settop(gL, 0);
        return v;
    };

    // In both games, in two different slots, and neither needs the other.
    const char* kACU = "uel0001";
    const char* kEnhA = "AdvancedEngineering";
    const char* kEnhB = "HeavyAntiMatterCannon";

    auto spawn = [&](const char* global, osc::f32 x, osc::f32 z) {
        return ask(gL, script::gate_put_unit, global, kACU, 1, x, z, 1e7).logged("enhance").id();
    };
    const osc::u32 id1 = spawn("__osc_enh1", 260.0f, 380.0f);
    const osc::u32 id2 = spawn("__osc_enh2", 280.0f, 380.0f);
    if (id1 == 0 || id2 == 0) {
        spdlog::error("[FAIL] enhance: could not create two '{}' commanders "
                      "(#{}, #{}) — nothing was measured", kACU, id1, id2);
        return 1;
    }
    for (int t = 0; t < 10; ++t) sim_state->tick();
    auto* e1 = sim_state->entity_registry().find(id1);
    auto* e2 = sim_state->entity_registry().find(id2);
    if (!e1 || !e1->is_unit() || !e2 || !e2->is_unit()) {
        spdlog::error("[FAIL] enhance: the commanders are not in the registry");
        return 1;
    }
    auto* acu1 = static_cast<osc::sim::Unit*>(e1);
    auto* acu2 = static_cast<osc::sim::Unit*>(e2);

    // ---- A. THE DENOMINATOR ------------------------------------------------
    const std::string census =
        ask(gL, script::gate_enhance_census, kACU, kEnhA, kEnhB).logged("enhance").text();
    spdlog::info("[enhance] A: bp offers {}|{} (a|b), fresh commander has "
                 "{}|{}, IssueScript is a {}", census.substr(0, 1),
                 census.size() > 2 ? census.substr(2, 1) : "?",
                 census.size() > 4 ? census.substr(4, 1) : "?",
                 census.size() > 6 ? census.substr(6, 1) : "?",
                 census.size() > 8 ? census.substr(8) : "?");
    check(census == "1|1|0|0|function", "A",
          "the corpus declares '" + std::string(kEnhA) + "' and '" +
              std::string(kEnhB) + "', the fresh commander has neither, and "
              "IssueScript is a function — census [" + census + "], want "
              "[1|1|0|0|function]");
    if (census.substr(0, 3) != "1|1") {
        spdlog::error("[FAIL] enhance: the loaded corpus does not give '{}' "
                      "both enhancements, so every part below would be "
                      "vacuous.", kACU);
        return 1;
    }

    // As long as BuildTime and BuildRate say.
    auto budget_for = [&](const auto&... enhancements) {
        return ask(gL, script::gate_enhancement_ticks, kACU, enhancements...).logged("enhance").whole(0, 0);
    };
    auto run_ticks = [&](int budget, osc::sim::Unit* u) {
        int used = 0;
        for (; used < budget; ++used) {
            if (used % 50 == 0)
                sim_str("local b = GetArmyBrain(1) "
                        "b:GiveResource('MASS', 100000) "
                        "b:GiveResource('ENERGY', 100000) return 'ok'");
            sim_state->tick();
            if (used > 20 && !u->is_enhancing() && u->command_queue().empty())
                break;
        }
        return used;
    };

    // -- B, C and D --
    // As the platoons' scripts give it.
    ask(gL, script::gate_order_enhancements, "__osc_enh1", kEnhA).logged("enhance");
    // A few ticks later, when the script asks for the first time.
    for (int t = 0; t < 5; ++t) sim_state->tick();
    const std::string during = sim_str(
        "return (__osc_enh1:IsUnitState('Upgrading') and 1 or 0) .. '|' .. "
        "(__osc_enh1:IsUnitState('Enhancing') and 1 or 0)");
    // The effects of the upgrade only, by their ids: a handle kept here would keep them alive.
    std::vector<osc::u32> upgrade_effects;
    lua_rawgeti(gL, LUA_REGISTRYINDEX, acu1->lua_table_ref());
    lua_pushstring(gL, "UpgradeEffectsBag");
    lua_gettable(gL, -2);
    if (lua_istable(gL, -1)) {
        lua_pushnil(gL);
        while (lua_next(gL, -2)) {
            if (lua_istable(gL, -1)) {
                lua_pushstring(gL, "_c_id");
                lua_rawget(gL, -2);
                if (lua_isnumber(gL, -1)) {
                    const auto id = static_cast<osc::u32>(lua_tonumber(gL, -1));
                    if (sim_state->effect_registry().find(id)) upgrade_effects.push_back(id);
                }
                lua_pop(gL, 1);
            }
            lua_pop(gL, 1);
        }
    }
    lua_pop(gL, 2);
    check(!upgrade_effects.empty(), "H", "authored UpgradeEffectsBag has " +
          std::to_string(upgrade_effects.size()) + " live native effect handles");
    lua_setgcthreshold(gL, 0);
    const int ticks_b = run_ticks(budget_for(kEnhA), acu1);
    size_t survivors = 0;
    for (const auto id : upgrade_effects)
        if (sim_state->effect_registry().find(id)) ++survivors;
    check(!upgrade_effects.empty() && survivors == 0, "I",
          "after completion/GC, " + std::to_string(survivors) + "/" +
          std::to_string(upgrade_effects.size()) + " authored enhancement effects survive");
    const std::string after = sim_str(
        std::string("return (__osc_enh1:HasEnhancement('") + kEnhA +
        "') and 1 or 0) .. '|' .. "
        "(__osc_enh1:IsUnitState('Upgrading') and 1 or 0)");
    spdlog::info("[enhance] B/C/D: '{}' ordered through IssueScript — "
                 "Upgrading|Enhancing during = [{}], HasEnhancement|Upgrading "
                 "after = [{}] in {} tick(s)", kEnhA, during, after, ticks_b);
    check(after.substr(0, 1) == "1", "B",
          "IssueScript({unit}, {TaskName='EnhanceTask', Enhancement='" +
              std::string(kEnhA) + "'}) completed in " +
              std::to_string(ticks_b) + " tick(s) — HasEnhancement|Upgrading "
              "after = [" + after + "]");
    check(during == "1|1" && after.size() > 2 && after.substr(2, 1) == "0", "C",
          "vanilla platoon.lua:301's `not unit:IsUnitState('Upgrading')` is "
          "false while enhancing and true after — during [" + during +
              "] want [1|1], after [" + after + "] want [1|0]");
    check(after.substr(0, 1) == "1", "D",
          "FAF platoon.lua:385's `unit:HasEnhancement(lastEnhancement)` became "
          "true, so the platoon thread terminates instead of re-waiting 5 s "
          "forever — [" + after + "]");

    // -- E and F --
    // One after the other without clearing, as the AI does.
    ask(gL, script::gate_order_enhancements, "__osc_enh2", kEnhA, kEnhB).logged("enhance");
    const int ticks_e = run_ticks(budget_for(kEnhA, kEnhB), acu2);
    const std::string both = sim_str(
        std::string("return (__osc_enh2:HasEnhancement('") + kEnhA +
        "') and 1 or 0) .. '|' .. (__osc_enh2:HasEnhancement('" + kEnhB +
        "') and 1 or 0)");
    spdlog::info("[enhance] E: two IssueScript orders in a row — "
                 "HasEnhancement('{}')|HasEnhancement('{}') = [{}] in {} "
                 "tick(s)", kEnhA, kEnhB, both, ticks_e);
    check(both == "1|1", "E",
          "both queued enhancements completed — [" + both + "], want [1|1]. "
          "Issue* APPENDS: the shipped loop issues one per entry in "
          "data.Enhancement with no clear between them");

    const std::string sue = sim_str(R"(
        local t = SimUnitEnhancements and SimUnitEnhancements[__osc_enh2:GetEntityId()]
        if not t then return 'NONE' end
        local out = {}
        for slot, name in t do table.insert(out, slot .. '=' .. name) end
        table.sort(out)
        return table.concat(out, ',')
    )");
    spdlog::info("[enhance] F: SimUnitEnhancements for #{} = [{}]", id2, sue);
    check(sue.find(kEnhA) != std::string::npos &&
              sue.find(kEnhB) != std::string::npos, "F",
          "SimUnitEnhancements carries both — [" + sue + "]. That table is "
          "what EnhanceCommon.GetEnhancements syncs to the panel");

    // -- G --
    // An order for a script of that name. If there is none it must not hold up what comes next.
    sim_str("IssueClearCommands({__osc_enh1})\n"
            "IssueScript({__osc_enh1}, {TaskName = 'NoSuchTask', To = 2})\n"
            "local x, y, z = unpack(__osc_enh1:GetPosition())\n"
            "IssueMove({__osc_enh1}, {x + 40, y, z}) return 'ok'");
    const auto& queue_g = acu1->command_queue();
    const bool queued_g =
        queue_g.size() == 2 && queue_g.front().type == sim::CommandType::Script;
    for (int t = 0; t < 3; ++t) sim_state->tick();
    const bool moved_on = queue_g.size() == 1 &&
                          queue_g.front().type == sim::CommandType::Move &&
                          !acu1->is_enhancing();
    spdlog::info("[enhance] G: TaskName 'NoSuchTask' — a script order {}, and "
                 "three ticks later {}", queued_g ? "queued" : "NOT QUEUED",
                 moved_on ? "the move after it" : "still in the way");
    check(queued_g && moved_on, "G",
          "another TaskName is a script order, not an enhancement, and one "
          "without a script lets the next order through");

    // The test looks for this line and its numbers.
    spdlog::info("Enhance test: {}/{} passed", passed, total);
    if (passed == total) spdlog::info("[PASS] enhance gates");
    else spdlog::info("[FAIL] enhance gates ({} of {} failed)",
                      total - passed, total);
    return passed == total ? 0 : 1;
}

} // namespace osc::diagnostics
