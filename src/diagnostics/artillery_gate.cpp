/// `--artillery-test`: guns that fire in an arc.

#include "diagnostics/answer.hpp"
#include "diagnostics/gates.hpp"

#include "boot_context.hpp"
#include "core/types.hpp"
#include "diagnostics/integration_tests.hpp"
#include "lua/lua_state.hpp"
#include "map/terrain.hpp"
#include "sim/manipulator.hpp"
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
#include <cstdlib>
#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace osc::diagnostics {

/// Artillery: the aim, gravity, the ground in the way, the target's box and the reload have to
/// be right at once, and a fault in any of them looks the same: the shell lands somewhere else.
/// The guns come from the loaded blueprints.
int run_artillery_gates(const osc::BootContext& ctx) {
    auto& sim_lua_state = ctx.sim_lua_state;
    auto& sim_state = ctx.sim_state;
    if (!sim_lua_state || !sim_state || !sim_state->terrain()) {
        spdlog::error("[FAIL] artillery: no sim/terrain");
        return 1;
    }
    osc::test::watch_everything(*sim_state, 0); // most of these outrange sight
    lua_State* gL = sim_lua_state->raw();
    const auto* terrain = sim_state->terrain();
    int failures = 0;
    int fixture_failures = 0;

    // The guns, and an unarmed building with much health to shoot at.
    if (!ask(gL, script::gate_artillery_census)) {
        spdlog::error("[FAIL] artillery: blueprint scan failed");
        return 1;
    }

    auto str = [&](const char* chunk) {
        auto rr = sim_lua_state->do_string(chunk);
        std::string v = (rr && lua_type(gL, -1) == LUA_TSTRING)
                            ? lua_tostring(gL, -1) : "";
        lua_pop(gL, 1);
        return v;
    };
    auto num = [&](const char* chunk) {
        auto rr = sim_lua_state->do_string(chunk);
        osc::f32 v = rr ? static_cast<osc::f32>(lua_tonumber(gL, -1)) : -1.0f;
        lua_pop(gL, 1);
        return v;
    };

    // The map is cleared first: some of them reach 825 ogrids, and would shoot at whatever else
    // is there.
    sim_lua_state->do_string(R"(
        for _, brain in ArmyBrains or {} do
            for _, u in brain:GetListOfUnits(categories.ALLUNITS, false) do
                if u and not u:BeenDestroyed() then u:Destroy() end
            end
        end
        return true)");
    lua_settop(gL, 0);
    for (int i = 0; i < 3; i++) sim_state->tick();

    // And every tree, which stops shells.
    auto& artillery_registry = sim_state->entity_registry();
    const auto fixture_ids = artillery_registry.ordered_ids();
    unsigned removed_props = 0;
    for (const auto id : fixture_ids) {
        const auto* e = artillery_registry.find(id);
        if (e && !e->destroyed() && e->is_prop()) {
            artillery_registry.unregister_entity(id);
            ++removed_props;
        }
    }
    auto audit_prop_free = [&]() {
        unsigned remaining = 0;
        for (const auto id : artillery_registry.ordered_ids()) {
            const auto* e = artillery_registry.find(id);
            if (e && !e->destroyed() && e->is_prop()) ++remaining;
        }
        return remaining;
    };
    const auto initial_props = audit_prop_free();
    spdlog::info("[arty-lane] removedProps={} remainingProps={} population=all-live-map-props",
                 removed_props, initial_props);
    if (initial_props != 0) {
        spdlog::error("[FAIL] artillery fixture: lane is not prop-free");
        return 1;
    }

    const std::string dummy = str("return __osc_dummy");
    const int arty_count = static_cast<int>(num("return table.getn(__osc_arty)"));
    spdlog::info("[arty] discovered {} artillery blueprints; target dummy = {}",
                 arty_count, dummy.empty() ? "(none)" : dummy);
    if (dummy.empty() || arty_count == 0) {
        spdlog::error("[FAIL] artillery: nothing to test (arty={} dummy='{}')",
                      arty_count, dummy);
        return 1;
    }

    // Every gun there is, in the order of their names, since the order of __blueprints is not
    // the same in every version.
    std::vector<int> subjects;
    for (int i = 1; i <= arty_count; ++i) subjects.push_back(i);
    {
        std::vector<std::pair<std::string, int>> keyed;
        keyed.reserve(subjects.size());
        for (int i : subjects)
            keyed.emplace_back(
                str(("return __osc_arty[" + std::to_string(i) + "].unit").c_str()),
                i);
        std::sort(keyed.begin(), keyed.end());
        subjects.clear();
        std::string roster;
        for (const auto& [id, i] : keyed) {
            subjects.push_back(i);
            roster += (roster.empty() ? "" : " ") + id + "(" +
                      str(("return __osc_arty[" + std::to_string(i) + "].tier")
                              .c_str()) + ")";
        }
        spdlog::info("[arty] subjects ({} of {} discovered, sorted): {}",
                     subjects.size(), arty_count, roster);
    }

    // A place for the gun and one for the target, both dry and well inside the map, the wanted
    // distance apart, away from those used already, and with the ground between them below the
    // straight line. That asks more than retail's own test, so a gun that does not shoot is a
    // fault. The ground must not reach into the gun's body either, or a barrel at its side
    // could begin below the surface.
    std::vector<std::pair<osc::f32, osc::f32>> claimed;
    auto dry_pair = [&](osc::f32 span, osc::f32 sep, osc::f32 dist,
                        osc::f32 fp_x, osc::f32 fp_z, osc::f32 size_y,
                        osc::f32& ox, osc::f32& oz, osc::f32& otx) {
        const osc::f32 mw = static_cast<osc::f32>(terrain->map_width());
        const osc::f32 mh = static_cast<osc::f32>(terrain->map_height());
        constexpr osc::f32 kEdge = 24.0f;
        auto dry = [&](osc::f32 x, osc::f32 z) {
            for (osc::f32 d = -span; d <= span; d += span)
                if (terrain->get_terrain_height(x + d, z) <=
                    terrain->water_elevation() + 0.5f) return false;
            return true;
        };
        // From 2 ogrids above the ground at both ends.
        auto clear_line = [&](osc::f32 x, osc::f32 z, osc::f32 tx) {
            const osc::f32 y0 = terrain->get_terrain_height(x, z) + 2.0f;
            const osc::f32 y1 = terrain->get_terrain_height(tx, z) + 2.0f;
            const int steps = std::max(1, static_cast<int>(std::abs(tx - x)));
            for (int i = 1; i < steps; ++i) {
                const osc::f32 t = static_cast<osc::f32>(i) /
                                   static_cast<osc::f32>(steps);
                const osc::f32 px = x + (tx - x) * t;
                if (terrain->get_terrain_height(px, z) > y0 + (y1 - y0) * t)
                    return false;
            }
            return true;
        };
        // Below the top of its body everywhere (origin + SizeY).
        auto hull_clear = [&](osc::f32 x, osc::f32 z) {
            const osc::f32 y0 = terrain->get_terrain_height(x, z);
            const osc::f32 top = y0 + size_y;
            for (osc::f32 fz = z - fp_z * 0.5f; fz <= z + fp_z * 0.5f;
                 fz += 1.0f)
                for (osc::f32 fx = x - fp_x * 0.5f; fx <= x + fp_x * 0.5f;
                     fx += 1.0f)
                    if (terrain->get_terrain_height(fx, fz) > top)
                        return false;
            return true;
        };
        for (osc::f32 z = 40; z < mh - 40; z += 8)
            for (osc::f32 x = 40; x < mw - 40; x += 8) {
                for (const osc::f32 sign : {1.0f, -1.0f}) {
                    const osc::f32 tx = x + sign * dist;
                    if (tx < kEdge || tx > mw - kEdge) continue;
                    if (!dry(x, z) || !dry(tx, z)) continue;
                    if (!hull_clear(x, z)) continue;
                    bool ok = true;
                    for (const auto& c : claimed) {
                        const osc::f32 dx = c.first - x, dz = c.second - z;
                        if (std::sqrt(dx * dx + dz * dz) < sep) { ok = false; break; }
                    }
                    if (!ok || !clear_line(x, z, tx)) continue;
                    ox = x; oz = z; otx = tx;
                    claimed.emplace_back(x, z);
                    return true;
                }
            }
        return false;
    };

    // If the map has no such place the distance gets shorter. The log says how far it was.
    auto site_for = [&](osc::f32 want, osc::f32 floor_dist, osc::f32 fp_x,
                        osc::f32 fp_z, osc::f32 size_y, osc::f32& cx,
                        osc::f32& cz, osc::f32& tx, osc::f32& got) {
        for (const osc::f32 f : {1.0f, 0.75f, 0.5f, 0.35f, 0.25f}) {
            const osc::f32 d = std::max(want * f, floor_dist);
            if (dry_pair(8.0f, 40.0f, d, fp_x, fp_z, size_y, cx, cz, tx)) {
                got = d;
                return true;
            }
            if (d <= floor_dist) break;
        }
        return false;
    };

    int skipped = 0;
    for (int idx : subjects) {
        const std::string q = "return __osc_arty[" + std::to_string(idx) + "].";
        const std::string unit_id = str((q + "unit").c_str());
        const std::string tier = str((q + "tier").c_str());
        const osc::f32 range = num((q + "range").c_str());
        const osc::f32 minr = num((q + "minr").c_str());
        const osc::f32 bp_dmg = num((q + "dmg").c_str());
        const osc::f32 fp_x = num((q + "sizeX").c_str());
        const osc::f32 fp_z = num((q + "sizeZ").c_str());
        const osc::f32 size_y = num((q + "sizeY").c_str());
        // How far off a shell may land: by FiringRandomness at that distance, and DamageRadius.
        const osc::f32 frand = num((q + "frand").c_str());
        const osc::f32 dradius = num((q + "dradius").c_str());

        // 60 % of its range, as far as the map has room, and not below its smallest range.
        const osc::f32 map_span =
            std::min(static_cast<osc::f32>(terrain->map_width()),
                     static_cast<osc::f32>(terrain->map_height())) - 96.0f;
        osc::f32 want = std::min(range * 0.6f, map_span);
        want = std::max(want, minr + 10.0f);

        osc::f32 cx = 0, cz = 0, tx = 0, dist = 0;
        if (!site_for(want, minr + 10.0f, fp_x, fp_z, size_y, cx, cz, tx,
                      dist)) {
            spdlog::warn("[arty] {} ({}): no dry shooter/target pair with a "
                         "clear line, both on the map, at any distance from "
                         "{:.0f} down to {:.0f} ogrids — SKIPPED, not passed",
                         unit_id, tier, want, minr + 10.0f);
            ++skipped;
            continue;
        }
        const bool range_limited = dist < range * 0.6f;
        constexpr osc::f32 kDeg2Rad = 0.01745329252f;
        const osc::f32 landed_bound =
            std::tan(frand * kDeg2Rad) * dist * 2.0f + dradius + 2.0f;

        // The places are checked before the result is read.
        const osc::f32 mw = static_cast<osc::f32>(terrain->map_width());
        const osc::f32 mh = static_cast<osc::f32>(terrain->map_height());
        const bool on_map = tx >= 0 && tx <= mw && cx >= 0 && cx <= mw &&
                            cz >= 0 && cz <= mh;
        // For the log: how far the ground is below the top of its body.
        const osc::f32 g0 = terrain->get_terrain_height(cx, cz);
        osc::f32 footprint_rise = 0.0f;
        for (osc::f32 fz = cz - fp_z * 0.5f; fz <= cz + fp_z * 0.5f; fz += 1.0f)
            for (osc::f32 fx = cx - fp_x * 0.5f; fx <= cx + fp_x * 0.5f;
                 fx += 1.0f)
                footprint_rise = std::max(
                    footprint_rise, terrain->get_terrain_height(fx, fz) - g0);
        const bool hull_clear = footprint_rise <= size_y;
        spdlog::info("[arty] {} ({}) site shooter=({:.0f},{:.0f}) "
                     "target=({:.0f},{:.0f}) sep={:.0f} map={:.0f}x{:.0f} "
                     "onMap={} groundShooter={:.1f} groundTarget={:.1f} "
                     "footprintRise={:.2f} sizeY={:.1f} hullClear={}",
                     unit_id, tier, cx, cz, tx, cz, dist, mw, mh,
                     on_map ? "yes" : "NO", terrain->get_terrain_height(cx, cz),
                     terrain->get_terrain_height(tx, cz), footprint_rise,
                     size_y, hull_clear ? "yes" : "NO");
        if (!hull_clear) ++fixture_failures;
        // OSC_SLOPE_PROBE logs how steep the ground is around the gun and below it, beside the
        // MaxSlope of its footprint.
        static const bool slope_probe =
            std::getenv("OSC_SLOPE_PROBE") != nullptr;
        if (slope_probe) {
            const osc::f32 sz_x = num((q + "sizeX").c_str());
            const osc::f32 sz_z = num((q + "sizeZ").c_str());
            osc::f32 max_slope_patch = 0.0f, max_slope_foot = 0.0f;
            for (osc::f32 z = cz - 12.0f; z <= cz + 12.0f; z += 1.0f) {
                for (osc::f32 x = cx - 12.0f; x <= cx + 12.0f; x += 1.0f) {
                    const osc::f32 h = terrain->get_terrain_height(x, z);
                    const osc::f32 hx = terrain->get_terrain_height(x + 1.0f, z);
                    const osc::f32 hz = terrain->get_terrain_height(x, z + 1.0f);
                    max_slope_patch = std::max(
                        max_slope_patch,
                        std::max(std::fabs(hx - h), std::fabs(hz - h)));
                    const bool in_foot =
                        std::fabs(x - cx) <= sz_x * 0.5f &&
                        std::fabs(z - cz) <= sz_z * 0.5f;
                    if (in_foot)
                        max_slope_foot = std::max(
                            max_slope_foot,
                            std::max(std::fabs(hx - h), std::fabs(hz - h)));
                }
            }
            spdlog::info(
                "SLOPEPROBE {} size=({:.1f}x{:.1f}) footprint=({:.0f}x{:.0f}) "
                "maxSlopePerOgrid patch24={:.3f} withinFootprint={:.3f}",
                unit_id, sz_x, sz_z, std::ceil(sz_x), std::ceil(sz_z),
                max_slope_patch, max_slope_foot);
        }
        if (!on_map) {
            spdlog::error("[FAIL] artillery {} ({}): the phase's own fixture is "
                          "off the map (shooter {:.0f},{:.0f} target {:.0f},"
                          "{:.0f} on a {:.0f}x{:.0f} map). Nothing measured "
                          "here says anything about artillery.",
                          unit_id, tier, cx, cz, tx, cz, mw, mh);
            failures++;
            continue;
        }

        // One that moves stands on level ground, as one that is built does. What shoots nearly
        // straight up has its target beyond the arc of its barrel on a small slope (url0401,
        // from 2.9 degrees), and this asks about its shells.
        const osc::f32 pad = std::ceil(std::max(fp_x, fp_z)) + 2.0f;
        if (!ask(gL, script::gate_artillery_put_pair, unit_id, dummy, cx, cz, tx, pad)) {
            spdlog::error("[FAIL] artillery {}: setup failed", unit_id);
            failures++;
            continue;
        }

        // For the log: did it not fire, did the shell go elsewhere, or did it do no damage?
        const osc::u32 arty_id =
            static_cast<osc::u32>(num("return __osc_a:GetEntityId()"));
        auto& areg = sim_state->entity_registry();
        int fired_ticks = 0;
        // By blueprint, so that a shell and the pieces that it breaks into are not mixed up.
        std::map<std::string, std::set<osc::u32>> arty_created;
        // How near anything of a shot has come to the target. A shell may burst early and leave
        // the rest of the way to its pieces, so all count.
        osc::f32 closest_approach = -1.0f;
        std::string refusal = "(never sampled)";
        osc::f32 aim_pitch = 0, aim_goal_pitch = 0, aim_pitch_lo = 0,
                 aim_pitch_hi = 0;
        bool aim_on_target = false, have_manip = false;
        if (const auto props = audit_prop_free(); props != 0) {
            spdlog::error("[FAIL] artillery fixture {}: {} live props before firing",
                          unit_id, props);
            return 1;
        }
        osc::sim::set_impact_census(true);
        osc::sim::reset_impact_census();
        for (int i = 0; i < 1200; i++) {
            sim_state->tick();
            auto* ae = areg.find(arty_id);
            if (ae && !ae->destroyed() && ae->is_unit()) {
                for (const auto& w : static_cast<osc::sim::Unit*>(ae)->weapons()) {
                    if (!w) continue;
                    if (w->last_refusal == osc::sim::Weapon::FireRefusal::Fired)
                        ++fired_ticks;
                    else
                        refusal =
                            osc::sim::Weapon::refusal_name(w->last_refusal);
                    if (w->aim_manip) {
                        have_manip = true;
                        aim_pitch = w->aim_manip->pitch();
                        aim_goal_pitch = w->aim_manip->goal_pitch();
                        aim_on_target = w->aim_manip->on_target();
                        aim_pitch_lo = w->aim_manip->pitch_min();
                        aim_pitch_hi = w->aim_manip->pitch_max();
                    }
                }
            }
            for (const osc::u32 eid : areg.ordered_ids()) {
                auto* e = areg.find(eid);
                if (!e || !e->is_projectile() || e->destroyed()) continue;
                const auto p = e->position();
                if (std::abs(p.x - cx) > dist + 80.0f ||
                    std::abs(p.z - cz) > 80.0f)
                    continue;   // another phase's site
                arty_created[e->blueprint_id()].insert(eid);
                const osc::f32 dx = p.x - tx, dz = p.z - cz;
                const osc::f32 d = std::sqrt(dx * dx + dz * dz);
                closest_approach = closest_approach < 0.0f
                                       ? d
                                       : std::min(closest_approach, d);
            }
        }
        // A copy, because switching the count off empties it.
        const auto impact_census = osc::sim::impact_census();
        osc::sim::set_impact_census(false);
        int proj_seen = 0;
        for (const auto& [bp, ids] : arty_created) proj_seen += static_cast<int>(ids.size());
        // Of the pieces: how many had an impact, how many of those had an OnImpact, and how
        // many of those ran without an error. If one of these is less than the one before, the
        // test fails with that, because the damage alone would not show why.
        std::string frag_census;
        std::string chain_defect;
        for (const auto& [bp, ids] : arty_created) {
            if (bp.find("fragmentationsensor") == std::string::npos) continue;
            const auto& row = impact_census.count(bp) ? impact_census.at(bp)
                                                      : osc::sim::ImpactCensusRow{};
            const std::string name = bp.substr(bp.rfind('/') + 1);
            frag_census += (frag_census.empty() ? "" : " ") + name +
                           ":created=" + std::to_string(ids.size()) +
                           " impactEvents=" + std::to_string(row.events) +
                           " callableOnImpact=" + std::to_string(row.callable) +
                           " handled=" + std::to_string(row.handled);
            if (row.callable < row.events)
                chain_defect += (chain_defect.empty() ? "" : "; ") + name +
                                ": " + std::to_string(row.events) +
                                " impacted, " + std::to_string(row.callable) +
                                " callable OnImpact (script-class loss)";
            else if (row.handled < row.callable)
                chain_defect += (chain_defect.empty() ? "" : "; ") + name +
                                ": " + std::to_string(row.callable) +
                                " callable OnImpact, " +
                                std::to_string(row.handled) + " handled "
                                "(OnImpact raised)";
        }
        spdlog::info("[arty] {} ({}) firedTicks={} projectiles={} "
                     "lastRefusal={} aimPitch={:.1f} demanded={:.1f} "
                     "arc=[{:.0f},{:.0f}] onTarget={}{} "
                     "closest={:.1f} bound={:.1f}",
                     unit_id, tier, fired_ticks, proj_seen, refusal,
                     aim_pitch, aim_goal_pitch, aim_pitch_lo, aim_pitch_hi,
                     aim_on_target ? "yes" : "no",
                     have_manip ? "" : " (no aim controller)",
                     closest_approach, landed_bound);
        if (!frag_census.empty())
            spdlog::info("[arty] {} ({}) frag-census on {} salvo(es): {}",
                         unit_id, tier, fired_ticks, frag_census);

        const auto props_after_firing = audit_prop_free();
        spdlog::info("[arty-lane] {} remainingProps={} population=all-live-map-props beforeVerdict=1",
                     unit_id, props_after_firing);
        if (props_after_firing != 0) {
            spdlog::error("[FAIL] artillery fixture {}: a prop contaminated the firing lane",
                          unit_id);
            return 1;
        }
        const osc::f32 hp0 = num("return __osc_hp0");
        const osc::f32 hp1 = num("return __osc_t:GetHealth()");
        const osc::f32 dealt = hp0 - hp1;
        // What it was aiming at.
        const osc::f32 aimed_at_dummy = num(
            "local w = __osc_a:GetWeapon(1)\n"
            "if not w then return -1 end\n"
            "local t = w:GetCurrentTarget()\n"
            "if not t then return 0 end\n"
            "return (t == __osc_t) and 1 or 2");

        spdlog::info("[arty] {} ({}) range={:.0f} firing at {:.0f}{} bpDamage={:.0f}"
                     " -> target {:.0f} -> {:.0f} (dealt {:.0f}) aim={}",
                     unit_id, tier, range, dist,
                     range_limited ? " (MAP-LIMITED)" : "", bp_dmg, hp0, hp1,
                     dealt,
                     aimed_at_dummy == 1 ? "the test target"
                     : aimed_at_dummy == 2 ? "SOMETHING ELSE"
                     : aimed_at_dummy == 0 ? "nothing" : "unknown");

        // Taken away again, for these reach across the whole map.
        sim_lua_state->do_string(
            "if __osc_a and not __osc_a:BeenDestroyed() then __osc_a:Destroy() end\n"
            "if __osc_t and not __osc_t:BeenDestroyed() then __osc_t:Destroy() end\n"
            "return true");
        lua_settop(gL, 0);
        for (int i = 0; i < 3; i++) sim_state->tick();

        if (!chain_defect.empty()) {
            // The pieces first: a zero has another cause then.
            spdlog::error("[FAIL] artillery {} ({}): FRAGMENT CHAIN BROKEN — "
                          "{}",
                          unit_id, tier, chain_defect);
            failures++;
        } else if (dealt <= 0 && aimed_at_dummy == 2) {
            spdlog::error("[FAIL] artillery {} ({}): INCONCLUSIVE — it acquired "
                          "a target other than the one this phase created, so "
                          "the zero says nothing about artillery. Fix the gate, "
                          "not the engine.", unit_id, tier);
            failures++;
        } else if (dealt <= 0 && fired_ticks == 0) {
            // It has not fired.
            spdlog::error("[FAIL] artillery {} ({}): NEVER FIRED at a stationary "
                          "structure {:.0f} ogrids away — 0 firing ticks in "
                          "1,200, last refusal {}, barrel at {:.1f} deg against "
                          "an authored arc of [{:.0f},{:.0f}]. This is not a "
                          "ballistic or collision failure: the shot was never "
                          "taken. `AimNotOnTarget` here means the firing "
                          "solution demanded more elevation than "
                          "`TurretPitch +/- TurretPitchRange` allows, so the "
                          "turret pins at its limit and retail's fire-check "
                          "condition 5 never clears.",
                          unit_id, tier, dist, refusal, aim_pitch,
                          aim_pitch_lo, aim_pitch_hi);
            failures++;
        } else if (dealt <= 0) {
            spdlog::error("[FAIL] artillery {} ({}): fired on {} of 1,200 ticks "
                          "at a stationary structure {:.0f} ogrids away, put "
                          "{} projectiles in the air and dealt NO damage. The "
                          "high ballistic arc, the terrain sweep and the "
                          "target's collision box all have to agree for a shell "
                          "to land; this says at least one does not.",
                          unit_id, tier, fired_ticks, dist, proj_seen);
            failures++;
        } else if (fired_ticks > 0 && closest_approach >= 0.0f &&
                   closest_approach > landed_bound) {
            // Nothing of a shot came as near as the blueprint's own spread allows.
            spdlog::error("[FAIL] artillery {} ({}): NOTHING IN THE SHOT "
                          "CHAIN GOT INSIDE ITS AUTHORED SCATTER ENVELOPE — "
                          "closest approach {:.1f} ogrid(s) from the target "
                          "against a bound of {:.1f} (FiringRandomness {:.2f} "
                          "deg at {:.0f} ogrids + DamageRadius {:.1f}). It "
                          "dealt {:.0f} damage, so the draws landed — the "
                          "firing solution and the flight disagree.",
                          unit_id, tier, closest_approach, landed_bound,
                          frand, dist, dradius, dealt);
            failures++;
        } else {
            spdlog::info("[PASS] artillery {} ({}): {:.0f} damage delivered over "
                         "{:.0f} ogrids on a high arc", unit_id, tier, dealt, dist);
        }
    }

    // With how many were tested, or 15 without a place would look like a success.
    const int asserted = static_cast<int>(subjects.size()) - skipped;
    spdlog::info("[arty] asserted {} of {} discovered subjects ({} skipped for "
                 "want of a site), {} failed",
                 asserted, arty_count, skipped, failures);
    // None stands with the ground in its body.
    spdlog::info("[arty] fixture audit: {} of {} subjects stand with the "
                 "terrain below their hull top (footprintRise <= sizeY)",
                 asserted - fixture_failures, asserted);
    if (fixture_failures > 0) {
        spdlog::error("[FAIL] artillery fixture audit: {} subject(s) were "
                      "staged on ground rising into their own hull — the site "
                      "search must not hand a unit a site that buries its "
                      "muzzles",
                      fixture_failures);
        failures += fixture_failures;
    }
    if (failures == 0) spdlog::info("[PASS] artillery gates");
    else spdlog::error("[FAIL] artillery gates ({} failures)", failures);
    return failures == 0 ? 0 : 1;
}

} // namespace osc::diagnostics
