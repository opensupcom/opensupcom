/// `--vision-test`: sight, radar, omni and what a script lights.

#include "diagnostics/answer.hpp"
#include "diagnostics/gates.hpp"

#include "boot_context.hpp"
#include "core/types.hpp"
#include "lua/lua_state.hpp"
#include "map/terrain.hpp"
#include "map/visibility_grid.hpp"
#include "sim/entity.hpp"
#include "sim/sim_state.hpp"
#include "sim/unit.hpp"

extern "C" {
#include <lua.h>
}

#include <spdlog/spdlog.h>

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

namespace osc::diagnostics {

/// What an army sees. Each "hidden" goes with a "visible".
/// A. the radius of a blueprint reaches the grid: lit just inside it, dark just outside;
/// B. the grid follows its source, and the old place stays known;
/// C. radar without sight, omni, never seen, seen before and seen now are different, and each
/// occurs;
/// D. a VizMarker, which is no unit, shows its place to the army it names, for its LifeTime;
/// E. a shell with a CameraVisionRadius lights the place it hits;
/// F. what an alliance with the civilians hides.
int run_vision_gate(const osc::BootContext& ctx) {
    auto& sim_lua_state = ctx.sim_lua_state;
    auto& sim_state = ctx.sim_state;
    if (!sim_lua_state || !sim_state || !sim_state->terrain()) {
        spdlog::error("[FAIL] vision: no sim/terrain");
        return 1;
    }
    auto* vis = sim_state->visibility_grid();
    if (!vis) {
        spdlog::error("[FAIL] vision: no visibility grid");
        return 1;
    }
    lua_State* gL = sim_lua_state->raw();
    auto* terrain = sim_state->terrain();
    int pass = 0, fail = 0;
    auto check = [&](bool ok, const std::string& msg) {
        if (ok) { pass++; spdlog::info("[PASS] {}", msg); }
        else { fail++; spdlog::error("[FAIL] {}", msg); }
    };
    auto str = [&](const char* q) {
        auto r = sim_lua_state->do_string(q);
        if (!r) spdlog::error("[vision] probe raised: {}", r.error().message);
        std::string v = (r && lua_isstring(gL, -1)) ? lua_tostring(gL, -1) : "";
        lua_settop(gL, 0);
        return v;
    };
    auto num = [&](const char* q) {
        auto r = sim_lua_state->do_string(q);
        const double v = (r && lua_isnumber(gL, -1)) ? lua_tonumber(gL, -1) : -1.0;
        lua_settop(gL, 0);
        return v;
    };

    // Before the first tick, because what was once seen stays so.
    check(sim_state->tick_count() == 0,
          "V0: gate starts before the first tick (tick_count=" +
              std::to_string(sim_state->tick_count()) +
              ") — FogOfWar=unexplored below must precede any painting");
    sim_state->set_fog_of_war("unexplored");

    const Answer intel = ask(gL, script::gate_intel_census).logged("vision");
    const int c_vis = intel.whole(0), c_radar = intel.whole(1);
    const int c_sonar = intel.whole(2), c_omni = intel.whole(3);
    spdlog::info("[vision] CENSUS: blueprints declaring VisionRadius>0: {}, "
                 "RadarRadius>0: {}, SonarRadius>0: {}, OmniRadius>0: {}",
                 c_vis, c_radar, c_sonar, c_omni);
    check(c_vis > 0 && c_radar > 0 && c_sonar > 0 && c_omni > 0,
          "V1: census non-vacuous on all four intel types (" +
              std::to_string(c_vis) + "/" + std::to_string(c_radar) + "/" +
              std::to_string(c_sonar) + "/" + std::to_string(c_omni) + ")");

    const double mw = terrain->map_width(), mh = terrain->map_height();
    auto dry_site = [&](double& ox, double& oz, double clearance) {
        for (double z = clearance; z < mh - clearance; z += 8)
            for (double x = clearance; x < mw - clearance; x += 8)
                if (terrain->get_terrain_height((osc::f32)x, (osc::f32)z) >
                    terrain->water_elevation() + 1.0f) {
                    ox = x; oz = z; return true;
                }
        return false;
    };

    // -- A --
    double ax = 0, az = 0;
    if (!dry_site(ax, az, 140.0)) {
        spdlog::error("[FAIL] vision: no dry site");
        return 1;
    }
    // From the blueprint.
    const double bp_radar = num("local I=__blueprints['ueb3101'].Intel return I.RadarRadius");
    const double bp_vis = num("local I=__blueprints['ueb3101'].Intel return I.VisionRadius");
    check(bp_radar >= 80.0 && bp_vis > 0.0 && bp_vis < bp_radar,
          "A0: ueb3101 Intel readable from corpus (RadarRadius=" +
              std::to_string(bp_radar) + ", VisionRadius=" +
              std::to_string(bp_vis) + ")");
    char buf[1600];
    const osc::u32 radar_uid =
        ask(gL, script::gate_put_unit, "__osc_vu", "ueb3101", 1, ax, az).logged("vision").id();
    if (!radar_uid) {
        spdlog::error("[FAIL] vision: could not stage ueb3101");
        return 1;
    }
    sim_state->tick();
    sim_state->tick();

    auto* radar_ent = sim_state->entity_registry().find(radar_uid);
    check(radar_ent && radar_ent->is_unit(), "A1: staged radar unit is live");
    if (radar_ent && radar_ent->is_unit()) {
        auto* ru = static_cast<osc::sim::Unit*>(radar_ent);
        check(std::abs((double)ru->get_intel_radius("Radar") - bp_radar) < 0.01,
              "A2: blueprint RadarRadius reaches the entity (" +
                  std::to_string(ru->get_intel_radius("Radar")) + " vs bp " +
                  std::to_string(bp_radar) + ")");
        check(std::abs((double)ru->get_intel_radius("Vision") - bp_vis) < 0.01,
              "A3: blueprint VisionRadius reaches the entity (" +
                  std::to_string(ru->get_intel_radius("Vision")) + " vs bp " +
                  std::to_string(bp_vis) + ")");
    }
    // Lit just inside, dark just beyond.
    const double r_in = bp_radar * 0.7, r_out = bp_radar + 32.0;
    check(vis->has_radar((osc::f32)(ax + r_in), (osc::f32)az, 0),
          "A4: cell at 0.7xRadarRadius is radar-lit");
    check(!vis->has_radar((osc::f32)(ax + r_out), (osc::f32)az, 0),
          "A5: cell at RadarRadius+32 is radar-dark");
    int a_radar_cells = 0, a_vision_cells = 0;
    for (osc::u32 gz = 0; gz < vis->grid_height(); ++gz)
        for (osc::u32 gx = 0; gx < vis->grid_width(); ++gx) {
            auto f = vis->get(gx, gz, 0);
            if (osc::map::has_flag(f, osc::map::VisFlag::Radar)) a_radar_cells++;
            if (osc::map::has_flag(f, osc::map::VisFlag::Vision)) a_vision_cells++;
        }
    const int total_cells = (int)(vis->grid_width() * vis->grid_height());
    spdlog::info("[vision] A: army0 cells radar-lit {}/{}, vision-lit {}/{}",
                 a_radar_cells, total_cells, a_vision_cells, total_cells);
    check(a_radar_cells > 0 && a_radar_cells < total_cells,
          "A6: radar footprint is a proper subset of the map (" +
              std::to_string(a_radar_cells) + "/" + std::to_string(total_cells) +
              ")");
    // 4 ogrids, as in retail. With larger cells a small marker would often light none.
    check(vis->cell_size() == 4,
          "A7: grid resolution matches retail's CIntelGrid (cell_size=" +
              std::to_string(vis->cell_size()) + ", retail=4)");

    // -- B --
    // The source goes elsewhere: some cells have to be lit anew, and others have to go dark.
    const int gw = (int)vis->grid_width(), gh = (int)vis->grid_height();
    std::vector<unsigned char> before((size_t)gw * gh);
    for (int z = 0; z < gh; ++z)
        for (int x = 0; x < gw; ++x)
            before[(size_t)z * gw + x] =
                (unsigned char)vis->get((osc::u32)x, (osc::u32)z, 0);
    double bx = ax, bz = az + bp_radar * 2.2;
    if (bz > mh - 40 || terrain->get_terrain_height((osc::f32)bx, (osc::f32)bz) <=
                            terrain->water_elevation() + 1.0f)
        bz = az - bp_radar * 2.2; // stay on dry land, off the old footprint
    std::snprintf(buf, sizeof buf,
        "Warp(__osc_vu, Vector(%f, GetSurfaceHeight(%f, %f), %f)) return true",
        bx, bx, bz, bz);
    str(buf);
    sim_state->tick();
    sim_state->tick();
    int b_lost = 0, b_gained = 0;
    for (int z = 0; z < gh; ++z)
        for (int x = 0; x < gw; ++x) {
            unsigned char oldf = before[(size_t)z * gw + x];
            unsigned char newf =
                (unsigned char)vis->get((osc::u32)x, (osc::u32)z, 0);
            bool oldr = (oldf & (unsigned char)osc::map::VisFlag::Radar) != 0;
            bool newr = (newf & (unsigned char)osc::map::VisFlag::Radar) != 0;
            if (oldr && !newr) b_lost++;
            if (!oldr && newr) b_gained++;
        }
    spdlog::info("[vision] B: warp moved the source to ({:.0f},{:.0f}); cells "
                 "lost radar: {}, gained radar: {}", bx, bz, b_lost, b_gained);
    check(b_lost > 0, "B1: cells LOSE radar when the source leaves (" +
                          std::to_string(b_lost) + ")");
    check(b_gained > 0, "B2: cells GAIN radar at the new position (" +
                            std::to_string(b_gained) + ")");
    check(!vis->has_radar((osc::f32)ax, (osc::f32)az, 0) &&
              vis->has_radar((osc::f32)bx, (osc::f32)bz, 0),
          "B3: the source's own cell follows it");
    check(!vis->has_vision((osc::f32)ax, (osc::f32)az, 0) &&
              vis->ever_seen((osc::f32)ax, (osc::f32)az, 0),
          "B4: the vacated cell is seen-but-not-currently-visible "
          "(EverSeen sticky, Vision cleared)");

    int c_radar_only = 0, c_omni_before = 0, c_never = 0, c_mem = 0, c_now = 0;
    for (int z = 0; z < gh; ++z)
        for (int x = 0; x < gw; ++x) {
            auto f = vis->get((osc::u32)x, (osc::u32)z, 0);
            bool r = osc::map::has_flag(f, osc::map::VisFlag::Radar);
            bool v = osc::map::has_flag(f, osc::map::VisFlag::Vision);
            bool o = osc::map::has_flag(f, osc::map::VisFlag::Omni);
            bool e = osc::map::has_flag(f, osc::map::VisFlag::EverSeen);
            if (r && !v) c_radar_only++;
            if (o) c_omni_before++;
            if (!e && !v) c_never++;
            else if (e && !v) c_mem++;
            else if (v) c_now++;
        }
    spdlog::info("[vision] C: radar-without-vision cells {}, omni cells before "
                 "omni source {}, three-state split never/mem/now = {}/{}/{}",
                 c_radar_only, c_omni_before, c_never, c_mem, c_now);
    check(c_radar_only > 0, "C1: radar extends beyond vision (" +
                                std::to_string(c_radar_only) +
                                " cells Radar-only)");
    // The commander has an omni of 26, so there is some already. It must be less than the
    // radar's 115, or the two would be mixed up.
    check(c_omni_before < a_radar_cells,
          "C2: omni is not conflated with radar (" +
              std::to_string(c_omni_before) + " omni cells vs " +
              std::to_string(a_radar_cells) + " radar cells, pre-omni-source)");
    check(c_never > 0 && c_mem > 0 && c_now > 0,
          "C3: never-seen / seen-not-now / visible-now are all populated (" +
              std::to_string(c_never) + "/" + std::to_string(c_mem) + "/" +
              std::to_string(c_now) + ")");
    // -- D: a marker from a script --
    // Before the omni source, whose radar reaches across the whole map. In a place that is
    // dark, so that all light there is the marker's.
    double mx = 0, mz = 0;
    {
        // Dark for army 0, which the marker is for.
        bool found = false;
        for (double z = mh - 60; z > 60 && !found; z -= 8)
            for (double x = mw - 60; x > 60 && !found; x -= 8)
                if (terrain->get_terrain_height((osc::f32)x, (osc::f32)z) >
                        terrain->water_elevation() + 1.0f &&
                    !vis->has_radar((osc::f32)x, (osc::f32)z, 0) &&
                    !vis->has_vision((osc::f32)x, (osc::f32)z, 0)) {
                    mx = x; mz = z; found = true;
                }
        check(found, "D0: a dark dry site exists for the marker probe");
        {
            spdlog::info("[DIAG] D0 armies: {}", sim_state->army_count());
            spdlog::info("[DIAG] D0 site ({:.0f},{:.0f}) a0 vis/rad/omni={}{}{}"
                         " a1 vis/rad/omni={}{}{}",
                         mx, mz,
                         vis->has_vision((osc::f32)mx,(osc::f32)mz,0),
                         vis->has_radar((osc::f32)mx,(osc::f32)mz,0),
                         vis->has_omni((osc::f32)mx,(osc::f32)mz,0),
                         vis->has_vision((osc::f32)mx,(osc::f32)mz,1),
                         vis->has_radar((osc::f32)mx,(osc::f32)mz,1),
                         vis->has_omni((osc::f32)mx,(osc::f32)mz,1));
        }
    }
    const bool marked_1 = ask(gL, script::gate_put_marker, "__osc_vm", 1, mx, mz).logged("vision").yes();
    check(marked_1, "D1: shipped VizMarker class instantiated");
    sim_state->tick();
    sim_state->tick();
    check(vis->has_vision((osc::f32)mx, (osc::f32)mz, 0) &&
              vis->has_radar((osc::f32)mx, (osc::f32)mz, 0),
          "D2: marker paints Vision+Radar at its position for army 0");
    check(!vis->has_omni((osc::f32)mx, (osc::f32)mz, 0),
          "D3: Omni=false in the spec is respected");
    {
        // For the log: which army the marker is for.
        sim_state->entity_registry().for_each([&](const osc::sim::Entity& e) {
            if (e.destroyed() || e.is_unit()) return;
            if (e.intel_states().empty()) return;
            spdlog::info("[DIAG] D4 intel entity: army={} intel_army={} "
                         "vision_r={}", e.army(), e.intel_army(),
                         e.get_intel_radius("Vision"));
        });
        spdlog::info("[DIAG] D4 fog_mode={} (0=Explored 1=None 2=Unexplored)",
                     static_cast<int>(sim_state->fog_mode()));
        std::string who;
        for (int a = 0; a < (int)sim_state->army_count(); ++a)
            if (vis->has_vision((osc::f32)mx, (osc::f32)mz, a))
                who += std::to_string(a) + " ";
        spdlog::info("[DIAG] D4: armies with vision at the marker: [{}] of {}",
                     who, sim_state->army_count());
        // For the log: who is allied to whom, because allies share what they see.
        int na = (int)sim_state->army_count();
        int allied_pairs = 0;
        for (int a = 0; a < na; ++a) {
            std::string row;
            for (int b = 0; b < na; ++b) {
                bool al = sim_state->is_ally(a, b);
                row += (a == b) ? '.'
                     : al       ? 'A'
                     : sim_state->is_neutral(a, b) ? 'N' : 'E';
                if (al && b > a) allied_pairs++;
            }
            auto* br = sim_state->get_army(a);
            spdlog::info("[DIAG] D4 alliances army {} '{}'{}: {}", a,
                         br ? br->name() : "?",
                         (br && br->is_civilian()) ? " CIV" : "", row);
        }
        spdlog::info("[DIAG] D4 allied pairs: {} of {}", allied_pairs,
                     na * (na - 1) / 2);
    }
    check(!vis->has_vision((osc::f32)mx, (osc::f32)mz, 1),
          "D4: the marker's intel serves ONLY the army InitIntel named");
    // The army that it names sees it, and so do that army's allies, and nobody else. FAF makes
    // the civilians everybody's ally.
    {
        const int na = (int)sim_state->army_count();
        int lit = 0, dark = 0, leaked = 0;
        std::string leak;
        for (int a = 0; a < na; ++a) {
            if (!vis->has_vision((osc::f32)mx, (osc::f32)mz, a)) { dark++; continue; }
            lit++;
            if (a != 0 && !sim_state->is_ally(a, 0)) {
                leaked++;
                leak += std::to_string(a) + " ";
            }
        }
        check(leaked == 0,
              "D4a: the marker lights army 0 and its allies only (" +
                  std::to_string(lit) + " of " + std::to_string(na) +
                  " armies lit, " + std::to_string(leaked) +
                  " neither army 0 nor allied to it: [" + leak + "])");
        check(lit > 0 && dark > 0,
              "D4b: the lit set is a proper subset (" + std::to_string(lit) +
                  " lit / " + std::to_string(dark) + " dark of " +
                  std::to_string(na) + " armies)");
    }
    for (int i = 0; i < 26; ++i) sim_state->tick(); // LifeTime 2s = 20 ticks
    check(!vis->has_vision((osc::f32)mx, (osc::f32)mz, 0) &&
              vis->ever_seen((osc::f32)mx, (osc::f32)mz, 0),
          "D5: expired marker's cells revert to seen-but-not-visible");

    // For another army in the same place: then that one sees it, and not the first any more.
    // Not the first army, because the order of the armies must not matter.
    {
        const bool marked_3 = ask(gL, script::gate_put_marker, "__osc_vm2", 3, mx, mz).logged("vision").yes();
        check(marked_3,
              "D6: a second VizMarker, named for a different army");
        sim_state->tick();
        sim_state->tick();
        const int na = (int)sim_state->army_count();
        int lit = 0, leaked = 0;
        std::string who, leak;
        for (int a = 0; a < na; ++a) {
            if (!vis->has_vision((osc::f32)mx, (osc::f32)mz, a)) continue;
            lit++;
            who += std::to_string(a) + " ";
            if (a != 2 && !sim_state->is_ally(a, 2)) {
                leaked++;
                leak += std::to_string(a) + " ";
            }
        }
        spdlog::info("[vision] D: second marker (army 2) lights [{}] of {}",
                     who, na);
        check(vis->has_vision((osc::f32)mx, (osc::f32)mz, 2),
              "D7: the second marker lights the army it named (army 2)");
        check(leaked == 0,
              "D8: the lit set MOVED rather than widened (" +
                  std::to_string(lit) + " of " + std::to_string(na) +
                  " armies lit, " + std::to_string(leaked) +
                  " neither army 2 nor allied to it: [" + leak + "])");
        for (int i = 0; i < 26; ++i) sim_state->tick(); // let it expire
    }

    // -- F: who is allied with the civilians --
    // FAF makes them everybody's ally at the start and takes that back when one of them is
    // seen. An ally is no target, so units could be hidden that way from an army that ought to
    // shoot them. The log says how many, out of how many. On this map the civilians own
    // nothing.
    {
        const int na = (int)sim_state->army_count();
        std::vector<int> live(na, 0);
        int live_total = 0;
        sim_state->entity_registry().for_each([&](const osc::sim::Entity& e) {
            if (!e.is_unit() || e.destroyed()) return;
            const osc::i32 a = e.army();
            if (a < 0 || a >= na) return;
            live[(size_t)a]++;
            live_total++;
        });
        int owners = 0;
        for (int a = 0; a < na; ++a) if (live[(size_t)a] > 0) owners++;

        int allied_ordered = 0, allied_nonciv = 0;
        std::string nonciv;
        for (int a = 0; a < na; ++a) {
            const auto* ba = sim_state->army_at((size_t)a);
            for (int b = 0; b < na; ++b) {
                if (a == b || !sim_state->is_ally(a, b)) continue;
                allied_ordered++;
                const auto* bb = sim_state->army_at((size_t)b);
                if (!(ba && ba->is_civilian()) && !(bb && bb->is_civilian())) {
                    allied_nonciv++;
                    nonciv += std::to_string(a) + "-" + std::to_string(b) + " ";
                }
            }
        }
        // The alliances of armies that own units, and how many units are behind them.
        int acting_allied = 0, behind = 0;
        for (int a = 0; a < na; ++a) {
            if (live[(size_t)a] == 0) continue;
            for (int b = 0; b < na; ++b) {
                if (a == b || !sim_state->is_ally(a, b)) continue;
                acting_allied++;
                behind += live[(size_t)b];
            }
        }
        spdlog::info("[vision] F: boot matrix {} allied ordered pairs of {}, "
                     "{} of them held by an army that owns units and covering "
                     "{} units; {} live units over {} unit-owning armies of {}",
                     allied_ordered, na * (na - 1), acting_allied, behind,
                     live_total, owners, na);
        // F1. Only with civilians.
        check(allied_nonciv == 0,
              "F1: every boot alliance involves a civilian (" +
                  std::to_string(allied_nonciv) + " of " +
                  std::to_string(allied_ordered) +
                  " allied ordered pairs are army<->army: [" + nonciv + "])");
        // F2. An alliance has a direction, and what an army shoots at is up to its own side of
        // it. For each army that has units: how many units of others it does not take for
        // enemies.
        int hidden = 0, foreign_total = 0;
        std::string blind;
        for (int a = 0; a < na; ++a) {
            if (live[(size_t)a] == 0) continue;   // cannot target anything
            for (int b = 0; b < na; ++b) {
                if (a == b || live[(size_t)b] == 0) continue;
                foreign_total += live[(size_t)b];
                if (!sim_state->is_enemy(a, b)) {
                    hidden += live[(size_t)b];
                    blind += std::to_string(a) + "->" + std::to_string(b) + " ";
                }
            }
        }
        check(hidden == 0 && foreign_total > 0,
              "F2: no army that can act has a foreign live unit hidden from "
              "its own enemy filter by an alliance (" +
                  std::to_string(hidden) + " of " +
                  std::to_string(foreign_total) +
                  " army/foreign-unit pairings suppressed: [" + blind +
                  "]; denominator " + std::to_string(owners) +
                  " unit-owning armies of " + std::to_string(na) + ")");
        // F3. Army 0 can shoot at all units but its own.
        int targetable = 0;
        for (int b = 0; b < na; ++b)
            if (b != 0 && sim_state->is_enemy(0, b)) targetable += live[(size_t)b];
        check(targetable > 0 && targetable == live_total - live[0],
              "F3: army 0's enemy filter still sees every foreign live unit (" +
                  std::to_string(targetable) + " targetable of " +
                  std::to_string(live_total - live[0]) + " foreign, " +
                  std::to_string(live[0]) + " own)");

        // -- SetAllianceOneWay changes one side only --
        // By a script, as D9 does.
        const bool pre = !sim_state->is_ally(0, 1) && !sim_state->is_ally(1, 0);
        str("SetAllianceOneWay(1,2,'Ally') return true");
        check(pre && sim_state->is_ally(0, 1) && !sim_state->is_ally(1, 0),
              "F4: SetAllianceOneWay writes only army1's row (pre " +
                  std::to_string(pre) + ", 0->1 " +
                  std::to_string(sim_state->is_ally(0, 1)) + ", 1->0 " +
                  std::to_string(sim_state->is_ally(1, 0)) + ")");
        str("SetAlliance(1,2,'Ally') return true");
        check(sim_state->is_ally(0, 1) && sim_state->is_ally(1, 0),
              "F5: SetAlliance writes BOTH rows — the discriminator that makes "
              "F4 a measurement of one-wayness rather than of nothing (0->1 " +
                  std::to_string(sim_state->is_ally(0, 1)) + ", 1->0 " +
                  std::to_string(sim_state->is_ally(1, 0)) + ")");
        str("SetAlliance(1,2,'Enemy') return true");
        check(!sim_state->is_ally(0, 1) && !sim_state->is_ally(1, 0),
              "F6: the matrix is restored before D9 stages its hub (0->1 " +
                  std::to_string(sim_state->is_ally(0, 1)) + ", 1->0 " +
                  std::to_string(sim_state->is_ally(1, 0)) + ")");
    }

    // -- Seeing goes one step --
    // Two armies that are enemies and have the same ally must not see what the other sees. The
    // ally is the first army here; at the end of the list a fault would not show.
    {
        // Armies count from 1 in Lua, so this is army 0, allied with 1 and 2.
        str("SetAlliance(1,2,'Ally') SetAlliance(1,3,'Ally') return true");
        const bool staged = sim_state->is_ally(0, 1) &&
                            sim_state->is_ally(0, 2) &&
                            !sim_state->is_ally(1, 2);
        check(staged,
              "D9: a hub is staged through the shipped binding — army 0 allied "
              "to 1 and 2, 1 and 2 still enemies (0-1 " +
                  std::to_string(sim_state->is_ally(0, 1)) + ", 0-2 " +
                  std::to_string(sim_state->is_ally(0, 2)) + ", 1-2 " +
                  std::to_string(sim_state->is_ally(1, 2)) + ")");
        const bool built = ask(gL, script::gate_put_marker, "__osc_vm3", 2, mx, mz).logged("vision").yes();
        sim_state->tick();
        sim_state->tick();
        const int na = (int)sim_state->army_count();
        int lit = 0, leaked = 0;
        std::string who, leak;
        for (int a = 0; a < na; ++a) {
            if (!vis->has_vision((osc::f32)mx, (osc::f32)mz, a)) continue;
            lit++;
            who += std::to_string(a) + " ";
            if (a != 1 && !sim_state->is_ally(a, 1)) {
                leaked++;
                leak += std::to_string(a) + " ";
            }
        }
        spdlog::info("[vision] D: hub-case marker (army 1) lights [{}] of {}; "
                     "army 2 shares ally 0 with army 1 and must be dark",
                     who, na);
        check(built && lit > 0,
              "D10: the hub-case marker painted at all (" +
                  std::to_string(lit) + " of " + std::to_string(na) +
                  " armies lit) — the denominator for D11");
        check(!vis->has_vision((osc::f32)mx, (osc::f32)mz, 2) && leaked == 0,
              "D11: allied vision is ONE HOP — army 2 is an enemy of army 1 "
              "that shares ally army 0 with it, and reads nothing (" +
                  std::to_string(leaked) + " of " + std::to_string(lit) +
                  " lit armies neither army 1 nor allied to it: [" + leak +
                  "])");
        str("SetAlliance(1,2,'Enemy') SetAlliance(1,3,'Enemy') return true");
        for (int i = 0; i < 26; ++i) sim_state->tick(); // let it expire
    }

    const double bp_omni = num("local I=__blueprints['ueb3104'].Intel return I.OmniRadius");
    check(bp_omni > bp_vis, "C4: ueb3104 OmniRadius readable (" +
                                std::to_string(bp_omni) + ")");
    if (!ask(gL, script::gate_put_unit, "__osc_vo", "ueb3104", 1, bx, bz).logged("vision").id()) {
        spdlog::error("[FAIL] vision: could not stage ueb3104");
        fail++;
    } else {
        sim_state->tick();
        sim_state->tick();
        int c_omni = 0, c_omni_not_vis = 0;
        for (int z = 0; z < gh; ++z)
            for (int x = 0; x < gw; ++x) {
                auto f = vis->get((osc::u32)x, (osc::u32)z, 0);
                bool v = osc::map::has_flag(f, osc::map::VisFlag::Vision);
                bool o = osc::map::has_flag(f, osc::map::VisFlag::Omni);
                if (o) { c_omni++; if (!v) c_omni_not_vis++; }
            }
        check(c_omni > c_omni_before && c_omni < total_cells,
              "C5: omni source grows the omni footprint (" +
                  std::to_string(c_omni_before) + " -> " +
                  std::to_string(c_omni) + " cells)");
        check(c_omni_not_vis > 0,
              "C6: omni reaches beyond vision (" +
                  std::to_string(c_omni_not_vis) + " cells Omni-but-not-Vision)");
        check(!vis->has_omni((osc::f32)bx, (osc::f32)bz, 1),
              "C7: intel is per-army — army 1 has no omni at our source");
    }

    // -- E --
    // A Lobo shoots, and the script makes a marker from the weapon's CameraVisionRadius where
    // it hits. All other sources are gone or off, so what is lit there is the marker's.
    str("if __osc_vu and not __osc_vu:BeenDestroyed() then __osc_vu:Destroy() end "
        "if __osc_vo and not __osc_vo:BeenDestroyed() then __osc_vo:Destroy() end "
        "return true");
    for (int i = 0; i < 3; ++i) sim_state->tick();
    double ex = 0, ez = 0;
    {
        // Dry, and out of army 0's sight.
        bool found = false;
        for (double z = 300; z < mh - 300 && !found; z += 16)
            for (double x = 300; x < mw - 300 && !found; x += 16) {
                if (terrain->get_terrain_height((osc::f32)x, (osc::f32)z) <=
                    terrain->water_elevation() + 1.0f)
                    continue;
                bool dark = true;
                for (double d = -72; d <= 112 && dark; d += 16)
                    for (double e2 = -40; e2 <= 40 && dark; e2 += 16)
                        if (vis->has_vision((osc::f32)(x + d),
                                            (osc::f32)(z + e2), 0))
                            dark = false;
                if (dark) { ex = x; ez = z; found = true; }
            }
        check(found, "E0: a vision-dark dry site exists for the sensor-shell shot");
        if (!found) { ex = ax; ez = az; }
    }
    const Answer lobo = ask(gL, script::gate_put_lobo_shot, ex, ez).logged("vision");
    if (!lobo.id()) {
        spdlog::error("[FAIL] vision: could not stage the Lobo shot ({})",
                      lobo.text().empty() ? "probe raised" : lobo.text());
        fail++;
    } else {
        // The gun itself sees 18 ogrids.
        str("__osc_el:DisableIntel('Vision') return true");
        bool impact = false, lit = false;
        int max_proj = 0, markers_seen = 0;
        double marker_x = 0, marker_z = 0;
        const double hp0 = num("return __osc_et:GetHealth()");
        for (int i = 0; i < 1200 && !(impact && lit); ++i) {
            sim_state->tick();
            if ((i % 5) == 4) {
                int nproj = 0;
                sim_state->entity_registry().for_each([&](osc::sim::Entity& e) {
                    if (e.destroyed()) return;
                    if (e.is_projectile()) { nproj++; return; }
                    // The marker is the only entity here with intel that is no unit.
                    if (!e.is_unit() && !e.intel_states().empty()) {
                        markers_seen++;
                        marker_x = e.position().x;
                        marker_z = e.position().z;
                        if (vis->has_vision(e.position().x, e.position().z, 0))
                            lit = true;
                    }
                });
                if (nproj > max_proj) max_proj = nproj;
                double hp = num("return __osc_et:GetHealth()");
                if (hp >= 0 && hp < hp0 - 0.5) impact = true;
            }
        }
        const double hp1 = num("return __osc_et:GetHealth()");
        spdlog::info("[vision] E: in-flight projectiles peaked at {}; "
                     "VizMarker entities observed: {}; target health "
                     "{:.0f} -> {:.0f}",
                     max_proj, markers_seen, hp0, hp1);
        check(max_proj > 0, "E1: the Lobo fired ({} in-flight projectiles at "
                            "peak) — the denominator for the marker assertions");
        check(markers_seen > 0,
              "E2: the shipped OnImpact built a VizMarker from the "
              "projectile's Data");
        check(lit,
              "E3: the sensor shell's VizMarker lit its impact cell for the "
              "firing army (last seen at " + std::to_string(marker_x) + "," +
                  std::to_string(marker_z) + ")");
        str("__osc_el:Destroy() __osc_et:Destroy() return true");
        for (int i = 0; i < 3; ++i) sim_state->tick();
    }

    spdlog::info("[vision] RESULT: census vis/radar/sonar/omni = {}/{}/{}/{}; "
                 "radar footprint {}/{} cells; warp lost/gained {}/{}; "
                 "three-state never/mem/now = {}/{}/{}",
                 c_vis, c_radar, c_sonar, c_omni, a_radar_cells, total_cells,
                 b_lost, b_gained, c_never, c_mem, c_now);
    spdlog::info("vision test: {}/{} passed", pass, pass + fail);
    return fail;
}

} // namespace osc::diagnostics
