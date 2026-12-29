/// What the engine does for the computer's player: `--threat-test`, `--platoon-test`,
/// `--buildsite-test`.

#include "diagnostics/suite_tools.hpp"
#include "diagnostics/integration_tests.hpp"

#include "core/types.hpp"
#include "lua/lua_state.hpp"
#include "map/terrain.hpp"
#include "sim/sim_state.hpp"
#include "sim/unit.hpp"

extern "C" {
#include <lua.h>
}

#include <spdlog/fmt/fmt.h>
#include <spdlog/spdlog.h>

#include <cmath>
#include <string>

namespace osc::test {

// Threats: the script counts what holds and what does not, and C++ reads the numbers.
int test_threat(TestContext& ctx) {
    // Each looks for the other: an army knows no threat it has not detected.
    watch_everything(ctx.sim, 0);
    watch_everything(ctx.sim, 1);
    spdlog::info("=== THREAT TEST: Threat queries, targeting, command tracking ===");

    if (const auto error = scripts::run(ctx.L, script::suite_threat)) {
        spdlog::warn("Threat test injection error: {}", *error);
    }

    spdlog::info("Running threat test ticks...");
    for (int i = 0; i < 300; i++) {
        ctx.sim.tick();
    }

    // From the script.
    auto checks_r = ctx.lua_state.do_string("return __osc_threat_checks or 0");
    if (!checks_r)
        spdlog::warn("Threat test: reading the check counter raised: {}",
                     checks_r.error().message);
    const int checks = (checks_r && lua_isnumber(ctx.L, -1))
                           ? static_cast<int>(lua_tonumber(ctx.L, -1)) : 0;
    lua_settop(ctx.L, 0);
    auto fails_r = ctx.lua_state.do_string("return __osc_threat_fails or 0");
    if (!fails_r)
        spdlog::warn("Threat test: reading the failure counter raised: {}",
                     fails_r.error().message);
    const int script_fails = (fails_r && lua_isnumber(ctx.L, -1))
                                 ? static_cast<int>(lua_tonumber(ctx.L, -1)) : 0;
    lua_settop(ctx.L, 0);
    const int thread_fails = check_thread_errors(ctx.sim, "THREAT TEST");
    const int total_fails = script_fails + thread_fails;
    spdlog::info("Threat test: {}/{} checks passed", checks - script_fails,
                 checks);
    if (total_fails > 0)
        spdlog::error("[FAIL] threat: {} script check(s) and {} dead "
                      "thread(s)", script_fails, thread_fails);
    return total_fails;
}

// Platoons, in the same way.
int test_platoon(TestContext& ctx) {
    spdlog::info("=== PLATOON TEST: Platoon system ===");

    if (const auto error = scripts::run(ctx.L, script::suite_platoon)) {
        spdlog::warn("Platoon test injection error: {}", *error);
    }

    spdlog::info("Running platoon test ticks...");
    for (int i = 0; i < 300; i++) {
        ctx.sim.tick();
    }

    auto checks_r = ctx.lua_state.do_string("return __osc_platoon_checks or 0");
    const int checks = (checks_r && lua_isnumber(ctx.L, -1))
                           ? static_cast<int>(lua_tonumber(ctx.L, -1)) : 0;
    lua_settop(ctx.L, 0);
    auto fails_r = ctx.lua_state.do_string("return __osc_platoon_fails or 0");
    const int script_fails = (fails_r && lua_isnumber(ctx.L, -1))
                                 ? static_cast<int>(lua_tonumber(ctx.L, -1)) : 0;
    lua_settop(ctx.L, 0);
    const int thread_fails = check_thread_errors(ctx.sim, "PLATOON TEST");
    const int total_fails = script_fails + thread_fails;
    spdlog::info("Platoon test: {}/{} checks passed", checks - script_fails,
                 checks);
    if (total_fails > 0)
        spdlog::error("[FAIL] platoon: {} script check(s) and {} dead "
                      "thread(s)", script_fails, thread_fails);
    return total_fails;
}

// == The AI builds only where it may, and only when it is there ==
// By aiBrain:BuildStructure, which is the engine's.
// 1. a building for land that is ordered on water: on land nearby, or not at all;
// 1b. close to the shore it is built on land;
// 2. one that is 60 ogrids away is begun only when the engineer is within its MaxBuildDistance.
int test_buildsite(TestContext& ctx) {
    spdlog::info("=== BUILDSITE TEST: the AI's build path must "
                 "honour BuildOnLayerCaps and build range ===");
    int pass = 0, fail = 0;
    auto report = [&](bool ok, const std::string& msg) {
        if (ok) { pass++; spdlog::info("[PASS] {}", msg); }
        else    { fail++; spdlog::error("[FAIL] {}", msg); }
    };

    for (osc::u32 i = 0; i < 10; i++) ctx.sim.tick();
    auto* terrain = ctx.sim.terrain();
    if (!terrain || !terrain->has_water()) {
        spdlog::error("[FAIL] buildsite: this map has no water, so the rule "
                      "cannot be observed here");
        spdlog::info("Buildsite test: 0/1 passed");
        return 1;
    }
    const osc::f32 water = terrain->water_elevation();

    // Deep water with land within 30 ogrids, searched for.
    osc::f32 wx = 0, wz = 0, lx = 0, lz = 0;
    bool found = false;
    const osc::f32 mw = static_cast<osc::f32>(terrain->map_width());
    const osc::f32 mh = static_cast<osc::f32>(terrain->map_height());
    for (osc::f32 z = 40.0f; z < mh - 40.0f && !found; z += 8.0f) {
        for (osc::f32 x = 40.0f; x < mw - 40.0f && !found; x += 8.0f) {
            if (terrain->get_terrain_height(x, z) >= water - 2.0f) continue;
            for (int d = 12; d <= 30 && !found; d += 2) {
                const osc::f32 cx = x + static_cast<osc::f32>(d);
                if (cx >= mw - 8.0f) break;
                if (terrain->get_terrain_height(cx, z) <= water + 1.0f) continue;
                wx = x; wz = z; lx = cx; lz = z; found = true;
            }
        }
    }
    if (!found) {
        spdlog::error("[FAIL] buildsite: found no open-water point with dry "
                      "land within 30 ogrids — nothing was measured");
        spdlog::info("Buildsite test: 0/1 passed");
        return 1;
    }
    spdlog::info("[buildsite] water at ({:.1f},{:.1f}) height {:.2f} (water "
                 "line {:.2f}); dry land at ({:.1f},{:.1f}) height {:.2f}",
                 wx, wz, terrain->get_terrain_height(wx, wz), water, lx, lz,
                 terrain->get_terrain_height(lx, lz));

    // The UEF generator. Current FAF leaves out what is as usual, so without a BuildOnLayerCaps
    // it is for land.
    const char* kStruct = "ueb1101";
    const auto layers = ask(ctx.L, script::suite_build_layers, kStruct);
    const std::string caps_s = layers ? layers.text(0) : "(probe failed)";

    // For the log: how many leave it out.
    const std::string absent_s = layers ? layers.text(1) : "(probe failed)";
    spdlog::info("[buildsite] {} BuildOnLayerCaps Land/Water/Seabed = {}; "
                 "immobile blueprints with no BuildOnLayerCaps at all in this "
                 "corpus: {}", kStruct, caps_s, absent_s);

    // Not on water, either because the table says so or because there is none.
    const bool water_forbidden =
        caps_s.find("/false/false") != std::string::npos ||
        caps_s.find("/nil/nil") != std::string::npos ||
        caps_s.rfind("absent(", 0) == 0;
    report(water_forbidden,
           fmt::format("Test 0: '{}' really may not stand on water in "
                       "this corpus (BuildOnLayerCaps {}; {} immobile "
                       "blueprints state no caps at all and the engine defaults "
                       "those to Land), so 'it must not stand on water' is a "
                       "rule this map can break", kStruct, caps_s, absent_s));

    // -- 1 --
    const auto engineer_builds = [&](const char* test, osc::f32 at_x, osc::f32 at_z,
                                     const char* structure, osc::f32 x, osc::f32 z) {
        const osc::u32 id = spawn(ctx.L, "uel0105", at_x, at_z);
        ask(ctx.L, script::suite_supply, id);
        const auto ordered = ask(ctx.L, script::suite_build_structure, id, structure, x, z);
        if (!ordered) spdlog::error("[buildsite] {} setup raised: {}", test, ordered.error);
    };
    engineer_builds("Test 1", lx, lz, kStruct, wx, wz);
    for (osc::u32 i = 0; i < 900; i++) ctx.sim.tick();

    int on_water = 0, on_land = 0;
    ctx.sim.entity_registry().for_each([&](const osc::sim::Entity& e) {
        if (e.destroyed() || !e.is_unit()) return;
        const auto& u = static_cast<const osc::sim::Unit&>(e);
        if (u.blueprint_id() != kStruct) return;
        const auto& p = u.position();
        if (terrain->get_terrain_height(p.x, p.z) < water) {
            on_water++;
            spdlog::warn("[buildsite] {} #{} stands at ({:.1f},{:.1f}) where "
                         "the ground is {:.2f}, below the {:.2f} water line",
                         kStruct, u.entity_id(), p.x, p.z,
                         terrain->get_terrain_height(p.x, p.z), water);
        } else {
            on_land++;
        }
    });
    spdlog::info("[buildsite] after ordering '{}' onto open water: {} on land, "
                 "{} ON WATER", kStruct, on_land, on_water);
    report(on_water == 0,
           fmt::format("Test 1: ordering a land-only '{}' onto open "
                       "water produced NO structure on water ({} on land, {} "
                       "on water) — either snapped to the nearest valid "
                       "position or refused, both of which honour the "
                       "blueprint", kStruct, on_land, on_water));

    // -- 1b --
    // Within reach of land, so there has to be a building. Otherwise refusing everything would
    // do for 1.
    osc::f32 sw_x = 0, sw_z = 0;
    bool shore = false;
    for (osc::f32 z = 40.0f; z < mh - 40.0f && !shore; z += 4.0f) {
        for (osc::f32 x = 40.0f; x < mw - 40.0f && !shore; x += 4.0f) {
            if (terrain->get_terrain_height(x, z) >= water) continue;
            // Water here, land within 4 ogrids, and some more of it behind.
            for (int d = 2; d <= 4 && !shore; ++d) {
                const osc::f32 cx = x + static_cast<osc::f32>(d);
                if (terrain->get_terrain_height(cx, z) <= water + 0.5f) continue;
                if (terrain->get_terrain_height(cx + 3.0f, z) <= water + 0.5f)
                    continue;
                sw_x = x; sw_z = z; shore = true;
            }
        }
    }
    if (!shore) {
        spdlog::info("[buildsite] no shoreline with dry land within 4 ogrids "
                     "on this map — the snap branch is not asserted here");
    } else {
        spdlog::info("[buildsite] shoreline water at ({:.1f},{:.1f}) height "
                     "{:.2f}", sw_x, sw_z,
                     terrain->get_terrain_height(sw_x, sw_z));
        engineer_builds("Test 1b", sw_x + 8.0f, sw_z, "ueb2101", sw_x, sw_z);
        for (osc::u32 i = 0; i < 900; i++) ctx.sim.tick();
        int pd_land = 0, pd_water = 0;
        ctx.sim.entity_registry().for_each([&](const osc::sim::Entity& e) {
            if (e.destroyed() || !e.is_unit()) return;
            const auto& u = static_cast<const osc::sim::Unit&>(e);
            if (u.blueprint_id() != "ueb2101") return;
            const auto& p = u.position();
            if (terrain->get_terrain_height(p.x, p.z) < water) pd_water++;
            else pd_land++;
        });
        spdlog::info("[buildsite] land-only 'ueb2101' ordered 2-4 ogrids into "
                     "the water: {} on land, {} on water", pd_land, pd_water);
        report(pd_land > 0 && pd_water == 0,
               fmt::format("Test 1b: a build ordered just off the shore "
                           "was SNAPPED to the nearest valid position and "
                           "stands on land — {} on land, {} on water (this is "
                           "the branch a refuse-everything implementation "
                           "fails)", pd_land, pd_water));
    }

    // -- 2 --
    const auto before = osc::sim::build_start_range_census();
    // Open land for the way.
    osc::f32 fx = lx, fz = lz;
    for (int d = 40; d <= 90; d += 5) {
        const osc::f32 cx = lx + static_cast<osc::f32>(d);
        if (cx >= mw - 8.0f) break;
        if (terrain->get_terrain_height(cx, lz) > water + 1.0f) { fx = cx; fz = lz; }
    }
    const osc::f32 order_dist =
        std::sqrt((fx - lx) * (fx - lx) + (fz - lz) * (fz - lz));
    engineer_builds("Test 2", lx, lz, kStruct, fx, fz);
    for (osc::u32 i = 0; i < 1200; i++) ctx.sim.tick();
    const auto& after = osc::sim::build_start_range_census();
    const osc::u64 starts = after.starts - before.starts;
    const osc::u64 oor = after.out_of_range - before.out_of_range;
    spdlog::info("[buildsite] ordered a build {:.1f} ogrids from the engineer: "
                 "{} BuildMobile start(s), {} of them out of range "
                 "(worst excess {:.1f} ogrids)",
                 order_dist, starts, oor, after.worst_excess);
    report(order_dist >= 30.0f,
           fmt::format("Test 2a: the order really was distant — {:.1f} "
                       "ogrids, far beyond any engineer's MaxBuildDistance "
                       "(denominator)", order_dist));
    report(starts > 0,
           fmt::format("Test 2b: the engineer travelled and started the "
                       "build — {} BuildMobile start(s); zero would mean this "
                       "gate measured nothing", starts));
    report(oor == 0,
           fmt::format("Test 2c: no build began at a site the builder "
                       "had not reached — {} of {} start(s) out of range",
                       oor, starts));

    spdlog::info("Buildsite test: {}/{} passed", pass, pass + fail);
    return fail;
}

} // namespace osc::test
