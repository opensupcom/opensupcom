/// Who builds, and what is seen of it: `--kennel-test`, `--buildperm-test`,
/// `--buildbeam-test`.

#include "diagnostics/suite_tools.hpp"
#include "diagnostics/integration_tests.hpp"

#include "core/math_types.hpp"
#include "core/types.hpp"
#include "lua/lua_state.hpp"
#include "map/terrain.hpp"
#include "diagnostics/mesh_extent_probe.hpp"
#include "sim/ieffect.hpp"
#include "sim/sim_state.hpp"
#include "sim/unit.hpp"

extern "C" {
#include <lua.h>
}

#include <spdlog/fmt/fmt.h>
#include <spdlog/spdlog.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <map>
#include <memory>
#include <string>
#include <utility>

namespace osc::test {

// FAF's kennel builds its drone again when that is destroyed (terranunits.lua). Its script
// reads the drone's costs by brain:GetUnitBlueprint; without them its thread would die. A
// kennel is built, its drone is killed, and a new one has to come. Vanilla has no kennel.
int test_kennel(TestContext& ctx) {
    spdlog::info("=== KENNEL TEST: pod death -> rebuild path ===");

    int fail = 0;
    if (const auto error = scripts::run(ctx.L, script::suite_kennel)) {
        spdlog::error("KENNEL TEST: create Lua error: {}", *error);
        return 1;
    }

    // Long enough: it takes about 320.
    for (int i = 0; i < 1200; i++) ctx.sim.tick();

    bool na = false, failed = false;
    {
        lua_pushstring(ctx.L, "__kennel_na");
        lua_rawget(ctx.L, LUA_GLOBALSINDEX);
        na = lua_toboolean(ctx.L, -1) != 0;
        lua_pop(ctx.L, 1);
        lua_pushstring(ctx.L, "__kennel_failed");
        lua_rawget(ctx.L, LUA_GLOBALSINDEX);
        failed = lua_toboolean(ctx.L, -1) != 0;
        lua_pop(ctx.L, 1);
    }
    if (na) {
        spdlog::info("KENNEL TEST: not applicable (no xeb0104 in this corpus)");
        return 0;
    }

    // In any case, because the name is as in the file.
    int pods = 0, kennels = 0;
    ctx.sim.entity_registry().for_each([&](const sim::Entity& e) {
        if (e.destroyed()) return;
        std::string id = e.blueprint_id();
        std::transform(id.begin(), id.end(), id.begin(),
                       [](unsigned char c) { return std::tolower(c); });
        if (id == "xea3204") pods++;
        if (id == "xeb0104") kennels++;
    });
    spdlog::info("KENNEL TEST: live kennels={} live pods={}", kennels, pods);

    if (kennels == 0) {
        spdlog::error("[FAIL] kennel test: no live xeb0104 after creation");
        fail++;
    }
    if (failed || pods == 0) {
        spdlog::error("[FAIL] kennel test: pod never (re)spawned — the "
                      "rebuild path did not complete");
        fail++;
    }

    const int deaths = check_thread_errors(ctx.sim, "kennel");
    if (deaths > 0) fail += deaths;
    if (fail == 0) {
        spdlog::info("KENNEL TEST: PASS — pod died and was rebuilt, zero "
                     "thread deaths");
    } else {
        spdlog::error("KENNEL TEST: {}/{} failed — a thread died on a nil "
                      "BuildCostEnergy", fail, fail);
    }
    return fail;
}

// == Who takes an order to build ==
// Only a FACTORY, an ENGINEER, a POD or a NEEDMOBILEBUILD (exe 0x006f6d6f), whatever its
// BuildableCategory and its BuildRate say. So a scout does not, and a Monkeylord does; and the
// building is finished only if the builder has a rate. FAF gives units without one a rate of 0,
// vanilla 1.
int test_buildperm(TestContext& ctx) {
    auto& sim = ctx.sim;
    lua_State* gL = ctx.L;
    int pass = 0, fail = 0;
    auto report = [&](bool ok, const std::string& msg) {
        if (ok) { pass++; spdlog::info("[PASS] {}", msg); }
        else    { fail++; spdlog::error("[FAIL] {}", msg); }
    };
    auto count_bp = [&](const char* bp) -> int {
        int n = 0;
        sim.entity_registry().for_each([&](const osc::sim::Entity& e) {
            if (!e.destroyed() && e.blueprint_id() == bp) ++n;
        });
        return n;
    };

    // -- 1: what the blueprints say --
    const auto census = ask(gL, script::suite_builder_blueprints);
    const int total = census.whole(0);
    const int nocat = census.whole(1);
    const int masked = census.whole(2);
    const int catrate = census.whole(3);
    const int buildcap = census.whole(4);
    spdlog::info("[buildperm] census: {} unit blueprints; {} with no "
                 "BuildableCategory ({} of them rate-masked by the corpus's "
                 "own processing, {} with BuildRate); {} declaring "
                 "RULEUCC_Build", total, nocat, masked, catrate, buildcap);
    // None of them has RULEUCC_Build.
    report(total > 0 && buildcap == 0,
           fmt::format("Phase 1a: {} of {} unit blueprints declare "
                       "RULEUCC_Build — the filed mechanism stays absent, so "
                       "the engine owes no command-cap gate", buildcap, total));
    // Some have a rate and no BuildableCategory, and they do build.
    report(catrate > 0,
           fmt::format("Phase 1b: {} of {} unit blueprints author "
                       "BuildRate with no BuildableCategory — the corpus "
                       "depends on the engine permitting category-less "
                       "builders", catrate, total));

    // -- 2: a scout and a Monkeylord --
    // Neither has a BuildableCategory or a rate of its own.
    constexpr const char* kSite = "ueb1101";
    auto* terrain = sim.terrain();
    osc::f32 ex = -1, ez = -1;
    if (terrain)
        for (osc::f32 z = 80; z < terrain->map_height() - 80 && ex < 0; z += 12)
            for (osc::f32 x = 80; x < terrain->map_width() - 80 && ex < 0; x += 12)
                if (terrain->get_terrain_height(x, z) > terrain->water_elevation() + 0.5f &&
                    sim.can_build_at(kSite, x + 12, z, 0, 0) &&
                    sim.can_build_at("ueb0101", x, z, 0, 0)) {
                    ex = x;
                    ez = z;
                }
    if (ex < 0) {
        report(false, "Phase 2: no dry site on this map — the "
                      "behavioural half measured nothing");
        spdlog::info("Buildperm test: {}/{} passed", pass, pass + fail);
        return fail;
    }
    clear_ground(sim, ex + 12.0f, ez, 8.0f);
    struct Builder {
        osc::sim::Unit* unit;
        double rate, categories, build_time;
    };
    const auto builder = [&](const char* bp) {
        const auto made = ask(gL, script::suite_builder, bp, kSite, ex, ez);
        auto* e = sim.entity_registry().find(made.id());
        for (int i = 0; i < 5; ++i) sim.tick();
        return Builder{e && e->is_unit() ? static_cast<osc::sim::Unit*>(e) : nullptr,
                       made.number(1), made.number(2), made.number(3)};
    };
    // By a script, and as the interface and the network give one, because the script's own
    // function asks before the engine does.
    osc::sim::UnitCommand order;
    order.type = osc::sim::CommandType::BuildMobile;
    order.blueprint_id = kSite;
    order.target_pos = {ex + 12.0f, sim.surface_height(ex + 12.0f, ez), ez};
    const auto starts = [&] { return sim.build_callback_counts().on_start_build; };

    if (const auto [scout, rate, categories, build_time] = builder("uel0101"); !scout) {
        report(false, "Phase 2: could not create the scout uel0101 on this corpus");
    } else {
        const u64 before = starts();
        const int sites = count_bp(kSite);
        ask(gL, script::suite_build_mobile, scout->entity_id(), kSite, ex + 12.0f, 0, ez);
        const size_t by_script = scout->command_queue().size();
        sim.route_command({scout->entity_id()}, order, false);
        const size_t by_player = scout->command_queue().size();
        for (int i = 0; i < 100; ++i) sim.tick();
        report(categories == 0 && !scout->has_category("ENGINEER") &&
                   by_script == 0 && by_player == 0 && starts() == before &&
                   count_bp(kSite) == sites,
               fmt::format("Phase 2: a scout is no builder, and takes no order to "
                           "build from a script ({}) nor from a player ({}), {} builds began",
                           by_script, by_player, starts() - before));
        scout->mark_destroyed();
        for (int i = 0; i < 5; ++i) sim.tick();
    }

    if (const auto [spider, rate, catn, build_time] = builder("url0402"); !spider) {
        report(false, "Phase 2a: could not create url0402 on this corpus");
    } else {
        const u64 before = starts();
        const int sites = count_bp(kSite);
        sim.route_command({spider->entity_id()}, order, false);
        const size_t taken = spider->command_queue().size();
        for (int i = 0; i < 100 && count_bp(kSite) == sites; ++i) sim.tick();
        report(catn == 0 && spider->has_category("NEEDMOBILEBUILD") && taken == 1 &&
                   starts() > before && count_bp(kSite) > sites,
               fmt::format("Phase 2a: url0402 is NEEDMOBILEBUILD with {} BuildableCategory "
                           "entries, and takes the order ({}) and starts the build (OnStartBuild "
                           "{} -> {}, skeleton {} -> {}): the engine asks for neither the category "
                           "nor the rate", catn, taken, before, starts(), sites, count_bp(kSite)));

        // Whether it is finished goes by the rate that the game gives it, and how long it may
        // take by BuildTime and that rate.
        const int budget = build_time > 0 && rate > 0
            ? static_cast<int>(std::ceil(build_time / rate * 12.0)) + 400
            : 300;
        // Its own upkeep would eat what the army has; the rate is what is asked.
        for (int i = 0; i < budget; ++i) {
            if (i % 10 == 0) {
                ctx.lua_state.do_string(
                    "local br = __osc_bp_unit:GetAIBrain()\n"
                    "br:GiveResource('MASS', 1000) br:GiveResource('ENERGY', 10000)");
                lua_settop(gL, 0);
            }
            sim.tick();
        }
        osc::f32 frac = 0.0f;
        sim.entity_registry().for_each([&](const osc::sim::Entity& e) {
            if (!e.destroyed() && e.blueprint_id() == kSite)
                frac = std::max(frac, static_cast<const osc::sim::Unit&>(e).fraction_complete());
        });
        const bool completed = count_bp(kSite) > sites && frac >= 1.0f;
        report(rate > 0 ? completed : !completed,
               fmt::format("Phase 2b: the corpus gives it BuildRate={:.4g}, so in {} ticks "
                           "the build {} ({:.2f})", rate, budget,
                           rate > 0 ? "is completed" : "cannot be", frac));
        spider->mark_destroyed();
        for (int i = 0; i < 5; ++i) sim.tick();
    }

    spdlog::info("Buildperm test: {}/{} passed", pass, pass + fail);
    return fail;
}

// == The beams of building end with it ==
// The scripts make them in OnStartBuild and take them away in OnStopBuild, so the engine has to
// call both, once each. While something is built there must be beams, and soon afterwards as
// many as before.
int test_buildbeam(TestContext& ctx) {
    // OSC_FACTORY_POSE_CENSUS looks at factories instead.
    if (const char* fixture = std::getenv("OSC_FACTORY_POSE_CENSUS")) {
        std::ifstream stream(fixture);
        const std::string body((std::istreambuf_iterator<char>(stream)), {});
        if (!stream || body.empty()) {
            spdlog::error("[FAIL] factory pose fixture unavailable: {}", fixture);
            return 1;
        }
        const auto loaded = ctx.lua_state.do_string(body.c_str());
        if (!loaded) {
            spdlog::error("[FAIL] factory pose setup: {}", loaded.error().message);
            return 1;
        }
        lua_settop(ctx.L, 0);
        diagnostics::MeshExtentProbe mesh_probe(ctx.vfs, ctx.store, ctx.L);
        struct ExtentTotals {
            u32 samples=0, build_samples=0, below_samples=0, missing=0, invalid=0;
            u32 build_below=0, post_below=0, worst_tick=0;
            u64 vertices=0, below_vertices=0, hidden=0;
            f32 minimum=1e9f, min_root=1e9f;
            f32 worst_fraction=0, worst_root=0;
            Vector3 worst_vertex{};
            std::string bp, path, shader;
        };
        std::map<u32, ExtentTotals> extents;
        for (int i=0; i<3020; ++i) {
            ctx.sim.tick();
            if (i % 10 != 0) continue;
            lua_getglobal(ctx.L, "__pose_mesh_products");
            if (lua_istable(ctx.L, -1)) {
                for (int n=1;; ++n) {
                    lua_rawgeti(ctx.L, -1, n);
                    const u32 id = lua_isnumber(ctx.L,-1) ? static_cast<u32>(lua_tonumber(ctx.L,-1)) : 0;
                    lua_pop(ctx.L,1);
                    if (!id) break;
                    const auto* entity=ctx.sim.entity_registry().find(id);
                    if (!entity || !entity->is_unit() || entity->destroyed()) continue;
                    const auto& unit=static_cast<const sim::Unit&>(*entity);
                    auto& totals=extents[id];
                    totals.bp=unit.blueprint_id();
                    const auto sample=mesh_probe.sample(unit,[&](f32 x,f32 z) {
                        return ctx.sim.terrain()->heightmap().get_height(x,z);
                    });
                    if (!sample) { ++totals.missing; continue; }
                    ++totals.samples;
                    if (unit.fraction_complete()<1) ++totals.build_samples;
                    if (sample->below) {
                        ++totals.below_samples;
                        if (unit.fraction_complete()<1) ++totals.build_below;
                        else ++totals.post_below;
                    }
                    totals.vertices+=sample->vertices;
                    totals.below_vertices+=sample->below;
                    totals.hidden+=sample->hidden;
                    totals.invalid+=sample->invalid_bones;
                    if (sample->min_clearance<totals.minimum) {
                        totals.minimum=sample->min_clearance;
                        totals.path=sample->path; totals.shader=sample->shader;
                        totals.worst_tick=ctx.sim.tick_count();
                        totals.worst_fraction=unit.fraction_complete();
                        totals.worst_root=sample->root_clearance;
                        totals.worst_vertex=sample->lowest_point;
                    }
                    totals.min_root=std::min(totals.min_root,sample->root_clearance);
                }
            }
            lua_pop(ctx.L,1);
        }
        bool extent_population=extents.size()==120;
        for (const auto& [id,t] : extents) {
            extent_population &= t.samples>0 && t.vertices>0 && t.missing==0 && t.invalid==0;
            spdlog::info("MESH_EXTENT id={} bp={} samples={} build_samples={} vertices={} hidden={} "
                         "below_samples={} below_vertices={} min_clearance={} min_root={} missing={} invalid={} path={} shader={} "
                         "build_below={} post_below={} worst_tick={} fraction={} worst_root={} vertex={},{},{}",
                         id,t.bp,t.samples,t.build_samples,t.vertices,t.hidden,t.below_samples,t.below_vertices,
                         t.minimum,t.min_root,t.missing,t.invalid,t.path,t.shader,
                         t.build_below,t.post_below,t.worst_tick,t.worst_fraction,t.worst_root,
                         t.worst_vertex.x,t.worst_vertex.y,t.worst_vertex.z);
        }
        spdlog::info("MESH_EXTENT_POPULATION products={} resolved={}",extents.size(),extent_population);
        lua_getglobal(ctx.L, "__pose_pass");
        const bool passed = lua_isboolean(ctx.L,-1) && lua_toboolean(ctx.L,-1);
        lua_pop(ctx.L,1);
        const int deaths = check_thread_errors(ctx.sim,"factory pose");
        if (!passed || deaths || !extent_population) {
            spdlog::error("[FAIL] factory pose: expected 72 cases / 120 completed "
                         "products, no post-settle build-bone mismatches");
        } else {
            spdlog::info("[PASS] factory pose: 72 cases / 120 completed products; "
                        "no post-settle build-bone mismatches");
            return 0;
        }
        return 1;
    }
    spdlog::info("=== BUILDBEAM TEST: a build beam does not outlive "
                 "its construction ===");
    int pass = 0, fail = 0;
    auto report = [&](bool ok, const std::string& msg) {
        if (ok) { pass++; spdlog::info("[PASS] {}", msg); }
        else    { fail++; spdlog::error("[FAIL] {}", msg); }
    };

    auto is_live_beam = [](const std::unique_ptr<sim::IEffect>& fx) {
        if (!fx || fx->destroyed()) return false;
        using ET = sim::EffectType;
        return fx->type() == ET::BEAM_ENTITY_TO_ENTITY ||
               fx->type() == ET::ATTACHED_BEAM ||
               fx->type() == ET::BEAM_EMITTER;
    };
    auto count_all_beams = [&]() {
        int n = 0;
        for (const auto& fx : ctx.sim.effect_registry().all())
            if (is_live_beam(fx)) ++n;
        return n;
    };
    auto count_beams_for = [&](u32 builder_id) {
        int n = 0;
        for (const auto& fx : ctx.sim.effect_registry().all()) {
            if (!is_live_beam(fx)) continue;
            if (fx->entity_id() == builder_id ||
                fx->target_entity_id() == builder_id) ++n;
        }
        return n;
    };

    auto counts = [&]() {
        const auto& c = ctx.sim.build_callback_counts();
        // Vanilla's Cybran engineers do away with their bots, which are at work too.
        return std::pair<u64, u64>{c.on_start_build, c.on_stop_build + c.of_the_dead};
    };

    // Boot ticks so the scenario's ACU/props exist.
    for (osc::u32 i = 0; i < 10; i++) ctx.sim.tick();

    // A UEF engineer and a generator: it has a beam for each of its bones.
    auto* terrain = ctx.sim.terrain();
    const char* kEng = "uel0105";
    const char* kStruct = "ueb1101";
    const char* factory_bp = "ueb0201";
    if (const char* faction = std::getenv("OSC_BUILDBEAM_FACTION")) {
        if (std::strcmp(faction, "aeon") == 0) {
            kEng = "ual0105"; kStruct = "uab1101";
        } else if (std::strcmp(faction, "cybran") == 0) {
            kEng = "url0105"; kStruct = "urb1101";
        } else if (std::strcmp(faction, "seraphim") == 0) {
            kEng = "xsl0105"; kStruct = "xsb1101";
        } else if (std::strcmp(faction, "uef") != 0) {
            spdlog::error("[FAIL] unknown buildbeam fixture faction '{}'", faction);
            return 1;
        }
    }
    // A commander has other functions for it.
    std::string commander_bp;
    if (std::getenv("OSC_BUILDBEAM_COMMANDER")) {
        commander_bp = std::string(kEng, 3) + "0001";
        kEng = commander_bp.c_str();
    }
    spdlog::info("[beam] fixture engineer={} structure={} factory={}",
                 kEng, kStruct, factory_bp);

    // Each part at a place of its own.
    auto find_dry_spot = [&](osc::f32 start_x_frac, osc::f32& ox, osc::f32& oz) {
        if (!terrain) return false;
        const osc::f32 mw = static_cast<osc::f32>(terrain->map_width());
        const osc::f32 mh = static_cast<osc::f32>(terrain->map_height());
        const osc::f32 water = terrain->water_elevation();
        for (osc::f32 z = mh * 0.3f; z < mh - 40.0f; z += 8.0f) {
            for (osc::f32 x = mw * start_x_frac; x < mw - 40.0f; x += 8.0f) {
                if (terrain->get_terrain_height(x, z) <= water + 1.0f) continue;
                if (terrain->get_terrain_height(x + 6.0f, z) <= water + 1.0f)
                    continue;
                ox = x; oz = z;
                return true;
            }
        }
        return false;
    };

    // Level and dry, near the middle.
    osc::f32 ex = 0, ez = 0;
    const bool spot = find_dry_spot(0.25f, ex, ez);
    if (!spot) {
        spdlog::error("[FAIL] buildbeam: found no dry build site on this map — "
                      "nothing was measured");
        spdlog::info("Beam test: 0/0 passed");
        return 1;
    }

    const auto [sb0, ob0] = counts();
    // Something is built six ogrids beside the builder.
    const auto build_beside = [&](u32 builder, osc::f32 x, osc::f32 z) {
        return ask(ctx.L, script::suite_build_mobile, builder, kStruct, x + 6.0f,
                   terrain->get_surface_height(x + 6.0f, z), z);
    };
    const u32 eng_id = spawn(ctx.L, kEng, ex, ez);
    ask(ctx.L, script::suite_supply, eng_id);
    if (const auto ordered = build_beside(eng_id, ex, ez); !ordered) {
        spdlog::error("[FAIL] buildbeam setup raised: {}", ordered.error);
        spdlog::info("Beam test: 0/0 passed");
        return 1;
    }

    // -- Half built --
    // At tick 30 of about 63.
    bool reached_mid = false;
    u32 struct_id = 0;
    for (int i = 0; i < 40; i++) {
        ctx.sim.tick();
        const int beams = count_beams_for(eng_id);
        if (beams > 0) {
            reached_mid = true;
            // While it is there.
            ctx.sim.entity_registry().for_each([&](const sim::Entity& e) {
                if (struct_id || e.destroyed() || !e.is_unit()) return;
                if (e.blueprint_id() == kStruct) struct_id = e.entity_id();
            });
        }
    }
    const auto [sb_mid, ob_mid] = counts();
    const int beams_mid = count_beams_for(eng_id);
    // All garbage goes now: the bag holds its beams weakly, and they must stay all the same.
    lua_setgcthreshold(ctx.L, 0);
    spdlog::info("[beam] mid-build: OnStartBuild={} OnStopBuild={} live_beams={} "
                 "(engineer #{}, structure #{})",
                 sb_mid - sb0, ob_mid - ob0, beams_mid, eng_id, struct_id);
    report(reached_mid && beams_mid > 0,
           fmt::format("Test 1 (population): the build beam WAS drawn "
                       "during construction — {} live beam effect(s) at the "
                       "mid-build snapshot, so a post-build count of zero is "
                       "meaningful and not a vacuous 'never saw a beam'",
                       beams_mid));

    // -- Finished --
    // And 40 ticks more.
    bool completed = false;
    for (int i = 0; i < 600; i++) {
        ctx.sim.tick();
        if (i % 10 == 0) lua_setgcthreshold(ctx.L, 0);
        if (!completed) {
            bool any = false;
            ctx.sim.entity_registry().for_each([&](const sim::Entity& e) {
                if (e.destroyed() || !e.is_unit()) return;
                if (e.blueprint_id() == kStruct &&
                    e.fraction_complete() >= 1.0f &&
                    !static_cast<const sim::Unit&>(e).is_being_built()) {
                    any = true;
                }
            });
            if (any) {
                completed = true;
                spdlog::info("[beam] structure '{}' reached completion at +{} "
                             "ticks", kStruct, i + 1);
            }
        }
    }
    for (int i = 0; i < 40; i++) ctx.sim.tick();

    const auto [sb_end, ob_end] = counts();
    const int beams_end = count_beams_for(eng_id);
    const u64 d_start = sb_end - sb0;
    const u64 d_stop = ob_end - ob0;
    spdlog::info("[beam] post-completion: OnStartBuild={} OnStopBuild={} "
                 "live_beams={} (completed={})",
                 d_start, d_stop, beams_end, completed);

    // Begun once and ended once.
    report(d_start >= 1 && d_start == d_stop,
           fmt::format("Test 2 (pairing): the engine delivered "
                       "OnStartBuild and OnStopBuild in a 1:1 pair — "
                       "{} start / {} stop", d_start, d_stop));

    // As many beams as before.
    report(beams_end == 0,
           fmt::format("Test 3 (leak): no build beam outlives the "
                       "construction that created it — {} live beam effect(s) "
                       "after completion (was {} mid-build)",
                       beams_end, beams_mid));

    // -- 4: a factory --
    // Another class, the same two functions.
    {
        // A UEF one, because Cybran factories have sparks and no beams.
        const u32 fac_id = spawn(ctx.L, factory_bp, ex + 20.0f, ez + 20.0f);
        ask(ctx.L, script::suite_supply, fac_id);
        const auto ordered = ask(ctx.L, script::suite_build_in_factory, fac_id, "uel0105");
        if (!ordered) {
            spdlog::warn("[beam] Test 4 setup raised: {}", ordered.error);
        } else {
            const auto [fsb0, fob0] = counts();
            int fpeak = 0;
            for (int i = 0; i < 800; i++) {
                ctx.sim.tick();
                fpeak = std::max(fpeak, count_beams_for(fac_id));
                if (i % 10 == 0) lua_setgcthreshold(ctx.L, 0);
            }
            for (int i = 0; i < 40; i++) ctx.sim.tick();
            const auto [fsb1, fob1] = counts();
            const int fbeams = count_beams_for(fac_id);
            const u64 fds = fsb1 - fsb0, fdo = fob1 - fob0;
            spdlog::info("[beam] factory: peak_beams={} OnStartBuild={} "
                         "OnStopBuild={} post_beams={}", fpeak, fds, fdo, fbeams);
            if (fpeak == 0) {
                spdlog::warn("[SKIP] Test 4: factory never drew a build beam "
                             "— cannot judge the factory path");
            } else {
                report(fds >= 1 && fds == fdo,
                       fmt::format("Test 4a (factory pairing): the factory "
                                   "build paired OnStartBuild/OnStopBuild — "
                                   "{} start / {} stop", fds, fdo));
                report(fbeams == 0,
                       fmt::format("Test 4b (factory leak): no factory "
                                   "build beam outlived the unit it built — {} "
                                   "live beam effect(s) after completion (peak "
                                   "{})", fbeams, fpeak));
            }
        }
    }

    // -- 5: given up in the middle --
    // Its orders are cleared, and the beams have to go then as well.
    {
        osc::f32 cx2 = 0, cz2 = 0;
        const bool cspot = find_dry_spot(0.55f, cx2, cz2);
        if (!cspot) { cx2 = ex; cz2 = ez; }
        const u32 ceng_id = spawn(ctx.L, kEng, cx2, cz2);
        ask(ctx.L, script::suite_supply, ceng_id);
        if (const auto ordered = build_beside(ceng_id, cx2, cz2); !ordered) {
            spdlog::warn("[beam] Test 5 setup raised: {}", ordered.error);
        } else {
            const auto [csb0, cob0] = counts();
            // As soon as there is a beam.
            int cpeak = 0;
            bool drew = false;
            for (int i = 0; i < 60; i++) {
                ctx.sim.tick();
                cpeak = std::max(cpeak, count_beams_for(ceng_id));
                if (cpeak > 0) drew = true;
            }
            if (!drew) {
                spdlog::warn("[SKIP] Test 5: engineer never drew a beam before "
                             "the cancel — cannot judge the abandon path");
            } else {
                ask(ctx.L, script::suite_move, ceng_id, 0, 0, 0, true);
                // Some time to go.
                int cafter_cancel = 0;
                for (int i = 0; i < 80; i++) {
                    ctx.sim.tick();
                    cafter_cancel = std::max(cafter_cancel,
                                             count_beams_for(ceng_id));
                }
                const auto [csb1, cob1] = counts();
                const int cbeams = count_beams_for(ceng_id);
                const u64 cds = csb1 - csb0, cdo = cob1 - cob0;
                spdlog::info("[beam] abandon: peak_beams={} post_cancel_peak={} "
                             "OnStartBuild={} OnStopBuild={} final_beams={}",
                             cpeak, cafter_cancel, cds, cdo, cbeams);
                report(cds >= 1 && cds == cdo,
                       fmt::format("Test 5a (abandon pairing): a cancelled "
                                   "build still delivered the OnStopBuild that "
                                   "tears the beam down — {} start / {} stop",
                                   cds, cdo));
                report(cbeams == 0,
                       fmt::format("Test 5b (abandon leak): no build beam "
                                   "outlived an ABANDONED build — {} live beam "
                                   "effect(s) after cancel (peak {} during, "
                                   "{} after)", cbeams, cpeak, cafter_cancel));
            }
        }
    }

    // -- 6: with a helper --
    // Its beams count too, and those of its bots.
    {
        osc::f32 ax = 0, az = 0;
        const bool aspot = find_dry_spot(0.70f, ax, az);
        const int all_before = count_all_beams();
        const auto [asb0, aob0] = counts();
        const auto pair = ask(ctx.L, script::suite_assisted_build, kEng, kStruct, aspot ? ax : ex,
                              aspot ? az : ez,
                              std::getenv("OSC_BUILDBEAM_ASSIST_STRUCTURE") != nullptr);
        const u32 primary_id = pair.id(0);
        const u32 helper_id = pair.id(1);
        if (primary_id == 0 || helper_id == 0) {
            spdlog::error("[FAIL] Test 6 setup raised: {}",
                          pair ? std::string("missing engineer ids") : pair.error);
        } else {
            int primary_peak = 0;
            int helper_peak = 0;
            int all_peak = all_before;
            bool assisted_complete = false;
            for (int i = 0; i < 700; ++i) {
                ctx.sim.tick();
                primary_peak = std::max(primary_peak,
                                        count_beams_for(primary_id));
                helper_peak = std::max(helper_peak,
                                       count_beams_for(helper_id));
                all_peak = std::max(all_peak, count_all_beams());
                ctx.sim.entity_registry().for_each([&](const sim::Entity& e) {
                    if (e.destroyed() || !e.is_unit() ||
                        e.blueprint_id() != kStruct) return;
                    if (e.position().x > (aspot ? ax : ex) + 3.0f &&
                        e.fraction_complete() >= 1.0f &&
                        !static_cast<const sim::Unit&>(e).is_being_built())
                        assisted_complete = true;
                });
                if (assisted_complete && count_all_beams() == all_before)
                    break;
            }
            for (int i = 0; i < 40; ++i) ctx.sim.tick();
            const auto [asb1, aob1] = counts();
            const u64 ads = asb1 - asb0, ado = aob1 - aob0;
            const int all_after = count_all_beams();
            spdlog::info("[beam] assisted: primary_peak={} helper_peak={} "
                         "all={}->{}->{} OnStartBuild={} OnStopBuild={} "
                         "completed={}", primary_peak, helper_peak, all_before,
                         all_peak, all_after, ads, ado, assisted_complete);
            report(primary_peak > 0 && helper_peak > 0 &&
                       all_peak > all_before,
                   fmt::format("Test 6a (assisted population): both "
                               "builders drew beams — primary peak {}, helper "
                               "peak {}, global {} -> {}", primary_peak,
                               helper_peak, all_before, all_peak));
            report(assisted_complete && ads >= 2 && ads == ado,
                   fmt::format("Test 6b (assisted pairing): both builders "
                               "paired OnStartBuild/OnStopBuild — {} start / "
                               "{} stop (completed={})", ads, ado,
                               assisted_complete));
            report(all_after == all_before,
                   fmt::format("Test 6c (assisted leak): every helper and "
                               "build-bot beam returned to the global baseline "
                               "— {} before / {} after (peak {})", all_before,
                               all_after, all_peak));
        }
    }

    // A building that is repaired is destroyed. It goes at the end of the tick, and by then its
    // repairer has let go of it.
    {
        f32 rx = 0, rz = 0;
        const bool rspot = find_dry_spot(0.82f, rx, rz);
        const std::string repair_eng = std::string(kEng).substr(0, 3) + "0208";
        const int before = count_all_beams();
        const auto [rs0, ro0] = counts();
        const auto started = ask(ctx.L, script::suite_repair, repair_eng, kStruct,
                                 rspot ? rx : ex, rspot ? rz : ez, "IssueRepair");
        ask(ctx.L, script::suite_supply, started.id());
        // Vanilla's Cybran bots take their time.
        for (int i = 0; i < 50 && count_all_beams() <= before; ++i) ctx.sim.tick();
        const int during = count_all_beams();
        const auto [rs1, ro1] = counts();
        report(rspot && started && during > before && rs1 > rs0 && ro1 == ro0,
               fmt::format("Test 7a (repair population): {} beams {} -> {}, "
                           "start/stop {}/{}", repair_eng, before, during,
                           rs1 - rs0, ro1 - ro0));
        const auto fell = ctx.lua_state.do_string("__bb_rtarget:Destroy()\n");
        lua_settop(ctx.L, 0);
        ctx.sim.tick();
        const auto destroyed = ctx.lua_state.do_string(
            "return __bb_rstop==1 and __bb_rstop_live and not pcall(__bb_rtarget.GetEntityId,__bb_rtarget)\n");
        const bool stopped_live = fell && destroyed && lua_toboolean(ctx.L, -1);
        lua_settop(ctx.L, 0);
        report(stopped_live,
               "Test 7b (repair teardown): OnStopBuild once BEFORE target removal");
        for (int i = 0; i < 40; ++i) ctx.sim.tick();
        const int after = count_all_beams();
        const auto [rs2, ro2] = counts();
        report(after == before,
               fmt::format("Test 7c (repair leak): all beam endpoints {} -> {} -> {}",
                           before, during, after));
        report(rs2 - rs0 == ro2 - ro0 && rs2 == rs1,
               fmt::format("Test 7d (repair pairing): start/stop {}/{}",
                           rs2 - rs0, ro2 - ro0));
        spdlog::info("[beam] repair target destroyed: engineer={} before={} during={} "
                     "after={} stopped-live={} start/stop={}/{}", repair_eng,
                     before, during, after, stopped_live, rs2 - rs0, ro2 - ro0);
    }

    // The repair ends by another order, in two ways, and the building stays. FAF's Cybran bots
    // repair as well, and go on for 0.2 seconds after their engineer has stopped. So the
    // engineer's own calls are counted, and all others only in pairs.
    const auto own = [&](const char* what) {
        const auto r = ctx.lua_state.do_string(std::string("return ") + what);
        const int n = r ? static_cast<int>(lua_tonumber(ctx.L, -1)) : -1;
        lua_settop(ctx.L, 0);
        return n;
    };
    for (const bool guard : {false, true}) {
        for (const bool move : {false, true}) {
            f32 rx = 0, rz = 0;
            const bool spot = find_dry_spot(0.82f, rx, rz);
            const auto repair_eng = std::string(kEng).substr(0, 3) + "0208";
            const int before = count_all_beams();
            const auto [s0, o0] = counts();
            const auto started = ask(ctx.L, script::suite_repair, repair_eng, kStruct,
                                     spot ? rx : ex, spot ? rz : ez,
                                     guard ? "IssueGuard" : "IssueRepair");
            for (int i = 0; i < 50 && count_all_beams() <= before; ++i)
                ctx.sim.tick();
            const int during = count_all_beams();
            const auto [s1, o1] = counts();
            const int begun = own("__bb_rstart"), over = own("__bb_rstop");
            report(spot && started && during > before && begun == 1 && over == 0 && o1 == o0,
                   fmt::format("Test 8 population guard={} move={}: beams {} -> {}, start/stop {}/{}, everybody's {}/{}",
                               guard, move, before, during, begun, over, s1-s0, o1-o0));
            // The move is a player's, which replaces the repair; a script's goes behind it.
            const auto interrupted = ctx.lua_state.do_string(move ?
                "return __bb_reng:GetEntityId()" :
                "IssueClearCommands({__bb_reng})");
            if (move && interrupted) {
                const u32 id = static_cast<u32>(lua_tonumber(ctx.L, -1));
                const auto* reng = ctx.sim.entity_registry().find(id);
                sim::UnitCommand order;
                order.type = sim::CommandType::Move;
                if (reng) order.target_pos = reng->position();
                order.target_pos.x += 20;
                ctx.sim.route_command({id}, order, /*clear_existing=*/true);
            }
            lua_settop(ctx.L, 0);
            for (int i = 0; i < 40; ++i) ctx.sim.tick();
            const auto alive = ctx.lua_state.do_string(
                "return not __bb_rtarget:BeenDestroyed() and "
                "__bb_rtarget:GetHealth() < __bb_rtarget:GetMaxHealth()");
            const bool still_damaged = alive && lua_toboolean(ctx.L, -1);
            lua_settop(ctx.L, 0);
            const int after = count_all_beams();
            const auto [s2, o2] = counts();
            const int begun2 = own("__bb_rstart"), over2 = own("__bb_rstop");
            report(interrupted && still_damaged && after == before &&
                       begun2 == 1 && over2 == 1 && o2 - o0 == s2 - s0,
                   fmt::format("Test 8 teardown guard={} move={}: live damaged={} beams {} -> {} -> {}, start/stop {}/{}, everybody's {}/{}",
                               guard, move, still_damaged, before, during, after, begun2, over2, s2-s0, o2-o0));
            spdlog::info("[beam] repair command removed: guard={} move={} damaged={} beams={}->{}->{} start/stop={}/{}",
                         guard, move, still_damaged, before, during, after, s2-s0, o2-o0);
            ctx.lua_state.do_string("__bb_rtarget:Destroy() __bb_reng:Destroy()");
            lua_settop(ctx.L, 0);
            for (int i = 0; i < 40; ++i) ctx.sim.tick();
        }
    }

    ctx.lua_state.do_string(
        "rawset(_G, '__bb_reng', nil) rawset(_G, '__bb_rtarget', nil) "
        "rawset(_G, '__bb_rstart', nil) "
        "rawset(_G, '__bb_rstop', nil) rawset(_G, '__bb_rstop_live', nil)");
    const int deaths = check_thread_errors(ctx.sim, "buildbeam");
    if (deaths > 0) fail += deaths;
    spdlog::info("Beam test: {}/{} passed", pass, pass + fail);
    return fail;
}

} // namespace osc::test
