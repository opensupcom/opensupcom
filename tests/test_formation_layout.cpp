#include "lua/category_utils.hpp"
#include "lua/lua_state.hpp"
#include "sim/formation_instance.hpp"
#include "sim/formation_layout.hpp"
#include "sim/manipulator.hpp"
#include "sim/replay.hpp"
#include "sim/shield.hpp"
#include "sim/sim_state.hpp"
#include "sim/surface_steering.hpp"
#include "sim/unit.hpp"
extern "C" {
#include <lauxlib.h>
#include <lua.h>
}
#include <algorithm>
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <limits>
#include <numeric>

using namespace osc::sim;

TEST_CASE("spline velocity limits lateral correction and vector acceleration",
          "[motion]") {
    // When the bow turns it still moves on as before.
    const auto coast = surface_step_velocity({.5f, 0, 0}, {0, 0, 1},
                                             .5f, 1, 0, 0, .01f);
    CHECK(coast.x == Catch::Approx(.49f));
    CHECK(coast.z == 0);
    const auto steering = surface_step_velocity({.5f, 0, 0}, {0, 0, 1},
                                                .5f, 1, .01f, .03f, .01f);
    const float x = steering.x - coast.x, z = steering.z - coast.z;
    // Against its movement: it brakes.
    CHECK(std::sqrt(x * x + z * z) == Catch::Approx(.03f));
    const auto accelerate = surface_step_velocity({0, 0, .1f}, {0, 0, 1},
                                                  .5f, 1, .01f, .03f, .01f);
    CHECK(accelerate.z == Catch::Approx(.11f));
    const auto clamped = surface_step_velocity({0, 0, 2}, {0, 0, 1},
                                               2, .5f, 1, 1, 1);
    CHECK(clamped.z == Catch::Approx(.5f));
}

TEST_CASE("the 20-80 spline branch blends velocity rather than heading",
          "[motion]") {
    const auto ordinary = surface_step_velocity({.5f, 0, 0}, {0, 0, 1},
                                                .5f, 1, 0, 0, 0);
    CHECK(ordinary.x == .5f);
    CHECK(ordinary.z == 0);
    const auto stopped = surface_step_velocity({.5f, 0, 0}, {0, 0, 1},
                                               0, 1, 0, 0, 0);
    CHECK(stopped.x == Catch::Approx(.4f));
    CHECK(stopped.z == Catch::Approx(.1f));
}
using Catch::Approx;

TEST_CASE("formation destinations query physical bounds and transport "
          "exclusions",
          "[formation]") {
    SimState sim(nullptr, nullptr);
    Unit traveler;
    traveler.set_footprint_size(2, 8);
    traveler.set_layer("Water");
    auto owned = std::make_unique<Unit>();
    auto *obstacle = owned.get();
    obstacle->set_layer("Water");
    obstacle->set_position({24, 0, 20});
    obstacle->set_collision_shape({CollisionShapeType::BOX, 0, 0, 0, 1, 1, 1});
    sim.entity_registry().register_entity(std::move(owned));
    // The square goes from (19,16) to (27,24) and is not round (20,20).
    CHECK_FALSE(formation_destination_clear(traveler, sim.entity_registry(),
                                            {20, 0, 20}));
    obstacle->sample_tick_velocity();
    obstacle->set_position({24.1f, 0, 20});
    obstacle->sample_tick_velocity();
    CHECK(formation_destination_clear(traveler, sim.entity_registry(),
                                      {20, 0, 20}));
    obstacle->sample_tick_velocity(); // stopped; same occupied rectangle
    CHECK_FALSE(formation_destination_clear(traveler, sim.entity_registry(),
                                            {20, 0, 20}));
    obstacle->set_unit_state("Attached", true);
    CHECK(formation_destination_clear(traveler, sim.entity_registry(),
                                      {20, 0, 20}));
    obstacle->set_unit_state("Attached", false);
    traveler.add_command_cap("RULEUCC_Transport");
    traveler.snapshot_command_caps();
    traveler.set_unit_state("TransportLoading", true);
    CHECK(formation_destination_clear(traveler, sim.entity_registry(),
                                      {20, 0, 20}));
    traveler.set_unit_state("TransportLoading", false);
    CHECK_FALSE(formation_destination_clear(traveler, sim.entity_registry(),
                                            {20, 0, 20}));
    traveler.set_layer("Sub");
    CHECK(formation_destination_clear(traveler, sim.entity_registry(),
                                      {20, 0, 20}));
    obstacle->set_layer("Sub");
    CHECK_FALSE(formation_destination_clear(traveler, sim.entity_registry(),
                                            {20, 0, 20}));
}

TEST_CASE("a parked aircraft takes up its place, one in the air does not",
          "[formation][air][landing]") {
    SimState sim(nullptr, nullptr);
    Unit unit;
    unit.set_footprint_size(1, 4);
    unit.set_layer("Air");
    auto owned = std::make_unique<Unit>();
    auto *aircraft = owned.get();
    aircraft->set_motion_type("RULEUMT_Air");
    aircraft->set_position({20, 0, 20});
    aircraft->set_collision_shape({CollisionShapeType::BOX, 0, 0, 0, .5f, .5f, .5f});
    sim.entity_registry().register_entity(std::move(owned));
    const auto &registry = sim.entity_registry();
    aircraft->set_layer("Air");
    CHECK(formation_destination_clear(unit, registry, {20, 0, 20}, true));
    aircraft->set_layer("Land");
    CHECK_FALSE(formation_destination_clear(unit, registry, {20, 0, 20}, true));
    // Two further on: clear of the narrow footprint's corner, not of the square that
    // an aircraft coming down needs.
    CHECK(formation_destination_clear(unit, registry, {22, 0, 22}, true));
    osc::map::Footprint square;
    square.size_x = square.size_z = 4;
    CHECK_FALSE(formation_destination_clear(unit, registry, {22, 0, 22}, true, &square));
}

TEST_CASE("formation relocation visits complete perimeter rings",
          "[formation]") {
    std::vector<osc::Vector3> visited;
    const auto result =
        find_formation_destination({10, 0, 20}, [&](osc::Vector3 p) {
            visited.push_back(p);
            return p.x == 11 && p.z == 21;
        });
    REQUIRE(result);
    REQUIRE(visited.size() == 9);
    CHECK(visited[1].x == 9);
    CHECK(visited[1].z == 19);
    CHECK(visited[4].x == 10);
    CHECK(visited[4].z == 19);
    int probes = 0;
    CHECK_FALSE(find_formation_destination({}, [&](osc::Vector3) {
        ++probes;
        return false;
    }));
    // The place itself and 22 rings round it, 8r each.
    CHECK(probes == 2025);
    CHECK(formation_destinations_conflict({}, 2, {3, 0, 3}, 4));
    CHECK_FALSE(formation_destinations_conflict({}, 2, {4, 0, 3}, 4));
}

TEST_CASE("a nearby sidestep converges instead of orbiting",
          "[motion]") {
    for (const char *motion : {"RULEUMT_Water", "RULEUMT_Land", "RULEUMT_Hover",
                               "RULEUMT_Amphibious"}) {
        CAPTURE(motion);
        Unit u;
        u.set_motion_type(motion);
        u.set_max_speed(4.5f);
        u.set_max_acceleration(1.f);
        u.set_max_brake(1.f);
        u.set_turn_rate_rad(.5f);
        u.set_footprint_size(2, 4);
        u.set_position({20, 0, 20});
        u.navigator().set_goal({15.5f, 0, 20});
        int ticks = 0;
        while (u.navigator().is_moving() && ticks++ < 1200)
            u.navigator().update(u, u.max_speed(), .1, nullptr);
        CHECK_FALSE(u.navigator().is_moving());
        const auto stopped = u.position();
        for (int i = 0; i < 100; ++i)
            u.navigator().update(u, u.max_speed(), .1, nullptr);
        CHECK(u.position().x == stopped.x);
        CHECK(u.position().z == stopped.z);
    }
}

TEST_CASE("turn-speed cap distinguishes tight curves and rotate-on-spot",
          "[motion]") {
    const float unlimited = std::numeric_limits<float>::infinity();
    CHECK(surface_turn_speed(.45f, .05f, unlimited, {4, 0, 0}, {0, 0, 1}, false,
                             0, 0) == Approx(.05f));
    CHECK(surface_turn_speed(.45f, .05f, unlimited, {0, 0, 4}, {0, 0, 1}, false,
                             0, 0) == Approx(.45f));
    CHECK(surface_turn_speed(.45f, .05f, unlimited, {4, 0, 0}, {0, 0, 1}, true,
                             .25f, 0) == 0);
    CHECK(surface_turn_speed(.45f, .05f, unlimited, {0, 0, 4}, {0, 0, 1}, true,
                             .25f, 0) == Approx(.45f));
}

TEST_CASE(
    "formation request is shared and invokes authored Lua only on use",
    "[motion][formation]") {
    osc::lua::LuaState lua;
    SimState sim(lua.raw(), nullptr);
    osc::lua::push_category_name(lua.raw(), "MOBILE");
    lua_setglobal(lua.raw(), "filter");
    REQUIRE(lua.do_string(R"(
        calls=0
        function import(path)
            assert(path=='/lua/formations.lua')
            return { TestFormation=function(units)
                calls=calls+1
                assert(units[0] and units[1] and not units[2])
                return { {-1,0,filter,0,true}, {1,0,filter,0,true} }
            end }
        end
    )")
                .ok());
    std::vector<osc::u32> ids;
    for (int i = 0; i < 2; ++i) {
        auto u = std::make_unique<Unit>();
        u->set_max_speed(4);
        u->set_footprint_size(2, 2);
        u->add_category("MOBILE");
        u->set_motion_type("RULEUMT_Land");
        u->set_position({float(i * 10), 0, 0});
        lua_newtable(lua.raw());
        u->set_lua_table_ref(luaL_ref(lua.raw(), LUA_REGISTRYINDEX));
        ids.push_back(sim.entity_registry().register_entity(std::move(u)));
    }
    UnitCommand command;
    command.type = CommandType::Move;
    command.target_pos = {30, 0, 30};
    command.command_id = 27;
    command.formation_name = "TestFormation";
    sim.route_command(ids, command, false);
    auto *a = static_cast<Unit *>(sim.entity_registry().find(ids[0]));
    auto *b = static_cast<Unit *>(sim.entity_registry().find(ids[1]));
    auto formation = a->command_queue().front().formation;
    REQUIRE(formation);
    CHECK(formation == b->command_queue().front().formation);
    CHECK_FALSE(formation->initialized());
    REQUIRE(lua.do_string("assert(calls==0)").ok());
    // The two have changed places before it begins, and that has to count.
    a->set_position({10, 0, 0});
    b->set_position({0, 0, 0});
    SimContext ctx{sim.entity_registry(),
                   lua.raw(),
                   nullptr,
                   nullptr,
                   nullptr,
                   nullptr,
                   &sim};
    const int stack_before = lua_gettop(lua.raw());
    const auto pa = formation->destination(*a, ctx);
    const auto pb = formation->destination(*b, ctx);
    CHECK(pa.x == Approx(34));
    CHECK(pb.x == Approx(26));
    CHECK(pa.z == Approx(30));
    CHECK(pb.z == Approx(30));
    REQUIRE(lua.do_string("assert(calls==1)").ok());
    CHECK(lua_gettop(lua.raw()) == stack_before);
    // An ordinary order has no formation.
    command.formation_name.clear();
    command.target_pos = {31, 0, 30};
    command.command_id = 28;
    sim.route_command(ids, command, true);
    CHECK_FALSE(a->command_queue().front().formation);
    CHECK_FALSE(b->command_queue().front().formation);
}

TEST_CASE("replay retains formation request but never runtime pointers",
          "[motion][formation][replay]") {
    Replay replay;
    ScheduledCommand c;
    c.command.type = CommandType::Move;
    c.command.formation_name = "AuthoredFormation";
    c.command.formation_heading = 123.5f;
    c.unit_ids = {3, 7};
    c.command.formation = std::make_shared<FormationInstance>(
        c.unit_ids, c.command.formation_name, osc::Vector3{}, Quaternion{});
    replay.commands.push_back(c);
    Replay decoded;
    REQUIRE(Replay::deserialize(replay.serialize(), decoded));
    REQUIRE(decoded.commands.size() == 1);
    CHECK(decoded.commands[0].command.formation_name ==
          c.command.formation_name);
    CHECK(decoded.commands[0].command.formation_heading ==
          c.command.formation_heading);
    CHECK_FALSE(decoded.commands[0].command.formation);
    CHECK(decoded.commands[0].unit_ids == c.unit_ids);
}

TEST_CASE("formation slot ties follow retail's native partition",
          "[motion][formation]") {
    std::vector<float> keys;
    for (int i = 0; i < 65; ++i)
        keys.push_back(static_cast<float>(i % 5));
    // Worked out by retail's own code (Moho 0x101603b0), on numbers made here.
    const std::vector<size_t> expected{
        4,  59, 9,  54, 14, 49, 64, 29, 19, 44, 34, 24, 39, 8,  63, 38, 3,
        58, 33, 48, 53, 28, 13, 18, 43, 23, 2,  7,  12, 17, 22, 27, 32, 37,
        42, 47, 52, 57, 62, 41, 21, 46, 51, 36, 11, 16, 31, 6,  61, 26, 1,
        56, 25, 40, 30, 20, 45, 35, 0,  15, 50, 10, 55, 5,  60};
    CHECK(formation_slot_order(keys) == expected);
    // For small ones retail sorts in another way, which keeps equals in order.
    CHECK(formation_slot_order({3, 1, 2, 2, 3}) ==
          std::vector<size_t>{0, 4, 2, 3, 1});
    CHECK(formation_slot_order({}).empty());
}

TEST_CASE("formation placement uses authored filters and physical spacing",
          "[motion][formation]") {
    const std::vector<osc::Vector3> members{
        {10, 0, 10}, {20, 0, 10}, {15, 0, 20}};
    const std::vector<FormationSlot> slots{
        {{-1, 0, 0}, 1, {0, 1}}, {{1, 0, 0}, 1, {0, 1}}, {{0, 0, -1}, 2, {2}}};
    for (float footprint : {1.f, 4.f, 12.f}) {
        CAPTURE(footprint);
        const auto result =
            assign_formation_slots(members, slots, {}, 1, footprint);
        REQUIRE(result.size() == 3);
        std::vector<bool> seen(3, false);
        for (const auto &p : result) {
            CHECK_FALSE(seen[p.member]);
            seen[p.member] = true;
            CHECK(std::find(slots[p.slot].eligible_members.begin(),
                            slots[p.slot].eligible_members.end(),
                            p.member) != slots[p.slot].eligible_members.end());
            CHECK(p.offset.x ==
                  Approx(slots[p.slot].offset.x * (footprint + 2)));
            CHECK(p.offset.z ==
                  Approx(slots[p.slot].offset.z * (footprint + 2)));
            CHECK(p.row == slots[p.slot].row);
        }
    }
}

TEST_CASE("formation assignment is translation invariant without "
          "recentering slots",
          "[motion][formation]") {
    std::vector<osc::Vector3> members{{-5, 0, 0}, {5, 0, 0}};
    const std::vector<FormationSlot> slots{{{3, 0, 2}, 0, {0, 1}},
                                           {{5, 0, 2}, 0, {0, 1}}};
    const auto first = assign_formation_slots(members, slots, {}, 1, 1);
    for (auto &m : members) {
        m.x += 100;
        m.z -= 200;
    }
    const auto second = assign_formation_slots(members, slots, {}, 1, 1);
    REQUIRE(first.size() == 2);
    REQUIRE(second.size() == first.size());
    for (size_t i = 0; i < first.size(); ++i) {
        CHECK(second[i].member == first[i].member);
        CHECK(second[i].slot == first[i].slot);
        CHECK(second[i].offset.x == Approx(first[i].offset.x));
        // The 2 of the shape stays. Retail takes the middle off only to see who goes where.
        CHECK(second[i].offset.z == Approx(6));
    }
}

TEST_CASE(
    "predictive clearance uses oriented stopping boxes not a speed cone",
    "[motion][formation]") {
    SurfacePredictionBody mover{{0, 0, 0}, {0, 0, .4f}, {1, 0, 0}, {0, 0, 1},
                                2,         8,           1};
    SurfacePredictionBody blocker{{0, 0, 10}, {}, {1, 0, 0}, {0, 0, 1},
                                  2,          8,  1};
    CHECK(surface_prediction_closing(mover, blocker));
    CHECK_FALSE(surface_prediction_overlap(mover, blocker, true));
    // One that brakes faster looks less far ahead.
    mover.acceleration = 100;
    CHECK_FALSE(surface_prediction_closing(mover, blocker));
    mover.acceleration = 1;
    blocker.tick_velocity = mover.tick_velocity;
    CHECK_FALSE(surface_prediction_closing(mover, blocker));
    blocker.tick_velocity = {0, 0, 1};
    CHECK_FALSE(surface_prediction_closing(mover, blocker));

    mover.tick_velocity = {};
    blocker.tick_velocity = {};
    blocker.position = {0, 0, 7};
    CHECK(surface_prediction_overlap(mover, blocker));
    // A long hull across the way is in it, though its middle and its size are the same.
    blocker.right = {0, 0, -1};
    blocker.forward = {1, 0, 0};
    CHECK_FALSE(surface_prediction_overlap(mover, blocker));
}
