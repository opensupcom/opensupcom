/// Who gets a kill: `--vetfeed-test` for the unit, `--deathstats-probe` for its army.

#include "diagnostics/suite_tools.hpp"
#include "diagnostics/integration_tests.hpp"

#include "core/types.hpp"
#include "lua/lua_state.hpp"
#include "lua/sim_bindings.hpp"
#include "sim/sim_state.hpp"
#include "sim/unit.hpp"
#include "vfs/virtual_file_system.hpp"

extern "C" {
#include <lua.h>
}

#include <spdlog/fmt/fmt.h>
#include <spdlog/spdlog.h>

#include <string>
#include <string_view>

namespace osc::test {

// == Kills and veterans ==
// The engine adds one to the killer's stat KILLS after OnKilled (exe 0x00698af3, FAF
// 0x00692063). Vanilla's scripts go by that; FAF's give experience by mass
// (VeterancyDispersal).
int test_vetfeed(TestContext& ctx) {
    spdlog::info("=== VETFEED TEST: KILLS feed + award count, "
                 "both profiles ===");
    lua_State* L = ctx.L;
    int pass = 0, fail = 0;
    auto report = [&](bool ok, const std::string& what) {
        if (ok) { pass++; spdlog::info("[PASS] {}", what); }
        else    { fail++; spdlog::error("[FAIL] {}", what); }
    };
    auto read_num = [&](const char* g) {
        lua_pushstring(L, g);
        lua_rawget(L, LUA_GLOBALSINDEX);
        double v = lua_isnumber(L, -1) ? lua_tonumber(L, -1) : -1;
        lua_pop(L, 1);
        return v;
    };

    for (osc::u32 i = 0; i < 10; i++) ctx.sim.tick();

    // Which game it is, by its Unit.lua.
    bool faf_rule = false;
    if (auto src = ctx.vfs.read_file("/lua/sim/Unit.lua")) {
        faf_rule = std::string_view(src->data(), src->size())
                       .find("VeterancyDispersal") != std::string_view::npos;
    }
    spdlog::info("[vetfeed] loaded /lua/sim/Unit.lua {} VeterancyDispersal — "
                 "applying the {} rule",
                 faf_rule ? "DEFINES" : "does NOT define",
                 faf_rule ? "FAF" : "vanilla");

    // The killer and another unit in army 1, the victim in army 2. A wrapper counts
    // OnKilledUnit.
    {
        const auto r = ask(L, script::suite_veteran_units);
        if (!r) {
            report(false, fmt::format("setup: {}", r.error));
            spdlog::info("Vetfeed test: {}/{} passed", pass, pass + fail);
            return 1;
        }
    }
    // By Damage(), as a weapon does it, so that the scripts and the engine both hear of it.
    {
        auto r = ctx.lua_state.do_string(
            "local killer = rawget(_G, '__osc_vf_killer')\n"
            "local victim = rawget(_G, '__osc_vf_victim')\n"
            "Damage(killer, victim:GetPosition(), victim, 100, 'Normal')\n"
            "return true\n");
        if (!r) {
            report(false, fmt::format("damage: {}", r.error().message));
            spdlog::info("Vetfeed test: {}/{} passed", pass, pass + fail);
            return 1;
        }
    }
    {
        auto r = ctx.lua_state.do_string(
            "local killer = rawget(_G, '__osc_vf_killer')\n"
            "local victim = rawget(_G, '__osc_vf_victim')\n"
            "victim:Kill(killer, 'Normal', 1)\n"
            "return true\n");
        if (!r) {
            report(false, fmt::format("kill: {}", r.error().message));
            spdlog::info("Vetfeed test: {}/{} passed", pass, pass + fail);
            return 1;
        }
    }
    // FAF waits longer before the unit is gone.
    for (osc::u32 i = 0; i < 120; i++) ctx.sim.tick(); // let DeathThread settle

    double killer_kills = -1, bystander_kills = -1;
    {
        auto r = ctx.lua_state.do_string(
            "rawset(_G, '__osc_vf_kk', rawget(_G, '__osc_vf_killer'):GetStat('KILLS', 0).Value)\n"
            "rawset(_G, '__osc_vf_bk', rawget(_G, '__osc_vf_bystander'):GetStat('KILLS', 0).Value)\n"
            "return true\n");
        if (!r) {
            report(false, fmt::format("stat readback: {}", r.error().message));
        } else {
            killer_kills = read_num("__osc_vf_kk");
            bystander_kills = read_num("__osc_vf_bk");
        }
    }
    const double onkilledunit_calls = read_num("__osc_vf_onkilledunit");
    spdlog::info("[vetfeed] killer KILLS={} bystander KILLS={} shipped "
                 "OnKilledUnit calls={}",
                 killer_kills, bystander_kills, onkilledunit_calls);

    // The killer has one kill, the other unit none.
    report(killer_kills == 1.0,
           fmt::format("kills: instigator's per-unit KILLS stat is 1 after one "
                       "kill (got {})", killer_kills));
    report(bystander_kills == 0.0,
           fmt::format("kills: a unit that killed nothing reads KILLS=0 (got "
                       "{})", bystander_kills));

    // OnKilledUnit was called once.
    report(onkilledunit_calls == 1.0,
           fmt::format("shipped OnKilledUnit fired exactly once for one kill "
                       "(got {})", onkilledunit_calls));

    if (faf_rule) {
        // FAF's scripts credit the killer. The field has had two names, and the log says which
        // one it was.
        auto r = ctx.lua_state.do_string(
            "local k = rawget(_G, '__osc_vf_killer')\n"
            "rawset(_G, '__osc_vf_tmk', (k.Sync and k.Sync.totalMassKilled) or -1)\n"
            "rawset(_G, '__osc_vf_vetxp', k.VetExperience or -1)\n"
            "rawset(_G, '__osc_vf_vetcredit', k.VetMassKillCredit or -1)\n"
            "local st = k.GetStat and k:GetStat('VetExperience', -1)\n"
            "rawset(_G, '__osc_vf_vetstat', (st and st.Value) or -1)\n"
            "return true\n");
        const double tmk = r ? read_num("__osc_vf_tmk") : -1;
        const double vetxp = r ? read_num("__osc_vf_vetxp") : -1;
        const double vetcredit = r ? read_num("__osc_vf_vetcredit") : -1;
        const double vetstat = r ? read_num("__osc_vf_vetstat") : -1;
        const char* moved = tmk > 0 ? "Sync.totalMassKilled"
                          : vetxp > 0 ? "VetExperience"
                          : vetcredit > 0 ? "VetMassKillCredit" : "NOTHING";
        spdlog::info("[vetfeed] shipped credit on the killer: "
                     "Sync.totalMassKilled={} VetExperience={} "
                     "VetMassKillCredit={} GetStat('VetExperience')={}",
                     tmk, vetxp, vetcredit, vetstat);
        report(r && (tmk > 0 || vetxp > 0 || vetcredit > 0),
               fmt::format("veterancy (FAF): shipped VeterancyDispersal credited the "
                           "killer through {} (totalMassKilled={}, "
                           "VetExperience={}, VetMassKillCredit={})", moved, tmk, vetxp, vetcredit));
    } else {
        // Vanilla: with as many kills as the first level needs, it is a veteran.
        auto r = ctx.lua_state.do_string(
            "local k = rawget(_G, '__osc_vf_killer')\n"
            "local vet = k:GetBlueprint().Veteran or Game.VeteranDefault\n"
            "local need = vet.Level1 - k:GetStat('KILLS', 0).Value\n"
            "k:AddKills(need)\n"
            "rawset(_G, '__osc_vf_vlvl', k.VeteranLevel)\n"
            "rawset(_G, '__osc_vf_kk2', k:GetStat('KILLS', 0).Value)\n"
            "return true\n");
        const double vlvl = r ? read_num("__osc_vf_vlvl") : -1;
        const double kk2 = r ? read_num("__osc_vf_kk2") : -1;
        report(r && vlvl == 1,
               fmt::format("veterancy (vanilla): shipped AddKills/CheckVeteranLevel "
                           "took the killer to VeteranLevel=1 off the engine's "
                           "KILLS stat (level={}, KILLS={})", vlvl, kk2));
    }

    ctx.lua_state.do_string(
        "rawset(_G, '__osc_vf_killer', nil)\n"
        "rawset(_G, '__osc_vf_victim', nil)\n"
        "rawset(_G, '__osc_vf_bystander', nil)\n");
    spdlog::info("Vetfeed test: {}/{} passed", pass, pass + fail);
    return fail;
}

// == The brain hears of kills ==
// AddUnitStat is a function of FAF's aibrain.lua, so the brain has to have that class. And a
// kill counts for the army of who has done it, not for the one that has done most damage.
int test_deathstats(TestContext& ctx) {
    lua_State* L = ctx.L;
    int pass = 0, fail = 0;
    auto report = [&](bool ok, const std::string& what) {
        if (ok) { pass++; spdlog::info("[PASS] {}", what); }
        else    { fail++; spdlog::error("[FAIL] {}", what); }
    };
    for (osc::u32 i = 0; i < 10; i++) ctx.sim.tick();

    // Which game it is, by its files.
    bool faf_rule = false;
    if (auto src = ctx.vfs.read_file("/lua/sim/Unit.lua")) {
        faf_rule = std::string_view(src->data(), src->size())
                       .find("AddUnitStat") != std::string_view::npos;
    }
    bool brain_defines = false;
    if (auto src = ctx.vfs.read_file("/lua/aibrain.lua")) {
        brain_defines = std::string_view(src->data(), src->size())
                            .find("AddUnitStat") != std::string_view::npos;
    }
    spdlog::info("[deathstats] corpus: Unit.lua {} AddUnitStat; aibrain.lua "
                 "{} AddUnitStat — applying the {} rule",
                 faf_rule ? "calls" : "does NOT call",
                 brain_defines ? "defines" : "does NOT define",
                 faf_rule ? "FAF" : "vanilla");

    // 1. What each brain has.
    {
        const auto r = ask(L, script::suite_brains);
        if (!r) spdlog::warn("[deathstats] brain dump failed: {}", r.error);
        else spdlog::info("[deathstats] brain dump:\n{}", r.text());
    }

    // 2. The class itself, and whether it is the brain's.
    {
        auto r = ctx.lua_state.do_string(
            "local ok, mod = pcall(import, '/lua/aibrain.lua')\n"
            "if not ok then error('import failed: ' .. tostring(mod)) end\n"
            "local cls = mod.AIBrain\n"
            "rawset(_G, '__osc_ds_class_type', type(cls))\n"
            "rawset(_G, '__osc_ds_class_addunitstat', type(cls and cls.AddUnitStat))\n"
            "rawset(_G, '__osc_ds_class_oncreatehuman', type(cls and cls.OnCreateHuman))\n"
            "rawset(_G, '__osc_ds_class_mt', tostring(getmetatable(cls)))\n"
            "return true\n");
        if (!r) spdlog::warn("[deathstats] class probe failed: {}",
                             r.error().message);
        lua_getglobal(L, "__osc_ds_class_type");
        const char* ct = lua_isstring(L, -1) ? lua_tostring(L, -1) : "?";
        lua_pop(L, 1);
        lua_getglobal(L, "__osc_ds_class_addunitstat");
        const char* ca = lua_isstring(L, -1) ? lua_tostring(L, -1) : "?";
        lua_pop(L, 1);
        lua_getglobal(L, "__osc_ds_class_oncreatehuman");
        const char* co = lua_isstring(L, -1) ? lua_tostring(L, -1) : "?";
        lua_pop(L, 1);
        lua_getglobal(L, "__osc_ds_class_mt");
        const char* cm = lua_isstring(L, -1) ? lua_tostring(L, -1) : "?";
        lua_pop(L, 1);
        spdlog::info("[deathstats] imported AIBrain class: type={} "
                     "AddUnitStat={} OnCreateHuman={} metatable={}",
                     ct, ca, co, cm);
        // If the file defines it the class must have it.
        if (brain_defines)
            report(std::string(ca) == "function",
                   "death stats phase 2: the mounted aibrain.lua defines AddUnitStat "
                   "and the AIBrain class carries it");
        else
            spdlog::info("[deathstats] vanilla corpus: aibrain.lua does not "
                         "define AddUnitStat — nothing to resolve (expected)");
    }

    // 3. A unit kills another, by the scripts.
    {
        auto r = ctx.lua_state.do_string(
            "local x, z = 100, 100\n"
            "local victim = CreateUnit('ueb1103', 2, x, GetSurfaceHeight(x, z), z)\n"
            "local killer = CreateUnit('ueb1103', 1, x + 5, GetSurfaceHeight(x + 5, z), z)\n"
            "if not victim or not killer then error('CreateUnit failed') end\n"
            "killer.gainsVeterancy = true\n"
            "rawset(_G, '__osc_ds_victim', victim)\n"
            "rawset(_G, '__osc_ds_killer', killer)\n"
            "return true\n");
        if (!r) spdlog::warn("[deathstats] spawn failed: {}",
                             r.error().message);
    }

    // For the log: the Army of each unit and its brain.
    {
        const auto r = ask(L, script::suite_units_and_brains, false);
        if (!r) spdlog::warn("[deathstats] unit dump failed: {}", r.error);
        else spdlog::info("[deathstats] unit dump:\n{}", r.text());
    }

    // For every unit, the same as the scripts do it.
    {
        const auto r = ask(L, script::suite_units_and_brains, true);
        if (!r) spdlog::warn("[deathstats] replay dump failed: {}", r.error);
        else spdlog::info("[deathstats] replay dump:\n{}", r.text());
    }

    // By Damage() and then Kill(), so that the scripts know who it was.
    auto get_unit = [&](const char* g) -> osc::sim::Unit* {
        lua_getglobal(L, g);
        if (!lua_istable(L, -1)) { lua_pop(L, 1); return nullptr; }
        lua_pushstring(L, "_entity_id");
        lua_gettable(L, -2);
        auto id = static_cast<osc::u32>(lua_tonumber(L, -1));
        lua_pop(L, 2);
        auto* e = ctx.sim.entity_registry().find(id);
        return e && e->is_unit() ? static_cast<osc::sim::Unit*>(e) : nullptr;
    };
    auto* victim = get_unit("__osc_ds_victim");
    auto* killer = get_unit("__osc_ds_killer");
    if (victim && killer) {
        // Damage(killer, position, victim, amount, type), if it is a function here.
        lua_getglobal(L, "Damage");
        bool damage_fn = lua_isfunction(L, -1);
        if (damage_fn) {
            lua_getglobal(L, "__osc_ds_killer");
            lua_newtable(L);
            lua_pushnumber(L, 1); lua_pushnumber(L, 100.0); lua_rawset(L, -3);
            lua_pushnumber(L, 2); lua_pushnumber(L, 100.0); lua_rawset(L, -3);
            lua_pushnumber(L, 3); lua_pushnumber(L, 100.0); lua_rawset(L, -3);
            lua_getglobal(L, "__osc_ds_victim");
            lua_pushnumber(L, 360.0);
            lua_pushstring(L, "Normal");
            if (lua_pcall(L, 5, 0, 0) != 0) {
                spdlog::warn("[deathstats] Damage() raised: {}",
                             lua_tostring(L, -1));
                lua_pop(L, 1);
            }
        } else {
            lua_pop(L, 1); // non-function Damage global
            spdlog::info("[deathstats] Damage global not callable at probe "
                         "time — skipping the damage leg, Kill leg only");
        }
        for (osc::u32 i = 0; i < 5; i++) ctx.sim.tick();
        auto killed = osc::lua::kill_entity_through_lua(
            L, *victim, killer);
        report(killed, "death stats phase 3: a Kill through Lua completed without a "
                       "raised OnKilled error");
    } else {
        report(false, "death stats phase 3: failed to create victim+killer through "
                      "CreateUnit");
    }

    spdlog::info("deathstats probe: {}/{} passed", pass, pass + fail);
    return fail;
}

} // namespace osc::test
