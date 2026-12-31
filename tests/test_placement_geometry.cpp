// Which squares a rectangle covers. The far edge does not count: [48, 52) with squares of two
// ogrids is 24 and 25, and not 26, or nothing could be built right beside a building.

#include <catch2/catch_test_macros.hpp>

#include "lua/lua_state.hpp"
#include "lua/moho_bindings.hpp"
#include "map/heightmap.hpp"
#include "map/pathfinding_grid.hpp"
#include "map/terrain.hpp"
#include "sim/manipulator.hpp"
#include "sim/shield.hpp"
#include "sim/sim_state.hpp"
#include "sim/unit.hpp"
#include "sim/unit_command.hpp"
#include "renderer/input_handler.hpp"
#include "ui/build_in_hand.hpp"
#include "ui/ui_control.hpp"
#include "ui/ui_dispatch.hpp"
#include "ui/world_view.hpp"

#include <algorithm>
#include <cmath>
#include <optional>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

extern "C" {
#include <lua.h>
#include <lauxlib.h>
}

using osc::map::Heightmap;
using osc::map::PathfindingGrid;

namespace {

const osc::map::Terrain& flat_ground() {
    static const osc::map::Terrain ground(
        Heightmap(64, 64, 1.0f / 128.0f, std::vector<osc::u16>(65 * 65, 1000)), 0.0f, false);
    return ground;
}

} // namespace

TEST_CASE("a site covers the squares it touches and none past its far edge",
          "[placement][geometry]") {
    const PathfindingGrid grid(flat_ground());
    osc::u32 gx0, gz0, gx1, gz1;
    // 4 by 4 round (50,50): 24 and 25.
    grid.site_cells(48.0f, 48.0f, 52.0f, 52.0f, gx0, gz0, gx1, gz1);
    CHECK((gx0 == 24 && gz0 == 24 && gx1 == 25 && gz1 == 25));
    // A hair further, and it touches the next one.
    grid.site_cells(47.5f, 47.5f, 52.5f, 52.5f, gx0, gz0, gx1, gz1);
    CHECK((gx0 == 23 && gz0 == 23 && gx1 == 26 && gz1 == 26));
    // Nothing at all still covers one: the range must never turn over.
    grid.site_cells(20.0f, 20.0f, 20.0f, 20.0f, gx0, gz0, gx1, gz1);
    CHECK((gx0 == 10 && gz0 == 10 && gx1 == 10 && gz1 == 10));
}

// A building that is gone leaves its ground free.
namespace {

/// A finished one of 4 by 4, with its ground taken.
osc::u32 place_finished_structure(osc::sim::SimState& sim, osc::i32 army,
                                  float wx, float wz) {
    auto s = std::make_unique<osc::sim::Unit>();
    s->set_army(army);
    s->set_position({wx, 0.0f, wz});
    s->add_category("STRUCTURE");
    s->set_footprint_size(4, 4);
    auto id = sim.entity_registry().register_entity(std::move(s));
    auto* u = static_cast<osc::sim::Unit*>(sim.entity_registry().find(id));
    const auto body = u->footprint();
    sim.claim_ground(id, {{body.rect(body.origin(wx, wz))}, osc::map::kLayerLand});
    return id;
}

} // namespace

TEST_CASE("a destroyed structure frees its site for a rebuild",
          "[placement][lifecycle]") {
    osc::lua::LuaState lua;
    osc::sim::SimState sim(lua.raw(), nullptr);
    osc::map::Heightmap hm(128, 128, 0.1f,
                           std::vector<osc::u16>(129 * 129, 0));
    sim.set_terrain(
        std::make_unique<osc::map::Terrain>(std::move(hm), 0.0f, false));
    sim.build_pathfinding_grid();
    REQUIRE(sim.pathfinding_grid() != nullptr);

    auto r = lua.do_string(R"(
        __blueprints = {
            testmex = {
                Categories = { 'STRUCTURE' },
                Footprint = { SizeX = 4, SizeZ = 4 },
            },
        }
        return true
    )");
    REQUIRE(r.ok());

    // It has its place.
    auto mex = place_finished_structure(sim, 0, 50.0f, 50.0f);
    CHECK_FALSE(sim.can_build_at("testmex", 50.0f, 50.0f, 0, 0));

    // It dies.
    sim.entity_registry().unregister_entity(mex);

    // And now it is free.
    CHECK(sim.can_build_at("testmex", 50.0f, 50.0f, 0, 0));
    CHECK_FALSE(sim.pathfinding_grid()->ground_taken({50, 50}));
}

TEST_CASE("freeing one structure does not open its neighbour's cells",
          "[placement][lifecycle]") {
    osc::lua::LuaState lua;
    osc::sim::SimState sim(lua.raw(), nullptr);
    osc::map::Heightmap hm(128, 128, 0.1f,
                           std::vector<osc::u16>(129 * 129, 0));
    sim.set_terrain(
        std::make_unique<osc::map::Terrain>(std::move(hm), 0.0f, false));
    sim.build_pathfinding_grid();

    auto r = lua.do_string(R"(
        __blueprints = {
            testmex = {
                Categories = { 'STRUCTURE' },
                Footprint = { SizeX = 4, SizeZ = 4 },
            },
        }
        return true
    )");
    REQUIRE(r.ok());

    // Two side by side: each has its own ground, so the one that stays keeps all of it.
    auto left = place_finished_structure(sim, 0, 50.0f, 50.0f);
    place_finished_structure(sim, 0, 54.0f, 50.0f);

    sim.entity_registry().unregister_entity(left);

    // That one's place is free,
    CHECK(sim.can_build_at("testmex", 50.0f, 50.0f, 0, 0));
    // and this one's is not.
    CHECK_FALSE(sim.can_build_at("testmex", 54.0f, 50.0f, 0, 0));
}

// An engineer that guards an unfinished building goes on with it. FAF's AI does that with
// buildings whose builder has died.
TEST_CASE("an engineer can resume a half-built structure",
          "[placement][lifecycle][resume]") {
    osc::lua::LuaState lua;
    osc::sim::SimState sim(lua.raw(), nullptr);
    osc::map::Heightmap hm(128, 128, 0.1f,
                           std::vector<osc::u16>(129 * 129, 0));
    sim.set_terrain(
        std::make_unique<osc::map::Terrain>(std::move(hm), 0.0f, false));
    sim.build_pathfinding_grid();

    auto r = lua.do_string(R"(
        __blueprints = {
            testmex = {
                Categories = { 'STRUCTURE' },
                Footprint = { SizeX = 4, SizeZ = 4 },
                Economy = { BuildTime = 10, BuildCostMass = 20,
                            BuildCostEnergy = 40 },
            },
        }
        return true
    )");
    REQUIRE(r.ok());

    // Half built, and nobody at it.
    auto mex = std::make_unique<osc::sim::Unit>();
    mex->set_army(0);
    mex->set_position({50.0f, 0.0f, 50.0f});
    mex->add_category("STRUCTURE");
    mex->set_blueprint_id("testmex");
    mex->set_unit_id("testmex");
    mex->set_footprint_size(4, 4);
    mex->set_max_health(100.0f);
    mex->set_health(40.0f);
    mex->set_fraction_complete(0.4f);
    mex->set_is_being_built(true);
    auto mex_id = sim.entity_registry().register_entity(std::move(mex));

    // The engineer stands beside it.
    auto eng = std::make_unique<osc::sim::Unit>();
    eng->set_army(0);
    eng->set_position({50.0f, 0.0f, 50.0f});
    eng->add_category("REPAIR"); // it goes on with it as a repair (exe 0x00619be0)
    eng->set_build_rate(5.0f);
    auto eng_id = sim.entity_registry().register_entity(std::move(eng));
    auto* e = static_cast<osc::sim::Unit*>(sim.entity_registry().find(eng_id));

    osc::sim::UnitCommand guard{};
    guard.type = osc::sim::CommandType::Guard;
    guard.target_id = mex_id;
    e->push_command(guard, false);

    auto* m = static_cast<osc::sim::Unit*>(sim.entity_registry().find(mex_id));
    const float before = m->fraction_complete();

    for (int i = 0; i < 40; i++) sim.tick();

    m = static_cast<osc::sim::Unit*>(sim.entity_registry().find(mex_id));
    REQUIRE(m != nullptr);
    // It gets on.
    CHECK(m->fraction_complete() > before);
    CHECK_FALSE(e->is_building());
}

TEST_CASE("A row of buildings goes in whole steps from the press on", "[placement][ui]") {
    using osc::ui::build_line_sites;
    // Footprint, step, and where the mouse went: along, across, slanting, back, nowhere.
    for (const auto [foot, step] : {std::pair{1.0f, 1.0f}, {1.0f, 2.0f}, {5.0f, 8.0f}, {4.0f, 15.0f}})
        for (const auto [dx, dz] : {std::pair{40.0f, 0.0f}, {0.0f, -31.0f}, {33.0f, 12.0f},
                                    {-29.0f, 29.0f}, {-3.0f, 50.0f}, {0.0f, 0.0f}, {7.9f, 1.0f}}) {
            const auto row = build_line_sites(100, 100, 100 + dx, 100 + dz, foot, foot, step, step);
            CAPTURE(foot, step, dx, dz);
            osc::f32 ax = 100, az = 100, bx = 100 + dx, bz = 100 + dz;
            osc::ui::snap_build_site(foot, foot, ax, az);
            osc::ui::snap_build_site(foot, foot, bx, bz);
            const osc::f32 along = std::max(std::abs(bx - ax), std::abs(bz - az));
            REQUIRE(row.size() == static_cast<size_t>(along / step) + 1);
            CHECK((row[0].x == ax && row[0].z == az));
            for (size_t i = 1; i < row.size(); ++i) {
                const osc::f32 x = std::abs(row[i].x - row[i - 1].x), z = std::abs(row[i].z - row[i - 1].z);
                CHECK(std::max(x, z) == step); // beside each other, and never on each other
            }
            // As near the straight line to the end as whole ogrids let it.
            const osc::f32 part = along > 0 ? static_cast<osc::f32>(row.size() - 1) * step / along : 0;
            CHECK(std::abs(row.back().x - (ax + (bx - ax) * part)) <= 0.51f);
            CHECK(std::abs(row.back().z - (az + (bz - az) * part)) <= 0.51f);
        }
    // A step for each side, as a template has it.
    CHECK(build_line_sites(0, 0, 40, 10, 1, 1, 10, 3).size() == 5);
    CHECK(build_line_sites(0, 0, 10, 40, 1, 1, 10, 3).size() == 14);
    CHECK(build_line_sites(0, 0, 40, 10, 1, 1, 0, 0).size() == 1);
}

TEST_CASE("What a drag shows is what it orders", "[placement][ui]") {
    osc::lua::LuaState lua;
    osc::sim::SimState sim(lua.raw(), nullptr);
    osc::ui::UIControlRegistry registry;
    osc::map::Heightmap hm(256, 256, 0.1f, std::vector<osc::u16>(257 * 257, 0));
    sim.set_terrain(std::make_unique<osc::map::Terrain>(std::move(hm), 0.0f, false));
    sim.build_pathfinding_grid();
    sim.build_visibility_grid();
    sim.add_army("ARMY_1", "ARMY_1");
    osc::lua::register_moho_bindings(lua, sim);
    osc::lua::register_ui_bindings(lua, registry);
    REQUIRE(lua.do_string(R"(
        local function structure(foot, skirt, shift, ...)
            local physics = { SkirtSizeX = skirt, SkirtSizeZ = skirt, SkirtOffsetX = shift, SkirtOffsetZ = shift }
            return { Categories = { 'STRUCTURE', unpack(arg) }, Physics = physics,
                     Footprint = { SizeX = foot, SizeZ = foot } }
        end
        rawset(_G, '__blueprints', {
            small = structure(1, 2, -0.5, 'DRAGBUILD'),
            large = structure(5, 8, -1.5, 'DRAGBUILD'),
            alone = structure(1, 2, -0.5),
            builder = { Economy = { MaxBuildDistance = 10 } },
        })
    )").ok());

    osc::renderer::InputHandler input;
    input.set_player_army(0);
    sim.set_focus_army(0);
    lua_pushstring(lua.raw(), "__osc_input_handler");
    lua_pushlightuserdata(lua.raw(), &input);
    lua_rawset(lua.raw(), LUA_REGISTRYINDEX);
    auto made = std::make_unique<osc::sim::Unit>();
    made->set_army(0);
    made->set_blueprint_id("builder");
    made->add_category("ENGINEER");
    made->set_motion_type("RULEUMT_Land");
    made->set_position({100.0f, 0.0f, 90.0f});
    const auto id = sim.entity_registry().register_entity(std::move(made));
    auto& builder = static_cast<osc::sim::Unit&>(*sim.entity_registry().find(id));
    input.set_selected({id});

    struct Seen {
        std::vector<osc::ui::PlannedBuilding> shown;
        size_t allowed = 0;
        std::vector<osc::sim::UnitCommand> ordered;
    };
    auto& in_hand = osc::ui::build_in_hand(lua.raw());
    // Press, look, let go: the orders are the allowed ones, in the same places.
    const auto drag = [&](const char* what, osc::f32 foot, osc::f32 bx, osc::f32 bz, bool shift = false) {
        in_hand.blueprint = what;
        in_hand.foot_x = in_hand.foot_z = foot;
        Seen seen;
        const size_t before = shift ? builder.command_queue().size() : 0;
        seen.shown = osc::ui::planned_buildings(lua.raw(), sim, 100, 100, bx, bz, 0);
        osc::ui::UIDispatch dispatch;
        dispatch.issue_build_line(lua.raw(), &sim, &input, 100, 100, bx, bz, shift);
        const auto& queue = builder.command_queue();
        for (size_t i = before; i < queue.size(); ++i) seen.ordered.push_back(queue[i]);
        size_t next = 0;
        for (const auto& b : seen.shown) {
            if (!b.allowed) continue;
            ++seen.allowed;
            REQUIRE(next < seen.ordered.size());
            CHECK(seen.ordered[next].blueprint_id == b.blueprint);
            CHECK((seen.ordered[next].target_pos.x == b.at.x && seen.ordered[next].target_pos.z == b.at.z));
            ++next;
        }
        return seen;
    };
    const auto forget = [&] { builder.clear_commands("test"); };

    for (const auto [what, foot, step] : {std::tuple{"small", 1.0f, 2.0f}, {"large", 5.0f, 8.0f}}) {
        const auto row = drag(what, foot, 140, 100);
        CHECK(row.shown.size() == static_cast<size_t>(40 / step) + 1);
        CHECK(row.allowed == row.shown.size()); // nothing in the way, so nothing is dropped
        CHECK(row.ordered.size() == row.shown.size());
        forget();
    }
    const auto one = drag("alone", 1, 140, 100);
    CHECK((one.shown.size() == 1 && one.ordered.size() == 1));
    CHECK(one.ordered[0].target_pos.x == 100.5f); // where the press was
    forget();

    // Something in the middle of the row: red, and the others stay.
    place_finished_structure(sim, 0, 110.0f, 100.0f);
    const auto gap = drag("small", 1, 140, 100);
    CHECK((gap.allowed > 0 && gap.allowed < gap.shown.size()));
    CHECK(gap.ordered.size() == gap.allowed);
    // The queue is begun anew, and with Shift gone on with; what is ordered already is in the way.
    const auto again = drag("small", 1, 140, 100, true);
    CHECK((again.shown.size() == gap.shown.size() && again.ordered.empty()));
    CHECK(drag("small", 1, 100, 140, true).ordered.size() == 20); // the first place is taken
    forget();

    // Only within the reach of everybody who is selected.
    in_hand.in_reach = true;
    const auto near = drag("small", 1, 100, 60);
    for (const auto& b : near.shown)
        CHECK(b.allowed == (std::hypot(b.at.x - 100, b.at.z - 90) <= 10));
    CHECK((near.allowed > 0 && near.allowed < near.shown.size()));
    forget();
    in_hand.in_reach = false;

    // A template: all of its buildings, and the next one beside it.
    REQUIRE(lua.do_string("SetActiveBuildTemplate({ 4, 10, { 'small', 1, 0, 0 }, { 'large', 2, 0.5, 5.5 } })").ok());
    CHECK(drag("small", 1, 100, 100).ordered.size() == 2);
    forget();
    const auto pairs = drag("small", 1, 100, 60);
    CHECK((pairs.shown.size() == 10 && pairs.shown[0].blueprint == "small" && pairs.shown[1].blueprint == "large"));
    CHECK(pairs.shown[2].at.z == pairs.shown[0].at.z - 10);
}

TEST_CASE("the interface asks about a site with what the player knows",
          "[placement][ui]") {
    osc::lua::LuaState lua;
    osc::sim::SimState sim(lua.raw(), nullptr);
    osc::map::Heightmap hm(128, 128, 0.1f, std::vector<osc::u16>(129 * 129, 0));
    sim.set_terrain(std::make_unique<osc::map::Terrain>(std::move(hm), 0.0f, false));
    sim.build_pathfinding_grid();
    sim.build_visibility_grid();
    sim.add_army("ARMY_1", "ARMY_1");
    sim.add_army("ARMY_2", "ARMY_2");
    REQUIRE(lua.do_string(R"(
        __blueprints = {
            testmex = { Categories = { 'STRUCTURE' }, Footprint = { SizeX = 4, SizeZ = 4 } },
        }
    )").ok());

    const auto id = place_finished_structure(sim, 1, 50.0f, 50.0f);
    auto* theirs = static_cast<osc::sim::Unit*>(sim.entity_registry().find(id));
    // Nobody has seen it: the place looks free, and is not.
    CHECK(sim.can_order_build_at("testmex", 50.0f, 50.0f, 0));
    CHECK_FALSE(sim.can_build_at("testmex", 50.0f, 50.0f));
    theirs->set_recon(0, osc::sim::kReconBlip | osc::sim::kReconRadar);
    CHECK_FALSE(sim.can_order_build_at("testmex", 50.0f, 50.0f, 0));

    // What the army has ordered counts as there, for the interface.
    auto builder = std::make_unique<osc::sim::Unit>();
    builder->set_army(0);
    builder->set_motion_type("RULEUMT_Land");
    osc::sim::UnitCommand order;
    order.type = osc::sim::CommandType::BuildMobile;
    order.blueprint_id = "testmex";
    order.target_pos = {80.0f, 0.0f, 50.0f};
    builder->push_command(order, true);
    sim.entity_registry().register_entity(std::move(builder));
    CHECK_FALSE(sim.can_order_build_at("testmex", 83.0f, 50.0f, 0));
    CHECK(sim.can_order_build_at("testmex", 84.0f, 50.0f, 0)); // they may touch
    CHECK(sim.can_build_at("testmex", 83.0f, 50.0f));

    // Two ogrids off the edge.
    CHECK_FALSE(sim.can_order_build_at("testmex", 4.0f, 90.0f, 0));
    CHECK(sim.can_order_build_at("testmex", 5.0f, 90.0f, 0));
    CHECK(sim.can_build_at("testmex", 4.0f, 90.0f));

    // This is asked in every frame, so the scripts' state is not asked again: what a screen
    // shows must not move a garbage collection of theirs.
    REQUIRE(lua.do_string(R"(
        __blueprints = { late = { Categories = { 'DRAGBUILD' }, Footprint = { SizeX = 9, SizeZ = 9 } } }
    )").ok());
    CHECK(sim.can_order_build_at("testmex", 84.0f, 50.0f, 0));
    CHECK_FALSE(sim.can_order_build_at("testmex", 83.0f, 50.0f, 0));
    // Nor for a name that the match did not begin with.
    CHECK(sim.build_row_step("late") == 0.0f);
    CHECK(sim.build_place("late", 84.0f, 50.0f).x == sim.build_place("nothing", 84.0f, 50.0f).x);
}

// -- What can move and is built in the field --
// The original asks of it what it asks of its every later step.

namespace {

/// A lake eight deep up to x 40, its bank to x 80, a plain, and on that a hill with steep sides.
struct LakeAndPlain {
    osc::lua::LuaState lua;
    osc::sim::SimState sim{lua.raw(), nullptr};
    std::vector<std::pair<const char*, osc::map::Footprint>> kinds;

    LakeAndPlain() {
        std::vector<osc::u16> heights;
        for (int z = 0; z <= 128; ++z)
            for (int x = 0; x <= 128; ++x) {
                const bool hill = x > 100 && x < 112 && z > 100 && z < 112;
                heights.push_back(static_cast<osc::u16>(std::clamp((x - 40) * 5, 0, 200) + (hill ? 100 : 0)));
            }
        sim.set_terrain(std::make_unique<osc::map::Terrain>(
            Heightmap(128, 128, 0.1f, std::move(heights)), 8.0f, true));
        sim.build_pathfinding_grid();
        sim.add_army("ARMY_1", "ARMY_1");
        REQUIRE(lua.do_string(R"(
            local function moves(type, foot, skirt, needs)
                needs.SizeX, needs.SizeZ = foot, foot
                -- Neither is asked of what can move; in the game a carrier's list says land.
                return { Categories = {}, Footprint = needs,
                         Physics = { MotionType = type, MaxSpeed = 2, BuildOnLayerCaps = { LAYER_Orbit = true },
                                     MaxGroundVariation = 0, SkirtSizeX = skirt, SkirtSizeZ = skirt,
                                     SkirtOffsetX = (foot - skirt) / 2, SkirtOffsetZ = (foot - skirt) / 2 } }
            end
            __blueprints = {
                walker = moves('RULEUMT_Land', 3, 7, { MaxSlope = 0.75, MaxWaterDepth = 0.05 }),
                crawler = moves('RULEUMT_Amphibious', 5, 9, { MaxSlope = 0.75, MaxWaterDepth = 25 }),
                ship = moves('RULEUMT_Water', 2, 2, { MinWaterDepth = 1.5 }),
                diver = moves('RULEUMT_SurfacingSub', 8, 12, { MinWaterDepth = 5 }),
                flyer = moves('RULEUMT_Air', 6, 10, {}),
                -- It has a motion and no speed, so it is a building (exe 0x00525d77).
                still = { Categories = {}, Footprint = { SizeX = 3, SizeZ = 3 }, Physics = { MotionType = 'RULEUMT_Land' } },
                house = { Categories = { 'STRUCTURE' }, Footprint = { SizeX = 3, SizeZ = 3 } },
            }
        )").ok());
        const auto body = [](int cells, osc::u8 caps, float slope, float least, float most) {
            osc::map::Footprint f;
            f.size_x = f.size_z = static_cast<osc::u8>(cells);
            f.caps = caps;
            f.max_slope = slope;
            f.min_water_depth = least;
            f.max_water_depth = most;
            return f;
        };
        using osc::map::walked_layers;
        kinds = {{"walker", body(3, walked_layers("RULEUMT_Land"), .75f, 0, .05f)},
                 {"crawler", body(5, walked_layers("RULEUMT_Amphibious"), .75f, 0, 25)},
                 {"ship", body(2, walked_layers("RULEUMT_Water"), 0, 1.5f, 0)},
                 {"diver", body(8, walked_layers("RULEUMT_SurfacingSub"), 0, 5, 0)},
                 {"flyer", body(6, osc::map::kLayerAir, 0, 0, 0)}};
    }

    /// Something four by four, body and all, with a skirt of twelve.
    void build(float x, float z) {
        const auto id = place_finished_structure(sim, 0, x, z);
        auto& unit = static_cast<osc::sim::Unit&>(*sim.entity_registry().find(id));
        unit.set_skirt(12, 12, -4, -4);
        osc::sim::CollisionShape body;
        body.type = osc::sim::CollisionShapeType::BOX;
        body.sx = body.sy = body.sz = 2;
        unit.set_collision_shape(body);
    }
    std::string why_not(const char* bp, float x, float z, osc::i32 army) const {
        std::string why;
        return sim.can_build_at(bp, x, z, 0, army, &why) ? "" : why;
    }
    std::string why_no_order(const char* bp, float x, float z) const {
        std::string why;
        return sim.can_order_build_at(bp, x, z, 0, &why) ? "" : why;
    }
};

} // namespace

TEST_CASE("What can move is begun only where it can stand", "[placement]") {
    LakeAndPlain map;
    const auto& grid = *map.sim.pathfinding_grid();
    for (const auto& [name, body] : map.kinds) {
        INFO(name);
        int may = 0, may_not = 0, wrong = 0;
        for (float z = -2; z <= 130; z += 1.5f)
            for (float x = -2; x <= 130; x += 1.5f) {
                const bool stands = grid.may_stand(body, body.origin(x, z));
                ++(stands ? may : may_not);
                wrong += map.sim.can_build_at(name, x, z) != stands; // a builder begins
                wrong += map.sim.can_build_at(name, x, z, 0, 0) != stands; // a computer looks
                // The player's orders keep off the edge besides.
                const std::string why = map.why_no_order(name, x, z);
                wrong += why.empty() ? !stands : (why != "edge" && stands);
            }
        CHECK((may > 0 && may_not > 0));
        CHECK(wrong == 0);
    }
    const auto may = [&](const char* bp, float x, float z) { return map.sim.can_build_at(bp, x, z); };
    CHECK((may("walker", 90, 60) && !may("walker", 20, 60) && !may("walker", 101, 106)));
    CHECK((may("crawler", 90, 60) && may("crawler", 20, 60) && !may("crawler", 101, 106)));
    CHECK((!may("ship", 90, 60) && may("ship", 20, 60)));
    CHECK((!may("diver", 90, 60) && may("diver", 20, 60) && !may("diver", 49, 60)));
    CHECK((may("flyer", 90, 60) && may("flyer", 20, 60) && may("flyer", 101, 106)));
    // On the bank a walker stands and a building does not, nor what has no speed.
    CHECK((may("walker", 70, 60) && !may("house", 70, 60) && !may("still", 70, 60)));
    CHECK((may("house", 90, 60) && may("still", 90, 60)));
}

TEST_CASE("Beside a building, what can move is begun up to its foot and ordered up to its skirt",
          "[placement]") {
    LakeAndPlain map;
    map.build(90, 60); // foot 88 to 92, skirt 84 to 96
    // The walker's foot begins 1.5 before its middle, its skirt 3.5.
    CHECK(map.why_not("walker", 92.5f, 60.5f, -1) == "occupied");
    CHECK(map.why_not("walker", 93.5f, 60.5f, -1).empty());
    CHECK(map.why_not("walker", 93.5f, 60.5f, 0) == "building");
    CHECK(map.why_no_order("walker", 93.5f, 60.5f) == "building");
    // Further off the two skirts overlap, but the body of the building is not in reach.
    CHECK(map.why_not("walker", 96.5f, 60.5f, 0).empty());
    CHECK(map.why_no_order("walker", 96.5f, 60.5f) == "building");
    CHECK(map.why_not("walker", 99.5f, 60.5f, 0).empty());
    CHECK(map.why_no_order("walker", 99.5f, 60.5f).empty());
    // Nothing on the ground keeps what flies from being begun over it.
    CHECK(map.why_not("flyer", 90, 60, -1).empty());
    CHECK(map.why_not("flyer", 90, 60, 0) == "building");
    CHECK(map.why_no_order("flyer", 90, 60) == "building");

    // One that can move is in the player's way while it is being built, and never in the computer's.
    auto half = std::make_unique<osc::sim::Unit>();
    half->set_army(0);
    half->set_motion_type("RULEUMT_Air");
    half->set_footprint_size(6, 6);
    half->set_skirt(10, 10, -2, -2);
    half->set_position({110, 20, 30});
    half->set_is_being_built(true);
    const auto id = map.sim.entity_registry().register_entity(std::move(half));
    CHECK(map.why_no_order("walker", 114.5f, 30.5f) == "building");
    CHECK(map.why_not("walker", 114.5f, 30.5f, 0).empty());
    static_cast<osc::sim::Unit*>(map.sim.entity_registry().find(id))->set_is_being_built(false);
    CHECK(map.why_no_order("walker", 114.5f, 30.5f).empty());

    // What the army has ordered is in the way of the next order, by both their skirts.
    auto builder = std::make_unique<osc::sim::Unit>();
    builder->set_army(0);
    builder->set_motion_type("RULEUMT_Land");
    osc::sim::UnitCommand order;
    order.type = osc::sim::CommandType::BuildMobile;
    order.blueprint_id = "crawler";
    order.target_pos = {90.5f, 0.0f, 90.5f};
    builder->push_command(order, true);
    map.sim.entity_registry().register_entity(std::move(builder));
    CHECK(map.why_no_order("walker", 97.5f, 90.5f) == "pending-build");
    CHECK(map.why_not("walker", 97.5f, 90.5f, 0) == "pending-build");
    CHECK(map.why_not("walker", 97.5f, 90.5f, -1).empty());
    CHECK(map.why_no_order("walker", 98.5f, 90.5f).empty());

    // A computer takes the first of its places that will do.
    const std::vector<osc::sim::Vector3> places{{20, 0, 60}, {90.5f, 0, 60.5f}, {97.5f, 0, 90.5f}, {99.5f, 0, 60.5f}};
    CHECK(map.sim.first_free_place("walker", 0, places) == 3);
    CHECK(map.sim.first_free_place("ship", 0, places) == 0);
    CHECK(map.sim.first_free_place("walker", 0, {places[0]}) == -1);
}

TEST_CASE("A computer's order for what can move goes to the next place in steps", "[placement]") {
    LakeAndPlain map;
    const auto find = [&](const char* bp, float x, float z, osc::i32 step = 0) -> std::optional<osc::sim::Vector3> {
        osc::sim::Vector3 at{};
        if (!map.sim.find_valid_build_site(bp, x, z, 0, 0, &at.x, &at.z, 8.0f, step)) return std::nullopt;
        return at;
    };
    // A good place is kept, but for the whole ogrids.
    const auto kept = find("walker", 90, 60);
    REQUIRE(kept);
    CHECK((std::abs(kept->x - 90) <= .5f && std::abs(kept->z - 60) <= .5f));
    CHECK(map.sim.can_build_at("walker", kept->x, kept->z));
    // From the lake a walker goes ashore and from the plain a ship to the water, however far
    // that is, by whole steps: 8, or the footprint where it is larger.
    for (const auto& [bp, x, step] : {std::tuple{"walker", 10.5f, 8.f}, {"ship", 110.f, 8.f}, {"diver", 110.f, 8.f}}) {
        INFO(bp);
        const auto at = find(bp, x, 60.5f);
        REQUIRE(at);
        CHECK(map.sim.can_build_at(bp, at->x, at->z));
        CHECK(std::abs(at->x - x) > 16);
        const float steps = std::abs(at->x - x) / step;
        CHECK(std::abs(steps - std::nearbyint(steps)) <= .5f / step);
        CHECK_FALSE(map.sim.can_build_at(bp, x + (at->x > x ? 1 : -1) * step * (std::nearbyint(steps) - 1), 60.5f));
    }
    // Nowhere within fifteen steps of one ogrid.
    CHECK_FALSE(find("walker", 10.5f, 60.5f, 1));
    // That far from the edge of the ground in play.
    map.sim.set_playable_rect(80, 0, 128, 128);
    const auto inside = find("walker", 82.5f, 60.5f);
    REQUIRE(inside);
    CHECK(inside->x >= 88);
    // An army that may leave it, as those of a mission, keeps the place it asked for.
    map.sim.set_playable_rect(100, 0, 128, 128);
    const auto moved = find("walker", 90, 60);
    REQUIRE(moved);
    CHECK(moved->x >= 108);
    map.sim.army_at(0)->set_ignores_playable_rect(true);
    const auto beyond = find("walker", 90, 60);
    REQUIRE(beyond);
    CHECK((beyond->x == kept->x && beyond->z == kept->z));
}
