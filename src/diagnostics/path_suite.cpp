/// Where units on land and water may go: `--path-test`, with the footprints of all units as a
/// part of it, and `--mapbounds-test`.

#include "diagnostics/suite_tools.hpp"
#include "diagnostics/integration_tests.hpp"

#include "blueprints/blueprint_store.hpp"
#include "core/math_types.hpp"
#include "core/types.hpp"
#include "lua/engine_bindings.hpp"
#include "lua/lua_state.hpp"
#include "map/footprint.hpp"
#include "map/pathfinding_grid.hpp"
#include "map/terrain.hpp"
#include "sim/sim_state.hpp"
#include "sim/unit.hpp"

extern "C" {
#include <lauxlib.h>
#include <lua.h>
}

#include <spdlog/fmt/fmt.h>
#include <spdlog/spdlog.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace osc::test {

// Footprints: every mobile unit of an ordinary match has the footprint of footprints.lua that
// retail would choose.
// What is right is worked out here a second time: /lua/RuleInit.lua runs in a Lua state of its
// own that only records what blueprints and footprints are given, and then retail's rule is
// applied (exe 0x005315e0: the same layers, the smallest max(|dx|, |dz|), the first of equals).
//   F1  there are footprints, and some blueprint is given another one than it states
//   F2  every mobile unit's SizeX, SizeZ and Flags are those of its footprint
//   F3  all others keep their own
//   F4  a unit for each footprint has the same on the C++ side
namespace {

struct RecordedFootprintSpec {
    int x, z, caps, flags;
    f32 max_slope, min_depth, max_depth;
};
struct RecordedUnitBlueprint {
    std::string id, motion_type;
    int foot_x = 0, foot_z = 0;     // what the snap starts from
    double max_speed = 0;
};
struct FootprintOracle {
    std::vector<RecordedFootprintSpec> specs;
    std::map<std::string, RecordedUnitBlueprint> units;
};
FootprintOracle* g_footprint_oracle = nullptr;

double oracle_number(lua_State* L, int table, const char* key, double fallback) {
    if (!lua_istable(L, table)) return fallback;
    lua_pushstring(L, key);
    lua_rawget(L, table);
    const double v = lua_isnumber(L, -1) ? lua_tonumber(L, -1) : fallback;
    lua_pop(L, 1);
    return v;
}

std::string oracle_string(lua_State* L, int table, const char* key) {
    if (!lua_istable(L, table)) return {};
    lua_pushstring(L, key);
    lua_rawget(L, table);
    const std::string v = lua_isstring(L, -1) ? lua_tostring(L, -1) : "";
    lua_pop(L, 1);
    return v;
}

int l_record_footprint_specs(lua_State* L) {
    g_footprint_oracle->specs.clear();
    for (int i = 1; i <= luaL_getn(L, 1); ++i) {
        lua_rawgeti(L, 1, i);
        const int t = lua_gettop(L);
        g_footprint_oracle->specs.push_back(
            {static_cast<int>(oracle_number(L, t, "SizeX", 0)),
             static_cast<int>(oracle_number(L, t, "SizeZ", 0)),
             static_cast<int>(oracle_number(L, t, "Caps", 0)),
             static_cast<int>(oracle_number(L, t, "Flags", 0)),
             static_cast<f32>(oracle_number(L, t, "MaxSlope", 0)),
             static_cast<f32>(oracle_number(L, t, "MinWaterDepth", 0)),
             static_cast<f32>(oracle_number(L, t, "MaxWaterDepth", 0))});
        lua_pop(L, 1);
    }
    return 0;
}

int l_record_unit_blueprint(lua_State* L) {
    RecordedUnitBlueprint u;
    u.id = oracle_string(L, 1, "BlueprintId");
    std::transform(u.id.begin(), u.id.end(), u.id.begin(),
                   [](unsigned char c) { return std::tolower(c); });
    lua_pushstring(L, "Physics");
    lua_rawget(L, 1);
    u.max_speed = oracle_number(L, lua_gettop(L), "MaxSpeed", 0);
    u.motion_type = oracle_string(L, lua_gettop(L), "MotionType");
    lua_pop(L, 1);
    // Without one it is the unit's size rounded up, and without a size it is 1.
    lua_pushstring(L, "Footprint");
    lua_rawget(L, 1);
    const int fp = lua_gettop(L);
    u.foot_x = static_cast<int>(oracle_number(L, fp, "SizeX", 0));
    u.foot_z = static_cast<int>(oracle_number(L, fp, "SizeZ", 0));
    lua_pop(L, 1);
    if (!u.foot_x)
        u.foot_x = static_cast<int>(std::ceil(oracle_number(L, 1, "SizeX", 1)));
    if (!u.foot_z)
        u.foot_z = static_cast<int>(std::ceil(oracle_number(L, 1, "SizeZ", 1)));
    g_footprint_oracle->units[u.id] = u;
    return 0;
}

// Retail's layers of each motion type (Moho 0x10899f4c): LAND 1, SEABED 2, SUB 4, WATER 8. 0 if
// it walks nowhere.
int oracle_caps(const std::string& mt) {
    if (mt == "RULEUMT_Land" || mt == "RULEUMT_Biped") return 1;
    if (mt == "RULEUMT_Amphibious") return 1 | 2;
    if (mt == "RULEUMT_Hover" || mt == "RULEUMT_AmphibiousFloating") return 1 | 8;
    if (mt == "RULEUMT_Water") return 8;
    if (mt == "RULEUMT_SurfacingSub") return 4 | 8;
    return 0;
}

} // namespace

int test_footprints(TestContext& ctx) {
    spdlog::info("=== FOOTPRINT TEST: mounted specs on mounted blueprints ===");
    int pass = 0, failures = 0;
    auto report = [&](bool ok, const std::string& text) {
        if (ok) { ++pass; spdlog::info("[PASS] footprint {}", text); }
        else { ++failures; spdlog::error("[FAIL] footprint {}", text); }
    };

    FootprintOracle oracle;
    {
        lua::LuaState state;
        blueprints::BlueprintStore store(state.raw());
        state.set_vfs(&ctx.vfs);
        state.set_blueprint_store(&store);
        const auto quiet = [](lua_State*) { return 0; };
        for (const char* name : {"LOG", "WARN", "SPEW", "_ALERT"})
            state.register_function(name, quiet);
        lua::register_blueprint_bindings(state);
        for (const char* name :
             {"RegisterProjectileBlueprint", "RegisterMeshBlueprint",
              "RegisterPropBlueprint", "RegisterBeamBlueprint",
              "RegisterEmitterBlueprint", "RegisterTrailEmitterBlueprint"})
            state.register_function(name, quiet);
        state.register_function("RegisterUnitBlueprint", l_record_unit_blueprint);
        state.register_function("SpecFootprints", l_record_footprint_specs);
        g_footprint_oracle = &oracle;
        auto loaded = state.do_string("doscript '/lua/RuleInit.lua'");
        g_footprint_oracle = nullptr;
        if (!loaded) {
            spdlog::error("[FAIL] footprint oracle: /lua/RuleInit.lua raised: {}",
                          loaded.error().message);
            return 1;
        }
    }

    const auto select = [&](const RecordedUnitBlueprint& u)
        -> const RecordedFootprintSpec* {
        const int caps = u.max_speed != 0 ? oracle_caps(u.motion_type) : 0;
        if (!caps) return nullptr;
        const RecordedFootprintSpec* best = nullptr;
        int score = 0x7fff;
        for (const auto& s : oracle.specs) {
            if (s.caps != caps) continue;
            const int d = std::max(std::abs(s.x - u.foot_x),
                                   std::abs(s.z - u.foot_z));
            if (d < score) { score = d; best = &s; }
        }
        return best;
    };

    int mobile = 0, changed = 0, mobile_bad = 0, other = 0, other_bad = 0;
    std::string sample, other_sample;
    std::map<const RecordedFootprintSpec*, std::string> live_subject;
    for (const auto& [id, u] : oracle.units) {
        const RecordedFootprintSpec* want = select(u);
        const bool surface = u.max_speed != 0 && oracle_caps(u.motion_type);
        const auto* entry = ctx.store.find(id);
        int x = -1, z = -1, flags = -1;
        if (entry) {
            ctx.store.push_lua_table(*entry, ctx.L);
            if (lua_istable(ctx.L, -1)) {
                lua_pushstring(ctx.L, "Footprint");
                lua_rawget(ctx.L, -2);
                const int fp = lua_gettop(ctx.L);
                x = static_cast<int>(oracle_number(ctx.L, fp, "SizeX", -1));
                z = static_cast<int>(oracle_number(ctx.L, fp, "SizeZ", -1));
                flags = static_cast<int>(oracle_number(ctx.L, fp, "Flags", 0));
                lua_pop(ctx.L, 1);
            }
            lua_pop(ctx.L, 1);
        }
        if (surface) {
            ++mobile;
            if (want && (want->x != u.foot_x || want->z != u.foot_z)) ++changed;
            if (want) live_subject.try_emplace(want, id);
            if (!want || x != want->x || z != want->z || flags != want->flags) {
                ++mobile_bad;
                if (sample.empty())
                    sample = fmt::format(
                        "; first: {} ({}) authored {}x{}, live {}x{} flags {}, "
                        "spec {}", id, u.motion_type, u.foot_x, u.foot_z, x, z,
                        flags, want ? fmt::format("{}x{} flags {}", want->x,
                                                  want->z, want->flags)
                                    : std::string("none"));
            }
        } else {
            ++other;
            if (x != u.foot_x || z != u.foot_z) {
                ++other_bad;
                if (other_sample.empty())
                    other_sample = fmt::format("; first: {} authored {}x{}, live "
                                               "{}x{}", id, u.foot_x, u.foot_z,
                                               x, z);
            }
        }
    }

    report(!oracle.specs.empty() && changed > 0,
           fmt::format("F1 denominator: {} specs mounted, {} of {} surface-mobile "
                       "blueprints author a footprint other than their spec",
                       oracle.specs.size(), changed, mobile));
    report(mobile > 0 && mobile_bad == 0,
           fmt::format("F2 blueprints: {} of {} surface-mobile blueprints carry "
                       "the spec retail selects{}", mobile - mobile_bad, mobile,
                       sample));
    report(other > 0 && other_bad == 0,
           fmt::format("F3 untouched: {} of {} structures and aircraft keep "
                       "their authored footprint{}", other - other_bad, other,
                       other_sample));

    // F4. One unit for each.
    const f32 cx = ctx.sim.terrain() ? ctx.sim.terrain()->map_width() * 0.5f : 0;
    const f32 cz = ctx.sim.terrain() ? ctx.sim.terrain()->map_height() * 0.5f : 0;
    int created = 0, created_bad = 0, flagged = 0;
    std::string created_sample;
    for (const auto& [spec, id] : live_subject) {
        const u32 eid = spawn(ctx.L, id, cx, cz);
        const auto* e = eid ? ctx.sim.entity_registry().find(eid) : nullptr;
        const auto* unit = e && e->is_unit() ? static_cast<const sim::Unit*>(e)
                                             : nullptr;
        ++created;
        if (spec->flags) ++flagged;
        if (!unit || unit->footprint_size_x() != static_cast<f32>(spec->x) ||
            unit->footprint_size_z() != static_cast<f32>(spec->z) ||
            unit->footprint_flags() != spec->flags ||
            // And what the ground must be like for them to stand on it.
            unit->footprint().caps !=
                (unit->afloat() ? spec->caps & ~map::kLayerSub : spec->caps) ||
            unit->footprint().max_slope != spec->max_slope ||
            unit->footprint().min_water_depth != spec->min_depth ||
            unit->footprint().max_water_depth != spec->max_depth) {
            ++created_bad;
            if (created_sample.empty())
                created_sample = unit
                    ? fmt::format("; first: {} is {}x{} flags {}, spec {}x{} "
                                  "flags {}", id, unit->footprint_size_x(),
                                  unit->footprint_size_z(),
                                  unit->footprint_flags(), spec->x, spec->z,
                                  spec->flags)
                    : fmt::format("; first: {} was not created", id);
        }
    }
    report(created > 0 && flagged > 0 && created_bad == 0,
           fmt::format("F4 live units: {} of {} created units (one per selected "
                       "spec, {} with IgnoreStructures) carry their spec, depths and "
                       "slope included{}",
                       created - created_bad, created, flagged, created_sample));

    spdlog::info("Footprint test: {}/{} passed", pass, pass + failures);
    return failures;
}

// Paths: a commander walks by the scripts' IssueMove.
//   A1  it has moved
//   A2  its height was the ground's
//   A3  it has arrived
//   B1, B2  three generators in a row were built, and nobody may stand there
//   B3  it walks round them to the other side
int test_path(TestContext& ctx) {
    // footprint_gate_{faf,vanilla} is a part of this one, because every path is walked with a
    // footprint.
    if (std::getenv("OSC_FOOTPRINT_CENSUS")) return test_footprints(ctx);
    if (const char* script = std::getenv("OSC_SIM_SCRIPT"))
        return test_sim_script(ctx, script);

    spdlog::info("=== PATH TEST: A* over terrain and around structures ===");
    int failures = 0;
    auto* grid = ctx.sim.pathfinding_grid();
    auto* terrain = ctx.sim.terrain();
    if (!grid || !terrain) {
        spdlog::error("[FAIL] path: no grid/terrain — nothing measured");
        return 1;
    }

    auto find_unit = [&](osc::u32 id) -> osc::sim::Unit* {
        auto* e = ctx.sim.entity_registry().find(id);
        return (e && e->is_unit()) ? static_cast<osc::sim::Unit*>(e) : nullptr;
    };

    // First open land with room for all of it.
    map::Footprint walker; // a commander's, on dry land
    walker.caps = map::kLayerLand;
    walker.max_slope = 0.75f;
    walker.max_water_depth = 0.05f;
    int ogx = 0, ogz = 0;
    bool have_open = false;
    const int pad = 60;
    for (int gz = pad; gz + pad < static_cast<int>(grid->grid_height()) && !have_open; gz += 6)
        for (int gx = pad; gx + pad < static_cast<int>(grid->grid_width()) && !have_open; gx += 6) {
            bool ok = true;
            for (int z = gz - pad; z <= gz + pad && ok; ++z)
                for (int x = gx - pad; x <= gx + pad && ok; ++x)
                    ok = grid->may_stand(walker, {x, z});
            if (ok) { ogx = gx; ogz = gz; have_open = true; }
        }
    if (!have_open) {
        spdlog::error("[FAIL] path: no patch of open land {} cells clear on "
                      "this map — the fixture cannot stand, so nothing was "
                      "measured", pad);
        return 1;
    }
    const osc::f32 cx = static_cast<f32>(ogx) + 1, cz = static_cast<f32>(ogz) + 1;
    const osc::f32 sy = terrain->get_surface_height(cx, cz);

    // uel0001 walks 1.7 a second and builds at rate 10 in both games.
    const osc::u32 uid = spawn(ctx.L, "uel0001", cx, cz);
    if (uid == 0 || !find_unit(uid)) {
        spdlog::error("[FAIL] path: could not create the commander — "
                      "nothing measured");
        return 1;
    }
    ask(ctx.L, script::suite_supply, uid, 400000);
    for (int t = 0; t < 10; ++t) ctx.sim.tick();

    // -- 1: 60 ogrids over open ground --
    // That takes about 360 ticks; it may take 900. Its height is compared every 10 ticks.
    const osc::f32 goal_x = cx + 60.0f;
    ask(ctx.L, script::suite_move, uid, goal_x, sy, cz);
    double best_progress = 0.0, min_dist1 = 1e9;
    int y_tracked = 0;
    for (int t = 0; t < 900; ++t) {
        ctx.sim.tick();
        if (t % 10 == 0) {
            auto* u = find_unit(uid);
            if (!u) break;
            const auto& p = u->position();
            best_progress = std::max(best_progress,
                                     static_cast<double>(p.x - cx));
            const double d = std::sqrt(std::pow(p.x - goal_x, 2.0) +
                                       std::pow(p.z - cz, 2.0));
            min_dist1 = std::min(min_dist1, d);
            const double surf = terrain->get_surface_height(p.x, p.z);
            if (std::fabs(p.y - surf) < 1.5) ++y_tracked;
            if (d < 6.0) break; // arrived
        }
    }
    auto* acu = find_unit(uid);
    if (!acu) {
        spdlog::error("[FAIL] path: the commander vanished mid-move — "
                      "nothing measured");
        return 1;
    }
    const bool a1 = best_progress >= 30.0;
    const bool a2 = y_tracked >= 2;
    const bool a3 = min_dist1 < 6.0;
    spdlog::info("[path] phase 1: moved {:.1f} of 60 units, {} Y-tracking "
                 "samples within 1.5 of terrain, closest {:.1f} from goal",
                 best_progress, y_tracked, min_dist1);
    if (!a1)
        spdlog::error("[FAIL] path: the commander moved only {:.1f} of 60 "
                      "units — the Move order never engaged the navigator",
                      best_progress);
    else
        spdlog::info("[PASS] path: A1 moved across open terrain");
    if (!a2)
        spdlog::error("[FAIL] path: only {} of the sampled positions sat "
                      "within 1.5 units of the terrain surface — the unit "
                      "is not following the ground (y={:.1f} vs surface "
                      "{:.1f})", y_tracked,
                      static_cast<double>(find_unit(uid)
                              ? find_unit(uid)->position().y : -1.0),
                      static_cast<double>(
                          terrain->get_surface_height(cx + 30.0f, cz)));
    else
        spdlog::info("[PASS] path: A2 Y tracked the terrain");
    if (!a3)
        spdlog::error("[FAIL] path: closest approach was {:.1f} units — "
                      "never arrived at the goal", min_dist1);
    else
        spdlog::info("[PASS] path: A3 arrived at the phase-1 goal");
    if (!a1) ++failures;
    if (!a2) ++failures;
    if (!a3) ++failures;

    // -- 2: round a wall --
    // Three generators across the way at cx+95; the commander is at cx+60. Each takes its
    // ground when it is begun.
    const osc::f32 wx = cx + 95.0f;
    const osc::f32 zc[3] = {cz - 13.0f, cz, cz + 13.0f};
    for (int i = 0; i < 3; ++i) {
        // The height is given in the place of z. Where they really stand is asked below.
        ask(ctx.L, script::suite_build_structure, uid, "ueb1101", wx,
            terrain->get_surface_height(wx, zc[i]));
        // Until it is finished. Asked of the registry, because an order may have been refused.
        const osc::u32 want_pgens = static_cast<osc::u32>(i) + 1;
        int waited = 0;
        for (; waited < 1200; ++waited) {
            ctx.sim.tick();
            int standing = 0;
            ctx.sim.entity_registry().for_each([&](const osc::sim::Entity& e) {
                if (e.destroyed() || !e.is_unit()) return;
                const auto& u = static_cast<const osc::sim::Unit&>(e);
                if (u.blueprint_id() == "ueb1101" && !u.is_being_built())
                    ++standing;
            });
            if (standing >= static_cast<int>(want_pgens)) break;
        }
        if (waited >= 1200) {
            spdlog::error("[FAIL] path: pgen {} of the wall never completed "
                          "within the budget — the build mechanism or the "
                          "footprint stamp is broken", want_pgens);
            ++failures;
            break;
        }
    }
    int pgens = 0;
    ctx.sim.entity_registry().for_each([&](const osc::sim::Entity& e) {
        if (e.destroyed() || !e.is_unit()) return;
        const auto& u = static_cast<const osc::sim::Unit&>(e);
        if (u.blueprint_id() == "ueb1101" && !u.is_being_built()) ++pgens;
    });
    const bool b1 = pgens == 3;
    if (!b1) {
        spdlog::error("[FAIL] path: {} of 3 wall pgens stand — the wall is "
                      "not a wall", pgens);
        ++failures;
    } else {
        spdlog::info("[PASS] path: B1 the 3-pgen wall stands");
    }
    // B2. Where they really stand, for the engine may have moved a site.
    bool any_open = false;
    std::vector<Vector3> wall;
    ctx.sim.entity_registry().for_each([&](const osc::sim::Entity& e) {
        if (e.destroyed() || !e.is_unit()) return;
        const auto& u = static_cast<const osc::sim::Unit&>(e);
        if (u.blueprint_id() != "ueb1101" || u.is_being_built()) return;
        const auto& p = u.position();
        wall.push_back(p);
        const map::Footprint foot = u.footprint();
        const map::OgridRect r = foot.rect(foot.origin(p.x, p.z));
        for (int z = r.z0; z < r.z1; ++z)
            for (int x = r.x0; x < r.x1; ++x)
                if (grid->may_stand(walker, {x, z})) any_open = true;
    });
    const bool b2 = !wall.empty() && !any_open;
    if (!b2) {
        spdlog::error("[FAIL] path: a commander may stand where the wall does: "
                      "its ground was not taken");
        ++failures;
    } else {
        spdlog::info("[PASS] path: B2 the wall blocks the grid");
    }

    // B3. From one side of a generator to the other, so that the straight way is closed. It
    // must arrive and never stand on the wall.
    const Vector3 through = wall.empty() ? Vector3{wx, sy, cz} : wall[wall.size() / 2];
    const auto order = [&](f32 x, f32 z) {
        ask(ctx.L, script::suite_move, uid, x, terrain->get_surface_height(x, z), z, true);
        auto* u = find_unit(uid);
        const map::Ogrid goal = walker.origin(x, z);
        for (int t = 0; u && t < 1400; ++t) {
            ctx.sim.tick();
            u = find_unit(uid);
            if (u && walker.origin(u->position().x, u->position().z) == goal) return true;
        }
        return false;
    };
    const bool at_start = order(through.x - 25.0f, through.z);
    const map::Ogrid from = walker.origin(through.x - 25.0f, through.z),
                     to = walker.origin(through.x + 40.0f, through.z);
    const bool closed = !grid->may_walk(walker, from, to);
    int on_wall = 0;
    bool arrived = false;
    ask(ctx.L, script::suite_move, uid, through.x + 40.0f,
        terrain->get_surface_height(through.x + 40.0f, through.z), through.z);
    for (int t = 0; t < 1400 && !arrived; ++t) {
        ctx.sim.tick();
        auto* u = find_unit(uid);
        if (!u) break;
        const map::Ogrid at = walker.origin(u->position().x, u->position().z);
        on_wall += !grid->may_stand(walker, at);
        arrived = at == to;
    }
    if (!at_start || !closed || !arrived || on_wall) {
        spdlog::error("[FAIL] path: B3 to the far side of the wall: at its near side={}, "
                      "straight way closed={}, arrived={}, ticks on the wall={}",
                      at_start, closed, arrived, on_wall);
        ++failures;
    } else {
        spdlog::info("[PASS] path: B3 routed around the wall to the far side, "
                     "never standing on it");
    }

    const int total = 6;
    const int passed = total - failures;
    spdlog::info("Path test: {}/{} passed", passed, total);
    return failures;
}

// == Units on land and water stay on the map ==
// Retail keeps them within the ground in play from the first tick (exe 0x0074c4de); aircraft
// may leave it for a while. No order names a place off the map (0x006f6779), so each part first
// gives one that is refused and then one at the edge.
// 1. the ground in play is the whole map;
// 2. twelve land units at the west edge push each other: none is ever outside, and one was at
// the edge;
// 3. eight ships at the edge of a smaller part of the map, with more water beyond it;
// 4. an aircraft does turn outside.
int test_mapbounds(TestContext& ctx) {
    spdlog::info("=== MAPBOUNDS TEST: land/naval units never leave "
                 "the map ===");
    int pass = 0, fail = 0;
    auto report = [&](bool ok, const std::string& msg) {
        if (ok) { pass++; spdlog::info("[PASS] {}", msg); }
        else    { fail++; spdlog::error("[FAIL] {}", msg); }
    };

    for (osc::u32 i = 0; i < 10; i++) ctx.sim.tick();
    auto* terrain = ctx.sim.terrain();
    const auto* grid = ctx.sim.pathfinding_grid();
    if (!terrain || !grid) {
        spdlog::error("[FAIL] mapbounds: no terrain/grid — nothing measured");
        spdlog::info("Mapbounds test: 0/4 passed");
        return 1;
    }
    const osc::f32 mw = static_cast<osc::f32>(terrain->map_width());
    const osc::f32 mh = static_cast<osc::f32>(terrain->map_height());

    // -- 1 --
    report(ctx.sim.has_playable_rect() &&
               ctx.sim.playable_x0() == 0.0f && ctx.sim.playable_z0() == 0.0f &&
               ctx.sim.playable_x1() == mw && ctx.sim.playable_z1() == mh,
           fmt::format("Test 1: playable rect initialised at session "
                       "start to the full map (got {} ({:.0f},{:.0f}) - "
                       "({:.0f},{:.0f}), want (0,0) - ({:.0f},{:.0f}))",
                       ctx.sim.has_playable_rect() ? "set" : "UNSET",
                       ctx.sim.playable_x0(), ctx.sim.playable_z0(),
                       ctx.sim.playable_x1(), ctx.sim.playable_z1(), mw, mh));

    using Spot = std::pair<osc::f32, osc::f32>;
    const auto unit = [&](osc::u32 id) -> const osc::sim::Unit* {
        const auto* e = ctx.sim.entity_registry().find(id);
        return e && e->is_unit() && !e->destroyed()
                   ? static_cast<const osc::sim::Unit*>(e) : nullptr;
    };
    const auto place = [&](const char* bp, const std::vector<Spot>& spots) {
        std::vector<osc::u32> ids;
        for (const auto& [x, z] : spots) {
            if (const osc::u32 id = spawn(ctx.L, bp, x, z)) ids.push_back(id);
        }
        return ids;
    };
    const auto send = [&](const std::vector<osc::u32>& ids, osc::f32 x, osc::f32 z) {
        std::string units;
        for (osc::u32 id : ids) units += fmt::format("{} ", id);
        const auto sent = ask(ctx.L, script::suite_move, units, x, terrain->get_surface_height(x, z), z);
        if (!sent) spdlog::error("[FAIL] mapbounds: {}", sent.error);
        size_t have = 0;
        for (osc::u32 id : ids) have += unit(id) && !unit(id)->command_queue().empty();
        return have;
    };
    // How near to the edge any of them came.
    const auto innermost = [&](const std::vector<osc::u32>& ids, int ticks, auto&& inside) {
        osc::f32 least = 1e9f;
        for (int t = 0; t < ticks; ++t) {
            ctx.sim.tick();
            for (osc::u32 id : ids)
                if (const auto* u = unit(id)) least = std::min(least, inside(u->position()));
        }
        return least;
    };

    // -- 2 --
    std::vector<Spot> spots;
    osc::f32 at_z = 0;
    for (osc::f32 z = 16.0f; z < mh - 28.0f && spots.empty(); z += 4.0f) {
        map::Footprint walker;
        walker.caps = map::kLayerLand;
        walker.max_slope = 0.75f;
        bool open = true;
        for (osc::f32 x = 0.5f; x < 24.0f && open; x += 1.0f)
            for (osc::f32 dz = 0; dz < 9.0f && open; dz += 1.0f)
                open = grid->may_stand(walker, walker.origin(x, z + dz));
        if (!open) continue;
        at_z = z + 3.0f;
        for (int n = 0; n < 12; ++n)
            spots.emplace_back(12.0f + 3.0f * static_cast<osc::f32>(n % 4),
                               z + 3.0f * static_cast<osc::f32>(n / 4));
    }
    {
        const auto ids = place("uel0201", spots);
        const size_t beyond = send(ids, -80.0f, at_z), had = send(ids, 0.0f, at_z);
        const osc::f32 least = innermost(ids, 500, [](const auto& p) { return p.x; });
        report(ids.size() == 12 && beyond == 0 && had == 12 && least >= 0.0f && least < 2.0f,
               fmt::format("Test 2: of {} land units {} take an order to x=-80 and {} "
                           "one to x=0, pressed together there none is nearer the outside "
                           "than {:.2f} in any tick, z={:.0f}", ids.size(), beyond, had, least, at_z));
        for (osc::u32 id : ids) if (unit(id)) ctx.sim.entity_registry().find(id)->mark_destroyed();
    }

    // -- 3 --
    spots.clear();
    const osc::f32 edge = mw - 40.0f, we = terrain->water_elevation();
    for (osc::f32 z = 16.0f; z < mh - 32.0f && spots.empty() && terrain->has_water(); z += 4.0f) {
        bool deep = true;
        for (osc::f32 x = edge - 42.0f; x < edge + 8.0f && deep; x += 2.0f)
            for (osc::f32 dz = -4.0f; dz <= 14.0f && deep; dz += 2.0f)
                deep = terrain->get_terrain_height(x, z + dz) < we - 3.0f;
        if (!deep) continue;
        at_z = z + 4.0f;
        for (int n = 0; n < 8; ++n)
            spots.emplace_back(edge - 40.0f + 9.0f * static_cast<osc::f32>(n % 4),
                               z + 10.0f * static_cast<osc::f32>(n / 4));
    }
    {
        const auto rect = [&](osc::f32 x1) {
            return ask(ctx.L, script::suite_playable_rect, x1, mh) && ctx.sim.playable_x1() == x1;
        };
        const bool narrowed = rect(edge);
        const auto ids = place("ues0103", spots);
        const size_t beyond = send(ids, edge + 20.0f, at_z), had = send(ids, edge - 0.2f, at_z);
        const osc::f32 least = innermost(ids, 700, [&](const auto& p) { return edge - p.x; });
        report(narrowed && ids.size() == 8 && beyond == 0 && had == 8 && least >= 0.0f && least < 2.0f,
               fmt::format("Test 3: of {} ships {} take an order to x={:.0f}, outside an area "
                           "that ends at {:.0f}, and {} one to its edge, pressed together there none "
                           "is nearer the outside than {:.2f} in any tick, z={:.0f}", ids.size(), beyond,
                           edge + 20.0f, edge, had, least, at_z));
        for (osc::u32 id : ids) if (unit(id)) ctx.sim.entity_registry().find(id)->mark_destroyed();
        rect(mw);
    }

    // -- 4 --
    {
        const osc::f32 az = mh * 0.5f;
        const auto ids = place("uea0102", {{128.0f, az}});
        const size_t beyond = send(ids, -80.0f, az), had = send(ids, 1.0f, az);
        const osc::f32 least = innermost(ids, 400, [](const auto& p) { return p.x; });
        report(ids.size() == 1 && beyond == 0 && had == 1 && least < 0.0f,
               fmt::format("Test 4: an aircraft does {}take an order to x=-80, sent to x=1 "
                           "it got to x={:.2f} — it CROSSED, retail's brief-excursion behaviour "
                           "(mutation: clamp the air paths -> x >= 0)", beyond ? "" : "not ", least));
    }

    spdlog::info("Mapbounds test: {}/4 passed", pass);
    (void)fail;
    return fail;
}

} // namespace osc::test
