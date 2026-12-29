/// Aircraft and what shoots at them: `--aa-test`, `--airbuild-test`, `--aircrash-test`,
/// `--collider-test`.

#include "diagnostics/aa_contract_gate.hpp"
#include "diagnostics/answer.hpp"
#include "diagnostics/gates.hpp"

#include "boot_context.hpp"
#include "core/game_profile.hpp"
#include "core/math_types.hpp"
#include "core/types.hpp"
#include "lua/lua_state.hpp"
#include "map/terrain.hpp"
#include "sim/aa_stats.hpp"
#include "sim/bone_data.hpp"
#include "sim/manipulator.hpp"
#include "sim/sim_state.hpp"
#include "sim/unit.hpp"

extern "C" {
#include <lua.h>
}

#include <spdlog/fmt/fmt.h>
#include <spdlog/fmt/ranges.h>
#include <spdlog/spdlog.h>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <iterator>
#include <set>
#include <string>
#include <vector>

namespace osc::diagnostics {

/// Hit rate against aircraft: every Anti Air weapon of land units and buildings in one place,
/// and aircraft of eight speeds flown across it. AaStats notes each shot with the target's
/// speed and range: a gun that turns too slowly misses what is close and fast, a wrong aim
/// misses with range, whatever the speed.
/// 1. at least kMinFired shots;
/// 2. aircraft slower than 10 are hit at least kSlowMinRate of the time;
/// 3. all together at least kOverallMinRate.
int run_aa_gate(const osc::BootContext& ctx) {
    auto& sim_lua_state = ctx.sim_lua_state;
    auto& sim_state = ctx.sim_state;
    if (!sim_lua_state || !sim_state || !sim_state->terrain()) {
        spdlog::error("[FAIL] aa: no sim/terrain");
        return 1;
    }
    lua_State* gL = sim_lua_state->raw();
    auto* terrain = sim_state->terrain();
    int failures = 0;

    // Enough shots to say anything. The rates themselves are only logged; the aim, the turning
    // and the contact are what is checked.
    constexpr osc::u64 kMinFired = 200;
    constexpr osc::u64 kMinGroundFired = 500;
    constexpr osc::u64 kMinTraverseChecked = 40;
    constexpr osc::u64 kMinUnledNear = 300;

    auto& aa = osc::sim::AaStats::instance();
    aa.set_enabled();
    aa.reset();

    // -- Who takes part --
    const Answer who = ask(gL, script::gate_aa_census).logged("aa");
    std::vector<std::string> aa_units = pieces(who.text(0), ';');
    std::sort(aa_units.begin(), aa_units.end());

    struct AirRow { std::string id; double speed; };
    // "id=speed;id=speed", the slowest first
    const auto by_speed = [](const std::string& list) {
        std::vector<AirRow> rows;
        for (const std::string& row : pieces(list, ';')) {
            const std::size_t eq = row.find('=');
            if (eq != std::string::npos) rows.push_back({row.substr(0, eq), std::atof(row.c_str() + eq + 1)});
        }
        std::sort(rows.begin(), rows.end(), [](const AirRow& a, const AirRow& b) { return a.speed < b.speed; });
        return rows;
    };
    const std::vector<AirRow> air_roster = by_speed(who.text(1));
    const std::size_t aa_n = aa_units.size(), air_n = air_roster.size();
    const int naval_n = who.whole(2);
    spdlog::info("[aa] CENSUS: {} land/structure AA units ({} naval AA "
                 "excluded, stated not dropped), {} mobile air blueprints "
                 "in this corpus", aa_n, naval_n, air_n);
    if (aa_units.empty() || air_roster.size() < 8) {
        spdlog::error("[FAIL] aa: census found {} AA units and {} aircraft — "
                      "every assertion below would be vacuous",
                      aa_units.size(), air_roster.size());
        return 1;
    }

    // Eight aircraft, from the slowest to the fastest.
    std::vector<AirRow> flyers;
    for (int q = 0; q < 8; ++q) {
        const std::size_t idx =
            (air_roster.size() - 1) * static_cast<std::size_t>(q) / 7;
        const AirRow row = air_roster[idx];
        if (std::none_of(flyers.begin(), flyers.end(),
                         [&](const AirRow& f) { return f.id == row.id; }))
            flyers.push_back(row);
    }
    {
        std::string desc;
        for (const auto& f : flyers)
            desc += f.id + "(" + std::to_string(static_cast<int>(f.speed)) +
                    ") ";
        spdlog::info("[aa] FLYERS: {}", desc);
    }

    osc::f32 sx = 0, sz = 0;
    {
        const osc::f32 mw = static_cast<osc::f32>(terrain->map_width());
        const osc::f32 mh = static_cast<osc::f32>(terrain->map_height());
        bool found = false;
        for (osc::f32 z = 200; z < mh - 200 && !found; z += 16)
            for (osc::f32 x = 200; x < mw - 200 && !found; x += 16)
                if (terrain->get_terrain_height(x, z) >
                    terrain->water_elevation() + 1.0f) { sx = x; sz = z; found = true; }
        if (!found) {
            spdlog::error("[FAIL] aa: no dry site with a 200-ogrid margin");
            return 1;
        }
    }

    {
        sim_lua_state->do_string("rawset(_G, '__osc_aa', {})");
        int i = 0;
        for (const auto& id : aa_units) {
            const osc::f32 ux = sx + static_cast<osc::f32>(i % 5) * 12.0f - 24.0f;
            const osc::f32 uz = sz + static_cast<osc::f32>(i / 5) * 12.0f - 24.0f;
            const Answer added = ask(gL, script::gate_add_to_group, "__osc_aa", id, 1, ux, uz, 400000);
            if (!added) {
                spdlog::error("[FAIL] aa: cluster spawn raised: {}", added.error);
                return 1;
            }
            ++i;
        }
        ask(gL, script::gate_fill_stores, 1, 1e6, 1e7).logged("aa");
    }
    spdlog::info("[aa] STAGED: {} AA units at ({:.0f},{:.0f})",
                 aa_units.size(), sx, sz);

    // -- The flights --
    // Eight lines 10 ogrids apart. The aircraft change lines with every flight, and the
    // direction changes too. They have so much health that they live through it: this counts
    // hits, not kills.
    constexpr int kWaves = 8;
    constexpr int kWaveTicks = 200;
    constexpr int kTailTicks = 400;
    constexpr osc::f32 kLeg = 170.0f;
    for (int w = 0; w < kWaves; ++w) {
        sim_lua_state->do_string("rawset(_G, '__osc_flight', {})");
        for (int j = 0; j < static_cast<int>(flyers.size()); ++j) {
            const AirRow& row =
                flyers[static_cast<std::size_t>(j + w) % flyers.size()];
            const osc::f32 zline =
                sz - 35.0f + static_cast<osc::f32>(j) * 10.0f;
            const bool ltr = (w % 2) == 0;
            const osc::f32 x0 = ltr ? sx - kLeg : sx + kLeg;
            const osc::f32 x1 = ltr ? sx + kLeg : sx - kLeg;
            ask(gL, script::gate_add_to_group, "__osc_flight", row.id, 2, x0, zline, 200000, false, x1)
                .logged("aa");
        }
        for (int t = 0; t < kWaveTicks; ++t) sim_state->tick();
    }
    for (int t = 0; t < kTailTicks; ++t) sim_state->tick();

    // == Guns against ground units ==
    // The same shooters and targets, first standing still and then moving. Without the first
    // the second would say nothing: it could be that these weapons hit nothing at all. Far from
    // the other place, so that no anti-aircraft gun takes part.
    int ground_failures = 0;
    {
        // What is left of the aircraft goes first.
        sim_lua_state->do_string(
            "local b = GetArmyBrain(2)\n"
            "if b then for _, u in b:GetListOfUnits(categories.ALLUNITS, false) do\n"
            "  if u and not u:BeenDestroyed() then u:Destroy() end\n"
            "end end\n"
            "return true");
        lua_settop(gL, 0);

        // -- Who takes part --
        const Answer who_ground = ask(gL, script::gate_ground_fire_census).logged("aa");
        std::vector<std::string> gd_all = pieces(who_ground.text(0), ';');
        std::sort(gd_all.begin(), gd_all.end());
        const std::vector<AirRow> gt_roster = by_speed(who_ground.text(1));
        spdlog::info("[gnd] CENSUS: {} land/structure blueprints carry a "
                     "turreted direct-fire weapon; {} mobile land blueprints "
                     "have a MaxSpeed", gd_all.size(), gt_roster.size());
        if (gd_all.size() < 8 || gt_roster.size() < 6) {
            spdlog::error("[FAIL] gnd: census found {} shooters and {} land "
                          "targets — every assertion below would be vacuous",
                          gd_all.size(), gt_roster.size());
            return failures + 1;
        }

        // 24 of them, evenly spread over the list; the log says out of how many. The first 24
        // would be of one faction.
        constexpr std::size_t kShooters = 24;
        std::vector<std::string> shooters;
        for (std::size_t i = 0; i < kShooters && i < gd_all.size(); ++i)
            shooters.push_back(
                gd_all[gd_all.size() * i / std::min(kShooters, gd_all.size())]);
        shooters.erase(std::unique(shooters.begin(), shooters.end()),
                       shooters.end());

        // Six targets, from the slowest to the fastest.
        std::vector<AirRow> movers;
        for (int q = 0; q < 6; ++q) {
            const std::size_t idx =
                (gt_roster.size() - 1) * static_cast<std::size_t>(q) / 5;
            const AirRow row = gt_roster[idx];
            if (std::none_of(movers.begin(), movers.end(),
                             [&](const AirRow& m) { return m.id == row.id; }))
                movers.push_back(row);
        }
        {
            std::string desc;
            for (const auto& m : movers)
                desc += m.id + "(" + std::to_string(m.speed).substr(0, 4) + ") ";
            spdlog::info("[gnd] STAGING {} of {} shooters; targets: {}",
                         shooters.size(), gd_all.size(), desc);
        }

        // -- The place --
        // It has to be flat, or shells would hit the slope and not the target. The log says how
        // flat it is.
        osc::f32 gx = 0, gz = 0, g_relief = 0;
        {
            const osc::f32 mw = static_cast<osc::f32>(terrain->map_width());
            const osc::f32 mh = static_cast<osc::f32>(terrain->map_height());
            auto relief_at = [&](osc::f32 cx, osc::f32 cz, bool& dry) {
                osc::f32 lo = 1e9f, hi = -1e9f;
                dry = true;
                for (int i = -5; i <= 5; ++i)
                    for (int j = -3; j <= 3; ++j) {
                        const osc::f32 h = terrain->get_terrain_height(
                            cx + static_cast<osc::f32>(i) * 10.0f,
                            cz + static_cast<osc::f32>(j) * 8.0f);
                        if (h <= terrain->water_elevation() + 1.0f) dry = false;
                        lo = std::min(lo, h);
                        hi = std::max(hi, h);
                    }
                return hi - lo;
            };
            osc::f32 best = 1e9f;
            for (osc::f32 z = 120; z < mh - 120; z += 8)
                for (osc::f32 x = 120; x < mw - 120; x += 8) {
                    const osc::f32 dx = x - sx, dz = z - sz;
                    if (dx * dx + dz * dz < 250.0f * 250.0f) continue;
                    bool dry = false;
                    const osc::f32 r = relief_at(x, z, dry);
                    if (!dry || r >= best) continue;
                    best = r; gx = x; gz = z;
                }
            g_relief = best;
            if (best > 1e8f) {
                spdlog::error("[FAIL] gnd: no dry site 250 ogrids clear of the "
                              "air arm's cluster — the two phases would share "
                              "one population");
                return failures + 1;
            }
            spdlog::info("[gnd] SITE: ({:.0f},{:.0f}), relief {:.2f} ogrids "
                         "over the 100x48 staging box", gx, gz, g_relief);
            if (g_relief > 4.0f)
                spdlog::warn("[gnd] the flattest dry site on this map still "
                             "rises {:.2f} ogrids across the box; low-arc "
                             "shells will find the ground and the rate below "
                             "is a floor, not a clean measurement", g_relief);
        }

        {
            sim_lua_state->do_string("rawset(_G, '__osc_gd', {})");
            int i = 0;
            for (const auto& id : shooters) {
                const osc::f32 ux =
                    gx + static_cast<osc::f32>(i % 6) * 8.0f - 20.0f;
                const osc::f32 uz =
                    gz + static_cast<osc::f32>(i / 6) * 8.0f - 12.0f;
                const Answer added = ask(gL, script::gate_add_to_group, "__osc_gd", id, 1, ux, uz, 400000);
                if (!added) {
                    spdlog::error("[FAIL] gnd: shooter cluster raised: {}", added.error);
                    return failures + 1;
                }
                ++i;
            }
            ask(gL, script::gate_fill_stores, 1, 1e6, 1e7).logged("gnd");
        }
        spdlog::info("[gnd] STAGED: {} shooters at ({:.0f},{:.0f}), {:.0f} "
                     "ogrids from the air site", shooters.size(), gx, gz,
                     std::sqrt((gx - sx) * (gx - sx) + (gz - sz) * (gz - sz)));

        // -- Standing and moving --
        // Both on the same line and for the same time, so that only the movement differs.
        // SetFireState(1) is to hold fire: a target that shot back would be counted among the
        // shooters.
        constexpr int kPhaseTicks = 500;
        constexpr osc::f32 kLine = 14.0f;  // ogrids off the cluster's axis
        constexpr osc::f32 kGLeg = 45.0f;
        constexpr int kGWaves = 3;
        for (int phase = 0; phase < 2; ++phase) {
            aa.set_ground_phase(phase);
            for (int w = 0; w < kGWaves; ++w) {
                sim_lua_state->do_string("rawset(_G, '__osc_gt', {})");
                for (int j = 0; j < static_cast<int>(movers.size()); ++j) {
                    const AirRow& row =
                        movers[static_cast<std::size_t>(j + w) % movers.size()];
                    const osc::f32 tz =
                        gz + kLine + static_cast<osc::f32>(j % 3) * 6.0f;
                    const bool ltr = (w % 2) == 0;
                    const osc::f32 x0 = ltr ? gx - kGLeg : gx + kGLeg;
                    const osc::f32 x1 = ltr ? gx + kGLeg : gx - kGLeg;
                    // Those that stand still are spread along the line that the others drive.
                    const osc::f32 spawn_x =
                        phase == 0
                            ? gx - kGLeg +
                                  static_cast<osc::f32>(j) * (2.0f * kGLeg) /
                                      static_cast<osc::f32>(movers.size() - 1)
                            : x0;
                    if (phase == 0)
                        ask(gL, script::gate_add_to_group, "__osc_gt", row.id, 2, spawn_x, tz, 400000, true)
                            .logged("gnd");
                    else
                        ask(gL, script::gate_add_to_group, "__osc_gt", row.id, 2, spawn_x, tz, 400000, true, x1)
                            .logged("gnd");
                }
                for (int t = 0; t < kPhaseTicks; ++t) sim_state->tick();
                sim_lua_state->do_string(
                    "for _, u in __osc_gt do\n"
                    "  if u and not u:BeenDestroyed() then u:Destroy() end\n"
                    "end\n"
                    "return true");
                lua_settop(gL, 0);
                for (int t = 0; t < 30; ++t) sim_state->tick(); // resolve shots
            }
        }
        aa.set_ground_phase(-1);
    }

    aa.report();
    const osc::u64 fired = aa.fired();
    const osc::u64 hits = aa.hits();
    const double rate =
        fired ? static_cast<double>(hits) / static_cast<double>(fired) : 0.0;
    spdlog::info("[aa] RESULT: fired={} hits={} rate={:.3f} over {} AA units "
                 "x {} aircraft types x {} waves",
                 fired, hits, rate, aa_units.size(), flyers.size(), kWaves);

    if (fired < kMinFired) {
        spdlog::error("[FAIL] aa: DENOMINATOR — only {} shots at air targets "
                      "(need >= {}). A rate over this population would mean "
                      "nothing", fired, kMinFired);
        ++failures;
    }
    {
        osc::u64 sf = 0, sh = 0;
        for (int b = 0; b < 2; ++b) { // speed bands [0,5) and [5,10)
            const auto pr = aa.speed_band_counts(b);
            sf += pr.first;
            sh += pr.second;
        }
        const double srate =
            sf ? static_cast<double>(sh) / static_cast<double>(sf) : 0.0;
        spdlog::info("[aa] SLOW-BAND: fired={} hits={} rate={:.3f}", sf, sh,
                     srate);
    }
    for (bool air : {true, false}) {
        const auto& r = aa.aim_relation(air);
        spdlog::info("[aa] AIM-RELATION: {} unled launch solutions: checked={} mismatched={} max_error={}{}",
                     air ? "air" : "ground", r.checked, r.mismatched, r.max_error,
                     r.checked ? "" : " (no gun here writes LeadTarget = false)");
        if (r.mismatched != 0) {
            spdlog::error("[FAIL] aa: {} unled launch aim must equal native bone point + profile-conditional tick movement; checked={} mismatched={}",
                          air ? "air" : "ground", r.checked, r.mismatched);
            ++failures;
        }
        // The lead at rest, which is nearly all of them.
        const auto& led = aa.led_relation(air);
        spdlog::info("[aa] AIM-RELATION: {} led launch solutions: checked={} mismatched={} max_error={}",
                     air ? "air" : "ground", led.checked, led.mismatched, led.max_error);
        if (led.checked < kMinFired || led.mismatched != 0) {
            spdlog::error("[FAIL] aa: {} led launch aim must lie on the target's path, where it will be when the shot arrives; checked={} mismatched={}",
                          air ? "air" : "ground", led.checked, led.mismatched);
            ++failures;
        }
    }

    {
        // 1. The rate of the blueprint is that of the turret. The log says how many were
        // compared.
        osc::u64 checked = 0, mismatched = 0;
        auto& reg = sim_state->entity_registry();
        for (osc::u32 id : reg.ordered_ids()) {
            auto* e = reg.find(id);
            if (!e || e->destroyed() || !e->is_unit()) continue;
            auto* u = static_cast<osc::sim::Unit*>(e);
            for (const auto& wp : u->weapons()) {
                if (!wp) continue;
                const auto& w = *wp;
                if (!w.aim_manip) continue;
                const osc::f32 authored = w.aim_manip->yaw_speed();
                if (authored <= 0) continue; // "no traverse limit", by design
                // From the loaded blueprint, as weapon.lua hands it to SetFiringArc.
                const double bp_yaw = ask(gL, script::gate_turret_speed, u->blueprint_id(), w.label).number();
                if (bp_yaw < 0) continue; // no authored field: nothing to check
                ++checked;
                if (std::abs(bp_yaw - static_cast<double>(authored)) > 0.01) {
                    if (mismatched < 8)
                        spdlog::error("[FAIL] aa turret speed: {} '{}' traverses at "
                                      "{:.2f} deg/s but its blueprint authors "
                                      "TurretYawSpeed = {:.2f}. The shipped "
                                      "weapon.lua hands that field straight to "
                                      "SetFiringArc, so the two cannot differ",
                                      u->blueprint_id(), w.label, authored,
                                      bp_yaw);
                    ++mismatched;
                }
            }
        }
        spdlog::info("[aa] TRAVERSE: {} of {} live aim manipulators traverse "
                     "at exactly the TurretYawSpeed their blueprint authors",
                     checked - mismatched, checked);
        if (checked < kMinTraverseChecked) {
            spdlog::error("[FAIL] aa turret speed: only {} turreted weapons resolved "
                          "an aim manipulator (need >= {}; measured 85 vanilla "
                          "/ 131 FAF) — the traverse assertion would be "
                          "vacuous", checked, kMinTraverseChecked);
            ++failures;
        }
        if (mismatched > 0) ++failures;

        // 2. Is the turning too slow? Only logged.
        const auto over_all = aa.track_over_counts(true);
        const auto over_cross = aa.track_over_counts_band(true, 1);
        const auto refused = aa.track_refused_counts(true);
        const double over_rate =
            over_all.first
                ? static_cast<double>(over_all.second) / over_all.first
                : 0.0;
        const double cross_rate =
            over_cross.first
                ? static_cast<double>(over_cross.second) / over_cross.first
                : 0.0;
        spdlog::info("[aa] TRAVERSE-DEMAND: {} of {} tracking samples "
                     "({:.4f}) demanded a yaw rate above the authored "
                     "TurretYawSpeed; on the crossing band {} of {} ({:.4f}); "
                     "condition 5 declined on {} of {} (diagnostic)",
                     over_all.second, over_all.first, over_rate,
                     over_cross.second, over_cross.first, cross_rate,
                     refused.second, refused.first);
        if (over_all.first < 2000) {
            spdlog::error("[FAIL] aa tracking: only {} tracking samples — nothing "
                          "held a target long enough to measure a traverse "
                          "against", over_all.first);
            ++failures;
        }
    }

    // == Guns against ground units: the result ==
    {
        const auto st = aa.ground_phase_counts(0);
        const auto mv = aa.ground_phase_counts(1);
        const double st_rate =
            st.first ? static_cast<double>(st.second) / st.first : 0.0;
        const double mv_rate =
            mv.first ? static_cast<double>(mv.second) / mv.first : 0.0;
        const auto g_over = aa.track_over_counts(false);
        const auto g_ref = aa.track_refused_counts(false);
        spdlog::info("[gnd] RESULT: stationary {}/{} = {:.3f}; moving {}/{} = "
                     "{:.3f}; tracking samples {} of which {} demanded more "
                     "yaw than authored and {} were declined by condition 5",
                     st.second, st.first, st_rate, mv.second, mv.first, mv_rate,
                     g_over.first, g_over.second, g_ref.second);
        if (st.first < kMinGroundFired || mv.first < kMinGroundFired) {
            spdlog::error("[FAIL] shots at the ground: too few, {} stationary and {} "
                          "moving shots (need >= {} each). A hit rate over "
                          "this population would mean nothing",
                          st.first, mv.first, kMinGroundFired);
            ++ground_failures;
        }
    }

    // == Only logged ==
    // A curve for straight flight, without acceleration, turning and air bursts. It says
    // nothing about single hits.
    {
        osc::u64 near_f = 0, near_h = 0;
        for (int b = 0; b < 2; ++b) { // bins [0, 0.5) and [0.5, 1.0)
            for (bool air : {true, false}) {
                const auto pr = aa.unled_counts(air, b);
                near_f += pr.first;
                near_h += pr.second;
            }
        }
        std::string curve;
        for (int b = 0; b < osc::sim::AaStats::kUnledBins; ++b) {
            const auto a = aa.unled_counts(true, b);
            const auto g = aa.unled_counts(false, b);
            const osc::u64 f = a.first + g.first, h = a.second + g.second;
            if (f == 0) continue;
            curve += fmt::format("{:.1f}:{}/{} ", 0.5 * b, h, f);
        }
        const double near_rate =
            near_f ? static_cast<double>(near_h) / near_f : 0.0;
        spdlog::info("[aa] UNLED-CURVE (hit rate by predicted un-led miss in "
                     "target half-widths, moving targets only): {}— near band "
                     "(<1 half-width) {}/{} = {:.3f}",
                     curve, near_h, near_f, near_rate);
        if (near_f < kMinUnledNear) {
            spdlog::error("[FAIL] aa curve: only {} shots landed in the "
                          "near band (need >= {}) — the curve population "
                          "is too small to interpret", near_f, kMinUnledNear);
            ++failures;
        }
    }
    // Afterwards, so that they do not count in the numbers above.
    failures += run_aa_contract_controls();

    failures += ground_failures;

    if (failures == 0)
        spdlog::info("[PASS] aa: diagnostic hit rate {:.3f} over {} shots; "
                     "aim, traverse, stationary-contact and height-burst relations clean", rate,
                     fired);
    return failures;
}

/// An aircraft being built stays on the pad. It hangs from the factory's build bone until the
/// script lets go of it (FinishBuildThread). First: there is one, it is seen while it is being
/// built, and it is finished.
int run_airbuild_gate(const osc::BootContext& ctx) {
    auto& sim_lua_state = ctx.sim_lua_state;
    auto& sim_state = ctx.sim_state;
    if (!sim_lua_state || !sim_state || !sim_state->terrain()) {
        spdlog::error("[FAIL] airbuild: no sim/terrain");
        spdlog::info("Airbuild test: 0/1 passed");
        return 1;
    }
    lua_State* gL = sim_lua_state->raw();
    int pass = 0, fail = 0;
    auto report = [&](bool ok, const std::string& msg) {
        if (ok) { pass++; spdlog::info("[PASS] {}", msg); }
        else    { fail++; spdlog::error("[FAIL] {}", msg); }
    };
    auto verdict = [&]() {
        spdlog::info("Airbuild test: {}/{} passed", pass, pass + fail);
        return fail == 0 ? 0 : 1;
    };

    // The UEF air factory and scout. The bone is 'Attachpoint' in both games.
    const char* kFactory = "ueb0102";
    const char* kProduct = "uea0101";
    const osc::f32 fx = 300.0f, fz = 420.0f;
    if (!ask(gL, script::gate_put_unit, "__osc_ab", kFactory, 1, fx, fz, 1e6).id()) {
        spdlog::error("[FAIL] airbuild: could not create {}", kFactory);
        return verdict();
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
        spdlog::error("[FAIL] airbuild: the factory is not in the registry — "
                      "nothing was measured");
        return verdict();
    }
    const auto fac_pos = sim_state->entity_registry().find(fac_id)->position();

    // A rally point, so that it has somewhere to fly.
    const osc::f32 rx = fx + 120.0f, rz = fz + 120.0f;
    if (!ask(gL, script::gate_airbuild_order, kProduct, rx, rz)) {
        spdlog::error("[FAIL] airbuild: IssueBuildFactory raised");
        return verdict();
    }

    // How far it is from the pad and how high, at every tick until 200 ticks after it is
    // finished. Measured from the bone of the blueprint.
    osc::i32 build_bone = 0;
    if (auto* fbe = sim_state->entity_registry().find(fac_id)) {
        if (auto* bd = fbe->bone_data()) {
            const osc::i32 idx = bd->find_bone("Attachpoint");
            if (idx >= 0) build_bone = idx;
        }
    }

    osc::u32 prod_id = 0;
    osc::u64 building_ticks = 0, after_ticks = 0, attached_ticks = 0;
    double worst_bone_sep = 0.0;
    double worst_build_drift = 0.0, worst_build_alt = 0.0;
    double drift_at_completion = 0.0;
    double worst_after_move = 0.0;
    bool completed = false;
    osc::u32 completion_tick = 0;
    osc::Vector3 pos_at_completion{};
    // Halfway it is taken off the bone, as the scripts do now and then: unfinished and hanging
    // from nothing, it still must not fly.
    osc::u64 detached_build_ticks = 0;
    double worst_detached_build_drift = 0.0;
    bool detached_early = false;
    osc::Vector3 pos_at_detach{};
    for (osc::u32 t = 0; t < 2000; ++t) {
        sim_state->tick();
        if (!prod_id) {
            sim_state->entity_registry().for_each([&](osc::sim::Entity& e) {
                if (prod_id || !e.is_unit() || e.destroyed()) return;
                auto& u = static_cast<osc::sim::Unit&>(e);
                if (u.blueprint_id() == kProduct && u.army() == 0)
                    prod_id = e.entity_id();
            });
            if (!prod_id) continue;
        }
        auto* pe = sim_state->entity_registry().find(prod_id);
        if (!pe || pe->destroyed() || !pe->is_unit()) break;
        auto& pu = static_cast<osc::sim::Unit&>(*pe);
        const auto& p = pu.position();
        const double dx = p.x - fac_pos.x, dz = p.z - fac_pos.z;
        const double drift = std::sqrt(dx * dx + dz * dz);
        if (pu.is_being_built()) {
            building_ticks++;
            // The script attaches it. If it has not, the engine cannot be blamed.
            if (pu.parent_entity_id() == fac_id) {
                attached_ticks++;
                // It has to be where the bone is, in height as well.
                auto* fpe2 = sim_state->entity_registry().find(fac_id);
                if (fpe2) {
                    const auto b =
                        osc::sim::entity_bone_world_position(*fpe2, build_bone);
                    const double sx = p.x - b.x, sy = p.y - b.y,
                                 sz = p.z - b.z;
                    worst_bone_sep = std::max(
                        worst_bone_sep, std::sqrt(sx * sx + sy * sy + sz * sz));
                }
            }
            worst_build_drift = std::max(worst_build_drift, drift);
            worst_build_alt =
                std::max<double>(worst_build_alt, pu.current_altitude());
            if (!detached_early && building_ticks >= 30 &&
                pu.parent_entity_id() != 0) {
                if (auto* fpe = sim_state->entity_registry().find(fac_id))
                    fpe->remove_child(prod_id);
                pu.clear_parent();
                detached_early = true;
                pos_at_detach = p;
            } else if (detached_early) {
                detached_build_ticks++;
                const double ddx = p.x - pos_at_detach.x;
                const double ddz = p.z - pos_at_detach.z;
                worst_detached_build_drift =
                    std::max(worst_detached_build_drift,
                             std::sqrt(ddx * ddx + ddz * ddz));
            }
        } else {
            if (!completed) {
                completed = true;
                completion_tick = t;
                drift_at_completion = drift;
                pos_at_completion = p;
            }
            after_ticks++;
            const double ax = p.x - pos_at_completion.x;
            const double az = p.z - pos_at_completion.z;
            worst_after_move =
                std::max(worst_after_move, std::sqrt(ax * ax + az * az));
            if (after_ticks >= 200) break;
        }
    }

    spdlog::info("[airbuild] product '{}' entity #{}: {} ticks under "
                 "construction ({} of them attached to the factory's build "
                 "bone by the shipped Lua, before this fixture detached it "
                 "for Test 6), worst drift from the pad {:.2f} "
                 "ogrids, worst altitude {:.2f}; completed={} at tick {} "
                 "(drift {:.2f}); afterwards it moved {:.2f} ogrids in {} ticks",
                 kProduct, prod_id, building_ticks, attached_ticks,
                 worst_build_drift, worst_build_alt, completed ? "yes" : "NO",
                 completion_tick, drift_at_completion, worst_after_move,
                 after_ticks);
    spdlog::info("[airbuild] detached-while-unfinished: {} ticks with no "
                 "parent and is_being_built() still true, worst drift {:.2f} "
                 "ogrids from the detach point",
                 detached_build_ticks, worst_detached_build_drift);
    spdlog::info("[airbuild] attachment: build bone index {} ('Attachpoint'), "
                 "worst 3D separation between the product and that bone while "
                 "attached {:.2f} ogrids",
                 build_bone, worst_bone_sep);

    report(prod_id != 0 && building_ticks > 0,
           fmt::format("Test 1: the factory actually started an aircraft "
                       "— product #{} observed for {} ticks with "
                       "is_being_built() true (denominator; a zero here makes "
                       "Test 3 vacuous)",
                       prod_id, building_ticks));
    if (prod_id == 0 || building_ticks == 0) return verdict();

    report(completed,
           fmt::format("Test 2: construction COMPLETED, so the gate "
                       "measured a whole build rather than a truncated one "
                       "({} ticks building, {} after)",
                       building_ticks, after_ticks));

    // On the pad: half the diagonal of the factory's footprint.
    auto* fe2 = sim_state->entity_registry().find(fac_id);
    double pad = 8.0;
    if (fe2 && fe2->is_unit()) {
        auto& fu = static_cast<osc::sim::Unit&>(*fe2);
        const double sx = fu.footprint_size_x(), sz = fu.footprint_size_z();
        if (sx > 0 && sz > 0) pad = 0.5 * std::sqrt(sx * sx + sz * sz);
    }
    report(worst_build_drift <= pad,
           fmt::format("Test 3: the aircraft stayed on the pad for the "
                       "whole build — worst horizontal drift {:.2f} ogrids "
                       "against a {:.2f}-ogrid pad radius ({}x{} footprint)",
                       worst_build_drift, pad,
                       fe2 && fe2->is_unit()
                           ? static_cast<osc::sim::Unit&>(*fe2).footprint_size_x()
                           : 0,
                       fe2 && fe2->is_unit()
                           ? static_cast<osc::sim::Unit&>(*fe2).footprint_size_z()
                           : 0));

    // And exactly at the bone, not above it at its flying height.
    report(attached_ticks > 0,
           fmt::format("Test 4: the shipped Lua's AttachBoneTo actually "
                       "reached the engine — {} attached ticks (denominator "
                       "for Test 5; a zero would mean BuildingState never ran)",
                       attached_ticks));
    report(attached_ticks > 0 && worst_bone_sep <= 0.5,
           fmt::format("Test 5: while attached, the product's transform "
                       "WAS the factory's build bone — worst 3D separation "
                       "{:.2f} ogrids over {} ticks",
                       worst_bone_sep, attached_ticks));

    // Afterwards it has to fly.
    report(worst_after_move > pad,
           fmt::format("Test 6: once finished it LEFT the pad — moved "
                       "{:.2f} ogrids in {} ticks after completion (a gate that "
                       "omitted this would pass on an engine that never moves "
                       "an aircraft)",
                       worst_after_move, after_ticks));

    report(detached_early && detached_build_ticks > 0,
           fmt::format("Test 7: the fixture reached the detached-and-"
                       "unfinished state — {} ticks of it (denominator for "
                       "Test 8)", detached_build_ticks));
    report(detached_build_ticks > 0 && worst_detached_build_drift <= pad,
           fmt::format("Test 8: an unfinished aircraft with NO parent "
                       "still did not fly — worst drift {:.2f} ogrids over {} "
                       "ticks against a {:.2f}-ogrid pad radius",
                       worst_detached_build_drift, detached_build_ticks, pad));

    // And the factory has to go on. FAF's holds itself busy until the product has left by its
    // own size, so if one did not leave there would never be a second. Two more, without a
    // rally point; a hook of our own counts whether the scripts come to that loop.
    ask(gL, script::gate_airbuild_two_more).logged("airbuild");
    std::set<osc::u32> seen_products;
    for (osc::u32 t = 0; t < 1200; ++t) {
        sim_state->tick();
        sim_state->entity_registry().for_each([&](osc::sim::Entity& e) {
            if (!e.is_unit() || e.destroyed()) return;
            auto& u = static_cast<osc::sim::Unit&>(e);
            if (u.blueprint_id() == kProduct && u.army() == 0 &&
                !u.is_being_built())
                seen_products.insert(e.entity_id());
        });
        if (seen_products.size() >= 3) break;
    }
    std::string rolloff_runs = "?";
    if (sim_lua_state->do_string("return tostring(__osc_ab_rolloff)") &&
        lua_isstring(gL, -1))
        rolloff_runs = lua_tostring(gL, -1);
    lua_settop(gL, 0);
    spdlog::info("[airbuild] roll-off: FactoryUnit:RolloffBody entered {} "
                 "time(s) on this factory while producing {} more aircraft",
                 rolloff_runs, seen_products.size());
    report(seen_products.size() >= 3,
           fmt::format("Test 9: the build pad CLEARS with no rally "
                       "point set, so the factory keeps producing — {} "
                       "completed aircraft after two more orders (1 from the "
                       "first half of this gate + 2 here). Fewer means "
                       "RolloffBody is spinning on d=0.00 and the factory is "
                       "wedged on its own pad",
                       seen_products.size()));

    sim_lua_state->do_string("__osc_ab = nil return true");
    lua_settop(gL, 0);
    return verdict();
}

/// An aircraft that is shot down reaches the ground, once, and is gone then. The scripts get
/// out of the fall only by AirUnit.OnImpact, so the engine has to call it. Three crashes: a
/// plain one, one that is killed again while it falls, and one into water.
int run_aircrash_gate(const osc::BootContext& ctx) {
    auto& sim_lua_state = ctx.sim_lua_state;
    auto& sim_state = ctx.sim_state;
    if (!sim_lua_state || !sim_state || !sim_state->terrain()) {
        spdlog::error("[FAIL] aircrash: no sim/terrain");
        spdlog::info("Aircrash test: 0/1 passed");
        return 1;
    }
    auto* terrain = sim_state->terrain();
    lua_State* gL = sim_lua_state->raw();
    int pass = 0, fail = 0;
    auto report = [&](bool ok, const std::string& msg) {
        if (ok) { pass++; spdlog::info("[PASS] {}", msg); }
        else    { fail++; spdlog::error("[FAIL] {}", msg); }
    };
    auto verdict = [&]() {
        spdlog::info("Aircrash test: {}/{} passed", pass, pass + fail);
        return fail == 0 ? 0 : 1;
    };

    for (int t = 0; t < 10; ++t) sim_state->tick();

    // The deepest water of the map, by a coarse search.
    osc::f32 wx = 0, wz = 0;
    double best_depth = 0.0;
    const osc::f32 water_y = terrain->water_elevation();
    for (osc::f32 sx = 40.0f; sx < 980.0f; sx += 20.0f) {
        for (osc::f32 sz = 40.0f; sz < 980.0f; sz += 20.0f) {
            const double d = water_y - terrain->get_terrain_height(sx, sz);
            if (d > best_depth) { best_depth = d; wx = sx; wz = sz; }
        }
    }

    // One for each; uea0102 is in both games.
    const char* kAir = "uea0102";
    struct Case {
        const char* name;
        osc::f32 x, z;
        bool second_death;   ///< inject a second Kill + DamageArea mid-fall
        bool over_water;
    };
    const Case kCases[] = {
        {"control (land)",              280.0f, 280.0f, false, false},
        {"SECOND DEATH mid-fall (land)", 340.0f, 280.0f, true,  false},
        {"water impact",                 wx,     wz,    false, true},
    };

    struct Result {
        bool created = false;
        bool aloft_at_kill = false;
        bool descended = false;
        bool impacted = false;
        bool torn_down = false;
        double start_h = 0, end_h = 0;
        osc::u32 ticks_to_rest = 0;
        osc::u32 second_deaths = 0;
    };
    std::vector<Result> results(std::size(kCases));

    for (size_t ci = 0; ci < std::size(kCases); ++ci) {
        const auto& cse = kCases[ci];
        auto& res = results[ci];
        if (cse.over_water && best_depth <= 1.0) {
            spdlog::info("[aircrash] '{}': this map has no water deeper than "
                         "{:.2f} ogrids — fixture not run", cse.name,
                         best_depth);
            continue;
        }
        // Higher than it flies, so that the fall takes a while. DestroyNoFallRandomChance = 1,
        // because otherwise vanilla blows every second one up in the air by chance. FAF does
        // not read it.
        if (!ask(gL, script::gate_put_aircraft, kAir, cse.x, cse.z)) {
            spdlog::error("[aircrash] '{}': setup raised", cse.name);
            continue;
        }

        osc::u32 id = 0;
        sim_state->entity_registry().for_each([&](osc::sim::Entity& e) {
            if (!e.is_unit() || e.destroyed()) return;
            auto& u = static_cast<osc::sim::Unit&>(e);
            if (u.blueprint_id() == kAir && u.army() == 0 && !u.is_killed())
                id = std::max(id, e.entity_id());
        });
        if (!id) {
            spdlog::error("[aircrash] '{}': the aircraft was not created",
                          cse.name);
            continue;
        }
        res.created = true;

        auto height_of = [&](const osc::sim::Entity& e) {
            const auto& p = e.position();
            return static_cast<double>(p.y) -
                   terrain->get_surface_height(p.x, p.z);
        };
        if (auto* e0 = sim_state->entity_registry().find(id)) {
            res.start_h = height_of(*e0);
            res.aloft_at_kill = res.start_h > 5.0;
        }

        if (!sim_lua_state->do_string("__osc_ac:Kill() return true")) {
            spdlog::error("[aircrash] '{}': Kill raised", cse.name);
        }
        lua_settop(gL, 0);

        // 600 ticks are far more than the fall takes.
        double prev_h = res.start_h;
        double last_h = res.start_h;
        for (osc::u32 t = 0; t < 600; ++t) {
            sim_state->tick();
            auto* e = sim_state->entity_registry().find(id);
            // Where it was when it was gone. 0 would count as on the ground.
            if (!e || e->destroyed()) {
                res.torn_down = true;
                res.ticks_to_rest = t;
                break;
            }
            const double h = height_of(*e);
            last_h = h;
            if (h < prev_h - 0.01) res.descended = true;
            prev_h = h;
            if (e->is_unit()) {
                auto& u = static_cast<osc::sim::Unit&>(*e);
                if (u.ground_impact_dispatched()) res.impacted = true;
                // Killed again in the air, by a second Kill and by damage in an area.
                if (cse.second_death && t >= 1 && t <= 12 && !res.impacted &&
                    h > 2.0) {
                    res.second_deaths++;
                    sim_lua_state->do_string(
                        "if __osc_ac then __osc_ac:Kill() end return true");
                    lua_settop(gL, 0);
                    const auto& p = e->position();
                    sim_lua_state->do_string(
                        fmt::format("DamageArea(__osc_ac, {{ {}, {}, {} }}, 8, "
                                    "5000, 'Normal', true) return true",
                                    p.x, p.y, p.z).c_str());
                    lua_settop(gL, 0);
                }
            }
            res.ticks_to_rest = t;
        }
        res.end_h = last_h;
        sim_lua_state->do_string("rawset(_G, '__osc_ac', nil) return true");
        lua_settop(gL, 0);

        spdlog::info("[aircrash] '{}': created={} aloftAtKill={} startH={:.2f} "
                     "descended={} impacted={} tornDown={} endH={:.2f} "
                     "ticks={} secondDeathsInjected={}",
                     cse.name, res.created, res.aloft_at_kill, res.start_h,
                     res.descended, res.impacted, res.torn_down, res.end_h,
                     res.ticks_to_rest, res.second_deaths);
    }

    // First: there was one, and it was in the air.
    const bool water_ran = results[2].created;
    report(results[0].created && results[0].aloft_at_kill &&
               results[1].created && results[1].aloft_at_kill,
           fmt::format("Test 1: both land fixtures existed and were "
                       "AIRBORNE when killed — start heights {:.2f} and {:.2f} "
                       "ogrids (denominator)",
                       results[0].start_h, results[1].start_h));
    report(results[1].second_deaths > 0,
           fmt::format("Test 2: the second-death hypothesis was actually "
                       "exercised — {} extra Kill+DamageArea events delivered "
                       "while the aircraft was still falling (denominator; a "
                       "zero here makes Test 4 vacuous)",
                       results[1].second_deaths));

    // It has to reach the ground. Not by OnImpact alone, since vanilla may destroy it earlier.
    // None may hang in the air.
    report(results[0].descended && results[0].end_h <= 1.0 &&
               results[0].torn_down,
           fmt::format("Test 3: the control crash came DOWN and was "
                       "torn down — descended={} impacted={} tornDown={} in {} "
                       "ticks, last seen {:.2f} ogrids above the surface "
                       "(started at {:.2f})",
                       results[0].descended, results[0].impacted,
                       results[0].torn_down, results[0].ticks_to_rest,
                       results[0].end_h, results[0].start_h));

    report(results[1].descended && results[1].torn_down,
           fmt::format("Test 4: an aircraft that 'dies again' mid-fall "
                       "STILL falls and is torn down — descended={} "
                       "impacted={} tornDown={} after {} injected second "
                       "deaths",
                       results[1].descended, results[1].impacted,
                       results[1].torn_down, results[1].second_deaths));

    report(results[1].end_h <= 1.0,
           fmt::format("Test 5: and it did not FREEZE IN MID-AIR — it "
                       "was last seen {:.2f} ogrids above the surface, having "
                       "started at {:.2f}",
                       results[1].end_h, results[1].start_h));

    // If there is no water that must show.
    report(water_ran && results[2].aloft_at_kill,
           fmt::format("Test 6: a water fixture ran — deepest cell "
                       "found {:.2f} ogrids under the water line at "
                       "({:.0f},{:.0f}), aircraft start height {:.2f} "
                       "(denominator)",
                       best_depth, wx, wz, results[2].start_h));
    report(!water_ran || (results[2].descended && results[2].torn_down &&
                          results[2].end_h <= 1.0),
           fmt::format("Test 7: an aircraft that crashes into "
                       "WATER comes down to the surface and is torn down — "
                       "descended={} impacted={} tornDown={} lastH={:.2f}",
                       results[2].descended, results[2].impacted,
                       results[2].torn_down, results[2].end_h));

    return verdict();
}

/// CreateCollisionDetector reports a bone once each time it goes under the surface (Moho
/// 0x10221380). A falling UAA0310 does 1000 damage for each call on eight bones, so one that
/// repeats would do 8000 a tick. With a real one, whose function is wrapped and not replaced.
/// First: the bones were below the surface.
int run_collider_gate(const osc::BootContext& ctx) {
    auto& sim_lua_state = ctx.sim_lua_state;
    auto& sim_state = ctx.sim_state;
    if (!sim_lua_state || !sim_state || !sim_state->terrain()) {
        spdlog::error("[FAIL] collider: no sim/terrain");
        spdlog::info("Collider test: 0/1 passed");
        return 1;
    }
    auto* terrain = sim_state->terrain();
    lua_State* gL = sim_lua_state->raw();
    int pass = 0, fail = 0;
    auto report = [&](bool ok, const std::string& msg) {
        if (ok) { pass++; spdlog::info("[PASS] {}", msg); }
        else    { fail++; spdlog::error("[FAIL] {}", msg); }
    };
    auto num = [&](const char* chunk) -> double {
        auto r = sim_lua_state->do_string(chunk);
        double v = r ? lua_tonumber(gL, -1) : -1.0;
        lua_settop(gL, 0);
        return v;
    };
    auto str = [&](const char* chunk) -> std::string {
        auto r = sim_lua_state->do_string(chunk);
        std::string v = (r && lua_type(gL, -1) == LUA_TSTRING)
                            ? lua_tostring(gL, -1) : "";
        lua_settop(gL, 0);
        return v;
    };

    for (int t = 0; t < 10; ++t) sim_state->tick();

    // The highest ground, because over water the surface is the water (Moho 0x1022144c).
    osc::f32 sx = 0, sz = 0;
    double best_h = -1e9;
    for (osc::f32 px = 40.0f; px < 980.0f; px += 20.0f) {
        for (osc::f32 pz = 40.0f; pz < 980.0f; pz += 20.0f) {
            const double h = terrain->get_terrain_height(px, pz);
            if (h > best_h) { best_h = h; sx = px; sz = pz; }
        }
    }
    const osc::f32 ground = terrain->get_terrain_height(sx, sz);
    spdlog::info("[collider] site ({:.0f},{:.0f}) terrain={:.2f} water={} @{:.2f}"
                 " profile={}", sx, sz, ground, terrain->has_water(),
                 terrain->water_elevation(), osc::game_profile_name());

    // The bones that its script names. If they are renamed the test fails.
    static const char* const kBones[] = {
        "Left_Turret01_Muzzle",   "Right_Turret01_Muzzle",
        "Left_Turret02_WepFocus", "Right_Turret02_WepFocus",
        "Left_Turret03_Muzzle",   "Right_Turret03_Muzzle",
        "Attachpoint01",          "Attachpoint02",
    };
    constexpr int kNBones = 8;
    constexpr int kTicksPerArm = 30;
    const osc::u64 want_samples =
        static_cast<osc::u64>(kNBones) * static_cast<osc::u64>(kTicksPerArm);

    const Answer watching = ask(gL, script::gate_collider_watch, sx, ground + 60.0f, sz,
                                fmt::format("{}", fmt::join(kBones, ";")));
    if (!watching) {
        spdlog::error("[FAIL] collider: fixture setup raised: {}", watching.error);
        spdlog::info("Collider test: 0/1 passed");
        return 1;
    }

    osc::sim::Unit* czar = nullptr;
    osc::sim::Unit* czar2 = nullptr;
    sim_state->entity_registry().for_each([&](osc::sim::Entity& e) {
        if (!e.is_unit() || e.destroyed()) return;
        auto& u = static_cast<osc::sim::Unit&>(e);
        if (u.blueprint_id() != "uaa0310") return;
        if (u.position().x < sx + 30.0f) czar = &u;
        else czar2 = &u;
    });
    if (!czar || !czar2) {
        spdlog::error("[FAIL] collider: the Czar fixtures were not created");
        spdlog::info("Collider test: 0/1 passed");
        return 1;
    }

    // A dead unit stays where it is put, while a living aircraft goes back to its height within
    // a tick. All scripts that use this do so for the dead. By mark_killed(), so that no script
    // destroys it.
    for (auto* hull : {czar, czar2}) {
        hull->mark_killed();
        hull->set_layer("Land");
    }

    // For the log, if the numbers are wrong.
    auto dump_geometry = [&](const char* arm) {
        const auto* b = czar->bone_data();
        if (!b) return;
        double lo = 1e9, hi = -1e9;
        for (int i = 0; i < kNBones; ++i) {
            const osc::i32 bi = b->find_bone(kBones[i]);
            if (bi < 0) continue;
            const auto wp = osc::sim::entity_bone_world_position(*czar, bi);
            osc::f32 surf = terrain->get_terrain_height(wp.x, wp.z);
            if (terrain->has_water() && terrain->water_elevation() > surf)
                surf = terrain->water_elevation();
            lo = std::min(lo, static_cast<double>(surf - wp.y));
            hi = std::max(hi, static_cast<double>(surf - wp.y));
        }
        spdlog::info("[collider] {}: hull=({:.1f},{:.1f},{:.1f}) bone depth "
                     "below surface min={:+.2f} max={:+.2f}", arm,
                     czar->position().x, czar->position().y,
                     czar->position().z, lo, hi);
    };

    int bones_found = 0;
    const auto* bd = czar->bone_data();
    for (int i = 0; i < kNBones; ++i)
        if (bd && bd->find_bone(kBones[i]) >= 0) bones_found++;
    const bool has_orig = num("return __cd_hasorig") > 0.5;

    using Coldet = osc::sim::CollisionDetectorManipulator;

    Coldet::reset_stats();
    for (int t = 0; t < kTicksPerArm; ++t) {
        czar->set_position({sx, ground + 60.0f, sz});
        czar2->set_position({sx + 60.0f, ground + 60.0f, sz});
        sim_state->tick();
    }
    dump_geometry("ARM A (clear)");
    const auto air = Coldet::stats();
    const double air_dispatch = num("return __cd_n");

    Coldet::reset_stats();
    for (int t = 0; t < kTicksPerArm; ++t) {
        czar->set_position({sx, ground - 40.0f, sz});
        czar2->set_position({sx + 60.0f, ground - 40.0f, sz});
        sim_state->tick();
    }
    dump_geometry("ARM B (buried)");
    const auto dug = Coldet::stats();
    const double enters = num("return __cd_n");
    const double dup = num("return __cd_dup");
    const double badtype = num("return __cd_badtype");
    const double badname = num("return __cd_badname");
    const double posok = num("return __cd_posok");
    const double posbad = num("return __cd_posbad");
    const double origran = num("return __cd_origran");
    const double origerr = num("return __cd_origerr");
    const std::string errmsg = str("return __cd_errmsg");
    const double dmg = num("return __cd_dmg");
    const double dmgamt = num("return __cd_dmgamt");
    const double dmgrad = num("return __cd_dmgrad");
    const double cd2 = num("return __cd2_n");

    Coldet::reset_stats();
    for (int t = 0; t < kTicksPerArm; ++t) {
        czar->set_position({sx, ground + 60.0f, sz});
        czar2->set_position({sx + 60.0f, ground + 60.0f, sz});
        sim_state->tick();
    }
    dump_geometry("ARM C (clear)");
    const auto risen = Coldet::stats();
    const double exits = num("return __cd_exit");
    const double enters_after = num("return __cd_n");

    // -- The results --
    report(has_orig && bones_found == kNBones,
           fmt::format("Test 1 (fixture): the shipped UAA0310 "
                       "OnAnimTerrainCollision is a function ({}) and {} of {} "
                       "watched bones resolve in the loaded SCM",
                       has_orig, bones_found, kNBones));

    // First: bones were below the surface.
    report(dug.terrain_below_samples == want_samples,
           fmt::format("Test 2 (DENOMINATOR): {} of {} (tick,bone) samples had "
                       "a watched bone BELOW the collision surface — a zero "
                       "here would make Tests 4/5 vacuous",
                       dug.terrain_below_samples, want_samples));

    report(air.terrain_below_samples == 0 && air_dispatch == 0 &&
               air.samples >= want_samples,
           fmt::format("Test 3 (clear of the ground is SILENT): {} dispatches "
                       "over {} evaluated (tick,bone) samples, {} of them "
                       "below the surface",
                       air_dispatch, air.samples, air.terrain_below_samples));

    report(enters == kNBones && dup == 0,
           fmt::format("Test 4 (ENTRY): {} OnAnimTerrainCollision dispatches, "
                       "expected {} — one per watched bone ({} bones fired "
                       "twice)", enters, kNBones, dup));

    report(enters == kNBones,
           fmt::format("Test 5 (THE LATCH, edge-triggered): {} dispatches over "
                       "{} ticks with every bone continuously submerged; "
                       "without retail's per-bone state bit (0x0002 at "
                       "[bone+6]) this is {}",
                       enters, kTicksPerArm, want_samples));

    // Either the script does no damage, or 1000 for each bone, once. FAF has versions of both
    // kinds.
    const bool dmg_shape =
        (dmg == 0.0) ||
        (dmg == static_cast<double>(kNBones) &&
         dmgamt == static_cast<double>(kNBones) * 1000.0 && dmgrad == 5.0);
    report(dmg_shape,
           fmt::format("Test 6 (THE DAMAGE, in its own units): the shipped "
                       "handler called DamageArea {} times for {} total damage "
                       "at radius {} on {} — expected either 0 (a corpus whose "
                       "Czar dropped the damage) or exactly {} x 1000; an "
                       "unlatched detector reports {} calls and {} damage",
                       dmg, dmgamt, dmgrad, osc::game_profile_name(), kNBones,
                       want_samples, want_samples * 1000));

    report(badtype == 0 && badname == 0 && origerr == 0 &&
               origran == kNBones && posok == kNBones && posbad == 0,
           fmt::format("Test 7 (ARG CONTRACT): {} non-string bone args, {} "
                       "unrecognised bone names, {} of {} dispatches carried "
                       "the BONE's own world x/z (not the hull's), and the "
                       "shipped handler ran to completion {} times with {} "
                       "raises{}{}",
                       badtype, badname, posok, enters, origran, origerr,
                       origerr > 0 ? " — first: " : "", errmsg));

    report(exits == kNBones && enters_after == kNBones &&
               risen.terrain_below_samples == 0,
           fmt::format("Test 8 (EXIT): {} OnNotAnimTerrainCollision dispatches "
                       "(MohoEngine.dll 0x107408fc), expected {}; enters still "
                       "{} over {} samples, {} below the surface",
                       exits, kNBones, enters_after, risen.samples,
                       risen.terrain_below_samples));

    // 9: without the check nothing is reported.
    report(cd2 == 0,
           fmt::format("Test 9 (EnableTerrainCheck GATES the terrain branch): "
                       "a detector at the same depth with the flag CLEAR "
                       "dispatched OnAnimTerrainCollision {} times, expected 0 "
                       "— this is what stops Unit.lua's footfall detector "
                       "taking the Czar's branch", cd2));

    // How often the feet's kind reports here; only logged.
    spdlog::info("[collider] anim branch (terrain check OFF, 1 watched bone): "
                 "{} enters, {} of {} samples inside the 0.1 local-Y volume; "
                 "watched bones skipped for a bad index: {}",
                 risen.anim_enters, risen.anim_inside_samples, risen.samples,
                 risen.skipped_bad_bone);

    spdlog::info("Collider test: {}/{} passed", pass, pass + fail);
    return fail == 0 ? 0 : 1;
}

} // namespace osc::diagnostics
