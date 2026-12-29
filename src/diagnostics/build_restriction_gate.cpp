/// `--buildrestrict-test`: what may not be built.

#include "diagnostics/answer.hpp"
#include "diagnostics/gates.hpp"

#include "boot_context.hpp"
#include "core/types.hpp"
#include "lua/lua_state.hpp"
#include "lua/moho_bindings.hpp"
#include "sim/sim_state.hpp"
#include "sim/unit.hpp"

extern "C" {
#include <lua.h>
}

#include <spdlog/spdlog.h>

#include <cstdlib>
#include <string>
#include <unordered_set>

namespace osc::diagnostics {

/// AddBuildRestriction and RemoveBuildRestriction.
/// A. called with a category, as the scripts do, the restriction holds for the panel
/// (GetUnitCommandData) and for orders, and is gone when it is lifted;
/// B. FAF's rule for support factories, which is all in its scripts;
/// C. the restrictions of the lobby, which ask for the type of a category;
/// D. a commander's higher tiers, which its own script restricts;
/// E. FAF's Unit:UpdateBuildRestrictions.
/// What a game does not have is shown to be missing before it is left out.
int run_build_restriction_gate(const osc::BootContext& ctx) {
    auto& sim_lua_state = ctx.sim_lua_state;
    auto& sim_state = ctx.sim_state;
    auto& ui_lua_state = ctx.ui_lua_state;
    if (!sim_lua_state || !sim_state || !sim_state->terrain()) {
        spdlog::error("[FAIL] buildrestrict: no sim/terrain");
        return 1;
    }
    lua_State* gL = sim_lua_state->raw();
    lua_State* uL = ui_lua_state.raw();
    int failures = 0;

    auto sim_str = [&](const std::string& chunk) {
        auto r = sim_lua_state->do_string(chunk.c_str());
        if (!r)
            spdlog::error("[buildrestrict] sim probe raised: {}",
                          r.error().message);
        std::string v = (r && lua_isstring(gL, -1)) ? lua_tostring(gL, -1) : "";
        lua_settop(gL, 0);
        return v;
    };
    auto ui_str = [&](const std::string& chunk) {
        auto r = ui_lua_state.do_string(chunk.c_str());
        if (!r)
            spdlog::error("[buildrestrict] ui probe raised: {}",
                          r.error().message);
        std::string v = (r && lua_isstring(uL, -1)) ? lua_tostring(uL, -1) : "";
        lua_settop(uL, 0);
        return v;
    };

    // A UEF land factory. Both games have ueb0101 and ueb0201, only FAF has zeb9501.
    const char* kT1 = "ueb0101";
    const char* kHQ = "ueb0201";       // TECH2 RESEARCH (the HQ)
    const char* kSupport = "zeb9501";  // TECH2 SUPPORTFACTORY (FAF only)

    const osc::f32 fx = 300.0f, fz = 420.0f;
    const osc::u32 fac_id =
        ask(gL, script::gate_put_unit, "__osc_br_fac", kT1, 1, fx, fz, 1e6).logged("buildrestrict").id();
    if (fac_id == 0) {
        spdlog::error("[FAIL] buildrestrict: could not create '{}'", kT1);
        return 1;
    }
    for (int t = 0; t < 10; ++t) sim_state->tick();

    auto* fac_e = sim_state->entity_registry().find(fac_id);
    if (!fac_e || !fac_e->is_unit() || fac_e->destroyed()) {
        spdlog::error("[FAIL] buildrestrict: factory #{} is not in the "
                      "registry — nothing was measured", fac_id);
        return 1;
    }
    auto* fac = static_cast<osc::sim::Unit*>(fac_e);

    // As a selection would.
    lua_settop(uL, 0);
    osc::lua::push_unit_for_ui(uL, fac);
    lua_setglobal(uL, "__osc_br_unit");

    // What the panel offers this factory, and those of them that are upgrades of it.
    const auto offered_units = [&] {
        return ask(uL, script::gate_offered_units, "__osc_br_unit").logged("buildrestrict").text();
    };
    const auto offered_upgrades = [&] {
        return ask(uL, script::gate_offered_units, "__osc_br_unit", false, kT1).logged("buildrestrict").text();
    };
    auto count_of = [](const std::string& csv) {
        if (csv.empty()) return 0;
        int n = 1;
        for (char c : csv) if (c == ',') n++;
        return n;
    };

    const std::string offered_0 = offered_units();
    const std::string upgrades_0 = offered_upgrades();
    spdlog::info("[buildrestrict] baseline: factory '{}' offers {} unit(s); "
                 "upgrade options ({}): [{}]",
                 kT1, count_of(offered_0), count_of(upgrades_0), upgrades_0);

    // If it offers nothing at all, "not offered" would say nothing.
    if (offered_0.empty()) {
        spdlog::error("[FAIL] buildrestrict: the build panel offers factory "
                      "'{}' NOTHING, so no restriction could be observed to "
                      "remove anything. This gate measured nothing.", kT1);
        return 1;
    }

    // It has to stay a category, because the scripts add others to it.
    {
        const std::string operable = ui_str(R"(
            local unit = rawget(_G, '__osc_br_unit')
            local _, _, buildable = GetUnitCommandData({unit})
            local ok = pcall(function()
                local a = buildable + categories.LAND
                local b = buildable - categories.TECH3
                return EntityCategoryContains(a, 'ueb0201') or b
            end)
            return ok and 'yes' or 'no'
        )");
        if (operable != "yes") {
            spdlog::error("[FAIL] buildrestrict: buildableCategories no longer "
                          "supports `+` / `-`. The shipped Lua folds this value "
                          "(construction.lua:2466 ModifyBuildablesForACU), so a "
                          "node without the category metatable raises in the "
                          "ACU panel while still filtering correctly here.");
            failures++;
        }
    }

    const bool has_support_bp =
        offered_0.find(kSupport) != std::string::npos ||
        sim_str(std::string("return __blueprints['") + kSupport +
                "'] and 'yes' or 'no'") == "yes";

    // -- B --
    if (!has_support_bp) {
        // Shown to be missing.
        const std::string research_present =
            sim_str(std::string("return __blueprints['") + kHQ +
                    "'] and 'yes' or 'no'");
        if (research_present != "yes") {
            spdlog::error("[FAIL] buildrestrict B: neither '{}' nor '{}' is in "
                          "the loaded corpus — this is not a vanilla tree, it "
                          "is a broken one.", kSupport, kHQ);
            failures++;
        } else {
            spdlog::info("[SKIP-PROVEN] buildrestrict B: the loaded corpus has "
                         "'{}' but no '{}', so it ships no support factories "
                         "and FAF's HQ rule does not exist here. Part A still "
                         "ran.", kHQ, kSupport);
        }
    } else {
        // Without a headquarters the panel must offer that and not the support factory:
        // aibrain.lua restricts it from the start.
        const std::string before = offered_upgrades();
        // By CountHQs, which both versions of FAF have; the tables behind it have changed their
        // names.
        const char* kHQCount =
            "local b = GetArmyBrain(1) "
            "if type(b.CountHQs) ~= 'function' then return '-1' end "
            "return tostring(b:CountHQs('UEF', 'LAND', 'TECH2') or -1)";
        const int hqs_before = std::atoi(sim_str(kHQCount).c_str());

        // A finished one, whose OnStopBeingBuilt tells the brain.
        const osc::f32 hx = fx + 40.0f, hz = fz;
        const osc::u32 hq_id =
            ask(gL, script::gate_put_unit, "__osc_br_hq", kHQ, 1, hx, hz).logged("buildrestrict").id();
        for (int t = 0; t < 10; ++t) sim_state->tick();

        const int hqs_after = std::atoi(sim_str(kHQCount).c_str());
        const std::string after = offered_upgrades();

        spdlog::info("[buildrestrict] B: T1 factory upgrade options — "
                     "before HQ ({}): [{}]; after HQ #{} ({}): [{}]. "
                     "brain:CountHQs('UEF','LAND','TECH2') {} -> {}",
                     count_of(before), before, hq_id, count_of(after), after,
                     hqs_before, hqs_after);

        // If the scripts have not counted it, what follows says nothing about the engine.
        if (hqs_before != 0 || hqs_after != 1) {
            spdlog::error("[FAIL] buildrestrict B: FAF's own HQ census went "
                          "{} -> {} across building a '{}'. aibrain.lua's "
                          "AddHQ is dispatched from FactoryUnit:"
                          "OnStopBeingBuilt, so the rule's INPUT never "
                          "arrived and the option counts prove nothing.",
                          hqs_before, hqs_after, kHQ);
            failures++;
        } else if (before.find(kSupport) != std::string::npos) {
            spdlog::error("[FAIL] buildrestrict B: with NO tech-2 HQ the panel "
                          "offered the support factory '{}' as well as the HQ "
                          "'{}' — options [{}]. aibrain.lua restricts "
                          "(TECH3+TECH2)*SUPPORTFACTORY for every army at "
                          "creation; the engine ignored it.",
                          kSupport, kHQ, before);
            failures++;
        } else if (before.find(kHQ) == std::string::npos) {
            spdlog::error("[FAIL] buildrestrict B: with no HQ the panel "
                          "offered no '{}' either — options [{}]. FAF always "
                          "allows the HQ upgrade, so this is over-restricting, "
                          "not the rule.", kHQ, before);
            failures++;
        } else if (after.find(kSupport) == std::string::npos) {
            spdlog::error("[FAIL] buildrestrict B: a tech-2 HQ is built and "
                          "the support factory '{}' is STILL not offered — "
                          "options [{}]. RemoveBuildRestriction has to lift a "
                          "narrower expression than the blanket one that was "
                          "added at brain creation.", kSupport, after);
            failures++;
        } else if (after.find(kHQ) == std::string::npos) {
            spdlog::error("[FAIL] buildrestrict B: building an HQ took the HQ "
                          "upgrade '{}' away — options [{}].", kHQ, after);
            failures++;
        } else {
            spdlog::info("[PASS] buildrestrict B: a tech-1 factory offers {} "
                         "upgrade [{}] before a tech-2 HQ exists and {} "
                         "[{}] after — FAF's HQ / support-factory rule, "
                         "enforced by its own Lua", count_of(before), before,
                         count_of(after), after);
        }
    }

    // -- A --
    // With a category and not a name, one that both games' ueb0201 has. After B, which needs an
    // army without restrictions.
    {
        const char* kExpr = "categories.UEF * categories.LAND * "
                            "categories.TECH2 * categories.FACTORY";
        const std::string upgrades_pre = offered_upgrades();

        sim_str(std::string("AddBuildRestriction(1, ") + kExpr +
                ") return 'ok'");

        const std::string upgrades_a = offered_upgrades();
        const bool chooser_dropped_hq =
            upgrades_a.find(kHQ) == std::string::npos;

        // And the order. They are counted, because B may have built one.
        auto count_hq = [&] {
            int n = 0;
            sim_state->entity_registry().for_each([&](osc::sim::Entity& e) {
                if (!e.is_unit() || e.destroyed()) return;
                if (static_cast<osc::sim::Unit&>(e).blueprint_id() == kHQ) n++;
            });
            return n;
        };
        const int hq_units_before = count_hq();
        sim_str(std::string("IssueUpgrade({__osc_br_fac}, '") + kHQ +
                "') return 'ok'");
        for (int t = 0; t < 20; ++t) sim_state->tick();
        const bool doer_refused = count_hq() == hq_units_before;

        // Lifted by the same category, as FAF does it.
        sim_str(std::string("RemoveBuildRestriction(1, ") + kExpr +
                ") return 'ok'");
        const std::string upgrades_b = offered_upgrades();
        const bool chooser_restored = upgrades_b.find(kHQ) != std::string::npos;

        spdlog::info("[buildrestrict] A: options [{}] -> after "
                     "AddBuildRestriction(UEF LAND TECH2 FACTORY) [{}] -> "
                     "after RemoveBuildRestriction [{}]",
                     upgrades_pre, upgrades_a, upgrades_b);

        if (upgrades_pre.find(kHQ) == std::string::npos) {
            spdlog::error("[FAIL] buildrestrict A: the panel never offered "
                          "'{}' in the first place, so removing it proves "
                          "nothing. This gate measured nothing.", kHQ);
            failures++;
        } else {
            if (!chooser_dropped_hq) {
                spdlog::error("[FAIL] buildrestrict A (chooser): "
                              "AddBuildRestriction with a category OBJECT left "
                              "'{}' in the build panel. The binding read "
                              "argument 2 with lua_tostring, which is NULL for "
                              "a table, so every shipped call was a no-op.",
                              kHQ);
                failures++;
            }
            if (!doer_refused) {
                spdlog::error("[FAIL] buildrestrict A (doer): the upgrade to "
                              "'{}' was CARRIED OUT while that blueprint was "
                              "restricted — the order path and the panel read "
                              "different inputs.", kHQ);
                failures++;
            }
            if (!chooser_restored) {
                spdlog::error("[FAIL] buildrestrict A (remove): "
                              "RemoveBuildRestriction did not put '{}' back. A "
                              "restriction that cannot be lifted would block "
                              "FAF's support factories forever.", kHQ);
                failures++;
            }
            if (chooser_dropped_hq && doer_refused && chooser_restored)
                spdlog::info("[PASS] buildrestrict A: a category-object "
                             "restriction reached the build panel AND the "
                             "order path, and lifting it restored both");
        }
    }

    // -- C --
    // The lobby's restrictions go through AddRestriction of game.lua, and those of missions
    // through ScenarioFramework. Both ask first whether type(cats) is 'userdata'. Vanilla's
    // game.lua has nothing of it.
    {
        const char* kExpr = "categories.UEF * categories.LAND * "
                            "categories.TECH2 * categories.FACTORY";
        const std::string type_of = sim_str(
            std::string("return type(") + kExpr + ")");
        if (type_of != "userdata") {
            spdlog::error("[FAIL] buildrestrict C: type({}) is '{}', not "
                          "'userdata'. game.lua:122 and "
                          "ScenarioFramework.lua:1039 test exactly this, so "
                          "every lobby and scenario restriction returns "
                          "without doing anything.", kExpr, type_of);
            failures++;
        }

        const std::string got = ask(gL, script::gate_restriction_round_trip, kHQ).logged("buildrestrict").text();
        spdlog::info("[buildrestrict] C: Game.IsRestricted('{}', 1) "
                     "before|during|after = {}", kHQ, got);

        if (got == "ABSENT") {
            spdlog::info("[SKIP] buildrestrict C: this corpus ships no "
                         "Game.AddRestriction (vanilla game.lua has no "
                         "restriction functions), so there is nothing here to "
                         "measure.");
        } else if (got.compare(0, 6, "false|") != 0) {
            // It must not be restricted before.
            spdlog::error("[FAIL] buildrestrict C: '{}' was ALREADY restricted "
                          "before the call (got '{}'), so this measured "
                          "nothing.", kHQ, got);
            failures++;
        } else if (got != "false|true|false") {
            spdlog::error("[FAIL] buildrestrict C: expected "
                          "'false|true|false' from Game.AddRestriction / "
                          "RemoveRestriction, got '{}'. With "
                          "'false|false|false' the userdata guard rejected our "
                          "category and both calls returned early.", got);
            failures++;
        } else {
            spdlog::info("[PASS] buildrestrict C: the shipped "
                         "Game.AddRestriction / RemoveRestriction accept our "
                         "category and move '{}' in and out of the "
                         "restriction table", kHQ);
        }
    }

    // -- D --
    // A commander's OnCreate restricts BUILTBYTIER2COMMANDER and BUILTBYTIER3COMMANDER, and its
    // upgrade lifts them. What must be offered and what must not is worked out from the
    // script's own two categories, and both are checked.
    {
        const osc::f32 ax = 320.0f, az = 420.0f;
        const osc::u32 acu_id =
            ask(gL, script::gate_put_unit, "__osc_br_acu", "uel0001", 1, ax, az, 1e7).logged("buildrestrict").id();
        auto* acu_e = acu_id ? sim_state->entity_registry().find(acu_id)
                             : nullptr;
        if (!acu_e || !acu_e->is_unit() || acu_e->destroyed()) {
            spdlog::error("[FAIL] buildrestrict D: could not create 'uel0001' "
                          "— nothing was measured");
            failures++;
        } else {
            auto* acu = static_cast<osc::sim::Unit*>(acu_e);
            for (int t = 0; t < 10; ++t) sim_state->tick();
            lua_settop(uL, 0);
            osc::lua::push_unit_for_ui(uL, acu);
            lua_setglobal(uL, "__osc_br_acu_ui");

            const auto acu_offered = [&] {
                return ask(uL, script::gate_offered_units, "__osc_br_acu_ui").logged("buildrestrict").text();
            };
            const auto allowed = [&](bool upgraded) {
                return pieces(ask(uL, script::gate_commander_units, upgraded).logged("buildrestrict").text(), ',');
            };
            const auto offered = pieces(acu_offered(), ',');
            const auto must    = allowed(false);
            const auto mustnot = allowed(true);
            const std::unordered_set<std::string> offered_set(offered.begin(),
                                                              offered.end());

            int have = 0;
            std::string missing;
            for (const auto& b : must) {
                if (offered_set.count(b)) have++;
                else missing += (missing.empty() ? "" : ",") + b;
            }
            int leaked = 0;
            std::string leaked_names;
            for (const auto& b : mustnot)
                if (offered_set.count(b)) {
                    leaked++;
                    leaked_names += (leaked_names.empty() ? "" : ",") + b;
                }

            spdlog::info("[buildrestrict] D: a FRESH uel0001 is offered {} "
                         "unit(s); {} of {} that BUILTBYCOMMANDER*UEF - "
                         "gated names, and {} of {} that the gate forbids",
                         offered.size(), have, must.size(), leaked,
                         mustnot.size());
            spdlog::info("[buildrestrict] D: offered [{}]",
                         acu_offered());

            if (must.empty() || mustnot.empty()) {
                spdlog::error("[FAIL] buildrestrict D: the corpus resolves "
                              "{} must-offer and {} must-not-offer blueprints "
                              "— with either at zero this measures nothing.",
                              must.size(), mustnot.size());
                failures++;
            } else {
                if (have != static_cast<int>(must.size())) {
                    spdlog::error("[FAIL] buildrestrict D (over-restricted): "
                                  "the commander is offered only {} of the {} "
                                  "units BUILTBYCOMMANDER*UEF names outside the "
                                  "gate — missing [{}]. THIS is the failure a "
                                  "presence-only check cannot see: a gate that "
                                  "forbids everything would pass the other "
                                  "half.", have, must.size(), missing);
                    failures++;
                }
                if (leaked != 0) {
                    spdlog::error("[FAIL] buildrestrict D (under-restricted): "
                                  "the FRESH commander is offered {} unit(s) "
                                  "that UEL0001_script.lua:43 restricts — [{}]. "
                                  "Unit:AddBuildRestriction did not reach "
                                  "GetUnitCommandData.", leaked, leaked_names);
                    failures++;
                }
            }

            // -- and it is lifted --
            // By a real order for the upgrade (IssueScript).
            sim_str("IssueStop({__osc_br_acu}) "
                    "IssueClearCommands({__osc_br_acu})\n"
                    "IssueScript({__osc_br_acu}, {TaskName = 'EnhanceTask', "
                    "Enhancement = 'AdvancedEngineering'}) return 'ok'");
            int used = 0;
            for (; used < 4000; ++used) {
                if (used % 50 == 0)
                    sim_str("local b = GetArmyBrain(1) "
                            "b:GiveResource('MASS', 100000) "
                            "b:GiveResource('ENERGY', 100000) return 'ok'");
                sim_state->tick();
                if (used > 20 && !acu->is_enhancing() &&
                    acu->command_queue().empty()) break;
            }
            const std::string got_suite = sim_str(
                "return tostring(__osc_br_acu:HasEnhancement("
                "'AdvancedEngineering') and 1 or 0)");
            const auto offered2 = pieces(acu_offered(), ',');
            const std::unordered_set<std::string> offered2_set(offered2.begin(),
                                                               offered2.end());
            int t2_now = 0;
            for (const auto& b : mustnot) if (offered2_set.count(b)) t2_now++;
            int still_have = 0;
            for (const auto& b : must) if (offered2_set.count(b)) still_have++;
            spdlog::info("[buildrestrict] D: after AdvancedEngineering "
                         "(HasEnhancement={} in {} ticks) the commander is "
                         "offered {} unit(s), {} of {} formerly-gated and {} of "
                         "{} base", got_suite, used, offered2.size(), t2_now,
                         mustnot.size(), still_have, must.size());
            if (got_suite != "1") {
                spdlog::error("[FAIL] buildrestrict D: 'AdvancedEngineering' "
                              "never completed, so the lift half measured "
                              "nothing.");
                failures++;
            } else {
                if (t2_now == 0) {
                    spdlog::error("[FAIL] buildrestrict D (lift): the suite "
                                  "completed and NOT ONE of the {} gated "
                                  "blueprints came back. "
                                  "UEL0001_script.lua:213's "
                                  "RemoveBuildRestriction(ParseEntityCategory("
                                  "bp.BuildableCategoryAdds)) did not reach "
                                  "the panel.", mustnot.size());
                    failures++;
                }
                if (still_have != static_cast<int>(must.size())) {
                    spdlog::error("[FAIL] buildrestrict D (lift): the upgrade "
                                  "LOST {} of the base options the commander "
                                  "already had.",
                                  static_cast<int>(must.size()) - still_have);
                    failures++;
                }
                if (t2_now > 0 && still_have == static_cast<int>(must.size()))
                    spdlog::info("[PASS] buildrestrict D: the per-unit fold "
                                 "gates the commander's tech tiers on create "
                                 "and its engineering suite lifts them — "
                                 "{} -> {} offered", offered.size(),
                                 offered2.size());
            }

            // -- by orders, with two commanders --
            // The upgraded one builds something of the higher tier, and that is then ordered
            // from one without the upgrade, which must refuse. The first shows that the place
            // is good.
            auto count_of_bp = [&](const std::string& bp) {
                int n = 0;
                sim_state->entity_registry().for_each(
                    [&](osc::sim::Entity& e) {
                        if (!e.is_unit() || e.destroyed()) return;
                        if (static_cast<osc::sim::Unit&>(e).blueprint_id() == bp)
                            n++;
                    });
                return n;
            };
            auto try_build = [&](const char* who, const std::string& bp,
                                 int dx, int dz) {
                const int before_n = count_of_bp(bp);
                ask(gL, script::gate_build_beside, who, bp, dx, dz).logged("buildrestrict");
                for (int t = 0; t < 60; ++t) sim_state->tick();
                return count_of_bp(bp) > before_n;
            };

            std::string target;
            for (const auto& b : mustnot) {
                if (!offered2_set.count(b)) continue;   // not lifted anyway
                if (try_build("__osc_br_acu", b, 8, 8)) { target = b; break; }
            }
            if (got_suite != "1") {
                // the log has it already
            } else if (target.empty()) {
                spdlog::error("[FAIL] buildrestrict D (doer): the UPGRADED "
                              "commander could not actually build ANY of the "
                              "{} formerly-gated blueprints, so a refusal on "
                              "the fresh one would prove nothing. This half "
                              "measured nothing.", mustnot.size());
                failures++;
            } else {
                const osc::f32 bx = 350.0f, bz = 450.0f;
                const osc::u32 ctrl_id = ask(gL, script::gate_put_unit, "__osc_br_acu2", "uel0001", 1, bx, bz)
                                             .logged("buildrestrict").id();
                for (int t = 0; t < 10; ++t) sim_state->tick();
                const bool ctrl_built =
                    ctrl_id != 0 &&
                    try_build("__osc_br_acu2", target, 8, 8);
                spdlog::info("[buildrestrict] D (doer): '{}' — UPGRADED "
                             "commander built it, FRESH commander built it = "
                             "{}", target, ctrl_built ? "YES" : "no");
                if (ctrl_built) {
                    spdlog::error("[FAIL] buildrestrict D (doer): a commander "
                                  "with no engineering suite BUILT '{}', which "
                                  "UEL0001_script.lua:43 restricts. The panel "
                                  "and the order path read different inputs — "
                                  "the shape that cost this project the whole "
                                  "tech tree.", target);
                    failures++;
                } else {
                    spdlog::info("[PASS] buildrestrict D (doer): the same order "
                                 "for '{}' succeeds on an upgraded commander "
                                 "and is refused on a fresh one", target);
                }
            }
        }
    }

    // -- E --
    // FAF restricts (TECH3 + TECH2) * MOBILE on a support factory until there is a
    // headquarters. Vanilla has no such function, and that is checked.
    {
        // Asked before, because CreateUnit raises an error for an unknown one.
        const std::string bp_present = sim_str(
            std::string("return (__blueprints['") + kSupport +
            "'] and '1') or '0'");
        const osc::f32 sx = 340.0f, sz = 420.0f;
        const osc::u32 sup_id = bp_present != "1" ? 0 :
            ask(gL, script::gate_put_unit, "__osc_br_sup", kSupport, 1, sx, sz).logged("buildrestrict").id();
        const std::string method = sup_id ? sim_str(
            "return type(__osc_br_sup.UpdateBuildRestrictions)") : "nil";
        if (sup_id == 0 || method != "function") {
            // This game has no such factory, or no such function.
            spdlog::info("[buildrestrict] E: this corpus has no '{}' "
                         "(id={}) or no Unit:UpdateBuildRestrictions "
                         "(type={}) — the FAF support-factory rule does not "
                         "exist here.", kSupport, sup_id, method);
            spdlog::info("[SKIP] buildrestrict E: nothing to measure on this "
                         "corpus.");
        } else {
            auto* sup = static_cast<osc::sim::Unit*>(
                sim_state->entity_registry().find(sup_id));
            for (int t = 0; t < 10; ++t) sim_state->tick();
            lua_settop(uL, 0);
            osc::lua::push_unit_for_ui(uL, sup);
            lua_setglobal(uL, "__osc_br_sup_ui");
            const auto t2_mobile = [&] {
                return ask(uL, script::gate_offered_units, "__osc_br_sup_ui", "TECH2 MOBILE")
                    .logged("buildrestrict").text();
            };
            const std::string wide = t2_mobile();
            // B has built a headquarters. It is taken from the count by RemoveHQ, and the count
            // is checked.
            const std::string hq_zero = ask(gL, script::gate_remove_headquarters).logged("buildrestrict").text();
            const std::string hq_ok = hq_zero == "NOHQ" ? "NOHQ" : "ok";
            std::string no_hq, with_hq;
            if (hq_ok != "NOHQ") {
                sim_str("__osc_br_sup:UpdateBuildRestrictions() return 'ok'");
                no_hq = t2_mobile();
                // One headquarters, counted by the script's own way.
                sim_str(R"(
                    local b = __osc_br_sup:GetAIBrain()
                    b:AddHQ(__osc_br_sup.Blueprint.FactionCategory,
                            __osc_br_sup.Blueprint.LayerCategory, 'TECH2')
                    __osc_br_sup:UpdateBuildRestrictions()
                    return 'ok'
                )");
                with_hq = t2_mobile();
            }
            if (hq_ok != "NOHQ" && hq_zero != "0") {
                spdlog::error("[FAIL] buildrestrict E: the HQ ledger did not "
                              "zero (CountHQs total {}), so the 'no HQ' "
                              "measurement below is not a no-HQ measurement.",
                              hq_zero);
                failures++;
            }
            auto count_csv = [](const std::string& csv) {
                if (csv.empty()) return 0;
                int n = 1;
                for (char c : csv) if (c == ',') n++;
                return n;
            };
            spdlog::info("[buildrestrict] E: '{}' T2 MOBILE options — "
                         "unrestricted {}, after UpdateBuildRestrictions with "
                         "no HQ {}, with a TECH2 HQ {} (AddHQ={})",
                         kSupport, count_csv(wide), count_csv(no_hq),
                         count_csv(with_hq), hq_ok);
            spdlog::info("[buildrestrict] E: no-HQ [{}] with-HQ [{}]",
                         no_hq, with_hq);
            if (count_csv(wide) == 0) {
                spdlog::error("[FAIL] buildrestrict E: '{}' is offered no T2 "
                              "MOBILE unit even BEFORE the restriction, so "
                              "every count here is vacuous.", kSupport);
                failures++;
            } else if (hq_ok == "NOHQ") {
                spdlog::error("[FAIL] buildrestrict E: this corpus has "
                              "Unit:UpdateBuildRestrictions but no "
                              "AIBrain:AddHQ, so the lift half cannot be "
                              "driven — the rule is half-measured.");
                failures++;
            } else if (count_csv(no_hq) != 0) {
                spdlog::error("[FAIL] buildrestrict E: with NO matching HQ the "
                              "support factory still offers {} T2 MOBILE "
                              "unit(s) — [{}]. Unit.lua:428's "
                              "AddBuildRestriction((TECH3+TECH2)*MOBILE) did "
                              "not reach the panel.",
                              count_csv(no_hq), no_hq);
                failures++;
            } else if (count_csv(with_hq) == 0) {
                spdlog::error("[FAIL] buildrestrict E: a matching TECH2 HQ "
                              "exists and the support factory still offers NO "
                              "T2 MOBILE unit. RemoveBuildRestriction cannot "
                              "lift what AddBuildRestriction imposed, which "
                              "would block FAF support factories forever.");
                failures++;
            } else {
                spdlog::info("[PASS] buildrestrict E: FAF's support-factory "
                             "rule works end to end — {} T2 MOBILE options "
                             "without a matching HQ, {} with one",
                             count_csv(no_hq), count_csv(with_hq));
            }
        }
    }

    if (failures == 0) spdlog::info("[PASS] build restriction gates");
    else spdlog::info("[FAIL] build restriction gates ({} failure(s))",
                      failures);
    return failures == 0 ? 0 : 1;
}

} // namespace osc::diagnostics
