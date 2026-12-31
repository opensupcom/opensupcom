// How units push each other.
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "blueprints/blueprint_store.hpp"
#include "lua/lua_state.hpp"
#include "lua/moho_bindings.hpp"
#include "map/heightmap.hpp"
#include "sim/manipulator.hpp"
#include "sim/sim_state.hpp"
#include "sim/surface_contact.hpp"
#include "sim/unit.hpp"

extern "C" {
#include <lua.h>
}

#include <memory>

using Catch::Approx;
using osc::sim::SimState;
using osc::sim::Unit;

namespace {
void body(Unit &u, float x = 1, float y = 1, float z = 1) {
    u.set_blueprint_size(x, y, z);
    u.set_collision_shape({osc::sim::CollisionShapeType::BOX, 0, y * .5f, 0,
                           x * .5f, y * .5f, z * .5f});
}
} // namespace

TEST_CASE("steering occupancy uses narrow primitives and mobile exclusions",
          "[motion][prediction]") {
    SimState sim(nullptr, nullptr);
    Unit own;
    own.set_footprint_size(2, 6);
    own.set_layer("Land");
    auto candidate = std::make_unique<Unit>();
    body(*candidate, .5f, 1, .5f);
    candidate->set_motion_type("RULEUMT_Land");
    candidate->set_max_speed(3);
    candidate->set_footprint_size(2, 2);
    candidate->set_position({19.5f, 0, 20});
    auto* other = candidate.get();
    sim.entity_registry().register_entity(std::move(candidate));
    const auto occupied = [&] {
        return osc::sim::surface_footprint_occupied(
            own, sim.entity_registry(), {20, 0, 20});
    };
    // The square is [19,25] by [17,23], and the box around (22,20) is [21,23] in x. Retail uses
    // both.
    CHECK_FALSE(occupied());
    other->set_position({22,0,20});
    CHECK(occupied());
    other->set_layer("Water");
    CHECK_FALSE(occupied());
    other->set_layer("Land");
    own.set_footprint_flags(1); // the authored IgnoreStructures flag
    CHECK_FALSE(occupied());
    other->set_footprint_flags(1);
    CHECK(occupied());
    own.set_unit_state("WaitingForTransport", true);
    other->set_unit_state("WaitingForTransport", true);
    own.set_focus_entity_id(123);
    other->set_focus_entity_id(123);
    CHECK_FALSE(occupied());
    other->set_focus_entity_id(456);
    CHECK(occupied());
    other->set_unit_state("Attached", true);
    CHECK_FALSE(occupied());
    other->set_unit_state("Attached", false);
    other->set_max_speed(0);
    CHECK_FALSE(occupied());
}

TEST_CASE("production navigator consumes native trajectory and discards stale motion",
          "[motion][spline]") {
    Unit unit;
    unit.set_max_speed(4);
    unit.set_max_acceleration(2);
    unit.set_max_brake(3);
    unit.set_surface_turn_rate_degrees(80);
    unit.set_reverse_speed(4);
    unit.set_footprint_size(2,2);
    osc::sim::SurfaceSplineParameters params;
    params.max_speed = 4;
    params.acceleration = 2;
    params.brake = 3;
    params.turn_rate_degrees = 80;
    params.reverse_speed = 4;
    params.footprint_x = params.footprint_z = 2;
    const osc::sim::Vector3 goal{30,0,40};
    const auto expected = osc::sim::generate_surface_spline(params, {}, goal, 0);
    REQUIRE(expected.size() > 10);
    unit.navigator().set_goal(goal);
    for (size_t i = 0; i < 10; ++i) {
        REQUIRE(unit.navigator().update(unit, 4, .1, nullptr));
        CHECK(unit.position().x == Approx(expected[i].position.x));
        CHECK(unit.position().z == Approx(expected[i].position.z));
    }
    // Put elsewhere it stays there, whatever it was ordered.
    unit.set_position({100,0,100});
    REQUIRE(unit.navigator().update(unit, 4, .1, nullptr));
    CHECK(std::hypot(unit.position().x - 100, unit.position().z - 100) <= .4001f);
    // When it was pushed its way is gone. One without an order stays without.
    unit.navigator().abort_move();
    unit.add_surface_impulse(.1f, 0, 4);
    for (int tick = 0; tick < 100; ++tick)
        unit.navigator().update(unit, 4, .1, nullptr);
    CHECK_FALSE(unit.navigator().is_moving());
    CHECK_FALSE(unit.pushed());
}

TEST_CASE("a speed multiplier below 1 counts twice on the ground, one above once",
          "[motion][spline]") {
    for (const float multiplier : {.5f, .9f, 1.f, 1.25f}) {
        Unit unit;
        unit.set_max_speed(4);
        unit.set_max_acceleration(8);
        unit.set_max_brake(8);
        unit.set_surface_turn_rate_degrees(80);
        unit.set_footprint_size(2, 2);
        unit.set_speed_mult(multiplier);
        unit.navigator().set_goal({0, 0, 1000});
        for (int tick = 0; tick < 50; ++tick)
            REQUIRE(unit.navigator().update(unit, unit.effective_speed(), .1, nullptr));
        const float counted = multiplier < 1 ? multiplier * multiplier : multiplier;
        CHECK(unit.navigator().current_speed() == Approx(unit.max_speed() * counted));
    }
}

TEST_CASE("crossing trajectories yield without replacing either navigation order",
          "[motion][prediction]") {
    bool cancel = false;
    SECTION("yield completes and resumes the original destinations") {}
    SECTION("Stop during yield must not resurrect either destination") { cancel = true; }
    osc::lua::LuaState lua;
    SimState sim(lua.raw(), nullptr);
    std::vector<Unit*> units;
    const osc::sim::Vector3 starts[] = {{20,0,20}, {10,0,32}};
    const osc::sim::Vector3 goals[] = {{20,0,60}, {50,0,32}};
    for (int i = 0; i < 2; ++i) {
        auto u = std::make_unique<Unit>();
        u->set_position(starts[i]);
        u->set_army(1);
        u->set_motion_type("RULEUMT_Land");
        u->set_max_speed(4);
        u->set_max_acceleration(2);
        u->set_max_brake(3);
        u->set_surface_turn_rate_degrees(90);
        u->set_blueprint_size(2,1,2);
        u->set_footprint_size(2,2);
        // It gives way before the two touch.
        u->set_collision_shape({osc::sim::CollisionShapeType::BOX,0,.5f,0,.1f,.5f,.1f});
        u->set_orientation(osc::sim::euler_to_quat(i ? 1.57079632679f : 0,0,0));
        u->navigator().set_sim_state(&sim);
        units.push_back(u.get());
        sim.entity_registry().register_entity(std::move(u));
        osc::sim::UnitCommand command;
        command.type = osc::sim::CommandType::Move;
        command.command_id = i + 1;
        command.target_pos = goals[i];
        units.back()->push_command(command, false);
    }
    int yielding_ticks = 0;
    bool cancelled = false;
    for (int tick = 0; tick < 1000; ++tick) {
        sim.tick();
        for (int i = 0; i < 2; ++i) {
            if (!units[i]->navigator().is_yielding()) continue;
            ++yielding_ticks;
            CHECK(units[i]->navigator().goal().x == goals[i].x);
            CHECK(units[i]->navigator().goal().z == goals[i].z);
            REQUIRE(units[i]->command_queue().size() == 1);
            CHECK(units[i]->command_queue().front().command_id == osc::u32(i + 1));
        }
        if (cancel && !cancelled && yielding_ticks > 0) {
            for (auto* u : units) u->clear_commands();
            cancelled = true;
        }
    }
    INFO("final A=" << units[0]->position().x << "," << units[0]->position().z
         << " B=" << units[1]->position().x << "," << units[1]->position().z);
    REQUIRE(yielding_ticks > 0);
    for (int i = 0; i < 2; ++i) {
        CHECK(units[i]->command_queue().empty());
        CHECK_FALSE(units[i]->navigator().is_moving());
        if (!cancel)
            CHECK(osc::sim::same_footprint_cell(units[i]->position(), goals[i], 2, 2));
        else
            CHECK_FALSE(osc::sim::same_footprint_cell(units[i]->position(), goals[i], 2, 2));
    }
}

TEST_CASE("an order hears of the arrival a tick later, and the next one sets out at once",
          "[motion][arrival]") {
    // The orders have their turn before the body moves (exe 0x007514d0, 0x007514e6).
    osc::lua::LuaState lua;
    SimState sim(lua.raw(), nullptr);
    auto owned = std::make_unique<Unit>();
    auto* unit = owned.get();
    unit->set_position({20, 0, 20});
    unit->set_motion_type("RULEUMT_Land");
    unit->set_max_speed(4);
    unit->set_max_acceleration(2);
    unit->set_max_brake(3);
    unit->set_surface_turn_rate_degrees(90);
    unit->set_footprint_size(2, 2);
    unit->navigator().set_sim_state(&sim);
    sim.entity_registry().register_entity(std::move(owned));
    for (int i = 0; i < 2; ++i) {
        osc::sim::UnitCommand command;
        command.type = osc::sim::CommandType::Move;
        command.command_id = i + 1;
        command.target_pos = {20, 0, i ? 60.f : 20.f};
        unit->push_command(command, false);
    }
    sim.tick();
    CHECK(unit->navigator().arrived());
    CHECK(unit->command_queue().size() == 2);
    CHECK(unit->position().z == 20);
    sim.tick();
    REQUIRE(unit->command_queue().size() == 1);
    CHECK(unit->command_queue().front().command_id == 2);
    CHECK(unit->navigator().goal().z == 60);
    const float first_step = unit->position().z - 20;
    CHECK(first_step > 0);
    sim.tick();
    CHECK(unit->position().z - 20 - first_step < 0.5f); // and only once in a tick
}

TEST_CASE("task Stop consumes the retail braking path and stays stopped",
          "[motion][arrival]") {
    Unit unit;
    unit.set_max_speed(4);
    unit.set_max_acceleration(2);
    unit.set_max_brake(3);
    unit.set_surface_turn_rate_degrees(90);
    unit.set_footprint_size(2,2);
    unit.navigator().set_goal({0,0,100});
    for (int tick = 0; tick < 30; ++tick)
        unit.navigator().update(unit, 4, .1);
    const auto start = unit.position();
    osc::sim::SurfaceSplineParameters p;
    p.max_speed = 4;
    p.acceleration = 2;
    p.brake = 3;
    const auto v = unit.velocity();
    const auto expected = osc::sim::generate_surface_stop_spline(
        p, {start, {0,0,1}, {v.x*.1f,0,v.z*.1f},7}, 3);
    REQUIRE(expected.size() > 2);
    unit.navigator().abort_move();
    CHECK(unit.navigator().status() == osc::sim::Navigator::Status::Idle);
    CHECK(unit.navigator().is_moving()); // braking is not a live move task
    for (size_t i = 0; i + 1 < expected.size(); ++i) {
        unit.navigator().update(unit, 4, .1);
        CHECK(unit.position().z == Approx(expected[i].position.z));
    }
    for (int tick = 0; tick < 100; ++tick)
        unit.navigator().update(unit, 4, .1);
    CHECK_FALSE(unit.navigator().is_moving());
    CHECK(unit.position().z == Approx(expected.back().position.z));
    CHECK(unit.position().z > start.z);
    CHECK(unit.position().z < 100);
}

TEST_CASE("arrival compares footprint-origin cells, not a centre radius",
          "[motion][arrival]") {
    using osc::sim::same_footprint_cell;
    // The same relation at infantry, tank and experimental footprint sizes.
    for (float footprint : {1.f, 2.f, 8.f}) {
        const float centre = 20.f + footprint * .5f;
        CAPTURE(footprint);
        CHECK(same_footprint_cell({centre + .49f, 0, centre + .49f},
                                 {centre, 0, centre}, footprint, footprint));
        CHECK_FALSE(same_footprint_cell({centre + .51f, 0, centre},
                                       {centre, 0, centre}, footprint, footprint));
        // Halves are rounded to the even number, also below zero.
        CHECK(same_footprint_cell({footprint * .5f - .5f, 0, centre},
                                 {footprint * .5f, 0, centre}, footprint, footprint));
    }
}

TEST_CASE("endpoint cell arrival does not await an empty crowd circle",
          "[motion][arrival]") {
    SimState sim(nullptr, nullptr);
    auto own = std::make_unique<Unit>();
    auto other = std::make_unique<Unit>();
    // The boxes do not touch, but the circles round the footprints do.
    body(*own, .2f, 1, .2f);
    body(*other, .2f, 1, .2f);
    own->set_footprint_size(2, 2);
    other->set_footprint_size(2, 2);
    own->set_position({20.49f, 0, 20.49f});
    other->set_position({21, 0, 20});
    own->set_max_speed(4);
    Unit* mover = own.get();
    sim.entity_registry().register_entity(std::move(own));
    sim.entity_registry().register_entity(std::move(other));
    mover->navigator().set_sim_state(&sim);
    mover->navigator().set_goal({20, 0, 20});
    CHECK_FALSE(mover->navigator().update(*mover, 4, .1, nullptr));
    CHECK_FALSE(mover->navigator().is_moving());
    CHECK(mover->position().x == Approx(20.49f));
    CHECK(mover->position().z == Approx(20.49f));
}

TEST_CASE("braking reaches the endpoint cell rather than the old circle",
          "[motion][arrival]") {
    Unit unit;
    unit.set_footprint_size(1, 1);
    unit.set_position({20, 0, 10});
    unit.set_max_speed(4);
    unit.set_max_acceleration(1);
    unit.set_max_brake(1);
    unit.set_surface_turn_rate_degrees(90);
    // Half-cell click, with a footprint whose origin is half a unit back.
    unit.navigator().set_goal({20, 0, 20.1f});
    for (int i = 0; i < 1000 && unit.navigator().is_moving(); ++i)
        unit.navigator().update(unit, 4, .1, nullptr);
    CHECK_FALSE(unit.navigator().is_moving());
    CHECK(osc::sim::same_footprint_cell(unit.position(), {20, 0, 20.1f}, 1, 1));
}

TEST_CASE("contact exemption follows shared command lifetime",
          "[motion][separation]") {
    SimState sim(nullptr, nullptr);
    auto own = std::make_unique<Unit>();
    auto other = std::make_unique<Unit>();
    body(*own);
    body(*other);
    own->set_position({10, 0, 10});
    other->set_position({10.1f, 0, 10});
    own->set_max_speed(4);
    other->set_max_speed(4);
    osc::sim::UnitCommand command;
    command.type = osc::sim::CommandType::Move;
    command.command_id = 7;
    command.target_pos = {10, 0, 30};
    own->push_command(command, false);
    other->push_command(command, false);
    Unit* mover = own.get();
    Unit* neighbour = other.get();
    sim.entity_registry().register_entity(std::move(own));
    sim.entity_registry().register_entity(std::move(other));
    mover->navigator().set_sim_state(&sim);
    mover->navigator().set_goal(command.target_pos);
    mover->navigator().update(*mover, 4, .1, nullptr);
    CHECK(mover->navigator().separation_counts().sameorder == 1);
    CHECK(mover->navigator().separation_counts().impulses == 0);
    CHECK_FALSE(mover->pushed());
    // With another order they are not of one group any more, even while they touch.
    command.command_id = 8;
    neighbour->push_command(command, true);
    mover->navigator().update(*mover, 4, .1, nullptr);
    CHECK(mover->navigator().separation_counts().impulses == 2);
    CHECK(mover->pushed());
}

TEST_CASE("who pushes whom", "[motion][separation]") {
    // Two overlapping bodies of one weight, the first one under way.
    struct Arm {
        const char* name;
        void (*arrange)(Unit& mover, Unit& other);
        bool mover_pushed, other_pushed;
    };
    const Arm arms[] = {
        {"two of a kind", [](Unit&, Unit&) {}, true, true},
        {"another layer", [](Unit&, Unit& o) { o.set_layer("Water"); }, false, false},
        {"a ship pushes no ship",
         [](Unit& m, Unit& o) {
             for (Unit* u : {&m, &o}) { u->add_category("NAVAL"); u->set_layer("Water"); }
         }, false, false},
        {"a ship pushes no hovercraft",
         [](Unit& m, Unit& o) {
             for (Unit* u : {&m, &o}) u->set_layer("Water");
             m.add_category("NAVAL");
         }, false, false},
        {"a hovercraft and a ship",
         [](Unit& m, Unit& o) {
             for (Unit* u : {&m, &o}) u->set_layer("Water");
             o.add_category("NAVAL");
         }, true, true},
        {"under water",
         [](Unit& m, Unit& o) { for (Unit* u : {&m, &o}) u->set_layer("Sub"); },
         false, false},
        {"what walks over buildings and what does not",
         [](Unit& m, Unit&) { m.set_footprint_flags(1); }, false, false},
        {"the other way round",
         [](Unit&, Unit& o) { o.set_footprint_flags(1); }, true, false},
        {"two that walk over buildings",
         [](Unit& m, Unit& o) { for (Unit* u : {&m, &o}) u->set_footprint_flags(1); },
         true, true},
        {"both wait for one transport",
         [](Unit& m, Unit& o) {
             for (Unit* u : {&m, &o}) {
                 u->set_unit_state("WaitingForTransport", true);
                 u->set_focus_entity_id(77);
             }
         }, false, false},
        {"they wait for two transports",
         [](Unit& m, Unit& o) {
             for (Unit* u : {&m, &o}) u->set_unit_state("WaitingForTransport", true);
             m.set_focus_entity_id(77);
             o.set_focus_entity_id(78);
         }, true, true},
        {"an immobile one", [](Unit&, Unit& o) { o.set_immobile(true); }, true, false},
        // It has no motion before it is finished (exe 0x006c07a6).
        {"one that is not finished", [](Unit&, Unit& o) { o.set_is_being_built(true); }, true, false},
        {"what is in the factory",
         [](Unit&, Unit& o) { o.set_is_being_built(true); o.set_unit_state("Attached", true); },
         false, false},
    };
    for (const Arm& arm : arms) {
        CAPTURE(arm.name);
        SimState sim(nullptr, nullptr);
        Unit* units[2];
        for (int i = 0; i < 2; ++i) {
            auto u = std::make_unique<Unit>();
            body(*u);
            u->set_position({10.f + .1f * i, 0, 10});
            u->set_layer("Land");
            u->set_motion_type("RULEUMT_Land");
            u->set_max_speed(4.5f);
            units[i] = u.get();
            sim.entity_registry().register_entity(std::move(u));
        }
        arm.arrange(*units[0], *units[1]);
        units[0]->navigator().set_sim_state(&sim);
        units[0]->navigator().set_goal({10, 0, 30});
        units[0]->navigator().update(*units[0], 4.5f, .1, nullptr);
        CHECK(units[0]->pushed() == arm.mover_pushed);
        CHECK(units[1]->pushed() == arm.other_pushed);
    }
}

TEST_CASE("surface impulse converts the raw input and speed cap",
          "[motion][separation]") {
    Unit unit;
    // .4 * .5 + .02 = .22 a tick, which is below the limit.
    unit.set_velocity({4.0f, 0.0f, 0.0f});
    unit.add_surface_impulse(.02f, 0.0f, 10.0f);
    REQUIRE(unit.pushed());
    CHECK(unit.velocity().x == Approx(2.2f));

    // The limit: .9 a tick, which is 9 a second.
    unit.set_velocity({0.0f, 0.0f, 0.0f});
    unit.add_surface_impulse(3.0f, 4.0f, 4.5f);
    CHECK(unit.speed() == Approx(9.0f));
    CHECK(unit.velocity().x == Approx(5.4f));
    CHECK(unit.velocity().z == Approx(7.2f));
}

TEST_CASE("surface motion consumes the impulse before displacement",
          "[motion][separation]") {
    Unit unit;
    unit.set_max_speed(4.5f);
    unit.set_max_brake(1.0f);
    unit.set_velocity({9.0f, 0.0f, 0.0f});
    unit.set_pushed(true);
    unit.navigator().update(unit, unit.max_speed(), .1, nullptr);
    // .8 * .9 - .01 = .71. It moves first, and then the push gets less.
    CHECK(unit.position().x == Approx(.71f));
    CHECK(unit.velocity().x == Approx(7.1f));
}

TEST_CASE("a newly gathered contact excludes the spline in the same tick",
          "[motion][separation]") {
    SimState sim(nullptr, nullptr);
    auto own = std::make_unique<Unit>();
    auto other = std::make_unique<Unit>();
    body(*own);
    body(*other);
    own->set_position({10.0f, 0.0f, 10.0f});
    other->set_position({10.1f, 0.0f, 10.0f});
    own->set_max_speed(4.5f);
    other->set_max_speed(4.5f);
    Unit *mover = own.get();
    sim.entity_registry().register_entity(std::move(own));
    sim.entity_registry().register_entity(std::move(other));
    mover->navigator().set_sim_state(&sim);
    mover->navigator().set_goal({10.0f, 0.0f, 30.0f});
    REQUIRE(mover->navigator().update(*mover, 4.5f, .1, nullptr));
    // There was one pair.
    REQUIRE(mover->navigator().separation_counts().checks == 1);
    REQUIRE(mover->navigator().separation_counts().impulses == 2);
    REQUIRE(mover->pushed());
    CHECK(mover->position().x < 10.0f);
    // Only in x.
    CHECK(mover->position().z == Approx(10.0f));
}

TEST_CASE("pushed release compares velocities in the same units",
          "[motion][separation]") {
    Unit unit;
    unit.set_max_speed(4.5f);
    unit.set_velocity({.2f, 0.0f, 0.0f}); // .02/tick < 4.5*.01
    unit.set_pushed(true);
    unit.navigator().update(unit, 4.5f, .1, nullptr);
    CHECK_FALSE(unit.pushed());

    // By the blueprint's MaxSpeed, without SpeedMult.
    unit.set_velocity({.2f, 0.0f, 0.0f});
    unit.set_pushed(true);
    unit.navigator().update(unit, .45f, .1, nullptr);
    CHECK_FALSE(unit.pushed());
}

TEST_CASE("idle sidesteps are local steering, not replacement path orders",
          "[motion][arrival]") {
    Unit unit;
    unit.set_footprint_size(1, 1);
    unit.set_max_speed(4);
    unit.set_max_acceleration(2);
    unit.set_max_brake(3);
    unit.set_surface_turn_rate_degrees(90);
    unit.set_position({20, 0, 20});
    unit.navigator().set_goal(unit.position());
    unit.navigator().update(unit, 4, .1, nullptr);
    REQUIRE(unit.navigator().begin_idle_sidestep({24, 0, 20}));
    CHECK(unit.navigator().goal().x == 20);
    CHECK(unit.command_queue().empty());
    CHECK_FALSE(unit.navigator().begin_idle_sidestep({40, 0, 20}));
    for (int tick = 0; tick < 1000 && unit.navigator().is_moving(); ++tick)
        unit.navigator().update(unit, 4, .1, nullptr);
    CHECK_FALSE(unit.navigator().is_moving());
    CHECK_FALSE(unit.navigator().is_sidestep());
    CHECK(unit.navigator().goal().x == 20);
    CHECK(osc::sim::same_footprint_cell(unit.position(), {24, 0, 20}, 1, 1));

    REQUIRE(unit.navigator().begin_idle_sidestep({28, 0, 20}));
    osc::sim::UnitCommand command;
    command.type = osc::sim::CommandType::Move;
    command.target_pos = {20, 0, 20}; // same as the old completed destination
    unit.push_command(command, false); // Shift order into an empty queue
    CHECK_FALSE(unit.navigator().is_sidestep());
    CHECK_FALSE(unit.navigator().is_moving());
    CHECK(unit.command_queue().size() == 1);
}

TEST_CASE("contact after arrival never revives the finished destination",
          "[motion][arrival]") {
    Unit unit;
    unit.set_position({10, 0, 10});
    unit.set_max_speed(4);
    unit.navigator().set_goal(unit.position());
    REQUIRE_FALSE(unit.navigator().update(unit, 4, .1, nullptr));
    unit.add_surface_impulse(.05f, 0, 4);
    REQUIRE(unit.pushed());
    for (int tick = 0; tick < 100 && unit.pushed(); ++tick)
        unit.navigator().update(unit, 4, .1, nullptr);
    REQUIRE_FALSE(unit.pushed());
    REQUIRE_FALSE(unit.navigator().is_moving());
    const auto released = unit.position();
    REQUIRE(released.x > 10);
    for (int tick = 0; tick < 100; ++tick) {
        CHECK_FALSE(unit.navigator().update(unit, 4, .1, nullptr));
        CHECK(unit.position().x == released.x);
        CHECK(unit.position().z == released.z);
    }
}

TEST_CASE("unit contacts remain in all five stagger phases",
          "[motion][separation]") {
    for (osc::u32 phase = 0; phase < 5; ++phase) {
        CAPTURE(phase);
        SimState sim(nullptr, nullptr);
        // Only the clock goes on.
        for (osc::u32 tick = 0; tick < phase; ++tick)
            sim.tick();
        auto own = std::make_unique<Unit>();
        auto other = std::make_unique<Unit>();
        body(*own);
        body(*other);
        own->set_position({10.0f, 0.0f, 10.0f});
        other->set_position({10.1f, 0.0f, 10.0f});
        own->set_footprint_size(1.0f, 1.0f);
        other->set_footprint_size(1.0f, 1.0f);
        own->set_max_speed(4.5f);
        other->set_max_speed(4.5f);
        Unit *mover = own.get();
        sim.entity_registry().register_entity(std::move(own));
        sim.entity_registry().register_entity(std::move(other));
        mover->navigator().set_sim_state(&sim);
        mover->navigator().set_goal({10.0f, 0.0f, 30.0f});
        mover->navigator().update(*mover, 4.5f, .1, nullptr);
        // They do touch.
        CHECK(mover->navigator().separation_counts().checks == 1);
        CHECK(mover->navigator().separation_counts().impulses == 2);
        CHECK(mover->pushed());
    }
}

TEST_CASE("coincident contacts consume two seeded components not an ID angle",
          "[motion][separation]") {
    for (osc::u64 seed : {1, 2, 3, 12345}) {
        CAPTURE(seed);
        SimState sim(nullptr, nullptr);
        sim.set_seed(seed);
        osc::sim::SimRandom expected(seed);
        const float x = expected.range(-1, 1), z = expected.range(-1, 1);
        auto own = std::make_unique<Unit>();
        auto other = std::make_unique<Unit>();
        body(*own);
        body(*other);
        own->set_position({10, 0, 10});
        other->set_position({10, 0, 10});
        own->set_max_speed(4.5f);
        other->set_max_speed(4.5f);
        Unit* mover = own.get();
        Unit* receiver = other.get();
        sim.entity_registry().register_entity(std::move(own));
        sim.entity_registry().register_entity(std::move(other));
        mover->navigator().set_sim_state(&sim);
        mover->navigator().set_goal({10, 0, 30});
        mover->navigator().update(*mover, 4.5f, .1, nullptr);
        REQUIRE(mover->navigator().separation_counts().impulses == 2);
        const auto v = receiver->velocity();
        const float length = std::hypot(v.x, v.z);
        REQUIRE(length > 0);
        CHECK(v.x / length == Approx(-x / std::hypot(x, z)));
        CHECK(v.z / length == Approx(-z / std::hypot(x, z)));
        CHECK(sim.sim_rand() == expected.next_u32());
    }
}

TEST_CASE("a surface contact retains half the actual locomotion",
          "[motion][separation]") {
    Unit unit;
    unit.set_max_speed(4.5f);
    unit.set_position({10.0f, 0.0f, 10.0f});
    unit.navigator().set_goal({10.0f, 0.0f, 30.0f});
    REQUIRE(unit.navigator().update(unit, 4.5f, .1, nullptr));
    REQUIRE(unit.position().z == Approx(10.45f));
    // The push halves the same movement that the unit has made itself (Moho 0x102a0807).
    CHECK(unit.velocity().z == Approx(4.5f));
    unit.add_surface_impulse(.1f, 0.0f, 4.5f);
    CHECK(unit.velocity().x == Approx(1.0f));
    CHECK(unit.velocity().z == Approx(2.25f));
    const auto start = unit.position();
    unit.navigator().update(unit, 4.5f, .1, nullptr);
    CHECK(unit.position().x - start.x == Approx(.08f).margin(1e-5f));
    CHECK(unit.position().z - start.z == Approx(.18f).margin(1e-5f));
}

TEST_CASE(
    "narrow bodies collide by oriented dimensions not footprint circles",
    "[motion][separation][contact_geometry]") {
    // At any size, because a mod may have others.
    for (float scale : {.25f, 1.0f, 4.0f}) {
        for (bool rotated : {false, true}) {
            CAPTURE(scale, rotated);
            SimState sim(nullptr, nullptr);
            auto a = std::make_unique<Unit>();
            auto b = std::make_unique<Unit>();
            body(*a, 2 * scale, 2 * scale, 10 * scale);
            body(*b, 2 * scale, 2 * scale, 10 * scale);
            a->set_footprint_size(2 * scale, 12 * scale);
            b->set_footprint_size(2 * scale, 12 * scale);
            a->set_position({100, 0, 100});
            b->set_position({100 + 3 * scale, 0, 100});
            a->set_max_speed(4);
            b->set_max_speed(4);
            if (rotated)
                b->set_orientation(
                    osc::sim::euler_to_quat(1.57079632679f, 0, 0));
            Unit *mover = a.get();
            sim.entity_registry().register_entity(std::move(a));
            sim.entity_registry().register_entity(std::move(b));
            mover->navigator().set_sim_state(&sim);
            mover->navigator().set_goal({100, 0, 150});
            mover->navigator().update(*mover, 4, .1, nullptr);
            REQUIRE(mover->navigator().separation_counts().checks == 1);
            CHECK(mover->navigator().separation_counts().impulses ==
                  (rotated ? 2 : 0));
            CHECK(mover->pushed() == rotated);
        }
    }
}

TEST_CASE("box contact preserves retail depth including containment",
          "[motion][contact_geometry]") {
    using namespace osc::sim;
    Unit a, b;
    body(a, 2, 4, 10);
    body(b, 2, 4, 10);
    b.set_position({1.5f, 0, 0});
    auto contact =
        box_surface_contact(world_collision_box(a), world_collision_box(b));
    REQUIRE(contact.intersects);
    CHECK(contact.depth == Approx(.5f));
    CHECK(contact.normal.x == Approx(-1));
    b.set_position({2, 0, 0});
    contact =
        box_surface_contact(world_collision_box(a), world_collision_box(b));
    REQUIRE(contact.intersects);
    CHECK(contact.depth == 0);
    b.set_position({2.01f, 0, 0});
    CHECK_FALSE(
        box_surface_contact(world_collision_box(a), world_collision_box(b))
            .intersects);
    body(a, 20, 20, 20);
    b.set_position({0, 0, 0});
    contact =
        box_surface_contact(world_collision_box(a), world_collision_box(b));
    REQUIRE(contact.intersects);
    CHECK(contact.depth == Approx(2)); // overlap, NOT escape distance 11
}

TEST_CASE("movement query and candidate collision offset are distinct",
          "[motion][contact_geometry]") {
    using namespace osc::sim;
    Unit a, b;
    body(a, 2, 3, 10);
    body(b, 2, 3, 10);
    a.set_position({20, 4, 30});
    auto s = a.collision_shape();
    s.cx = 7;
    s.cz = 3;
    a.set_collision_shape(s);
    a.set_orientation(euler_to_quat(1.57079632679f, 0, 0));
    const auto query = movement_query_box(a, a.position());
    CHECK(query.center.x == 20);
    CHECK(query.center.y == 4);
    CHECK(query.extent[1] == 3); // FULL SizeY in the query, not half
    const auto target = world_collision_box(a);
    CHECK(target.center.x == Approx(23));
    CHECK(target.center.z == Approx(23));
    CHECK(target.center.y == Approx(5.5));
    CHECK(target.extent[1] == Approx(1.5));
}

TEST_CASE("broad phase includes long and runtime resized unit bodies",
          "[motion][contact_geometry]") {
    SimState sim(nullptr, nullptr);
    sim.entity_registry().init_spatial_grid(512, 512);
    auto a = std::make_unique<Unit>();
    auto b = std::make_unique<Unit>();
    body(*a, 2, 2, 2);
    body(*b, 2, 2, 2);
    a->set_position({100, 0, 100});
    b->set_position({120, 0, 100});
    a->set_max_speed(4);
    b->set_max_speed(4);
    Unit *mover = a.get();
    Unit *target = b.get();
    sim.entity_registry().register_entity(std::move(a));
    sim.entity_registry().register_entity(std::move(b));
    body(*target, 50, 2, 2); // shape changed AFTER registration
    mover->navigator().set_sim_state(&sim);
    mover->navigator().set_goal({100, 0, 140});
    mover->navigator().update(*mover, 4, .1, nullptr);
    REQUIRE(mover->navigator().separation_counts().checks == 1);
    CHECK(mover->navigator().separation_counts().impulses == 2);
}

TEST_CASE("contact strength uses physical blueprint radius not footprint",
          "[motion][contact_geometry]") {
    SimState sim(nullptr, nullptr);
    auto a = std::make_unique<Unit>();
    auto b = std::make_unique<Unit>();
    body(*a, 2, 2, 10);
    body(*b, 2, 2, 10);
    a->set_footprint_size(4, 4);
    b->set_footprint_size(4, 4);
    a->set_position({100, 0, 100});
    b->set_position({101.9f, 0, 100});
    a->set_max_speed(20);
    b->set_max_speed(20);
    Unit *mover = a.get();
    Unit *other = b.get();
    sim.entity_registry().register_entity(std::move(a));
    sim.entity_registry().register_entity(std::move(b));
    mover->navigator().set_sim_state(&sim);
    mover->navigator().set_goal({100, 0, 150});
    mover->navigator().update(*mover, 20, .1, nullptr);
    REQUIRE(mover->navigator().separation_counts().impulses == 2);
    // Half of the larger side is 5, half of the mass, in a tenth of a second.
    CHECK(other->velocity().x == Approx(25));
}

TEST_CASE("RevertCollisionShape restores the blueprint body through Lua",
          "[motion][contact_geometry][bindings]") {
    osc::lua::LuaState lua;
    osc::blueprints::BlueprintStore store(lua.raw());
    SimState sim(lua.raw(), &store);
    osc::lua::register_moho_bindings(lua, sim);
    lua_settop(lua.raw(), 0); // discard registrar scratch, not binding results
    REQUIRE(lua.do_string(R"(
        bp = { BlueprintId='contact_restore', SizeX=50, SizeY=4, SizeZ=6,
               CollisionOffsetX=2, CollisionOffsetY=-1, CollisionOffsetZ=3 }
    )")
                .ok());
    lua_getglobal(lua.raw(), "bp");
    store.register_blueprint(lua.raw(), osc::blueprints::BlueprintType::Unit,
                             lua_gettop(lua.raw()));
    lua_pop(lua.raw(), 1);
    auto owned = std::make_unique<Unit>();
    auto *unit = owned.get();
    unit->set_blueprint_id("contact_restore");
    // When its own shield is gone it is a box again.
    unit->set_collision_shape(
        {osc::sim::CollisionShapeType::SPHERE, 0, 2, 0, 1, 1, 1});
    sim.entity_registry().register_entity(std::move(owned));
    lua_newtable(lua.raw());
    lua_pushstring(lua.raw(), "_c_object");
    lua_pushlightuserdata(lua.raw(), unit);
    lua_rawset(lua.raw(), -3);
    lua_setglobal(lua.raw(), "subject");
    REQUIRE(
        lua.do_string("moho.unit_methods.RevertCollisionShape(subject)").ok());
    const auto shape = unit->collision_shape();
    CHECK(shape.type == osc::sim::CollisionShapeType::BOX);
    CHECK(shape.cx == 2);
    CHECK(shape.cy == 1); // CollisionOffsetY + SizeY/2
    CHECK(shape.cz == 3);
    CHECK(shape.sx == 25);
    CHECK(shape.sy == 2);
    CHECK(shape.sz == 3);
    CHECK(sim.entity_registry().max_unit_collision_bound() >= 25);
    CHECK(lua_gettop(lua.raw()) == 0);

    SECTION("explicit None replaces the temporary body") {
        REQUIRE(lua.do_string("bp.CollisionShape = 'None'").ok());
        REQUIRE(lua.do_string("moho.unit_methods.RevertCollisionShape(subject)")
                    .ok());
        CHECK(unit->collision_shape().type ==
              osc::sim::CollisionShapeType::NONE);
    }
    SECTION("authored Sphere uses SizeX for radius and vertical centre") {
        REQUIRE(lua.do_string("bp.CollisionShape = 'Sphere'").ok());
        REQUIRE(lua.do_string("moho.unit_methods.RevertCollisionShape(subject)")
                    .ok());
        CHECK(unit->collision_shape().type ==
              osc::sim::CollisionShapeType::SPHERE);
        CHECK(unit->collision_shape().sx == 25);
        CHECK(unit->collision_shape().cy == 24);
    }
    SECTION("missing blueprint does not retain a temporary body") {
        unit->set_blueprint_id("missing");
        REQUIRE(lua.do_string("moho.unit_methods.RevertCollisionShape(subject)")
                    .ok());
        CHECK(unit->collision_shape().type ==
              osc::sim::CollisionShapeType::NONE);
    }
}
