/// Building and factories: `--buildaim-test`, `--construction-test`, `--factory-requeue-test`,
/// `--work-replacement-test`.

#include "diagnostics/answer.hpp"
#include "diagnostics/gates.hpp"
#include "diagnostics/suite_tools.hpp"

#include "boot_context.hpp"
#include "core/types.hpp"
#include "lua/lua_state.hpp"
#include "map/pathfinder.hpp"
#include "map/pathfinding_grid.hpp"
#include "map/terrain.hpp"
#include "sim/bone_data.hpp"
#include "sim/sim_state.hpp"
#include "sim/unit.hpp"
#include "sim/unit_command.hpp"

extern "C" {
#include <lua.h>
}

#include <spdlog/fmt/fmt.h>
#include <spdlog/spdlog.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace osc::diagnostics {

/// A commander's upper body turns to what it builds, by itself (CBuilderArmManipulator, exe
/// 0x0063d060); the scripts only make the arm. The place is straight behind the unit and within
/// reach, so that
/// - the torso begins more than 90 degrees off,
/// - the legs do not turn: the heading must not change,
/// - after two ticks, at 360 degrees a second, it is partway;
/// - then it stays within 10 degrees for 90 % of the time it builds.
int run_buildaim_gate(const osc::BootContext& ctx) {
    auto& sim_lua_state = ctx.sim_lua_state;
    auto& sim_state = ctx.sim_state;
    if (!sim_lua_state || !sim_state || !sim_state->terrain()) {
        spdlog::error("[FAIL] buildaim: no sim/terrain");
        return 1;
    }
    lua_State* gL = sim_lua_state->raw();
    auto* terrain = sim_state->terrain();
    int failures = 0;

    // Level ground, or it would first walk off and turn.
    osc::f32 sx = 0, sz = 0;
    {
        bool found = false;
        for (osc::f32 z = 80; z < static_cast<osc::f32>(terrain->map_height()) - 80 && !found; z += 8)
            for (osc::f32 x = 80; x < static_cast<osc::f32>(terrain->map_width()) - 80 && !found; x += 8)
                if (terrain->get_terrain_height(x, z) > terrain->water_elevation() + 1.0f &&
                    sim_state->can_build_at("ueb1101", x, z, 0, 0) &&
                    sim_state->can_build_at("ueb1101", x, z - 8, 0, 0)) {
                    sx = x; sz = z; found = true;
                }
        if (!found) {
            spdlog::error("[FAIL] buildaim: no level dry site on this map");
            return 1;
        }
    }

    const Answer placed = ask(gL, script::gate_put_unit, "__osc_ba", "uel0001", 1, sx, sz, 1e6);
    const osc::u32 acu_id = placed.id();
    auto* ae = sim_state->entity_registry().find(acu_id);
    if (!ae || !ae->is_unit()) {
        spdlog::error("[FAIL] buildaim: could not stage uel0001 ({})",
                      placed ? "no acu" : "probe raised");
        return 1;
    }
    auto& acu = static_cast<osc::sim::Unit&>(*ae);
    if (!acu.bone_data() || acu.bone_data()->find_bone("Torso") < 0) {
        spdlog::error("[FAIL] buildaim: uel0001 has no 'Torso' bone — the "
                      "fixture cannot measure what it asserts on");
        return 1;
    }
    const osc::i32 torso_bone = acu.bone_data()->find_bone("Torso");
    // The script has to have made the arm.
    for (int t = 0; t < 3; ++t) sim_state->tick();
    auto r = sim_lua_state->do_string(
        "local bp = __osc_ba:GetBlueprint()\n"
        "local bb = bp.General and bp.General.BuildBones\n"
        "return tostring(bb and bb.YawBone) .. '#' .."
        "       tostring(__osc_ba.BuildArmManipulator ~= nil)");
    const std::string reply = (r && lua_isstring(gL, -1)) ? lua_tostring(gL, -1) : "";
    lua_settop(gL, 0);
    const bool bp_has_bones = reply.find("Torso") != std::string::npos;
    const bool arm_exists = reply.find("#true") != std::string::npos;
    spdlog::info("[buildaim] ARM: blueprint BuildBones.YawBone resolves={} — "
                 "BuildArmManipulator created by shipped SetupBuildBones={}",
                 bp_has_bones, arm_exists);
    if (!bp_has_bones || !arm_exists) {
        spdlog::error("[FAIL] buildaim: the builder arm does not exist "
                      "(blueprint bones={}, manipulator={}) — the break is "
                      "the manipulator's CREATION, not its targeting",
                      bp_has_bones, arm_exists);
        failures++;
    }

    // Behind it and within reach.
    const osc::f32 site_x = sx, site_z = sz - 8.0f;
    test::clear_ground(*sim_state, site_x, site_z, 8.0f);

    // In degrees, between where the torso points (+Z) and the level line to the place.
    auto torso_error = [&]() -> osc::f32 {
        const auto from = osc::sim::entity_bone_world_position(acu, torso_bone);
        const auto fwd = osc::sim::entity_bone_world_axis(acu, torso_bone, 2);
        const osc::f32 dx = site_x - from.x, dz = site_z - from.z;
        const osc::f32 fl = std::sqrt(dx * dx + dz * dz);
        const osc::f32 wl = std::sqrt(fwd.x * fwd.x + fwd.z * fwd.z);
        if (fl < 1e-4f || wl < 1e-4f) return -1.0f;
        const osc::f32 d = std::clamp(
            (dx * fwd.x + dz * fwd.z) / (fl * wl), -1.0f, 1.0f);
        return std::acos(d) * 180.0f / 3.14159265f;
    };

    const osc::f32 heading_start = acu.heading();
    ask(gL, script::gate_build_at, "__osc_ba", "ueb1101", site_x, site_z).logged("buildaim");

    // The script switches the right gun off while it builds, and on again afterwards.
    auto gun_enabled = [&]() -> int {
        for (osc::i32 i = 0; i < acu.weapon_count(); ++i) {
            if (auto* w = acu.get_weapon(i))
                if (w->label == "RightZephyr") return w->enabled ? 1 : 0;
        }
        return -1;
    };
    const int gun_before = gun_enabled();

    int engaged_ticks = 0, settled_ticks = 0, settled_on_target = 0;
    int gun_during = -1;
    osc::f32 err_start = -1.0f, err_mid = -1.0f;
    bool was_engaged = false, build_done = false;
    for (int t = 0; t < 900 && !build_done; ++t) {
        sim_state->tick();
        if (acu.is_building()) {
            was_engaged = true;
            ++engaged_ticks;
            if (engaged_ticks == 3) gun_during = gun_enabled();
            const osc::f32 err = torso_error();
            if (engaged_ticks == 1) err_start = err;
            if (engaged_ticks == 3) err_mid = err; // ~0.3 s into the traverse
            if (engaged_ticks > 15) {              // traverse is ~5 ticks
                ++settled_ticks;
                if (err >= 0 && err < 10.0f) ++settled_on_target;
            }
        } else if (was_engaged) {
            build_done = true; // focus disengaged after engaging: build finished
        }
    }
    const osc::f32 heading_end = acu.heading();
    osc::f32 body_turn =
        std::fmod(std::abs(heading_end - heading_start) * 180.0f / 3.14159265f,
                  360.0f);
    if (body_turn > 180.0f) body_turn = 360.0f - body_turn;

    spdlog::info("[buildaim] CENSUS: focus engaged {} ticks ({} after the "
                 "traverse window); torso error {:.1f} deg at engagement, "
                 "{:.1f} deg 3 ticks in; body turned {:.2f} deg over the build",
                 engaged_ticks, settled_ticks, err_start, err_mid, body_turn);

    if (engaged_ticks < 60) {
        spdlog::error("[FAIL] buildaim: the build focus was engaged only {} "
                      "ticks — a gate over an empty population proves nothing "
                      "(a ueb1101 build is ~125 ticks at BuildRate 10)",
                      engaged_ticks);
        failures++;
    }
    if (err_start < 90.0f) {
        spdlog::error("[FAIL] buildaim: the torso started {:.1f} deg off a "
                      "site placed directly BEHIND the ACU — the fixture is "
                      "measuring the spawn facing, not the traverse, and "
                      "would pass with the handoff deleted",
                      err_start);
        failures++;
    }
    if (body_turn > 5.0f) {
        spdlog::error("[FAIL] buildaim: the BODY turned {:.1f} deg during the "
                      "build — the gate can no longer attribute the torso's "
                      "bearing to the builder arm",
                      body_turn);
        failures++;
    }
    if (engaged_ticks >= 3 &&
        !(err_mid > 10.0f && err_mid < err_start - 30.0f)) {
        spdlog::error("[FAIL] buildaim: 3 ticks into the build the torso "
                      "error was {:.1f} deg (started {:.1f}) — a snap-to-goal "
                      "reads 0, a dead handoff reads ~180, and 360 deg/s says "
                      "it should be PARTWAY. Neither extreme is retail's "
                      "traverse",
                      err_mid, err_start);
        failures++;
    }
    if (settled_ticks == 0) {
        spdlog::error("[FAIL] buildaim: no settled ticks measured");
        failures++;
    } else {
        const double frac =
            static_cast<double>(settled_on_target) / settled_ticks;
        spdlog::info("[buildaim] SETTLED: torso within 10 deg of the build "
                     "target on {} of {} post-traverse ticks ({:.3f})",
                     settled_on_target, settled_ticks, frac);
        if (frac < 0.9) {
            spdlog::error("[FAIL] buildaim: torso on target only {:.3f} of "
                          "settled ticks ({} of {}) — the arm is not tracking "
                          "the focus",
                          frac, settled_on_target, settled_ticks);
            failures++;
        }
    }

    // Off while it builds, and on again after it.
    for (int t = 0; t < 5; ++t) sim_state->tick(); // let OnStopBuild settle
    const int gun_after = gun_enabled();
    spdlog::info("[buildaim] ARM LIFECYCLE: right gun enabled before/during/"
                 "after build = {}/{}/{} (want 1/0/1 — the shipped "
                 "CommandUnit disables it in OnPrepareArmToBuild and restores "
                 "it in ResetRightArm)",
                 gun_before, gun_during, gun_after);
    if (gun_before != 1 || gun_during != 0 || gun_after != 1) {
        spdlog::error("[FAIL] buildaim: the arm's lifecycle is off: gun "
                      "enabled before/during/after = {}/{}/{}, want 1/0/1. "
                      "A 0 before means the fixture's ACU is broken; a 1 "
                      "during means OnPrepareArmToBuild never ran; a 0 after "
                      "means ResetRightArm never ran and the commander stays "
                      "disarmed",
                      gun_before, gun_during, gun_after);
        failures++;
    }

    // Nothing stays behind.
    sim_lua_state->do_string(
        "if __osc_ba and not __osc_ba:BeenDestroyed() then "
        "__osc_ba:Destroy() end __osc_ba = nil return true");
    lua_settop(gL, 0);

    if (failures == 0) {
        spdlog::info("[buildaim] RESULT: the ACU torso traversed {:.0f} deg "
                     "onto a build site placed behind it and held within 10 "
                     "deg for {} of {} settled build ticks",
                     err_start, settled_on_target, settled_ticks);
        spdlog::info("[PASS] buildaim: the build-focus -> BuilderArm "
                     "handoff is live");
    }
    return failures;
}

/// A building does nothing before it is finished. The scripts switch production on in OnCreate
/// already and do not check, so the engine has to. Intel is switched on by a script when the
/// unit is finished. The same unit is measured before and after.
int run_construction_gate(const osc::BootContext& ctx) {
    auto& sim_lua_state = ctx.sim_lua_state;
    auto& sim_state = ctx.sim_state;
    if (!sim_lua_state || !sim_state || !sim_state->terrain()) {
        spdlog::error("[FAIL] construction: no sim/terrain");
        return 1;
    }
    lua_State* gL = sim_lua_state->raw();
    const auto* terrain = sim_state->terrain();
    int failures = 0;

    std::vector<std::pair<osc::f32, osc::f32>> claimed;
    auto dry_spot = [&](osc::f32 span, osc::f32& ox, osc::f32& oz) {
        for (osc::f32 z = 60; z < static_cast<osc::f32>(terrain->map_height()) - 60; z += 10)
            for (osc::f32 x = 60; x < static_cast<osc::f32>(terrain->map_width()) - 60; x += 10) {
                bool ok = true;
                for (osc::f32 d = -span; d <= span && ok; d += span)
                    if (terrain->get_terrain_height(x + d, z + d) <=
                        terrain->water_elevation() + 0.5f) ok = false;
                for (const auto& s : claimed) {
                    if (!ok) break;
                    const osc::f32 dx = s.first - x, dz = s.second - z;
                    if (std::sqrt(dx * dx + dz * dz) < 80.0f) ok = false;
                }
                if (ok) { ox = x; oz = z; claimed.emplace_back(x, z); return true; }
            }
        return false;
    };
    auto num = [&](const char* chunk) {
        auto rr = sim_lua_state->do_string(chunk);
        osc::f32 v = rr ? static_cast<osc::f32>(lua_tonumber(gL, -1)) : -1.0f;
        lua_pop(gL, 1);
        return v;
    };
    auto unit_of = [&](const char* global) -> osc::sim::Unit* {
        char chunk[256];
        std::snprintf(chunk, sizeof chunk,
                      "return %s and %s:GetEntityId() or 0\n", global, global);
        const auto id = static_cast<osc::u32>(num(chunk));
        if (id == 0) return nullptr;
        auto* e = sim_state->entity_registry().find(id);
        if (!e || !e->is_unit()) return nullptr;
        return static_cast<osc::sim::Unit*>(e);
    };

    // -- A. Production --
    // Armies count from 1 in Lua and from 0 here, so the brain is taken from the unit itself.
    {
        osc::f32 x = 0, z = 0;
        if (!dry_spot(12.0f, x, z)) {
            spdlog::error("[FAIL] construction: no dry site for the generator");
            failures++;
        } else {
            const bool ok = ask(gL, script::gate_put_unit, "__osc_c58_pg", "ueb1101", 1, x, z).id() != 0;
            auto* pg = ok ? unit_of("__osc_c58_pg") : nullptr;
            auto* brain = pg ? sim_state->get_army(pg->army()) : nullptr;
            if (!pg || !brain) {
                spdlog::error("[FAIL] construction: could not create ueb1101 "
                              "or resolve its brain");
                failures++;
            } else {
                const osc::f64 rate = num(
                    "return __osc_c58_pg:GetBlueprint()"
                    ".Economy.ProductionPerSecondEnergy or 0\n");

                // Unfinished again. The script has switched production on, and that stays.
                for (int i = 0; i < 3; i++) sim_state->tick();
                pg->set_is_being_built(true);
                pg->set_fraction_complete(0.5f);
                for (int i = 0; i < 10; i++) sim_state->tick();
                const osc::f64 inc_income = brain->economy().energy.income;
                const bool flag_while_building = pg->economy().production_active;

                pg->set_is_being_built(false);
                pg->set_fraction_complete(1.0f);
                for (int i = 0; i < 10; i++) sim_state->tick();
                const osc::f64 done_income = brain->economy().energy.income;

                // When it is finished the income has to rise by exactly what the blueprint
                // says. It would not if it had produced before, or if it never did.
                const osc::f64 delta = done_income - inc_income;
                spdlog::info("[construction] army {} energy income: "
                             "half-built={:.2f} finished={:.2f} (delta {:+.2f}, "
                             "blueprint rate {:.2f}); generator prod_e={:.2f}, "
                             "Lua's production_active stayed {}",
                             pg->army(), inc_income, done_income, delta, rate,
                             pg->economy().production_energy,
                             flag_while_building ? "true" : "false");

                if (rate <= 0.0) {
                    spdlog::error("[FAIL] construction: ueb1101 has no "
                                  "ProductionPerSecondEnergy to test with");
                    failures++;
                } else if (std::fabs(delta - rate) > 0.01) {
                    spdlog::error("[FAIL] construction: completing the generator "
                                  "changed army energy income by {:+.2f}, not "
                                  "the {:.2f} its blueprint produces. Half-built "
                                  "income was {:.2f} and finished {:.2f}: it was "
                                  "already producing while under construction. "
                                  "Unit.lua:296 sets SetProductionActive(true) "
                                  "in OnCreate, so the engine -- not the script "
                                  "-- must withhold output until "
                                  "fraction_complete reaches 1.",
                                  delta, rate, inc_income, done_income);
                    failures++;
                } else {
                    spdlog::info("[PASS] construction: a half-built generator "
                                 "produced nothing; completing it added exactly "
                                 "its blueprint {:.2f} energy/s", rate);
                }
            }
        }
    }

    // -- B. Weapons --
    {
        osc::f32 x = 0, z = 0;
        if (!dry_spot(16.0f, x, z)) {
            spdlog::error("[FAIL] construction: no dry site for the PD");
            failures++;
        } else {
            const bool ok = ask(gL, script::gate_put_two, "__osc_c58_pd", "ueb2101", "__osc_c58_tgt", "ueb1301",
                                2, x, z, 12).yes();
            auto* pd = ok ? unit_of("__osc_c58_pd") : nullptr;
            if (!pd) {
                spdlog::error("[FAIL] construction: could not create ueb2101 + target");
                failures++;
            } else {
                // At once, or it would get a shot away.
                pd->set_is_being_built(true);
                pd->set_fraction_complete(0.5f);
                for (int i = 0; i < 5; i++) sim_state->tick();

                const osc::f32 hp0 = num("return __osc_c58_tgt:GetHealth()\n");
                for (int i = 0; i < 200; i++) sim_state->tick();
                const osc::f32 hp_building =
                    num("if __osc_c58_tgt:BeenDestroyed() then return 0 end\n"
                        "return __osc_c58_tgt:GetHealth()\n");

                // Whether it may fire can be set while it is being built.
                pd->set_fire_state(1);
                const bool hold_took = pd->fire_state() == 1;
                pd->set_fire_state(0);
                const bool release_took = pd->fire_state() == 0;

                pd->set_is_being_built(false);
                pd->set_fraction_complete(1.0f);
                for (int i = 0; i < 200; i++) sim_state->tick();
                const osc::f32 hp_done =
                    num("if __osc_c58_tgt:BeenDestroyed() then return 0 end\n"
                        "return __osc_c58_tgt:GetHealth()\n");

                spdlog::info("[construction] target HP {:.0f} -> {:.0f} "
                             "(PD half-built) -> {:.0f} (PD finished); "
                             "fireState settable while building: hold={} "
                             "release={}",
                             hp0, hp_building, hp_done, hold_took, release_took);

                if (hp_building < hp0) {
                    spdlog::error("[FAIL] construction: a HALF-BUILT point "
                                  "defense dealt {:.0f} damage. Nothing in the "
                                  "shipped Lua gates firing on completion, so "
                                  "Weapon::update must.",
                                  hp0 - hp_building);
                    failures++;
                } else if (hp_done >= hp_building) {
                    spdlog::error("[FAIL] construction: the FINISHED point "
                                  "defense did no damage either ({:.0f} HP), so "
                                  "the incomplete result proves nothing.",
                                  hp_done);
                    failures++;
                } else if (!hold_took || !release_took) {
                    spdlog::error("[FAIL] construction: fire state was not "
                                  "settable on a unit under construction "
                                  "(hold={} release={})", hold_took,
                                  release_took);
                    failures++;
                } else {
                    spdlog::info("[PASS] construction: a half-built point "
                                 "defense held fire, the finished one dealt "
                                 "{:.0f} damage, and fire state stayed "
                                 "settable throughout construction",
                                 hp_building - hp_done);
                }
            }
        }
    }

    if (failures == 0) spdlog::info("[PASS] construction gates");
    else spdlog::info("[FAIL] construction gates ({} failure(s))", failures);
    return failures == 0 ? 0 : 1;
}

// Rally points of factories, a part of --factory-requeue-test (OSC_FACTORY_RALLY). A real
// factory, its script, two products and a rally point. The engine gives the move to the rally
// point and the script the one off the pad, and only a real game shows which comes first. For
// land and for air:
// R1 both are finished;
// R2 the last order of each is the move to the rally point, at the tick it is handed over;
// R3 on land exactly one move off the pad comes before it, in the air none;
// R4 each ends up nearer to the rally point than to the factory;
// R5 the factory does not build while it holds itself busy. On land it must have been busy at
// some time; in the air vanilla's may never be.
static int factory_rally_arm(const osc::BootContext& ctx) {
    auto& lua = *ctx.sim_lua_state;
    auto& sim = *ctx.sim_state;
    lua_State* L = lua.raw();
    const auto* grid = sim.pathfinding_grid();
    int pass = 0, failures = 0;
    auto report = [&](bool ok, const std::string& text) {
        if (ok) { ++pass; spdlog::info("[PASS] factory-rally {}", text); }
        else { ++failures; spdlog::error("[FAIL] factory-rally {}", text); }
    };

    // Around the factory and the rally point.
    const int reach = 48;
    float cx = 0, cz = 0;
    for (int gz = reach; grid && !cx && gz + reach < static_cast<int>(grid->grid_height()); gz += 8)
        for (int gx = reach; !cx && gx + reach < static_cast<int>(grid->grid_width()); gx += 8) {
            bool open = true;
            for (int z = gz - reach; open && z <= gz + reach; ++z)
                for (int x = gx - reach; open && x <= gx + reach; ++x)
                    open = tank_ground(*grid, x, z);
            if (open) {
                cx = static_cast<float>(gx) + .5f;
                cz = static_cast<float>(gz) + .5f;
            }
        }
    if (!cx) {
        spdlog::error("[FAIL] factory-rally: no open ground for the fixture");
        return 1;
    }
    const float rx = cx + 34, rz = cz + 6;

    struct Domain { const char* name; const char* factory; const char* product; bool rolls_off; };
    for (const Domain& d : {Domain{"land", "ueb0101", "uel0201", true},
                            Domain{"air", "ueb0102", "uea0101", false}}) {
        const Answer made = ask(L, script::gate_put_factory, d.factory, d.product, cx, cz, rx, rz);
        const osc::u32 factory_id = made.id();
        if (!factory_id) {
            spdlog::error("[FAIL] factory-rally {}: the fixture raised: {}", d.name,
                          made ? std::string("no factory") : made.error);
            return 1;
        }

        struct Product { osc::u32 id; bool last_is_rally; size_t before; };
        std::vector<Product> products;
        int busy_ticks = 0, busy_and_building = 0, settled_for = 0;
        for (int t = 0; t < 4000 && settled_for < 20; ++t) {
            sim.tick();
            const auto* fe = sim.entity_registry().find(factory_id);
            if (!fe || fe->destroyed()) break;
            const auto& factory = static_cast<const osc::sim::Unit&>(*fe);
            if (factory.busy()) {
                ++busy_ticks;
                if (factory.build_target_id()) ++busy_and_building;
            }
            bool settled = products.size() == 2;
            for (const osc::u32 id : sim.entity_registry().ordered_ids()) {
                const auto* e = sim.entity_registry().find(id);
                if (!e || !e->is_unit() || e->destroyed()) continue;
                const auto& u = static_cast<const osc::sim::Unit&>(*e);
                if (u.army() != 0 || u.blueprint_id() != d.product ||
                    u.is_being_built()) continue;
                const auto& q = u.command_queue();
                if (!q.empty()) settled = false;
                if (std::any_of(products.begin(), products.end(),
                                [&](const Product& p) { return p.id == id; }))
                    continue;
                const bool rally = !q.empty() &&
                    q.back().type == osc::sim::CommandType::Move &&
                    std::abs(q.back().target_pos.x - rx) < 0.01f &&
                    std::abs(q.back().target_pos.z - rz) < 0.01f;
                std::string queue;
                for (const auto& c : q)
                    queue += fmt::format(" ({:.1f},{:.1f})", c.target_pos.x,
                                         c.target_pos.z);
                spdlog::info("[factory-rally] {} product #{} handed over at tick "
                             "{} with{} | factory ({:.1f},{:.1f}), rally "
                             "({:.1f},{:.1f})", d.name, id, t,
                             queue.empty() ? " an empty queue" : queue, cx, cz,
                             rx, rz);
                products.push_back({id, rally, q.size() - (rally ? 1 : 0)});
                settled = false;
            }
            settled_for = settled ? settled_for + 1 : 0;
        }

        int last = 0, order = 0, gathered = 0;
        std::string ends;
        for (const auto& p : products) {
            last += p.last_is_rally;
            order += p.last_is_rally && p.before == (d.rolls_off ? 1u : 0u);
            const auto* e = sim.entity_registry().find(p.id);
            if (!e) continue;
            const float to_rally = std::hypot(e->position().x - rx, e->position().z - rz);
            const float to_pad = std::hypot(e->position().x - cx, e->position().z - cz);
            gathered += to_rally < to_pad;
            ends += fmt::format(" {:.1f}/{:.1f}", to_rally, to_pad);
        }
        const int n = static_cast<int>(products.size());
        report(n == 2, fmt::format("{} R1: {} of 2 products completed", d.name, n));
        report(n && last == n, fmt::format("{} R2: the last queued command is the "
                                           "rally on {} of {}", d.name, last, n));
        report(n && order == n, fmt::format("{} R3: {} of {} have {} before the rally",
                                            d.name, order, n,
                                            d.rolls_off ? "one roll-off" : "nothing"));
        report(n && gathered == n,
               fmt::format("{} R4: {} of {} end nearer the rally than the factory "
                           "(distance to rally/factory:{})", d.name, gathered, n, ends));
        report((busy_ticks > 0 || !d.rolls_off) && busy_and_building == 0,
               fmt::format("{} R5: {} of {} Busy ticks had a build running", d.name,
                           busy_and_building, busy_ticks));

        // Only those: without its commander the army would be beaten.
        lua.do_string(fmt::format(
            "for _, u in GetUnitsInRect({}, {}, {}, {}) or {{}} do\n"
            "    local id = u:GetUnitId()\n"
            "    if id == '{}' or id == '{}' then u:Destroy() end\n"
            "end\nreturn true", cx - 60, cz - 60, cx + 60, cz + 60, d.factory,
            d.product).c_str());
        lua_settop(L, 0);
        for (int t = 0; t < 5; ++t) sim.tick();
    }
    spdlog::info("Factory rally test: {}/{} passed", pass, pass + failures);
    return failures > 0 ? 1 : 0;
}

/// An order that a script gives while a build is being given up goes with the rest of the list
/// that is being cleared (exe 0x006f4d74, then 0x006f4d94). A hook of our own gives one, and that
/// it did is checked first. The list is as good as new afterwards.
int run_factory_requeue_gate(const osc::BootContext& ctx) {
    auto& sim_lua_state = ctx.sim_lua_state;
    auto& sim_state = ctx.sim_state;
    if (!sim_lua_state || !sim_state || !sim_state->terrain()) {
        spdlog::error("[FAIL] factory-requeue: no sim/terrain");
        return 1;
    }
    if (std::getenv("OSC_FACTORY_RALLY")) return factory_rally_arm(ctx);
    lua_State* gL = sim_lua_state->raw();
    auto str = [&](const char* q) {
        auto r = sim_lua_state->do_string(q);
        if (!r) spdlog::error("[factory-requeue] probe raised: {}",
                              r.error().message);
        std::string v = (r && lua_isstring(gL, -1)) ? lua_tostring(gL, -1) : "";
        lua_settop(gL, 0);
        return v;
    };

    const char* kFactory = "ueb0101";
    const char* kProduct = "uel0105";
    const osc::f32 fx = 300.0f, fz = 420.0f;
    if (!ask(gL, script::gate_put_unit, "__osc_fq", kFactory, 1, fx, fz, 1e6)) {
        spdlog::error("[FAIL] factory-requeue: could not create {}", kFactory);
        return 1;
    }
    for (int t = 0; t < 10; ++t) sim_state->tick();

    osc::u32 fac_id = 0;
    sim_state->entity_registry().for_each([&](osc::sim::Entity& e) {
        if (fac_id || !e.is_unit() || e.destroyed()) return;
        auto& u = static_cast<osc::sim::Unit&>(e);
        if (u.blueprint_id() == kFactory && u.army() == 0)
            fac_id = e.entity_id();
    });
    if (!fac_id) {
        spdlog::error("[FAIL] factory-requeue: the factory is not in the "
                      "registry — nothing was measured");
        return 1;
    }

    // Before the order, and it calls the script's own function too.
    const std::string hook =
        std::string("__osc_fq_requeued = 0\n"
        "local f, prev = __osc_fq, __osc_fq.OnFailedToBuild\n"
        "f.OnFailedToBuild = function(self)\n"
        "    if prev then prev(self) end\n"
        "    __osc_fq_requeued = __osc_fq_requeued + 1\n"
        "    IssueBuildFactory({self}, '") + kProduct + "', 1)\n"
        "end\n"
        "return true";
    if (!sim_lua_state->do_string(hook.c_str())) {
        spdlog::error("[FAIL] factory-requeue: could not install the re-queue "
                      "hook");
        return 1;
    }
    lua_settop(gL, 0);

    const std::string order =
        std::string("IssueBuildFactory({__osc_fq}, '") + kProduct +
        "', 1) return true";
    if (!sim_lua_state->do_string(order.c_str())) {
        spdlog::error("[FAIL] factory-requeue: IssueBuildFactory raised");
        return 1;
    }
    lua_settop(gL, 0);

    // Until it has begun to build.
    bool engaged = false;
    for (int t = 0; t < 400 && !engaged; ++t) {
        sim_state->tick();
        auto* e = sim_state->entity_registry().find(fac_id);
        if (e && e->is_unit() && !e->destroyed())
            engaged = static_cast<osc::sim::Unit*>(e)->build_target_id() != 0;
    }
    if (!engaged) {
        spdlog::error("[FAIL] factory-requeue: the factory never started "
                      "building '{}' in 400 ticks — the gate never reached the "
                      "state it is about", kProduct);
        return 1;
    }

    if (!sim_lua_state->do_string("IssueClearCommands({__osc_fq}) return true")) {
        spdlog::error("[FAIL] factory-requeue: IssueClearCommands raised");
        return 1;
    }
    lua_settop(gL, 0);

    const std::string requeued = str("return tostring(__osc_fq_requeued)");
    int pending = 0;
    auto* fe = sim_state->entity_registry().find(fac_id);
    if (fe && fe->is_unit() && !fe->destroyed()) {
        for (const auto& c : static_cast<osc::sim::Unit*>(fe)->command_queue())
            if (c.type == osc::sim::CommandType::BuildFactory) ++pending;
    }
    spdlog::info("[factory-requeue] requeued={} pendingBuildFactory={} "
                 "(factory #{} '{}')", requeued, pending, fac_id, kFactory);

    if (requeued == "0" || requeued.empty()) {
        spdlog::error("[FAIL] factory-requeue: the teardown callback re-queued "
                      "{} times — the Stop never dispatched OnFailedToBuild, so "
                      "an empty queue afterwards would prove nothing. This gate "
                      "measured nothing.", requeued.empty() ? "?" : requeued);
        return 1;
    }
    if (pending != 0) {
        spdlog::error("[FAIL] factory-requeue: {} of {} build(s) that the callback ordered are "
                      "left after the clearing", pending, requeued);
        return 1;
    }
    // And it takes the next order.
    if (!sim_lua_state->do_string(order.c_str())) return 1;
    lua_settop(gL, 0);
    bool again = false;
    for (int t = 0; t < 400 && !again; ++t) {
        sim_state->tick();
        const auto* e = sim_state->entity_registry().find(fac_id);
        again = e && static_cast<const osc::sim::Unit*>(e)->build_target_id() != 0;
    }
    if (!again) {
        spdlog::error("[FAIL] factory-requeue: the factory does not begin the next order");
        return 1;
    }
    spdlog::info("[PASS] factory-requeue: {} build(s) ordered from inside went with the rest, "
                 "and factory #{} builds the next one", requeued, fac_id);
    return 0;
}

/// Work ends with the order that it belongs to. Each time a new engineer at a new place:
///   control        the building is finished, with one OnStopBuild;
///   capture        a player's order replaces it: torn down, with its callback;
///   reclaim        the same;
///   platoon-move   platoon:Stop and then MoveToLocation. The move alone would go behind the building.
/// First: the work had begun.
int run_work_replacement_gate(const osc::BootContext& ctx) {
    auto& sim_lua_state = ctx.sim_lua_state;
    auto& sim_state = ctx.sim_state;
    if (!sim_lua_state || !sim_state || !sim_state->terrain()) {
        spdlog::error("[FAIL] work-replacement: no sim/terrain");
        return 1;
    }
    lua_State* gL = sim_lua_state->raw();
    auto* terrain = sim_state->terrain();
    auto& registry = sim_state->entity_registry();
    int pass = 0, fail = 0;
    auto report = [&](bool ok, const std::string& msg) {
        if (ok) { pass++; spdlog::info("[PASS] {}", msg); }
        else    { fail++; spdlog::error("[FAIL] {}", msg); }
    };

    // The UEF engineer, which has a build rate in both games.
    const char* kEngineer = "uel0105";   // UEF T1 land engineer (both corpora)
    const char* kStructure = "ueb1101";  // UEF T1 power generator
    const char* kEnemy = "uel0101";      // capturable/reclaimable enemy unit

    std::vector<std::pair<osc::f32, osc::f32>> claimed_sites;
    auto dry_spot = [&](osc::f32 span, osc::f32& ox, osc::f32& oz) {
        constexpr osc::f32 kSiteSeparation = 80.0f;
        for (osc::f32 z = 60; z < static_cast<osc::f32>(terrain->map_height()) - 60; z += 10)
            for (osc::f32 x = 60; x < static_cast<osc::f32>(terrain->map_width()) - 60; x += 10) {
                bool ok = true;
                for (osc::f32 d = -span; d <= span && ok; d += span)
                    if (terrain->get_terrain_height(x + d, z + d) <=
                        terrain->water_elevation() + 0.5f) ok = false;
                for (const auto& s : claimed_sites) {
                    if (!ok) break;
                    const osc::f32 sdx = s.first - x, sdz = s.second - z;
                    if (std::sqrt(sdx * sdx + sdz * sdz) < kSiteSeparation)
                        ok = false;
                }
                if (ok) { ox = x; oz = z; claimed_sites.emplace_back(x, z); return true; }
            }
        return false;
    };

    auto num = [&](const char* chunk) {
        auto rr = sim_lua_state->do_string(chunk);
        osc::f32 v = rr ? static_cast<osc::f32>(lua_tonumber(gL, -1)) : -1.0f;
        lua_settop(gL, 0);
        return v;
    };

    // It has to be able to build.
    {
        auto r = sim_lua_state->do_string(
            (std::string("local bp = __blueprints['") + kEngineer + "']\n"
             "rawset(_G, '__osc_wr_rate', (bp and bp.Economy and\n"
             "        bp.Economy.BuildRate) or -1)\n"
             "return true").c_str());
        lua_settop(gL, 0);
        const osc::f32 rate = r ? num("return __osc_wr_rate") : -1.0f;
        spdlog::info("[work-replacement] fixture: builder {} has "
                     "Economy.BuildRate={:.1f}, structure {}",
                     kEngineer, rate, kStructure);
        if (!(rate > 0.0f)) {
            spdlog::error("[FAIL] work-replacement fixture: builder {} has "
                          "BuildRate={:.1f} on this corpus — no arm below could "
                          "measure anything, so the gate refuses rather than "
                          "reporting four empty denominators", kEngineer, rate);
            spdlog::info("Work-replacement test: 0/4 passed");
            return 1;
        }
    }

    // -- One case --
    // `replacement` is a script that runs once the build has begun, `player_order` a player's
    // click on the enemy without Shift.
    auto run_arm = [&](const char* name, const std::string& replacement,
                       bool expect_teardown,
                       std::optional<osc::sim::CommandType> player_order = {}) {
        osc::f32 ex, ez, sx, sz, tx, tz;
        if (!dry_spot(14.0f, ex, ez)) {
            spdlog::error("[FAIL] {}: no dry site for the engineer", name);
            fail++;
            return;
        }
        sx = ex + 8.0f; sz = ez;
        tx = ex + 60.0f; tz = ez;

        if (!ask(gL, script::gate_put_builder, kEngineer, kEnemy, ex, ez, tx, tz)) {
            spdlog::error("[FAIL] {}: setup failed", name);
            fail++;
            return;
        }
        for (int t = 0; t < 10; ++t) sim_state->tick();

        // By its id, because the earlier ones are still there.
        osc::u32 eng_id =
            static_cast<osc::u32>(num("return __osc_eng:GetEntityId()"));
        if (!eng_id) {
            spdlog::error("[FAIL] {}: the engineer is not in the registry — "
                          "nothing was measured", name);
            fail++;
            return;
        }

        const std::string order =
            std::string("IssueBuildMobile({__osc_eng}, {") +
            std::to_string(sx) + ", 0, " + std::to_string(sz) + "}, '" +
            kStructure + "') return true";
        if (!sim_lua_state->do_string(order.c_str())) {
            spdlog::error("[FAIL] {}: IssueBuildMobile raised", name);
            fail++;
            return;
        }
        lua_settop(gL, 0);

        bool engaged = false;
        for (int t = 0; t < 600 && !engaged; ++t) {
            sim_state->tick();
            auto* e = registry.find(eng_id);
            if (e && e->is_unit() && !e->destroyed())
                engaged = static_cast<osc::sim::Unit*>(e)->build_target_id() != 0;
        }
        if (!engaged) {
            spdlog::error("[FAIL] {}: the engineer never engaged the build in "
                          "600 ticks — the arm measured nothing", name);
            fail++;
            return;
        }

        if (player_order) {
            osc::sim::UnitCommand order;
            order.type = *player_order;
            order.target_id = static_cast<osc::u32>(
                num("return __osc_enemy:GetEntityId()"));
            if (const auto* enemy = registry.find(order.target_id))
                order.target_pos = enemy->position();
            sim_state->route_command({eng_id}, order, /*clear_existing=*/true);
            for (int t = 0; t < 12; ++t) sim_state->tick();
        } else if (!replacement.empty()) {
            if (!sim_lua_state->do_string(replacement.c_str())) {
                spdlog::error("[FAIL] {}: replacement Lua raised", name);
                fail++;
                return;
            }
            lua_settop(gL, 0);
            for (int t = 0; t < 12; ++t) sim_state->tick();
        } else {
            for (int t = 0; t < 1800; ++t) sim_state->tick();
        }

        auto* eng = registry.find(eng_id);
        const bool alive = eng && eng->is_unit() && !eng->destroyed();
        const osc::u32 bt = alive
            ? static_cast<osc::sim::Unit*>(eng)->build_target_id() : 0;
        const int stop_cnt = static_cast<int>(num("return __osc_wr_stop"));
        const int failed_cnt =
            static_cast<int>(num("return __osc_wr_failed"));
        const osc::u32 cap_id = alive
            ? static_cast<osc::sim::Unit*>(eng)->capture_target_id() : 0;
        const osc::u32 rec_id = alive
            ? static_cast<osc::sim::Unit*>(eng)->reclaim_target_id() : 0;
        osc::f32 struct_frac = -1.0f;
        if (bt) {
            auto* st = registry.find(bt);
            if (st && st->is_unit())
                struct_frac = static_cast<osc::sim::Unit*>(st)
                                  ->fraction_complete();
        }

        spdlog::info("[work-replacement][{}] buildTarget={} stop={} "
                     "failed={} capture={} reclaim={} structFrac={:.2f}",
                     name, bt, stop_cnt, failed_cnt, cap_id, rec_id,
                     struct_frac);

        if (expect_teardown) {
            const bool torn = bt == 0 && (stop_cnt + failed_cnt) >= 1;
            report(torn,
                   std::string("work-replacement ") + name + ": replacing the "
                   "engaged build torn it down (build_target_id_=0 and a "
                   "teardown callback fired)");
        } else if (replacement.empty() && !player_order) {
            report(stop_cnt == 1 && bt == 0,
                   std::string("work-replacement control: build completed "
                               "(1 OnStopBuild)"));
        } else {
            // Torn down, with the callbacks.
            const bool torn = bt == 0 && (stop_cnt + failed_cnt) >= 1;
            report(torn,
                   std::string("work-replacement platoon-move: the platoon "
                               "move tore the build down with callbacks"));
        }
    };

    run_arm("control", "", false);
    run_arm("capture", "", true, osc::sim::CommandType::Capture);
    run_arm("reclaim", "", true, osc::sim::CommandType::Reclaim);
    // MoveToLocation only takes the squads 1 to 5, so it is checked that there is a move.
    run_arm("platoon-move",
            "local brain = __osc_eng:GetAIBrain()\n"
            "local plat = brain:MakePlatoon('', '')\n"
            "brain:AssignUnitsToPlatoon(plat, {__osc_eng}, 'Support', "
            "'None')\n"
            "plat:Stop()\n"
            "local commands = plat:MoveToLocation({0, 0, 0})\n"
            "assert(type(commands) == 'table' and table.getn(commands) == 1, "
            "'work-replacement fixture did not issue exactly one move')\n"
            "return true", false);

    spdlog::info("Work-replacement test: {}/{} passed", pass, pass + fail);
    return fail ? 1 : 0;
}

} // namespace osc::diagnostics
