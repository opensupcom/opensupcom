/// A unit's script class, making it and destroying it: `--typeclass-test`,
/// `--createunit-crash-test`, `--destroyvfx-test`. And the check of all blueprints that other
/// tests call.

#include "diagnostics/answer.hpp"
#include "diagnostics/gates.hpp"

#include "blueprints/blueprint_store.hpp"
#include "boot_context.hpp"
#include "core/game_profile.hpp"
#include "core/types.hpp"
#include "lua/lua_state.hpp"
#include "sim/bone_cache.hpp"
#include "sim/entity.hpp"
#include "sim/sim_state.hpp"
#include "sim/unit.hpp"

extern "C" {
#include <lua.h>
}

#include <spdlog/spdlog.h>

#include <cstdlib>
#include <string>
#include <utility>
#include <vector>

namespace osc::diagnostics {

/// Every blueprint is found, is the one asked for, and knows its size.
/// 1. All blueprints of the store are asked, buildings too.
/// 2. Each is fetched as the engine does it and must report its own BlueprintId, in both Lua
/// states: a reference from the other state, or an old one, gives another table.
/// 3. Entity:GetBlueprint must not have to fall back on the store.
/// 4. GetFootPrintSize of sim/Unit.lua is called on every unit there is.
bool b5_blueprint_lookup_gate(
    const char* where,
    osc::blueprints::BlueprintStore& sim_store, lua_State* simL,
    osc::blueprints::BlueprintStore& ui_store, lua_State* uiL,
    osc::sim::SimState* sim_state = nullptr) {
    using osc::blueprints::BlueprintType;

    struct Sweep { const char* name; osc::blueprints::BlueprintStore* store;
                   lua_State* L; };
    const Sweep sweeps[2] = {{"sim", &sim_store, simL},
                             {"ui",  &ui_store,  uiL}};

    bool ok = true;
    for (const auto& s : sweeps) {
        if (!s.L) continue;
        auto units = s.store->get_all(BlueprintType::Unit);
        if (units.empty()) continue;
        int not_a_table = 0, no_footprint = 0, no_size = 0;
        std::string sample;
        for (const auto* e : units) {
            s.store->push_lua_table(*e, s.L);
            if (!lua_istable(s.L, -1)) {
                if (sample.empty()) sample = e->id;
                not_a_table++;
                lua_pop(s.L, 1);
                continue;
            }
            lua_pushstring(s.L, "Footprint");
            lua_rawget(s.L, -2);
            if (!lua_istable(s.L, -1)) {
                if (sample.empty()) sample = e->id;
                no_footprint++;
            } else {
                lua_pushstring(s.L, "SizeX");
                lua_rawget(s.L, -2);
                bool has_x = lua_isnumber(s.L, -1) != 0;
                lua_pop(s.L, 1);
                lua_pushstring(s.L, "SizeZ");
                lua_rawget(s.L, -2);
                bool has_z = lua_isnumber(s.L, -1) != 0;
                lua_pop(s.L, 1);
                if (!has_x || !has_z) {
                    if (sample.empty()) sample = e->id;
                    no_size++;
                }
            }
            lua_pop(s.L, 2); // Footprint (or nil) + blueprint table
        }
        if (not_a_table || no_footprint || no_size) {
            spdlog::error("[FAIL] blueprint lookup ({} state, {}): of {} unit "
                          "blueprints, {} did not resolve to a table, {} have "
                          "no Footprint table, {} have no numeric "
                          "Footprint.SizeX/SizeZ (e.g. '{}') — "
                          "GetFootPrintSize will nil-math",
                          s.name, where, units.size(), not_a_table,
                          no_footprint, no_size, sample);
            ok = false;
        } else {
            spdlog::info("[PASS] blueprint lookup ({} state, {}): all {} unit "
                         "blueprints resolve to their own table with a numeric "
                         "Footprint.SizeX/SizeZ", s.name, where, units.size());
        }
    }

    // On every unit there is.
    if (sim_state && simL) {
        int called = 0, failed = 0;
        std::string sample, why;
        sim_state->entity_registry().for_each([&](const osc::sim::Entity& ce) {
            auto& e = const_cast<osc::sim::Entity&>(ce);
            if (e.destroyed() || !e.is_unit() || e.lua_table_ref() < 0) return;
            lua_rawgeti(simL, LUA_REGISTRYINDEX, e.lua_table_ref());
            lua_pushstring(simL, "GetFootPrintSize");
            lua_gettable(simL, -2);
            if (!lua_isfunction(simL, -1)) { lua_pop(simL, 2); return; }
            called++;
            lua_pushvalue(simL, -2); // self
            if (lua_pcall(simL, 1, 1, 0) != 0) {
                if (sample.empty()) {
                    sample = e.blueprint_id();
                    why = lua_isstring(simL, -1) ? lua_tostring(simL, -1) : "?";
                }
                failed++;
            } else if (!lua_isnumber(simL, -1)) {
                if (sample.empty()) {
                    sample = e.blueprint_id();
                    why = "returned a non-number";
                }
                failed++;
            }
            lua_pop(simL, 2); // result/error + unit table
        });
        if (failed) {
            spdlog::error("[FAIL] blueprint lookup ({}): "
                          "unit:GetFootPrintSize() failed on {} of {} live "
                          "units (e.g. '{}': {})",
                          where, failed, called, sample, why);
            ok = false;
        } else if (called) {
            spdlog::info("[PASS] blueprint lookup ({}): "
                         "unit:GetFootPrintSize() returned a number for all {} "
                         "live units", where, called);
        }
    }

    osc::u64 fallbacks = osc::blueprints::blueprint_lookup_fallbacks();
    osc::u64 bad = osc::blueprints::blueprint_lookup_audit_failures();
    osc::u64 checked = osc::blueprints::blueprint_lookup_audit_calls();
    osc::u64 collisions = sim_store.id_collisions() + ui_store.id_collisions();
    if (fallbacks || bad || collisions) {
        spdlog::error("[FAIL] blueprint lookup ({}): {} GetBlueprint "
                      "fallback(s) to the store, {} of {} store lookup(s) "
                      "returned the wrong table, {} blueprint-ID collision(s) "
                      "— see the [BP-AUDIT] lines above", where, fallbacks,
                      bad, checked, collisions);
        ok = false;
    } else {
        spdlog::info("[PASS] blueprint lookup ({}): {} store lookups all "
                     "returned the blueprint asked for; 0 GetBlueprint "
                     "fallbacks to the store; 0 ID collisions",
                     where, checked);
    }
    return ok;
}

/// CreateUnit with an unknown blueprint raises "Unknown unit kind: %s" and does not end the
/// program (exe 0x006d5fe0). A known one still makes a unit.
int run_createunit_crash_gate(const osc::BootContext& ctx) {
    auto& sim_lua_state = ctx.sim_lua_state;
    auto& sim_state = ctx.sim_state;
    if (!sim_lua_state || !sim_state || !sim_state->terrain()) {
        spdlog::error("[FAIL] createunit: no sim/terrain");
        return 1;
    }
    lua_State* gL = sim_lua_state->raw();
    int failures = 0;

    auto sim_str = [&](const std::string& chunk) {
        auto r = sim_lua_state->do_string(chunk.c_str());
        if (!r)
            spdlog::error("[createunit] sim probe raised: {}",
                          r.error().message);
        std::string v =
            (r && lua_isstring(gL, -1)) ? lua_tostring(gL, -1) : "";
        lua_settop(gL, 0);
        return v;
    };

    // A. A name that is in neither game.
    const std::string nonsense = sim_str(R"(
        local ok, u = pcall(CreateUnit, 'zeb9999', 1, 100, 25, 100)
        if ok then return 'returned:' .. type(u) end
        return 'raised:' .. tostring(u)
    )");
    spdlog::info("[createunit] A: nonsense id 'zeb9999' -> {}", nonsense);
    if (nonsense.rfind("raised:", 0) != 0) {
        spdlog::error("[FAIL] createunit A: CreateUnit with a nonsense id "
                      "did not raise (got '{}') — retail raises \"Unknown "
                      "unit kind: %s\" and nil-returning would silently "
                      "mislead `if u then` call sites.", nonsense);
        failures++;
    }

    // B. One that is in both.
    const std::string valid = sim_str(R"(
        local ok, t = pcall(CreateUnit, 'uel0201', 1, 100, 25, 100)
        if not ok then return 'raise' end
        if type(t) ~= 'table' then return tostring(type(t)) end
        local id = t:GetEntityId()
        return tostring(id and id > 0 and id or -1)
    )");
    const auto valid_id = static_cast<osc::u32>(std::atoi(valid.c_str()));
    spdlog::info("[createunit] B: valid id 'uel0201' -> entity {}", valid_id);
    if (valid_id == 0) {
        spdlog::error("[FAIL] createunit B: CreateUnit('uel0201') did not "
                      "create a unit (got '{}') — a binding that always "
                      "raises would make part A's survival vacuous.", valid);
        failures++;
    }

    if (failures == 0) spdlog::info("[PASS] createunit crash gate");
    else spdlog::info("[FAIL] createunit crash gate ({} failure(s))",
                      failures);
    return failures == 0 ? 0 : 1;
}

/// Entity:Destroy() draws nothing: no effect, decal or sound (exe 0x00698510, 0x00680580).
/// Loading a map shows it, because the scripts make wrecks that way. `units_destroyed` must not
/// be 0.
int run_destroy_vfx_gate(const osc::BootContext& ctx) {
    auto& sim_state = ctx.sim_state;
    if (!sim_state) {
        spdlog::error("[FAIL] destroyvfx: no sim");
        return 1;
    }
    sim_state->tick();  // what was destroyed goes at the end of the first tick
    const auto& dc = osc::sim::death_census();
    const osc::u64 teardowns = dc.units_destroyed;
    const osc::u64 unkilled = dc.destroyed_unkilled;
    const osc::u64 events = sim_state->death_events().size();

    spdlog::info("[destroyvfx] map load ({}): unitTeardowns={} "
                 "(destroyedWithoutBeingKilled={}, i.e. the shipped wreck "
                 "conversion) engineDeathEvents={}",
                 osc::game_profile_name(), teardowns, unkilled, events);

    int failures = 0;
    // Without any the test says nothing.
    if (teardowns == 0) {
        spdlog::error("[FAIL] destroyvfx: the map load tore down NO "
                      "units at all, so this gate measured nothing. The "
                      "WRECKAGE group of SCMP_009 is supposed to reach "
                      "Entity:Destroy through the shipped scenario Lua — an "
                      "empty denominator here is a scenario-loading "
                      "regression, not a pass.");
        failures++;
    }
    if (events != 0) {
        spdlog::error("[FAIL] destroyvfx: the engine raised {} death "
                      "event(s) over {} unit teardown(s) at map load. Retail's "
                      "Entity:Destroy draws nothing (exe 0x00698510 -> "
                      "0x00680580, both extents PROVEN: an arg check, a flag, "
                      "a deque push and two log lines). Every explosion is the "
                      "shipped Lua's, through DeathThread and "
                      "defaultexplosions.lua. Whatever feeds "
                      "SimState::add_death_event has to answer that first.",
                      events, teardowns);
        failures++;
    }
    // And some time after: FAF lets some units play their death first. How many have ended by
    // then is only logged.
    constexpr int kSettleTicks = 100;
    for (int i = 0; i < kSettleTicks; i++) sim_state->tick();
    const osc::u64 teardowns_after = osc::sim::death_census().units_destroyed;
    const osc::u64 events_after = sim_state->death_events().size();
    spdlog::info("[destroyvfx] after {} settling ticks: unitTeardowns={} "
                 "(+{} since load) engineDeathEvents={}",
                 kSettleTicks, teardowns_after, teardowns_after - teardowns,
                 events_after);
    if (events_after != 0) {
        spdlog::error("[FAIL] destroyvfx: the engine raised {} death "
                      "event(s) by tick {} over {} unit teardown(s). The map "
                      "load itself raised {} — so this is an emission on a "
                      "LATER Entity:Destroy, and retail's Destroy draws nothing "
                      "there either.",
                      events_after, kSettleTicks, teardowns_after, events);
        failures++;
    }

    if (failures == 0) {
        spdlog::info("[PASS] destroyvfx: {} unit teardown(s) during the "
                     "map load ({} of them the shipped wreck conversion) and "
                     "{} by tick {}, and the engine invented 0 explosions",
                     teardowns, unkilled, teardowns_after, kSettleTicks);
    }
    return failures;
}

/// A unit's script class is the TypeClass of its script, whatever the file itself calls it
/// (local, or by another unit's name). The unit's metatable has to be that very table. The log
/// says how many scripts there are of each kind.
int run_typeclass_gate(const osc::BootContext& ctx) {
    auto& sim_lua_state = ctx.sim_lua_state;
    auto& sim_state = ctx.sim_state;
    if (!sim_lua_state || !sim_state || !sim_state->terrain()) {
        spdlog::error("[FAIL] typeclass: no sim/terrain");
        return 1;
    }
    lua_State* gL = sim_lua_state->raw();
    int failures = 0;
    int asserted = 0;

    auto str = [&](const std::string& q) {
        auto r = sim_lua_state->do_string(q.c_str());
        if (!r)
            spdlog::error("[typeclass] probe raised: {}", r.error().message);
        std::string v = (r && lua_isstring(gL, -1)) ? lua_tostring(gL, -1) : "";
        lua_settop(gL, 0);
        return v;
    };

    // One unit for each kind; __blueprints is asked whether the game has it.
    const std::pair<const char*, const char*> cases[] = {
        {"uel0309", "local"},          // `local UEL0309 = Class(TConstructionUnit)`
        {"xra0105", "different-name"}, // `URA0203 = Class(CAirUnit)` — TypeClass = URA0203
        {"uel0101", "global"},         // `UEL0101 = Class(TConstructionUnit)` — control
    };
    const int n_cases = static_cast<int>(sizeof(cases) / sizeof(cases[0]));
    for (const auto& c : cases) {
        const std::string bp = c.first, shape = c.second;
        if (str("return tostring(__blueprints['" + bp + "'] ~= nil)") !=
            "true") {
            spdlog::warn("[typeclass] {} ({}) not in this corpus — skipped",
                         bp, shape);
            continue;
        }
        const osc::f32 x = 400.0f + asserted * 25.0f, z = 400.0f;
        if (!ask(gL, script::gate_put_unit, "__osc_tc", bp, 1, x, z).logged("typeclass").id()) {
            spdlog::error("[FAIL] typeclass {} ({}): could not create the "
                          "unit", bp, shape);
            failures++;
            continue;
        }
        for (int t = 0; t < 5; ++t) sim_state->tick();

        const std::string report = ask(gL, script::gate_check_unit_class,
                                       "/units/" + bp + "/" + bp + "_script.lua").logged("typeclass").text();
        spdlog::info("[typeclass] {} ({}) -> {}", bp, shape, report);
        if (report == "ok") {
            asserted++;
        } else {
            spdlog::error("[FAIL] typeclass {} ({}): the unit's metatable is "
                          "not its script's TypeClass (probe: '{}'). A script "
                          "that declares the class as {} has no by-name key "
                          "for the engine to find; it reads TypeClass "
                          "instead", bp, shape, report, shape);
            failures++;
        }
    }

    // -- A: blueprints with upgrades built in --
    // FAF makes them by copying the blueprint of a commander under a new name. There is no
    // script of that name, so the class comes from the blueprint's Source. The metatables of
    // the unit and of its weapons have to be those of that script. Vanilla has none.
    int preset_pop = 0, preset_ok = 0;
    const std::string preset_list = str(
        "local ids = {}\n"
        "for id, bp in __blueprints do\n"
        "  if bp.EnhancementPresetAssigned and bp.Source then\n"
        "    table.insert(ids, id)\n"
        "  end\n"
        "end\n"
        "table.sort(ids)\n"
        "return table.concat(ids, ';')");
    {
        const std::vector<std::string> presets = pieces(preset_list, ';');
        const bool corpus_ships_presets =
            str("return tostring(__blueprints['xsl0301'] ~= nil and "
                "__blueprints['xsl0301'].EnhancementPresets ~= nil)") == "true";
        if (presets.empty()) {
            if (corpus_ships_presets) {
                spdlog::error("[FAIL] typeclass presets: this corpus ships "
                              "EnhancementPresets on xsl0301 but generated ZERO "
                              "preset blueprints — the pipeline broke, and "
                              "every assertion below would be vacuous");
                failures++;
            } else {
                spdlog::warn("[typeclass] no EnhancementPresetAssigned "
                             "blueprints in this corpus — preset arm skipped "
                             "(vanilla ships none)");
            }
        }
        int pi = 0;
        for (const auto& pid : presets) {
            ++preset_pop;
            const osc::f32 x = 600.0f + 25.0f * (pi++), z = 600.0f;
            const osc::u32 uid =
                ask(gL, script::gate_put_unit, "__osc_tc", pid, 1, x, z).logged("typeclass").id();
            if (!uid) {
                spdlog::error("[FAIL] typeclass preset {}: could not create "
                              "the unit", pid);
                failures++;
                continue;
            }
            for (int t = 0; t < 20; ++t) sim_state->tick();
            const std::string report =
                ask(gL, script::gate_check_preset_class, pid).logged("typeclass").text();
            spdlog::info("[typeclass] preset {} -> {}", pid, report);
            if (report == "ok") {
                ++preset_ok;
            } else {
                spdlog::error("[FAIL] typeclass preset {}: {} — the preset's "
                              "blueprint exists only as a Source-carrying "
                              "deepcopy; if its unit/weapons do not run the "
                              "BASE unit's script class, its tactical missile "
                              "is a bare Weapon with no state machine",
                              pid, report);
                failures++;
            }

            // Its missile is off until the unit has the upgrade 'Missile', and that is for the
            // script to do.
            if (pid.rfind("xsl0301_", 0) == 0) {
                auto* ent = sim_state->entity_registry().find(uid);
                bool found_w = false, enabled = false;
                if (ent && ent->is_unit()) {
                    auto& u = static_cast<osc::sim::Unit&>(*ent);
                    for (osc::i32 wi = 0; wi < u.weapon_count(); ++wi) {
                        auto* w = u.get_weapon(wi);
                        if (w && w->label == "Missile") {
                            found_w = true;
                            enabled = w->enabled;
                        }
                    }
                }
                const bool expected = (pid == "xsl0301_missile");
                if (found_w && enabled == expected) {
                    spdlog::info("[typeclass] preset {} observable: Missile "
                                 "weapon enabled={} as the shipped script "
                                 "commands", pid, enabled);
                } else {
                    spdlog::error("[FAIL] typeclass preset {}: Missile weapon "
                                  "enabled={} (found={}), the shipped script "
                                  "says {} — the state machine did not run", pid, enabled, found_w, expected);
                    failures++;
                }
            }
        }
    }
    spdlog::info("[typeclass] presets={} of {} preset blueprints bind the "
                 "base unit's script class", preset_ok, preset_pop);

    // -- B: a weapon that the script does not name --
    // It has to work as a plain Weapon (GetWeaponClass ends in `or Weapon`). The log says how
    // many there are.
    int base_pop = 0, base_ok = 0, base_probed = 0;
    {
        const Answer found = ask(gL, script::gate_undeclared_weapons).logged("typeclass");
        base_pop = found.whole(0, 0);
        if (base_pop == 0) {
            spdlog::warn("[typeclass] no script-undeclared weapon labels in "
                         "this corpus — base-Weapon arm skipped");
        }
        for (std::size_t i = 1; i <= 3; ++i) {
            const std::string name = found.text(i);
            const std::size_t bar = name.find('|');
            if (bar == std::string::npos) continue;
            const std::string bid = name.substr(0, bar), blabel = name.substr(bar + 1);
            ++base_probed;
            const osc::f32 x = 900.0f + 25.0f * base_probed, z = 900.0f;
            if (!ask(gL, script::gate_put_with_weapon, bid, blabel, x, z).logged("typeclass").yes()) {
                spdlog::error("[FAIL] typeclass base-weapon {} '{}': could not "
                              "create the unit", bid, blabel);
                failures++;
                continue;
            }
            for (int t = 0; t < 5; ++t) sim_state->tick();
            const std::string report =
                ask(gL, script::gate_check_base_weapon, blabel).logged("typeclass").text();
            spdlog::info("[typeclass] base-weapon {} '{}' -> {}", bid, blabel,
                         report);
            if (report == "ok") {
                ++base_ok;
            } else {
                spdlog::error("[FAIL] typeclass base-weapon {} '{}': {} — a "
                              "weapon its script does not declare must fall "
                              "back to the base Weapon class and stay "
                              "functional",
                              bid, blabel, report);
                failures++;
            }
        }
    }
    spdlog::info("[typeclass] baseWeapon={} of {} probed (corpus has {} "
                 "script-undeclared weapon labels)", base_ok, base_probed,
                 base_pop);

    // The test reads this line.
    spdlog::info("[typeclass] ownClass={} of {} declaration shapes asserted",
                 asserted, n_cases);

    if (asserted == 0) {
        spdlog::warn("[typeclass] no probe unit in this corpus — SKIPPED, "
                     "not passed");
        return 0;
    }
    if (failures) {
        spdlog::error("[typeclass] FAILED: {} of {} declaration shapes "
                      "failed", failures, n_cases);
        return 1;
    }
    spdlog::info("[PASS] typeclass: all {} declaration shapes resolve to the "
                 "script's TypeClass", asserted);
    return 0;
}

} // namespace osc::diagnostics
