/// Where a gun points: `--aim-test`, `--lead-test`.

#include "diagnostics/answer.hpp"
#include "diagnostics/gates.hpp"

#include "boot_context.hpp"
#include "core/game_profile.hpp"
#include "core/types.hpp"
#include "diagnostics/integration_tests.hpp"
#include "lua/lua_state.hpp"
#include "map/terrain.hpp"
#include "sim/bone_data.hpp"
#include "sim/entity.hpp"
#include "sim/projectile.hpp"
#include "sim/sim_state.hpp"
#include "sim/unit.hpp"
#include "sim/weapon.hpp"

extern "C" {
#include <lua.h>
}

#include <spdlog/spdlog.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

namespace osc::diagnostics {

/// Turrets turn to their target before they fire.
/// A. every Turreted weapon has its aim manipulator and no other has one;
/// B. a commander's muzzle bone ends up on a target 90 degrees off, and is only partway there
/// after a third of a second;
/// C. it does not fire while it swings: AimNotOnTarget;
/// D. a tank hits a target on rising ground, by the health taken for each shot;
/// E. every one of them gets its shots away;
/// G. a gun does not shoot at what is behind a ridge;
/// H. a moving target is led.
int run_aim_gate(const osc::BootContext& ctx) {
    auto& sim_lua_state = ctx.sim_lua_state;
    auto& sim_state = ctx.sim_state;
    if (!sim_lua_state || !sim_state || !sim_state->terrain()) {
        spdlog::error("[FAIL] aim: no sim/terrain");
        return 1;
    }
    osc::test::watch_everything(*sim_state, 0); // some of these outrange sight
    lua_State* gL = sim_lua_state->raw();
    auto* terrain = sim_state->terrain();
    int failures = 0;

    auto str = [&](const char* q) {
        auto r = sim_lua_state->do_string(q);
        if (!r) spdlog::error("[aim] probe raised: {}", r.error().message);
        std::string v = (r && lua_isstring(gL, -1)) ? lua_tostring(gL, -1) : "";
        lua_settop(gL, 0);
        return v;
    };

    const Answer turrets = ask(gL, script::gate_turret_census).logged("aim");
    const int bp_total = turrets.whole(0);
    const int bp_turr = turrets.whole(1);
    const int bp_bones = turrets.whole(2);
    const int bp_tol = turrets.whole(3);
    const int bp_dual = turrets.whole(4);
    const std::vector<std::string> turret_units = pieces(turrets.text(5), ';');
    spdlog::info("[aim] CENSUS: {} weapon entries in this corpus; {} declare "
                 "Turreted = true ({} with a full yaw+pitch+muzzle bone set, {} "
                 "stating FiringTolerance, {} TurretDualManipulators); they "
                 "live on {} unit blueprints",
                 bp_total, bp_turr, bp_bones, bp_tol, bp_dual,
                 turret_units.size());
    if (bp_total == 0 || bp_turr == 0 || turret_units.empty()) {
        spdlog::error("[FAIL] aim: the census found {} turreted weapon entries "
                      "in {} — every assertion below would be vacuous",
                      bp_turr, bp_total);
        return 1;
    }

    // -- A. Every weapon of every unit --
    // One after the other in the same place.
    osc::f32 sx = 0, sz = 0;
    {
        bool found = false;
        for (osc::f32 z = 80; z < static_cast<osc::f32>(terrain->map_height()) - 80 && !found; z += 8)
            for (osc::f32 x = 80; x < static_cast<osc::f32>(terrain->map_width()) - 80 && !found; x += 8)
                if (terrain->get_terrain_height(x, z) >
                    terrain->water_elevation() + 1.0f) { sx = x; sz = z; found = true; }
        if (!found) {
            spdlog::error("[FAIL] aim: no dry site on this map");
            return 1;
        }
    }

    int a_turr_pop = 0, a_turr_ok = 0;
    int a_plain_pop = 0, a_plain_bad = 0;
    int a_spawned = 0, a_excluded = 0;
    int a_tol_pop = 0, a_tol_ok = 0, a_unstaged = 0;
    std::vector<std::string> a_missing, a_excluded_names, a_tol_bad;
    for (const auto& id : turret_units) {
        // If a bone is missing, SetupTurret gives up with an error, and so it does in retail:
        // two turrets of FAF name the unit instead of a bone. Those are left out and counted.
        // Asked by the same function that the script uses.
        const Answer made = ask(gL, script::gate_put_turret, id, sx, sz).logged("aim");
        if (!made.id()) {
            // Nothing may stay behind for the next one.
            sim_lua_state->do_string(
                "if __osc_au and not __osc_au:BeenDestroyed() then "
                "__osc_au:Destroy() end __osc_au = nil return true");
            lua_settop(gL, 0);
            sim_state->tick();
            ++a_unstaged;
            continue;
        }
        ++a_spawned;
        const osc::u32 uid = made.id();
        const std::string bad = made.text(1);
        const std::string tols = made.text(2);
        auto bone_refused = [&](const std::string& label) {
            return !label.empty() && bad.find(label + ";") != std::string::npos;
        };
        // -1 if the blueprint does not say.
        auto bp_tolerance = [&](const std::string& label) {
            if (label.empty()) return -1.0;
            const std::size_t at = tols.find(label + "=");
            if (at == std::string::npos) return -1.0;
            return std::atof(tols.c_str() + at + label.size() + 1);
        };
        if (auto* e = sim_state->entity_registry().find(uid)) {
            if (e->is_unit()) {
                auto& u = static_cast<osc::sim::Unit&>(*e);
                for (osc::i32 i = 0; i < u.weapon_count(); ++i) {
                    auto* w = u.get_weapon(i);
                    if (!w) continue;
                    if (w->turreted) {
                        if (bone_refused(w->label)) {
                            ++a_excluded;
                            if (a_excluded_names.size() < 12)
                                a_excluded_names.push_back(id + " '" + w->label + "'");
                            continue;
                        }
                        ++a_turr_pop;
                        if (w->aim_manip) ++a_turr_ok;
                        else if (a_missing.size() < 12)
                            a_missing.push_back(id + " '" + w->label + "'");
                        const double want = bp_tolerance(w->label);
                        if (want >= 0) {
                            ++a_tol_pop;
                            if (std::abs(static_cast<double>(w->firing_tolerance)
                                         - want) < 1e-3)
                                ++a_tol_ok;
                            else if (a_tol_bad.size() < 12)
                                a_tol_bad.push_back(
                                    id + " '" + w->label + "' bp=" +
                                    std::to_string(want) + " engine=" +
                                    std::to_string(w->firing_tolerance));
                        }
                    } else {
                        ++a_plain_pop;
                        if (w->aim_manip) ++a_plain_bad;
                    }
                }
            }
        }
        sim_lua_state->do_string("if __osc_au and not __osc_au:BeenDestroyed() "
                                 "then __osc_au:Destroy() end return true");
        lua_settop(gL, 0);
        sim_state->tick();
    }
    {
        std::string ex;
        for (const auto& n : a_excluded_names) ex += " " + n;
        spdlog::info("[aim] A: {} unit blueprints staged; {} of {} TURRETED "
                     "weapons have an aim manipulator; {} of {} non-turreted "
                     "weapons wrongly have one; {} excluded because the shipped "
                     "SetupTurret refuses them for a missing bone:{}; {} "
                     "blueprints could not be staged at all",
                     a_spawned, a_turr_ok, a_turr_pop, a_plain_bad, a_plain_pop,
                     a_excluded, ex.empty() ? " (none)" : ex, a_unstaged);
    }
    if (a_turr_pop == 0) {
        spdlog::error("[FAIL] aim A: no turreted weapon was staged at all — the "
                      "assertion measured nothing");
        failures++;
    } else if (a_turr_ok != a_turr_pop) {
        std::string names;
        for (const auto& n : a_missing) names += "\n    " + n;
        spdlog::error("[FAIL] aim A: {} of {} TURRETED weapons reached C++ with "
                      "aim_manip == nullptr. The shipped SetupTurret creates "
                      "the manipulator (weapon.lua) and CreateAimController is "
                      "what has to record it.{}",
                      a_turr_pop - a_turr_ok, a_turr_pop, names);
        failures++;
    }
    spdlog::info("[aim] A2: {} of {} turreted weapons carry their blueprint's "
                 "own FiringTolerance into the engine",
                 a_tol_ok, a_tol_pop);
    if (a_tol_pop == 0) {
        spdlog::error("[FAIL] aim A2: not one turreted weapon states "
                      "FiringTolerance in this corpus — both shipped games have "
                      "hundreds, so the probe read the wrong field");
        failures++;
    } else if (a_tol_ok != a_tol_pop) {
        std::string names;
        for (const auto& n : a_tol_bad) names += "\n    " + n;
        spdlog::error("[FAIL] aim A2: {} of {} turreted weapons do NOT carry "
                      "their blueprint's FiringTolerance. Retail's fire-check "
                      "condition 5 compares against exactly this angle, so an "
                      "unread field gates every turret in the game on a "
                      "default.{}", a_tol_pop - a_tol_ok, a_tol_pop, names);
        failures++;
    }
    if (a_plain_bad != 0) {
        spdlog::error("[FAIL] aim A: {} of {} NON-turreted weapons have an aim "
                      "manipulator. Retail creates one iff `bp.Turreted == "
                      "true`, so a bomb bay or a fixed launcher must have none "
                      "— those launch along their welded muzzle bone",
                      a_plain_bad, a_plain_pop);
        failures++;
    }

    // -- B, C and E --
    // By where the muzzle points in the world, because that is where the shot goes. The
    // commander's weapon turns the torso.
    struct AimCase {
        const char* shooter;
        const char* label;
        const char* target;
        osc::f32 range;
        int settle;      // ticks allowed to traverse AND get a shot away
        /// By how many degrees the barrel has to point above the straight line to the target. 0
        /// for direct fire; a RULEUBA_HighArc gun has to lob.
        osc::f32 min_loft;
    };
    // A walker, a tank and a building. uel0303 has two arms and SetFireControl('Right') says
    // which one counts. uel0103 is a howitzer: from 20 ogrids its barrel has to be at 75
    // degrees, so 20 is little to ask.
    const AimCase cases[] = {
        {"uel0001", "RightZephyr",   "uel0201", 18.0f,  63,  0.0f},
        {"uel0101", "MainGun",       "uel0201", 16.0f,  63,  0.0f},
        {"ueb2101", "MainGun",       "uel0201", 20.0f,  63,  0.0f},
        {"uel0303", "HeavyPlasma01", "uel0201", 18.0f,  63,  0.0f},
        {"uel0103", "MainGun",       "uel0201", 20.0f, 200, 20.0f},
    };
    int f_pop = 0, f_ok = 0;
    int b_pop = 0, b_arrived = 0, b_traversed = 0, b_started_wide = 0;
    int c_pop = 0, c_refused = 0;
    int e_pop = 0, e_fired = 0;
    for (const auto& c : cases) {
        // Behind it, so that the turret has the longest way to turn.
        const Answer pair = ask(gL, script::gate_put_duel, "__osc_as", c.shooter, "__osc_at", c.target,
                                sx, sz, c.range).logged("aim");
        if (!pair.id(1)) {
            spdlog::error("[FAIL] aim B: could not stage {} ({})", c.shooter,
                          pair ? pair.text() : "probe raised");
            failures++;
            continue;
        }
        const osc::u32 sid = pair.id(0), tid = pair.id(1);

        auto weapon_of = [&](osc::u32 id, const char* label) -> osc::sim::Weapon* {
            auto* e = sim_state->entity_registry().find(id);
            if (!e || !e->is_unit()) return nullptr;
            auto& u = static_cast<osc::sim::Unit&>(*e);
            for (osc::i32 i = 0; i < u.weapon_count(); ++i)
                if (auto* w = u.get_weapon(i))
                    if (w->label == label) return w;
            return nullptr;
        };
        // In degrees, between where the muzzle bone points (+Z) and the level line to the
        // target.
        auto muzzle_error = [&]() -> osc::f32 {
            auto* se = sim_state->entity_registry().find(sid);
            auto* te = sim_state->entity_registry().find(tid);
            if (!se || !te || !se->is_unit()) return -1.0f;
            auto& su = static_cast<osc::sim::Unit&>(*se);
            auto* w = weapon_of(sid, c.label);
            if (!w || !su.bone_data()) return -1.0f;
            const osc::i32 mb = su.bone_data()->find_bone(w->muzzle_bone_name);
            if (mb < 0) return -1.0f;
            const auto from = osc::sim::entity_bone_world_position(su, mb);
            const auto fwd = osc::sim::entity_bone_world_axis(su, mb, 2);
            const auto to = osc::sim::entity_collide_box(*te).centre;
            const osc::f32 dx = to.x - from.x, dz = to.z - from.z;
            const osc::f32 fl = std::sqrt(dx * dx + dz * dz);
            const osc::f32 wl = std::sqrt(fwd.x * fwd.x + fwd.z * fwd.z);
            if (fl < 1e-4f || wl < 1e-4f) return -1.0f;
            const osc::f32 d = std::clamp(
                (dx * fwd.x + dz * fwd.z) / (fl * wl), -1.0f, 1.0f);
            return std::acos(d) * 180.0f / 3.14159265f;
        };

        // How far above the straight line to the target it points.
        auto muzzle_loft = [&]() -> osc::f32 {
            auto* se = sim_state->entity_registry().find(sid);
            auto* te = sim_state->entity_registry().find(tid);
            if (!se || !te || !se->is_unit()) return -999.0f;
            auto& su = static_cast<osc::sim::Unit&>(*se);
            auto* w = weapon_of(sid, c.label);
            if (!w || !su.bone_data()) return -999.0f;
            const osc::i32 mb = su.bone_data()->find_bone(w->muzzle_bone_name);
            if (mb < 0) return -999.0f;
            const auto from = osc::sim::entity_bone_world_position(su, mb);
            const auto fwd = osc::sim::entity_bone_world_axis(su, mb, 2);
            const auto to = osc::sim::entity_collide_box(*te).centre;
            const osc::f32 dx = to.x - from.x, dy = to.y - from.y,
                           dz = to.z - from.z;
            const osc::f32 fl = std::sqrt(dx * dx + dz * dz);
            if (fl < 1e-4f) return -999.0f;
            constexpr osc::f32 kR2D = 180.0f / 3.14159265f;
            const osc::f32 chord = std::atan2(dy, fl) * kR2D;
            const osc::f32 barrel =
                std::asin(std::clamp(fwd.y, -1.0f, 1.0f)) * kR2D;
            return barrel - chord;
        };

        // Finished by the scripts, or it would not fire.
        sim_lua_state->do_string(
            "if __osc_as then __osc_as:SetHealth(__osc_as, __osc_as:GetMaxHealth()) end\n"
            "return true");
        lua_settop(gL, 0);
        // The target counts from the tick the shooter's army finds it: each tick one army looks
        // around.
        for (size_t t = 0; t <= sim_state->army_count(); ++t) {
            sim_state->tick();
            const auto* w = weapon_of(sid, c.label);
            if (w && w->target_entity_id == tid) break;
        }
        const osc::f32 err0 = muzzle_error();
        for (int t = 0; t < 3; ++t) sim_state->tick();   // 0.3 s
        const osc::f32 err_mid = muzzle_error();
        auto* w_mid = weapon_of(sid, c.label);
        const auto refusal_mid =
            w_mid ? w_mid->last_refusal
                  : osc::sim::Weapon::FireRefusal::Disabled;
        const osc::u32 shots_mid = w_mid ? w_mid->shots_fired : 0;
        for (int t = 0; t < c.settle - 3; ++t) sim_state->tick();
        const osc::f32 err_end = muzzle_error();
        const osc::f32 loft_end = muzzle_loft();
        auto* w_end = weapon_of(sid, c.label);
        const osc::f32 tol = w_end && w_end->firing_tolerance > 0
                                 ? w_end->firing_tolerance : 1.0f;

        ++b_pop;
        ++c_pop;
        ++e_pop;
        const bool wide0 = err0 > 45.0f;
        // There, within a few degrees. A little more than FiringTolerance, for the bones at
        // rest need not point exactly ahead.
        const bool arrived = err_end >= 0 && err_end < std::max(tol, 5.0f);
        // Partway there after 0.3 s: it must not get there at once.
        const bool traversed = err_mid > 0 && err_mid < err0 - 1.0f &&
                               err_mid > std::max(tol, 5.0f);
        if (wide0) ++b_started_wide;
        if (arrived) ++b_arrived;
        if (traversed) ++b_traversed;
        // The reason is asked as well: whether a shot has got away by then depends on the
        // scripts' own threads.
        if (refusal_mid == osc::sim::Weapon::FireRefusal::AimNotOnTarget &&
            shots_mid == 0)
            ++c_refused;
        if (w_end && w_end->shots_fired > 0) ++e_fired;
        if (c.min_loft > 0) {
            ++f_pop;
            if (loft_end >= c.min_loft) ++f_ok;
            else
                spdlog::error("[FAIL] aim F {} '{}': the settled barrel sits "
                              "{:.1f} degrees above the straight line to the "
                              "target; a RULEUBA_HighArc piece has to be lofted "
                              "by at least {:.0f} (the steep root of its own "
                              "firing solution is ~75 here). The turret is "
                              "being aimed along a curve the shell does not fly "
                              "— retail computes the aim direction ONCE "
                              "(0x1021b320) and uses it both to steer the "
                              "barrel and to launch",
                              c.shooter, c.label, loft_end, c.min_loft);
        }

        spdlog::info("[aim] B {} '{}': muzzle-to-target angle {:.1f} deg at "
                     "spawn -> {:.1f} after 0.3 s -> {:.1f} after {:.1f} s "
                     "(FiringTolerance {:.1f}); barrel loft over the chord "
                     "{:+.1f}; refusal mid-traverse={}, "
                     "shots by 0.3 s={}, shots by the end={}",
                     c.shooter, c.label, err0, err_mid, err_end,
                     c.settle * 0.1, tol, loft_end,
                     osc::sim::Weapon::refusal_name(refusal_mid), shots_mid,
                     w_end ? w_end->shots_fired : 0);
        if (!wide0) {
            spdlog::error("[FAIL] aim B {} '{}': the muzzle already pointed "
                          "within {:.1f} degrees of the target at spawn, so "
                          "there was no traverse to measure — the case is "
                          "vacuous, not passing", c.shooter, c.label, err0);
            failures++;
        } else if (!arrived) {
            // The label of the weapon, not the name of a bone.
            spdlog::error("[FAIL] aim B {} '{}': after the settle window the "
                          "muzzle bone still points {:.1f} degrees off the "
                          "target. A turret that has arrived reads under its "
                          "FiringTolerance, and this one has not. Is its yaw "
                          "bone a commander's torso, that does not turn?",
                          c.shooter, c.label, err_end);
            failures++;
        }
        if (wide0 && !traversed) {
            spdlog::error("[FAIL] aim B {} '{}': the muzzle went from {:.1f} to "
                          "{:.1f} degrees in 0.3 s. A turret TRAVERSES at "
                          "TurretYawSpeed; arriving inside three ticks means it "
                          "teleported", c.shooter, c.label, err0, err_mid);
            failures++;
        }
        sim_lua_state->do_string(
            "if __osc_as and not __osc_as:BeenDestroyed() then __osc_as:Destroy() end\n"
            "if __osc_at and not __osc_at:BeenDestroyed() then __osc_at:Destroy() end\n"
            "return true");
        lua_settop(gL, 0);
        sim_state->tick();
    }
    spdlog::info("[aim] B: {} of {} turrets arrived on target, {} of {} "
                 "traversed rather than snapped, {} started wide",
                 b_arrived, b_pop, b_traversed, b_pop, b_started_wide);
    spdlog::info("[aim] C: {} of {} weapons held their fire while the barrel "
                 "was still swinging (retail fire-check condition 5)",
                 c_refused, c_pop);
    spdlog::info("[aim] F: {} of {} high-arc turrets settled with the barrel "
                 "lofted above the line to the target — the aim direction and "
                 "the launch direction are the same computation",
                 f_ok, f_pop);
    if (f_pop == 0) {
        spdlog::error("[FAIL] aim F: no RULEUBA_HighArc case was staged, so "
                      "nothing checked that the barrel points along the curve "
                      "the shell flies");
        failures++;
    } else if (f_ok != f_pop) {
        failures++;
    }
    spdlog::info("[aim] E: {} of {} turrets got their shots away once on "
                 "target — the gate must not make anything silent",
                 e_fired, e_pop);
    if (b_pop == 0) {
        spdlog::error("[FAIL] aim B: no turret case staged");
        failures++;
    }
    if (c_pop > 0 && c_refused != c_pop) {
        spdlog::error("[FAIL] aim C: {} of {} weapons FIRED while the barrel "
                      "was still traversing. Retail refuses until the aim is "
                      "within FiringTolerance (condition 5)", c_pop - c_refused, c_pop);
        failures++;
    }
    if (e_pop > 0 && e_fired != e_pop) {
        spdlog::error("[FAIL] aim E: {} of {} turrets fired NOTHING in their window "
                      "with a target in range. Gating fire on the aim is only "
                      "correct if the aim ARRIVES — a turret that can never "
                      "satisfy the gate is a weapon deleted",
                      e_pop - e_fired, e_pop);
        failures++;
    }

    // -- D. Uphill, on slopes of several kinds --
    // By the damage done. A shell of a gun flies low, so the ground between the two has to be
    // below its line everywhere, or this would test the ground and not the aim; the log says by
    // how much. The level one shows that the gun hits at all.
    const osc::f32 kRange = 14.0f;   // inside uel0201's MaxRadius 18 in 3D
    // How high the muzzle and the middle of the target are above their ground.
    constexpr osc::f32 kMuzzleUp = 0.09f;
    constexpr osc::f32 kAimUp = 0.25f;
    struct SlopeRow { osc::f32 want, x, z, rise, clearance; bool found; };
    SlopeRow rows[] = {{0.0f, 0, 0, 0, 0, false}, {1.0f, 0, 0, 0, 0, false},
                       {2.0f, 0, 0, 0, 0, false}, {3.0f, 0, 0, 0, 0, false},
                       {4.0f, 0, 0, 0, 0, false}};
    // It lies on the slope it stands on, and its turret pitches so far from there and no
    // farther. Five degrees are for the arc and the tolerance.
    const osc::f32 pitch_range = static_cast<osc::f32>(std::atof(
        str("return tostring(__blueprints.uel0201.Weapon[1].TurretPitchRange)").c_str()));
    const auto can_aim = [&](osc::f32 x, osc::f32 z, osc::f32 up) {
        const osc::sim::Vector3 n{
            terrain->get_terrain_height(x - 0.5f, z) - terrain->get_terrain_height(x + 0.5f, z), 1,
            terrain->get_terrain_height(x, z - 0.5f) - terrain->get_terrain_height(x, z + 0.5f)};
        const osc::f32 sine = (up - kRange * n.z) /
            std::sqrt((n.x * n.x + 1 + n.z * n.z) * (up * up + kRange * kRange));
        return std::asin(sine) * 57.29578f < pitch_range - 5;
    };
    for (auto& r : rows) {
        osc::f32 best_clear = -1e9f;
        for (osc::f32 z = 80; z < static_cast<osc::f32>(terrain->map_height()) - 80; z += 4)
            for (osc::f32 x = 80; x < static_cast<osc::f32>(terrain->map_width()) - 80; x += 4) {
                const osc::f32 h0 = terrain->get_terrain_height(x, z);
                const osc::f32 h1 = terrain->get_terrain_height(x, z - kRange);
                if (h0 <= terrain->water_elevation() + 1.0f) continue;
                if (h1 <= terrain->water_elevation() + 1.0f) continue;
                const osc::f32 d = h1 - h0;
                if (std::abs(d - r.want) > 0.3f) continue;
                if (!can_aim(x, z, d + kAimUp - kMuzzleUp)) continue;
                // The line of fire, and the worst clearance under it.
                const osc::f32 y0 = h0 + kMuzzleUp, y1 = h1 + kAimUp;
                osc::f32 clear = 1e9f;
                for (osc::f32 st = 1.0f; st <= kRange - 1.0f; st += 1.0f) {
                    const osc::f32 g = terrain->get_terrain_height(x, z - st);
                    clear = std::min(clear, y0 + (y1 - y0) * (st / kRange) - g);
                }
                if (clear > best_clear) {
                    best_clear = clear;
                    r.x = x; r.z = z; r.rise = d; r.clearance = clear;
                    r.found = clear > 0.0f;
                }
            }
    }

    int d_pop = 0, d_ok = 0;
    double flat_frac = -1;
    std::string curve;
    for (auto& r : rows) {
        if (!r.found) {
            spdlog::info("[aim] D rise {:.0f}: no site on this map whose ground "
                         "stays below the line of fire (best clearance {:+.2f}) "
                         "— skipped, and NOT counted as a pass",
                         r.want, r.clearance);
            continue;
        }
        const Answer pair = ask(gL, script::gate_put_duel, "__osc_ds", "uel0201", "__osc_dt", "uel0201",
                                r.x, r.z, kRange).logged("aim");
        if (!pair.id(1)) {
            spdlog::error("[FAIL] aim D (rise {:.0f}): could not stage the pair "
                          "({})", r.want, pair ? pair.text() : "probe raised");
            failures++;
            continue;
        }
        const osc::u32 sid = pair.id(0), tid = pair.id(1);
        double hp0 = 0;
        if (auto* t = sim_state->entity_registry().find(tid)) hp0 = t->health();
        for (int t = 0; t < 300; ++t) sim_state->tick();
        double hp1 = hp0;
        if (auto* t = sim_state->entity_registry().find(tid)) hp1 = t->health();
        osc::u32 shots = 0;
        osc::f32 dmg_per_shot = 0;
        if (auto* e = sim_state->entity_registry().find(sid)) {
            if (e->is_unit()) {
                auto& u = static_cast<osc::sim::Unit&>(*e);
                for (osc::i32 i = 0; i < u.weapon_count(); ++i)
                    if (auto* w = u.get_weapon(i)) {
                        shots += w->shots_fired;
                        if (w->damage > dmg_per_shot) dmg_per_shot = w->damage;
                    }
            }
        }
        const double taken = hp0 - hp1;
        const double expected = shots * static_cast<double>(dmg_per_shot);
        const double frac = expected > 0 ? taken / expected : 0.0;
        spdlog::info("[aim] D rise {:+.2f} over {:.0f} at ({:.0f},{:.0f}): line "
                     "of fire clears the ground by {:.2f} at worst; {} shots x "
                     "{:.0f} damage = {:.0f} possible, {:.0f} taken -> hit "
                     "fraction {:.2f}",
                     r.rise, static_cast<double>(kRange), r.x, r.z, r.clearance,
                     shots, dmg_per_shot, expected, taken, frac);
        char cb[64];
        std::snprintf(cb, sizeof cb, " %+.1f:%.2f", static_cast<double>(r.rise),
                      frac);
        curve += cb;
        if (shots == 0) {
            spdlog::error("[FAIL] aim D (rise {:+.2f}): the shooter fired "
                          "NOTHING in 30 s — no denominator", r.rise);
            failures++;
        } else {
            if (r.want == 0.0f) flat_frac = frac;
            ++d_pop;
            if (frac >= 0.5) ++d_ok;
        }
        sim_lua_state->do_string(
            "if __osc_ds and not __osc_ds:BeenDestroyed() then __osc_ds:Destroy() end\n"
            "if __osc_dt and not __osc_dt:BeenDestroyed() then __osc_dt:Destroy() end\n"
            "return true");
        lua_settop(gL, 0);
        sim_state->tick();
    }
    spdlog::info("[aim] D: hit fraction by ground rise over {:.0f} ogrids, on "
                 "sites with a PROVEN clear line of fire:{} — {} of {} rows "
                 "landed at least half their damage",
                 static_cast<double>(kRange), curve, d_ok, d_pop);
    if (d_pop < 2) {
        spdlog::error("[FAIL] aim D: only {} slope row(s) could be staged on "
                      "this map — the sweep measured nothing", d_pop);
        failures++;
    } else if (flat_frac < 0.5) {
        spdlog::error("[FAIL] aim D: the FLAT row landed {:.0f}% of its damage. "
                      "Whatever is wrong is not about elevation, and no uphill "
                      "number can be read until this one is right",
                      flat_frac * 100.0);
        failures++;
    } else if (d_ok != d_pop) {
        spdlog::error("[FAIL] aim D: {} of {} slope rows landed less than half "
                      "their damage AT A SITE WHERE THE GROUND IS PROVEN CLEAR "
                      "OF THE LINE OF FIRE, so this is not terrain blockage. "
                      "Playtester: \"aim often results in shooting on ground in "
                      "front of unit if enemy is on a slight elevation\" — the "
                      "curve is{}", d_pop - d_ok, d_pop, curve);
        failures++;
    }

    // -- G. Ground in the way --
    // In places where the ground is above the line. Retail does not take the shot
    // (AI_TestForTerrainBlockage, Moho 0x101c38d0), so there must be almost none; D and E show
    // that it does shoot when the way is clear.
    {
        struct BlockRow { osc::f32 want, x, z, rise, intrude; bool found; };
        BlockRow brows[] = {{3.0f, 0, 0, 0, 0, false},
                            {5.0f, 0, 0, 0, 0, false},
                            {7.0f, 0, 0, 0, 0, false}};
        for (auto& r : brows) {
            osc::f32 best = 0;
            for (osc::f32 z = 80; z < static_cast<osc::f32>(terrain->map_height()) - 80; z += 4)
                for (osc::f32 x = 80; x < static_cast<osc::f32>(terrain->map_width()) - 80; x += 4) {
                    const osc::f32 h0 = terrain->get_terrain_height(x, z);
                    const osc::f32 h1 = terrain->get_terrain_height(x, z - kRange);
                    if (h0 <= terrain->water_elevation() + 1.0f) continue;
                    if (h1 <= terrain->water_elevation() + 1.0f) continue;
                    const osc::f32 d = h1 - h0;
                    if (std::abs(d - r.want) > 0.6f) continue;
                    const osc::f32 y0 = h0 + kMuzzleUp, y1 = h1 + kAimUp;
                    osc::f32 worst = -1e9f;   // how far the ground pokes ABOVE
                    for (osc::f32 st = 1.0f; st <= kRange - 1.0f; st += 1.0f) {
                        const osc::f32 g = terrain->get_terrain_height(x, z - st);
                        worst = std::max(worst,
                                         g - (y0 + (y1 - y0) * (st / kRange)));
                    }
                    // The highest ridge there is: retail looks from 2 * SizeZ above the unit,
                    // so a low one does not count.
                    if (worst > best) {
                        best = worst;
                        r.x = x; r.z = z; r.rise = d; r.intrude = worst;
                        r.found = worst > 2.5f;   // above retail's own ray
                    }
                }
        }

        int g_pop = 0, g_declined = 0;
        std::string gcurve;
        for (auto& r : brows) {
            if (!r.found) {
                spdlog::info("[aim] G rise {:.0f}: no site on this map where "
                             "the ground stands more than 2.5 above the line of "
                             "fire (best {:+.2f}) — skipped, and NOT counted as "
                             "a pass", r.want, r.intrude);
                continue;
            }
            const Answer pair = ask(gL, script::gate_put_duel, "__osc_gs", "uel0201", "__osc_gt", "uel0201",
                                    r.x, r.z, kRange).logged("aim");
            if (!pair.id(1)) {
                spdlog::error("[FAIL] aim G (rise {:.0f}): could not stage the "
                              "pair ({})", r.want, pair ? pair.text() : "probe raised");
                failures++;
                continue;
            }
            const osc::u32 sid = pair.id(0), tid = pair.id(1);
            double hp0 = 0;
            if (auto* t = sim_state->entity_registry().find(tid)) hp0 = t->health();
            for (int t = 0; t < 300; ++t) sim_state->tick();
            double hp1 = hp0;
            if (auto* t = sim_state->entity_registry().find(tid)) hp1 = t->health();
            osc::u32 shots = 0;
            osc::f32 dmg_per_shot = 0;
            std::string refusal = "?";
            if (auto* e = sim_state->entity_registry().find(sid)) {
                if (e->is_unit()) {
                    auto& u = static_cast<osc::sim::Unit&>(*e);
                    for (osc::i32 i = 0; i < u.weapon_count(); ++i)
                        if (auto* w = u.get_weapon(i)) {
                            shots += w->shots_fired;
                            if (w->damage > dmg_per_shot) dmg_per_shot = w->damage;
                            refusal = osc::sim::Weapon::refusal_name(
                                w->last_refusal);
                        }
                }
            }
            const double taken = hp0 - hp1;
            const double expected = shots * static_cast<double>(dmg_per_shot);
            const double frac = expected > 0 ? taken / expected : 0.0;
            spdlog::info("[aim] G rise {:+.2f} over {:.0f} at ({:.0f},{:.0f}): "
                         "the ground stands {:+.2f} ABOVE the line of fire; "
                         "{} shots taken, {:.0f} of {:.0f} damage landed -> hit "
                         "fraction {:.2f}; last refusal {}",
                         r.rise, static_cast<double>(kRange), r.x, r.z,
                         r.intrude, shots, taken, expected, frac, refusal);
            char cb[80];
            std::snprintf(cb, sizeof cb, " %+.1f:%ushots/%.2f",
                          static_cast<double>(r.rise), shots, frac);
            gcurve += cb;
            ++g_pop;
            // Two shots may have been on their way already.
            if (shots <= 2) ++g_declined;
            sim_lua_state->do_string(
                "if __osc_gs and not __osc_gs:BeenDestroyed() then __osc_gs:Destroy() end\n"
                "if __osc_gt and not __osc_gt:BeenDestroyed() then __osc_gt:Destroy() end\n"
                "return true");
            lua_settop(gL, 0);
            sim_state->tick();
        }
        spdlog::info("[aim] G: shots taken at sites where the ground BLOCKS the "
                     "line of fire:{} — {} of {} rows declined the shot",
                     gcurve, g_declined, g_pop);
        if (g_pop < 1) {
            spdlog::error("[FAIL] aim G: no blocked site could be staged on "
                          "this map — AI_TestForTerrainBlockage was not "
                          "measured at all");
            failures++;
        } else if (g_declined != g_pop) {
            spdlog::error("[FAIL] aim G: {} of {} blocked rows still took the "
                          "shot. Retail's AI_TestForTerrainBlockage "
                          "(0x101c38d0) rejects a candidate whose line of fire "
                          "is inside the ground, and the round we fire instead "
                          "hits the hillside in front of the shooter — "
                          "Playtester: \"shooting on ground in front of unit if "
                          "enemy is on a slight elevation\". The rows are{}",
                          g_pop - g_declined, g_pop, gcurve);
            failures++;
        }
    }

    // -- H. A moving target --
    // It has to be hit when it drives straight on, and less often the more it turns; no lead
    // can know of a turn. url0303 leads (LeadTarget), and its shell is long enough in the air
    // for that to matter.
    {
        // Level ground, or the ground would be in the way.
        osc::f32 hx = 0, hz = 0, best_flat = 1e9f;
        for (osc::f32 z = 90; z < static_cast<osc::f32>(terrain->map_height()) - 90; z += 4)
            for (osc::f32 x = 90; x < static_cast<osc::f32>(terrain->map_width()) - 90; x += 4) {
                const osc::f32 h = terrain->get_terrain_height(x, z);
                if (h <= terrain->water_elevation() + 1.5f) continue;
                osc::f32 span = 0;
                for (osc::f32 dz = -14; dz <= 14; dz += 2)
                    for (osc::f32 dx = -14; dx <= 14; dx += 2)
                        span = std::max(span,
                            std::abs(terrain->get_terrain_height(x + dx, z + dz) - h));
                if (span >= best_flat) continue;
                // And no trees, which stop shells.
                bool wooded = false;
                for (osc::u32 id : sim_state->entity_registry()
                                       .collect_in_radius(x, z, 26.0f)) {
                    const auto* e = sim_state->entity_registry().find(id);
                    if (e && !e->destroyed() && e->is_prop()) { wooded = true; break; }
                }
                if (wooded) continue;
                best_flat = span; hx = x; hz = z;
            }
        spdlog::info("[aim] H site: flattest PROP-FREE 28x28 patch on this map "
                     "is at ({:.0f},{:.0f}), height span {:.2f}", hx, hz, best_flat);

        // -- H0. A unit that drives has a velocity --
        // By a real IssueMove, because the lead reads it. A tenth of MaxSpeed for each tick.
        {
            const osc::u32 id0 =
                ask(gL, script::gate_put_unit, "__osc_h0", "url0107", 2, hx - 16, hz).logged("aim").id();
            ask(gL, script::gate_drive, "__osc_h0", hx + 16, hz).logged("aim");
            osc::f32 top = 0;
            for (int t = 0; t < 60; ++t) {
                sim_state->tick();
                if (auto* e = sim_state->entity_registry().find(id0))
                    if (e->is_unit()) {
                        const auto& v =
                            static_cast<osc::sim::Unit*>(e)->tick_velocity();
                        top = std::max(top, std::sqrt(v.x * v.x + v.z * v.z));
                    }
            }
            // Half of its MaxSpeed of 3.6 or 3.7 a second.
            const double want = 0.18;
            spdlog::info("[aim] H0: a url0107 under an IssueMove reached "
                         "{:.3f} ogrids/tick ({:.2f}/s) on GetVelocity's own "
                         "scale", top, top * 10.0f);
            if (id0 == 0) {
                spdlog::error("[FAIL] aim H0: could not stage the mover");
                failures++;
            } else if (top < want) {
                spdlog::error("[FAIL] aim H0: a unit driving under orders "
                              "reports a velocity of {:.4f} ogrids/tick. "
                              "Nothing downstream of this can lead a moving "
                              "target: retail's aim compensation, the weapon's "
                              "LeadTarget intercept and the projectile's "
                              "in-flight pursuit all multiply this number", top);
                failures++;
            }
            sim_lua_state->do_string(
                "if __osc_h0 and not __osc_h0:BeenDestroyed() then __osc_h0:Destroy() end\n"
                "return true");
            lua_settop(gL, 0);
            sim_state->tick();
        }

        // The time until it turns round is all that differs. The first row stands still, to
        // show that the pair hits at all; the second never turns.
        struct LeadRow { const char* name; int leg; int ticks; osc::f32 speed;
                         osc::u32 shots; double taken, expected, frac; };
        LeadRow hrows[] = {{"stationary (control)  ", 999, 400, 0.00f, 0, 0, 0, 0},
                           {"one crossing, no turn ", 999,  80, 0.20f, 0, 0, 0, 0},
                           {"reverses every 3.0 s  ",  30, 400, 0.20f, 0, 0, 0, 0},
                           {"reverses every 1.5 s  ",  15, 400, 0.20f, 0, 0, 0, 0}};
        bool h_staged = true;
        for (auto& row : hrows) {
            // The target drives before the shooter exists, and at the end the shooter holds
            // fire for 2 s, so that every shell that was counted has also landed.
            // It crosses the line of fire.
            const osc::u32 tid =
                ask(gL, script::gate_put_sturdy, "__osc_ht", "url0107", 2, hx - 8, hz - 14).logged("aim").id();
            if (tid == 0) {
                spdlog::error("[FAIL] aim H ({}): could not stage the target",
                              row.name);
                failures++;
                h_staged = false;
                break;
            }
            for (int t = 0; t < 20; ++t) sim_state->tick();

            const osc::u32 sid =
                ask(gL, script::gate_put_sturdy, "__osc_hs", "url0303", 1, hx, hz, 1e6).logged("aim").id();
            if (sid == 0) {
                spdlog::error("[FAIL] aim H ({}): could not stage the shooter",
                              row.name);
                failures++;
                h_staged = false;
                break;
            }
            double hp0 = 0;
            if (auto* tgt = sim_state->entity_registry().find(tid))
                hp0 = tgt->health();
            const std::vector<osc::u32> shots0;

            // One step each tick, not by an order: a unit under orders stops and starts, and
            // then the test would be about finding paths. The engine measures velocity by the
            // distance of the last tick, so that is the same to it. Mostly across the line of
            // fire and within range all the time.
            const osc::f32 kTargetSpeed = row.speed;   // ogrids/tick
            constexpr osc::f32 kAmplitude = 8.0f;
            constexpr osc::f32 kStandoff = 14.0f;
            osc::f32 peak_speed = 0;
            int moving_ticks = 0;
            constexpr int kWarmup = 0;
            osc::f32 tpos = hx - kAmplitude;
            // By its position, not by the velocity that is being tested.
            osc::f32 travelled = 0;
            osc::f32 last_x = tpos;
            const auto drive = [&](int t, osc::f32 far_edge) {
                const int leg = t / row.leg;
                const osc::f32 dir = (leg % 2 == 0) ? 1.0f : -1.0f;
                tpos = std::clamp(tpos + dir * kTargetSpeed, hx - kAmplitude,
                                  far_edge);
                if (auto* t2 = sim_state->entity_registry().find(tid)) {
                    osc::sim::Vector3 p = t2->position();
                    p.x = tpos;
                    p.z = hz - kStandoff;
                    p.y = terrain->get_surface_height(p.x, p.z);
                    t2->set_position(p);
                }
                sim_state->tick();
            };
            for (int t = 0; t < row.ticks; ++t) {
                drive(t, hx + kAmplitude);
                travelled += std::abs(tpos - last_x);
                last_x = tpos;
                if (auto* t2 = sim_state->entity_registry().find(tid)) {
                    if (t2->is_unit()) {
                        const auto& v =
                            static_cast<osc::sim::Unit*>(t2)->tick_velocity();
                        const osc::f32 s =
                            std::sqrt(v.x * v.x + v.z * v.z);
                        if (t >= kWarmup) {
                            peak_speed = std::max(peak_speed, s);
                            if (s > 0.05f) ++moving_ticks;
                        }
                        static const bool htrace =
                            std::getenv("OSC_AIMH_TRACE") != nullptr;
                        if (htrace) {
                            auto* sh = sim_state->entity_registry().find(sid);
                            std::string aim;
                            if (sh && sh->is_unit()) {
                                auto& su = static_cast<osc::sim::Unit&>(*sh);
                                for (osc::i32 i = 0; i < su.weapon_count(); ++i)
                                    if (auto* w = su.get_weapon(i)) {
                                        char ab[160];
                                        std::snprintf(ab, sizeof ab,
                                            " %s aim=(%.2f,%.2f,%.2f) shots=%u ref=%s",
                                            w->label.c_str(),
                                            w->last_aim_position.x,
                                            w->last_aim_position.y,
                                            w->last_aim_position.z,
                                            w->shots_fired,
                                            osc::sim::Weapon::refusal_name(
                                                w->last_refusal));
                                        aim += ab;
                                    }
                            }
                            spdlog::info("AIMH t={} tgt=({:.2f},{:.2f},{:.2f}) "
                                         "v={:.3f}{}", t, t2->position().x,
                                         t2->position().y, t2->position().z, s,
                                         aim);
                        }
                    }
                }
            }
            // Then no more shots, until all have landed. The target drives on, or it would turn
            // away from under those in the air.
            sim_lua_state->do_string(
                "if __osc_hs and not __osc_hs:BeenDestroyed() then "
                "__osc_hs:SetFireState(1) end return true");
            lua_settop(gL, 0);
            for (int t = 0; t < 20; ++t)
                drive(row.ticks + t, hx + kAmplitude + 20 * kTargetSpeed);

            double hp1 = hp0;
            if (auto* t = sim_state->entity_registry().find(tid)) hp1 = t->health();
            // For each weapon by itself, because it has two of very different damage.
            std::string breakdown;
            if (auto* e = sim_state->entity_registry().find(sid)) {
                if (e->is_unit()) {
                    auto& u = static_cast<osc::sim::Unit&>(*e);
                    for (osc::i32 i = 0; i < u.weapon_count(); ++i)
                        if (auto* w = u.get_weapon(i)) {
                            const osc::u32 base =
                                static_cast<std::size_t>(i) < shots0.size()
                                    ? shots0[static_cast<std::size_t>(i)]
                                    : 0u;
                            const osc::u32 fired =
                                w->shots_fired > base ? w->shots_fired - base : 0u;
                            if (fired == 0) continue;
                            row.shots += fired;
                            row.expected += fired * static_cast<double>(w->damage);
                            char wb[128];
                            std::snprintf(wb, sizeof wb, " %s=%ux%.0f",
                                          w->label.c_str(), fired,
                                          static_cast<double>(w->damage));
                            breakdown += wb;
                        }
                }
            }
            row.taken = hp0 - hp1;
            row.frac = row.expected > 0 ? row.taken / row.expected : 0.0;
            spdlog::info("[aim] H {}: target drove {:.1f} ogrids, GetVelocity "
                         "peaked at {:.3f} ogrids/tick ({:.1f}/s), engine saw "
                         "it moving on {} of {} ticks;{} = {:.0f} damage "
                         "possible, {:.0f} taken -> hit fraction {:.2f}",
                         row.name, travelled, peak_speed, peak_speed * 10.0f,
                         moving_ticks, row.ticks, breakdown, row.expected,
                         row.taken, row.frac);
            if (row.speed > 0 && travelled < 4.0f) {
                spdlog::error("[FAIL] aim H ({}): the target only travelled "
                              "{:.2f} ogrids — there is no lead to measure and "
                              "the row is VACUOUS", row.name, travelled);
                failures++;
                h_staged = false;
            }
            sim_lua_state->do_string(
                "if __osc_hs and not __osc_hs:BeenDestroyed() then __osc_hs:Destroy() end\n"
                "if __osc_ht and not __osc_ht:BeenDestroyed() then __osc_ht:Destroy() end\n"
                "return true");
            lua_settop(gL, 0);
            sim_state->tick();
        }
        if (h_staged) {
            bool any_empty = false;
            std::string hcurve;
            for (const auto& row : hrows) {
                if (row.shots == 0) any_empty = true;
                char hb[64];
                std::snprintf(hb, sizeof hb, " %ds:%.2f", row.leg, row.frac);
                hcurve += hb;
            }
            if (any_empty) {
                spdlog::error("[FAIL] aim H: a row fired NOTHING "
                              "({} / {} / {} / {} shots) — no denominator",
                              hrows[0].shots, hrows[1].shots, hrows[2].shots,
                              hrows[3].shots);
                failures++;
            } else {
                spdlog::info("[aim] H: hit fraction by how long the target "
                             "drives before it reverses (ticks):{} — "
                             "stationary {:.2f}, straight-line {:.2f}, "
                             "jinking {:.2f}", hcurve, hrows[0].frac,
                             hrows[1].frac, hrows[3].frac);
                if (hrows[0].frac < 0.90) {
                    spdlog::error("[FAIL] aim H0b: the STATIONARY control took "
                                  "only {:.0f}% of the damage aimed at it. "
                                  "Whatever is wrong is not about leading, and "
                                  "no moving number can be read until this one "
                                  "is right", hrows[0].frac * 100.0);
                    failures++;
                }
                if (hrows[1].frac < 0.85) {
                    spdlog::error("[FAIL] aim H1: a target crossing the line of "
                                  "fire at CONSTANT velocity took only {:.0f}% "
                                  "of the damage aimed at it. The engine is "
                                  "aiming where the target IS, not where it "
                                  "will be — retail replaces the aim point with "
                                  "an intercept solution when the weapon "
                                  "blueprint says LeadTarget (0x1021b692), and "
                                  "the velocity it solves with has to be the "
                                  "unit's real motion",
                                  hrows[1].frac * 100.0);
                    failures++;
                }
                if (hrows[3].frac >= hrows[1].frac - 0.15) {
                    spdlog::error("[FAIL] aim H2: a target that reverses every "
                                  "1.5 s was hit about as often as one crossing "
                                  "in a straight line ({:.2f} vs {:.2f}). No "
                                  "lead can predict a turn, so this is a lead "
                                  "fitted to the gate rather than retail's — "
                                  "The playtester's own criterion is that ACTIVELY "
                                  "CHANGING DIRECTION is what still causes "
                                  "misses", hrows[3].frac, hrows[1].frac);
                    failures++;
                }
            }
        }
    }

    if (failures == 0) {
        spdlog::info("[aim] RESULT: {} of {} weapon entries are Turreted; all "
                     "{} turreted weapons on {} staged blueprints have an aim "
                     "manipulator and all {} non-turreted ones have none; {} of "
                     "{} turrets traversed onto a target 180 degrees away and "
                     "held their fire until they arrived",
                     bp_turr, bp_total, a_turr_pop, a_spawned, a_plain_pop,
                     b_arrived, b_pop);
        spdlog::info("[PASS] aim: the weapon -> AimController handoff is live");
    }
    return failures;
}

// -- Lead (--lead-test) --
// Where a gun aims, against the target's own velocity. Vanilla adds one tick of it always (exe
// 0x00638280), FAF only if the target has not been moved yet in this tick (Aim.hook of its
// patches).
// L0: how many weapons lead, and by which of the ways to work it out.
// L1: a turret without a lead, at a target that crosses. Once in each direction, so that what
// the bones and the box add falls out:
//   lead in ticks = (mean offset going +x - mean offset going -x) / (2 * speed)
// About 1 in vanilla and 0 in FAF, because here the target moves before the shooter does.
int run_lead_gate(const osc::BootContext& ctx) {
    auto& sim_lua_state = ctx.sim_lua_state;
    auto& sim_state = ctx.sim_state;
    if (!sim_lua_state || !sim_state->terrain()) {
        spdlog::error("[FAIL] lead: no sim/terrain");
        return 1;
    }
    lua_State* gL = sim_lua_state->raw();
    auto* terrain = sim_state->terrain();
    int failures = 0;

    auto num = [&](const char* q) {
        auto r = sim_lua_state->do_string(q);
        const double v =
            (r && lua_isnumber(gL, -1)) ? lua_tonumber(gL, -1) : -1.0;
        lua_settop(gL, 0);
        return v;
    };

    // -- L0 --
    // As Weapon::compute_aim_point decides: TrackTarget by the projectile's MaxSpeed,
    // UseGravity by steps, all others by the launch speed.
    const Answer weapons = ask(gL, script::gate_lead_census).logged("lead");
    const int w_total = weapons.whole(0);
    const int w_lt = weapons.whole(1);
    const int n_track = weapons.whole(2);
    const int n_ball = weapons.whole(3);
    const int n_closed = weapons.whole(4);
    const int n_noprop = weapons.whole(5);
    spdlog::info("[lead] CENSUS: {} weapon entries in this corpus; {} "
                 "lead -> solver branches: {} track/closed-form, {} "
                 "ballistic, {} plain closed-form, {} with no projectile "
                 "blueprint",
                 w_total, w_lt, n_track, n_ball, n_closed, n_noprop);
    if (w_total <= 0 || w_lt <= 0) {
        spdlog::error("[FAIL] lead: census found {} LeadTarget weapon entries "
                      "in {} — the population this gate is about is EMPTY",
                      w_lt, w_total);
        return 1;
    }

    // -- L1 --
    // uel0201 with its lead switched off, or that would hide the one tick.

    // Level and without trees.
    osc::f32 hx = 0, hz = 0, best_flat = 1e9f;
    for (osc::f32 z = 90; z < static_cast<osc::f32>(terrain->map_height()) - 90; z += 4)
        for (osc::f32 x = 90; x < static_cast<osc::f32>(terrain->map_width()) - 90; x += 4) {
            const osc::f32 h = terrain->get_terrain_height(x, z);
            if (h <= terrain->water_elevation() + 1.5f) continue;
            osc::f32 span = 0;
            for (osc::f32 dz = -14; dz <= 14; dz += 2)
                for (osc::f32 dx = -14; dx <= 14; dx += 2)
                    span = std::max(span,
                        std::abs(terrain->get_terrain_height(x + dx, z + dz) - h));
            if (span >= best_flat) continue;
            bool wooded = false;
            for (osc::u32 id : sim_state->entity_registry()
                                   .collect_in_radius(x, z, 26.0f)) {
                const auto* e = sim_state->entity_registry().find(id);
                if (e && !e->destroyed() && e->is_prop()) { wooded = true; break; }
            }
            if (wooded) continue;
            best_flat = span; hx = x; hz = z;
        }
    spdlog::info("[lead] L1 site: ({:.0f},{:.0f}), height span {:.2f}", hx, hz,
                 best_flat);

    // At 70 % of MaxRadius, so that it stays in range.
    const double max_radius =
        num("local bp = __blueprints['uel0201'] "
            "local best = 0 "
            "for _, w in bp.Weapon do "
            "  if (w.Damage or 0) > 0 and (w.MaxRadius or 0) > best then "
            "    best = w.MaxRadius end "
            "end return best");
    if (max_radius <= 10.0) {
        spdlog::error("[FAIL] lead: uel0201 MaxRadius read back as {:.1f} — "
                      "cannot place the crossing", max_radius);
        return failures + 1;
    }
    const osc::f32 kStandoff = static_cast<osc::f32>(max_radius) * 0.7f;
    constexpr osc::f32 kSpeed = 0.20f;   // ogrids per tick, set_position steps
    const osc::f32 kAmp = kStandoff * 0.55f;  // keeps the crossing inside range

    // The target first: units move in the order of their ids. The log has both.
    const osc::u32 tid =
        ask(gL, script::gate_put_sturdy, "__osc_lt", "url0107", 2, hx, hz - kStandoff).logged("lead").id();
    const osc::u32 sid =
        ask(gL, script::gate_put_sturdy, "__osc_ls", "uel0201", 1, hx, hz, 1e6).logged("lead").id();
    if (tid == 0 || sid == 0) {
        spdlog::error("[FAIL] lead: could not stage the pair (target {}, "
                      "shooter {})", tid, sid);
        return failures + 1;
    }
    spdlog::info("[lead] L1 pair: target id {} (updates first), shooter id {}",
                 tid, sid);
    if (auto* e = sim_state->entity_registry().find(sid); e && e->is_unit()) {
        auto& shooter = static_cast<osc::sim::Unit&>(*e);
        for (osc::i32 i = 0; i < shooter.weapon_count(); ++i)
            shooter.get_weapon(i)->lead_target = false;
    }
    if (!(tid < sid)) {
        spdlog::error("[FAIL] lead: the target was NOT staged before the "
                      "shooter ({} !< {}) — the update-order premise of the "
                      "FAF arm is broken and its number means nothing",
                      tid, sid);
        failures++;
    }

    // One crossing each way. A tick counts when the target has made its full step and the aim
    // is of this tick.
    double leg_sum[2] = {0, 0};
    int leg_n[2] = {0, 0};
    osc::f32 travelled[2] = {0, 0};
    osc::f32 tpos = hx - kAmp;
    const int leg_ticks = static_cast<int>((2.0f * kAmp) / kSpeed + 0.5f);
    for (int leg = 0; leg < 2; ++leg) {
        const osc::f32 dir = leg == 0 ? 1.0f : -1.0f;
        osc::f32 last_x = tpos;
        for (int t = 0; t < leg_ticks; ++t) {
            tpos = std::clamp(tpos + dir * kSpeed, hx - kAmp, hx + kAmp);
            travelled[leg] += std::abs(tpos - last_x);
            last_x = tpos;
            if (auto* te = sim_state->entity_registry().find(tid)) {
                osc::sim::Vector3 p = te->position();
                p.x = tpos;
                p.z = hz - kStandoff;
                p.y = terrain->get_surface_height(p.x, p.z);
                te->set_position(p);
            }
            sim_state->tick();
            if (t < 20) continue;  // acquisition + velocity-sampler warmup
            auto* te = sim_state->entity_registry().find(tid);
            auto* se = sim_state->entity_registry().find(sid);
            if (!te || !se || !se->is_unit()) continue;
            const auto& tv = static_cast<osc::sim::Unit*>(te)->tick_velocity();
            if (std::abs(tv.x) < 0.15f) continue;  // turnaround tick
            auto& su = static_cast<osc::sim::Unit&>(*se);
            for (osc::i32 i = 0; i < su.weapon_count(); ++i) {
                auto* w = su.get_weapon(i);
                if (!w || w->damage <= 0) continue;
                if (w->tick_aim_tick != sim_state->entity_registry().current_tick())
                    continue;
                leg_sum[leg] += w->tick_aim_position.x - te->position().x;
                leg_n[leg]++;
            }
        }
    }
    const double mean_p = leg_n[0] ? leg_sum[0] / leg_n[0] : 0.0;
    const double mean_m = leg_n[1] ? leg_sum[1] / leg_n[1] : 0.0;
    // The sign changes with the direction, so what is constant falls out and twice the lead
    // stays.
    const double k_ticks = (mean_p - mean_m) / (2.0 * kSpeed);
    // Most of the ticks have to count, and it must have crossed.
    const int min_samples = static_cast<int>((leg_ticks - 20) * 0.8);
    const double min_travel = 1.8 * kAmp;
    spdlog::info("[lead] L1: aim-target delta going +x {:.3f} over {} samples, "
                 "-x {:.3f} over {}; target travelled {:.1f}+{:.1f} ogrids -> "
                 "lead {:.3f} ticks (profile {})",
                 mean_p, leg_n[0], mean_m, leg_n[1], travelled[0],
                 travelled[1], k_ticks, osc::game_profile_name());
    if (leg_n[0] < min_samples || leg_n[1] < min_samples) {
        spdlog::error("[FAIL] lead L1: {}/{} aim samples per leg (need >= {}) "
                      "— the weapon never aimed, and no verdict follows from "
                      "nothing", leg_n[0], leg_n[1], min_samples);
        failures++;
    }
    if (travelled[0] < min_travel || travelled[1] < min_travel) {
        spdlog::error("[FAIL] lead L1: the target travelled {:.1f}/{:.1f} "
                      "ogrids of a {:.1f}-ogrid leg — VACUOUS, there is no "
                      "motion to lead",
                      travelled[0], travelled[1], 2.0 * kAmp);
        failures++;
    }
    if (leg_n[0] >= min_samples && leg_n[1] >= min_samples) {
        if (osc::game_profile() == osc::GameProfile::FafExe) {
            // FAF: the target has moved already, so nothing is added.
            if (std::abs(k_ticks) > 0.10) {
                spdlog::error("[FAIL] lead L1 (faf): the aim point leads a "
                              "freshly-updated target by {:.3f} ticks — "
                              "Aim.hook (in the exe since faf@3836) adds "
                              "the one-tick velocity ONLY to a STALE target "
                              "(entity+0x174 != sim tick). Ours should read "
                              "~0 here", k_ticks);
                failures++;
            }
        } else {
            // Vanilla: one tick, always.
            if (std::abs(k_ticks - 1.0) > 0.10) {
                spdlog::error("[FAIL] lead L1 (vanilla): the aim point leads a "
                              "crossing target by {:.3f} ticks — retail adds "
                              "exactly ONE tick of the target's velocity "
                              "(exe 0x638280), unconditionally", k_ticks);
                failures++;
            }
        }
    }

    sim_lua_state->do_string(
        "if __osc_ls and not __osc_ls:BeenDestroyed() then __osc_ls:Destroy() end\n"
        "if __osc_lt and not __osc_lt:BeenDestroyed() then __osc_lt:Destroy() end\n"
        "return true");
    lua_settop(gL, 0);
    sim_state->tick();

    if (failures == 0) {
        spdlog::info("[lead] RESULT: {} LeadTarget weapon entries of {} "
                     "censused; the one-tick velocity add reads {:.3f} ticks "
                     "on this profile",
                     w_lt, w_total, k_ticks);
        spdlog::info("[PASS] lead: the aim point's velocity compensation "
                     "matches this profile's engine");
    }
    return failures;
}

} // namespace osc::diagnostics
