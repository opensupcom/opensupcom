// Units that walk by a route, through the whole tick.
#include <catch2/catch_test_macros.hpp>

#include "hostile_bytes.hpp" // LogLines

#include "map/heightmap.hpp"
#include "map/pathfinder.hpp"
#include "map/pathfinding_grid.hpp"
#include "map/terrain.hpp"
#include "sim/army_brain.hpp"
#include "sim/order_rules.hpp"
#include "sim/route.hpp"
#include "sim/sim_state.hpp"
#include "sim/manipulator.hpp"
#include "sim/shield.hpp"
#include "sim/surface_contact.hpp"
#include "sim/unit.hpp"
#include "sim/unit_command.hpp"
#include "sim/weapon.hpp"

#include <algorithm>
#include <cmath>
#include <memory>
#include <vector>

using osc::sim::SimState;
using osc::sim::Unit;

namespace {
/// Flat open ground, 64 by 64, and units on it that walk by routes.
struct RouteFixture {
    SimState sim{nullptr, nullptr};
    RouteFixture() {
        sim.set_terrain(std::make_unique<osc::map::Terrain>(
            osc::map::Heightmap(64, 64, .1f, std::vector<osc::u16>(65 * 65, 0)), 0.f, false));
        sim.build_pathfinding_grid();
    }
    osc::map::PathfindingGrid& grid() { return *sim.pathfinding_grid(); }
    Unit& tank(osc::Vector3 at, osc::i32 army = 0) {
        auto made = std::make_unique<Unit>();
        made->set_army(army);
        made->set_position(at);
        made->set_layer("Land");
        made->set_motion_type("RULEUMT_Land");
        made->set_footprint_size(1, 1);
        made->set_max_speed(4);
        made->set_max_acceleration(4);
        made->set_max_brake(4);
        made->set_surface_turn_rate_degrees(180);
        osc::sim::CollisionShape shape;
        shape.type = osc::sim::CollisionShapeType::BOX;
        shape.sx = shape.sz = .3f;
        shape.sy = .5f;
        made->set_collision_shape(shape);
        const auto id = sim.entity_registry().register_entity(std::move(made));
        auto& unit = static_cast<Unit&>(*sim.entity_registry().find(id));
        unit.navigator().set_sim_state(&sim);
        return unit;
    }
    void order(Unit& unit, osc::Vector3 to,
               osc::sim::CommandType type = osc::sim::CommandType::Move, bool anew = true) {
        osc::sim::UnitCommand move;
        move.type = type;
        move.target_pos = to;
        unit.push_command(move, anew);
    }
    void wall(osc::map::OgridRect rect) {
        sim.claim_ground(next_wall--, {{rect}, osc::map::kLayerLand});
    }
    osc::map::Ogrid at(const Unit& unit) const {
        return unit.footprint().origin(unit.position().x, unit.position().z);
    }
    osc::u32 next_wall = 0xfffffff0u;
};
} // namespace

TEST_CASE("a unit walks round what is built, and never stands on it", "[motion][route]") {
    // Factories in the way at every offset to the unit's line, touching it by
    // one ogrid or more: on none of them does it stop or crawl along the wall.
    int straight_ticks = 0;
    for (int offset = -6; offset <= 5; ++offset) {
        RouteFixture f;
        if (offset > -6) f.wall({30 + offset, 28, 35 + offset, 33}); // else: open ground
        Unit& unit = f.tank({30.5f, 0, 10.5f});
        f.order(unit, {30.5f, 0, 50.5f});
        int ticks = 0;
        bool legal = true;
        for (; ticks < 400 && !unit.command_queue().empty(); ++ticks) {
            f.sim.tick();
            legal = legal && f.grid().may_stand(unit.footprint(), f.at(unit));
        }
        CAPTURE(offset, ticks, straight_ticks);
        CHECK(legal);
        CHECK(f.at(unit) == osc::map::Ogrid{30, 50});
        if (offset == -6) straight_ticks = ticks;
        // The way round five ogrids is a few longer; it does not take longer than that.
        else CHECK(ticks <= straight_ticks + 30);
    }
}

TEST_CASE("an ordinary route does not go round units that stand about", "[motion][route]") {
    const auto path_of = [](bool parked) {
        RouteFixture f;
        Unit& unit = f.tank({30.5f, 0, 10.5f});
        if (parked) // from edge to edge, within what a search looks at ogrid by ogrid
            for (int x = 0; x < 64; ++x) f.tank({static_cast<float>(x) + .5f, 0, 15.5f}, 1);
        f.sim.tick();
        f.order(unit, {30.5f, 0, 55.5f});
        for (int t = 0; t < 10 && (!unit.navigator().route() || unit.navigator().route()->path().empty()); ++t)
            f.sim.tick();
        REQUIRE(unit.navigator().route());
        return unit.navigator().route()->path();
    };
    // Entries it has gone past already are dropped: the ends are the same.
    const auto open = path_of(false), row = path_of(true);
    const auto rest = static_cast<std::ptrdiff_t>(std::min(open.size(), row.size()));
    REQUIRE(rest > 1);
    CHECK(std::equal(open.end() - rest, open.end(), row.end() - rest));
    // Nor does a unit claim the ground it stands on, and what it claims for the
    // journey is its goal, until it is there.
    RouteFixture f;
    Unit& unit = f.tank({30.5f, 0, 10.5f});
    f.sim.tick();
    CHECK_FALSE(f.grid().ground_taken({30, 10}));
    CHECK_FALSE(unit.path_reservation());
    f.order(unit, {30.5f, 0, 20.5f});
    f.sim.tick();
    CHECK(f.grid().reservation_count({30, 20}) == 1);
    for (int t = 0; t < 200 && !unit.command_queue().empty(); ++t) f.sim.tick();
    f.sim.tick();
    CHECK(f.at(unit) == osc::map::Ogrid{30, 20});
    CHECK(f.grid().reservation_count({30, 20}) == 0);
}

TEST_CASE("a unit goes round one that stands in its way", "[motion][route]") {
    RouteFixture f;
    Unit& unit = f.tank({30.5f, 0, 10.5f});
    Unit& other = f.tank({30.5f, 0, 30.5f}, 1); // not its own, so it will not step aside
    f.order(unit, {30.5f, 0, 50.5f});
    for (int t = 0; t < 400 && !unit.command_queue().empty(); ++t) f.sim.tick();
    CHECK(f.at(unit) == osc::map::Ogrid{30, 50});
    CHECK(std::hypot(other.position().x - 30.5f, other.position().z - 30.5f) < 1.5f);
}

TEST_CASE("an attacker goes round those who move as well", "[motion][route]") {
    // A wall with three gaps: in the nearest somebody stands, in the next somebody
    // is walking, and the one further off is free.
    const auto crossed_at = [](osc::sim::CommandType type) {
        RouteFixture f;
        f.wall({0, 30, 20, 32});
        f.wall({21, 30, 30, 32});
        f.wall({31, 30, 32, 32});
        f.wall({33, 30, 64, 32});
        f.tank({30.5f, 0, 30.5f}, 1);
        Unit& walker = f.tank({32.5f, 0, 28.5f}, 1);
        walker.set_max_speed(1);
        f.order(walker, {32.5f, 0, 40.5f});
        Unit& unit = f.tank({30.5f, 0, 20.5f});
        auto gun = std::make_unique<osc::sim::Weapon>();
        gun->max_range = 3;
        unit.add_weapon(std::move(gun));
        f.sim.tick();
        osc::sim::UnitCommand order;
        order.type = type;
        order.target_pos = {30.5f, 0, 50.5f};
        unit.push_command(order, true);
        for (int t = 0; t < 300 && unit.position().z < 30; ++t) f.sim.tick();
        REQUIRE(unit.position().z >= 30);
        return f.at(unit).x;
    };
    CHECK(crossed_at(osc::sim::CommandType::Move) == 32);
    CHECK(crossed_at(osc::sim::CommandType::Attack) == 20);
}

TEST_CASE("a goal that is taken on the way is gone to as near as can be", "[motion][route]") {
    // Goals inside a cluster of the path tables, and on the border of one; taken
    // by one, and with a crowd round it.
    for (const float goal : {28.5f, 32.5f})
        for (const int crowd : {0, 3}) {
            RouteFixture f;
            Unit& unit = f.tank({goal, 0, 10.5f});
            f.order(unit, {goal, 0, 32.5f});
            f.sim.tick();
            for (int dz = -crowd; dz <= crowd; ++dz)
                for (int dx = -crowd; dx <= crowd; ++dx)
                    f.tank({goal + static_cast<float>(dx), 0, 32.5f + static_cast<float>(dz)}, 1);
            int ticks = 0;
            for (; ticks < 600 && !unit.command_queue().empty(); ++ticks) f.sim.tick();
            CAPTURE(goal, crowd, ticks, unit.position().x, unit.position().z);
            CHECK(unit.command_queue().empty());
            CHECK(ticks < 250); // it takes 70 to get there and 30 to give up
            CHECK(std::hypot(unit.position().x - goal, unit.position().z - 32.5f) <
                  static_cast<float>(crowd) * 1.5f + 4);
        }
}

TEST_CASE("units sent to one spot one by one get a place each", "[motion][route]") {
    RouteFixture f;
    std::vector<Unit*> units;
    for (int i = 0; i < 16; ++i)
        units.push_back(&f.tank({20.5f + static_cast<float>(i % 8) * 2, 0, 10.5f + static_cast<float>(i / 8) * 2}));
    f.sim.tick();
    for (Unit* unit : units) f.order(*unit, {30.5f, 0, 40.5f});
    int ticks = 0;
    for (; ticks < 400; ++ticks) {
        f.sim.tick();
        if (std::all_of(units.begin(), units.end(), [](Unit* u) { return u->command_queue().empty(); })) break;
    }
    CAPTURE(ticks);
    CHECK(ticks < 200);
    for (size_t i = 0; i < units.size(); ++i) {
        CHECK(std::hypot(units[i]->position().x - 30.5f, units[i]->position().z - 40.5f) < 5);
        for (size_t j = 0; j < i; ++j) CHECK_FALSE(f.at(*units[i]) == f.at(*units[j]));
    }
}

TEST_CASE("units built one after another in a factory all leave it", "[motion][route]") {
    RouteFixture f;
    f.wall({28, 28, 33, 33});
    std::vector<Unit*> made;
    for (int i = 0; i < 12; ++i) {
        made.push_back(&f.tank({30.5f, 0, 30.5f}));
        f.order(*made.back(), {33.5f, 0, 30.5f}); // all to the ogrid beside the wall
        for (int t = 0; t < 40; ++t) f.sim.tick();
    }
    for (int t = 0; t < 400; ++t) f.sim.tick();
    for (const Unit* unit : made) {
        CAPTURE(unit->position().x, unit->position().z);
        CHECK(unit->command_queue().empty());
        CHECK(f.grid().may_stand(unit->footprint(), f.at(*unit)));
        CHECK(std::hypot(unit->position().x - 33.5f, unit->position().z - 30.5f) < 8);
    }
}

TEST_CASE("a unit built into a wall walks out of it", "[motion][route]") {
    RouteFixture f;
    f.wall({28, 28, 33, 33});
    Unit& unit = f.tank({30.5f, 0, 30.5f});
    REQUIRE_FALSE(f.grid().may_stand(unit.footprint(), f.at(unit)));
    f.order(unit, {30.5f, 0, 50.5f});
    bool out = false, back_in = false;
    for (int t = 0; t < 400 && !unit.command_queue().empty(); ++t) {
        f.sim.tick();
        const bool legal = f.grid().may_stand(unit.footprint(), f.at(unit));
        back_in = back_in || (out && !legal);
        out = out || legal;
    }
    CHECK(out);
    CHECK_FALSE(back_in);
    CHECK(f.at(unit) == osc::map::Ogrid{30, 50});
}

TEST_CASE("who cannot get there goes as far as it can and stops", "[motion][route]") {
    RouteFixture f;
    for (const osc::map::OgridRect& side : {osc::map::OgridRect{24, 24, 37, 25}, {24, 36, 37, 37},
                                            {24, 24, 25, 37}, {36, 24, 37, 37}})
        f.wall(side);
    // From inside to outside, and from outside to inside.
    for (const auto& [from, to] : {std::pair<osc::Vector3, osc::Vector3>{{30.5f, 0, 30.5f}, {30.5f, 0, 55.5f}},
                                   {{30.5f, 0, 10.5f}, {30.5f, 0, 30.5f}}}) {
        Unit& unit = f.tank(from);
        f.order(unit, to);
        bool legal = true;
        int ticks = 0;
        for (; ticks < 600 && !unit.command_queue().empty(); ++ticks) {
            f.sim.tick();
            legal = legal && f.grid().may_stand(unit.footprint(), f.at(unit));
        }
        CAPTURE(from.z, ticks);
        CHECK(unit.command_queue().empty());
        CHECK(legal);
        CHECK(std::abs(unit.position().z - to.z) < std::abs(from.z - to.z)); // nearer
        // A new order is a new journey.
        f.order(unit, from);
        for (int t = 0; t < 600 && !unit.command_queue().empty(); ++t) f.sim.tick();
        CHECK(f.at(unit) == unit.footprint().origin(from.x, from.z));
        unit.mark_destroyed();
    }
}

TEST_CASE("a way that does not exist is looked for once", "[motion][route][stuck]") {
    RouteFixture f;
    // A yard with walls round it, and a building of its own that can be taken away.
    f.wall({20, 20, 30, 21});
    f.wall({20, 29, 30, 30});
    f.wall({20, 21, 21, 29});
    const auto gate = f.next_wall;
    f.wall({29, 21, 30, 29});
    Unit& unit = f.tank({25.5f, 0, 25.5f});
    const auto sent = [&](osc::Vector3 to) {
        f.order(unit, to);
        for (int t = 0; t < 600 && !unit.command_queue().empty(); ++t) f.sim.tick();
        REQUIRE(unit.command_queue().empty());
        return unit.navigator().route()->requests();
    };
    const osc::Vector3 outside{50.5f, 0, 25.5f}, beyond{25.5f, 0, 50.5f};
    sent(outside);
    const auto there = f.at(unit); // as near as it can get
    const auto asked = sent(outside);
    CHECK(f.at(unit) == there);
    CHECK(sent(outside) == asked);
    // Another wall opens no way.
    f.wall({40, 40, 42, 42});
    CHECK(sent(outside) == asked);
    // Another goal is another question.
    CHECK(sent(beyond) > asked);
    // One wall less may open one, and does.
    sent(outside);
    f.sim.release_ground(gate);
    const auto before = unit.navigator().route()->requests();
    CHECK(sent(outside) > before);
    CHECK(f.at(unit) == osc::map::Ogrid{50, 25});
}

TEST_CASE("a unit that is shut in is in a player's log, once", "[motion][route]") {
    osc::test::LogLines log(spdlog::level::info);
    RouteFixture f;
    // One ogrid of room, and a yard that another can go round but not into.
    for (const osc::map::OgridRect& side : {osc::map::OgridRect{29, 29, 32, 30}, {29, 31, 32, 32},
                                            {29, 30, 30, 31}, {31, 30, 32, 31},
                                            {40, 40, 47, 41}, {40, 46, 47, 47},
                                            {40, 41, 41, 46}, {46, 41, 47, 46}})
        f.wall(side);
    Unit& shut_in = f.tank({30.5f, 0, 30.5f});
    Unit& other = f.tank({43.5f, 0, 36.5f});
    const auto send = [&](Unit& unit, osc::Vector3 to) {
        f.order(unit, to);
        for (int t = 0; t < 600 && !unit.command_queue().empty(); ++t) f.sim.tick();
        REQUIRE(unit.command_queue().empty());
        return unit.has_unit_state("ProblemGettingToGoal");
    };
    const auto lines = [&](const Unit& unit) {
        return log.naming("Shut in: ", "#" + std::to_string(unit.entity_id()) + " ");
    };
    for (int n = 1; n <= 20; ++n) {
        CAPTURE(n);
        REQUIRE(send(shut_in, {30.5f, 0, n % 2 ? 50.5f : 10.5f}));
        CHECK(lines(shut_in) == (n < 8 ? 0 : 1));
    }
    // This one gives up as often, now on one side of the yard and now on the other.
    int times = 0;
    for (int n = 1; n <= 20; ++n) {
        send(other, {43.5f, 0, n % 2 ? 50.5f : 36.5f});
        times += send(other, {43.5f, 0, 43.5f});
    }
    CHECK(times >= 8);
    CHECK(lines(other) == 0);
}

TEST_CASE("who stands is no obstacle to one it has to give way to", "[motion][route][stuck]") {
    using osc::sim::CommandType;
    RouteFixture f;
    Unit& large = f.tank({30.5f, 0, 10.5f});
    large.set_footprint_size(3, 3);
    Unit& small = f.tank({30.5f, 0, 20.5f});
    f.sim.tick();
    const auto in_the_way = [&](const Unit& unit, const Unit& other, bool passing) {
        return osc::sim::surface_footprint_occupied(unit, f.sim.entity_registry(), other.position(), passing);
    };
    // Whoever has nothing to do goes before one that is on a move, whatever their size.
    // One that is on an attack-move is not on a move: there the larger goes first.
    for (const auto type : {CommandType::Move, CommandType::AggressiveMove}) {
        f.order(large, {30.5f, 0, 50.5f}, type);
        large.navigator().set_goal({30.5f, 0, 50.5f});
        CAPTURE(static_cast<int>(type));
        CHECK(in_the_way(large, small, false) == (type == CommandType::Move));
        CHECK(in_the_way(large, small, true));
        CHECK(in_the_way(small, large, false) == (type != CommandType::Move));
    }
    // Who is not finished is not pushed, so he is gone round, whoever comes.
    small.set_is_being_built(true);
    CHECK(in_the_way(large, small, false));
}

TEST_CASE("a large unit that is not on a move gets out of a crowd that stands about", "[motion][route][stuck]") {
    using osc::sim::CommandType;
    const auto way = [](CommandType type) {
        RouteFixture f;
        Unit& unit = f.tank({30.5f, 0, 20.5f});
        unit.set_footprint_size(3, 3);
        osc::sim::CollisionShape shape;
        shape.type = osc::sim::CollisionShapeType::BOX;
        shape.sx = shape.sz = 1.2f;
        shape.sy = 1;
        unit.set_collision_shape(shape);
        for (int dz = -4; dz <= 4; ++dz)
            for (int dx = -4; dx <= 4; ++dx)
                if (std::max(std::abs(dx), std::abs(dz)) > 2)
                    f.tank({30.5f + static_cast<float>(dx), 0, 20.5f + static_cast<float>(dz)});
        f.sim.tick();
        f.order(unit, {30.5f, 0, 50.5f}, type);
        for (int t = 0; t < 400; ++t) f.sim.tick();
        return unit.position().z - 20.5f;
    };
    CHECK(way(CommandType::Move) < 5);
    CHECK(way(CommandType::AggressiveMove) > 20);
    CHECK(way(CommandType::Patrol) > 20);
}

TEST_CASE("a chase keeps moving while its new path is on the way", "[motion][route]") {
    RouteFixture f;
    Unit& unit = f.tank({10.5f, 0, 10.5f});
    f.sim.tick();
    // Its goal moves on by an ogrid with every tick; the army's queue, with
    // others before it, answers on one in eight.
    int stood = 0, moving = 0;
    for (int t = 0; t < 64; ++t) {
        const auto before = unit.position();
        const auto asked = unit.navigator().route() ? unit.navigator().route()->requests() : 0;
        unit.navigator().set_goal({20.5f + static_cast<float>(t % 40), 0, 40.5f});
        unit.navigator().set_goal({20.5f + static_cast<float>(t % 40), 0, 40.5f}); // the same again
        CHECK(unit.navigator().route()->requests() <= asked + 1);
        if (t % 8 == 0) f.sim.pathfinder()->tick();
        unit.navigator().begin_motion_tick();
        unit.navigator().update(unit, 4, .1, f.sim.terrain());
        if (t < 8) continue;
        const bool still = unit.position().x == before.x && unit.position().z == before.z;
        ++(still ? stood : moving);
    }
    CHECK(stood == 0);
    CHECK(moving > 50);
}

TEST_CASE("a stopped unit can be sent where it was going before", "[motion][route]") {
    RouteFixture f;
    Unit& unit = f.tank({10.5f, 0, 10.5f});
    f.order(unit, {10.5f, 0, 50.5f});
    for (int t = 0; t < 20; ++t) f.sim.tick();
    REQUIRE(unit.speed() > 0);
    unit.navigator().abort_move(); // it brakes, which counts as moving
    f.order(unit, {10.5f, 0, 50.5f});
    for (int t = 0; t < 300 && !unit.command_queue().empty(); ++t) f.sim.tick();
    CHECK(f.at(unit) == osc::map::Ogrid{10, 50});
}

TEST_CASE("who waits his turn in a formation sets out at once on another order", "[motion][route]") {
    const auto walked = [](bool another) {
        RouteFixture f;
        Unit& unit = f.tank({10.5f, 0, 10.5f});
        unit.navigator().set_goal({10.5f, 0, 50.5f});
        unit.navigator().wait_first(100);
        if (another) unit.navigator().set_goal({50.5f, 0, 10.5f});
        for (int t = 0; t < 20; ++t) {
            f.sim.tick();
            unit.navigator().begin_motion_tick();
            unit.navigator().update(unit, 4, .1, f.sim.terrain());
        }
        return std::hypot(unit.position().x - 10.5f, unit.position().z - 10.5f);
    };
    CHECK(walked(false) == 0);
    CHECK(walked(true) > 2);
}

TEST_CASE("an attack-move that is given another goal at the end of its way goes there",
          "[motion][route][stuck]") {
    RouteFixture f;
    Unit& unit = f.tank({10.5f, 0, 10.5f});
    osc::sim::UnitCommand order;
    order.type = osc::sim::CommandType::AggressiveMove;
    order.target_pos = {20.5f, 0, 10.5f};
    order.made = 7;
    unit.push_command(order, true);
    // Its way is over and the order is not yet: it goes on from a look round.
    for (int t = 0; t < 400 && (t < 5 || unit.navigator().is_under_way()); ++t) f.sim.tick();
    REQUIRE(f.at(unit) == osc::map::Ogrid{20, 10});
    REQUIRE(!unit.command_queue().empty());
    order.target_pos = {10.5f, 0, 40.5f};
    unit.set_order_target(7, order, nullptr, f.sim.entity_registry(), f.sim.pathfinding_grid());
    for (int t = 0; t < 600 && !unit.command_queue().empty(); ++t) f.sim.tick();
    CHECK(f.at(unit) == osc::map::Ogrid{10, 40});
}

TEST_CASE("who is pushed while he waits for his leader goes along when the leader does",
          "[motion][route][stuck]") {
    const auto walked = [](bool pushed) {
        RouteFixture f;
        Unit& leader = f.tank({30.5f, 0, 10.5f});
        Unit& unit = f.tank({10.5f, 0, 10.5f});
        auto& way = unit.navigator();
        way.set_goal_behind_leader({10.5f, 0, 50.5f}, leader.entity_id());
        const auto drive = [&](int ticks, bool leader_waits) {
            for (int t = 0; t < ticks; ++t) {
                way.follow(leader.entity_id(), osc::Vector3{10.5f, 0, 40.5f}, leader_waits);
                f.sim.tick();
                way.begin_motion_tick();
                way.update(unit, 4, .1, f.sim.terrain());
            }
        };
        drive(5, true);
        if (pushed) unit.add_surface_impulse(.2f, 0, 4);
        drive(40, true);
        const osc::Vector3 waited = unit.position();
        CHECK(!unit.pushed());
        CHECK(waited.z == 10.5f);
        CHECK((waited.x != 10.5f) == pushed);
        drive(60, false);
        return std::hypot(unit.position().x - waited.x, unit.position().z - waited.z);
    };
    CHECK(walked(false) > 5);
    CHECK(walked(true) > 5);
}

TEST_CASE("Stop releases the route reservation before braking finishes",
          "[motion][arrival]") {
    RouteFixture f;
    Unit& unit = f.tank({10.5f, 0, 10.5f});
    f.order(unit, {30.5f, 0, 30.5f});
    for (int t = 0; t < 20; ++t) f.sim.tick();
    f.grid().reserve({30, 30, 31, 31}); // another owner's overlapping claim
    REQUIRE(f.grid().reservation_count({30, 30}) == 2);
    REQUIRE(unit.speed() > 0);
    unit.navigator().abort_move();
    REQUIRE(unit.navigator().is_moving()); // braking tail is still live
    unit.sync_reservation(&f.grid());
    CHECK_FALSE(unit.path_reservation());
    CHECK(f.grid().reservation_count({30, 30}) == 1);
    unit.sync_reservation(&f.grid()); // cannot recreate the cancelled claim
    CHECK(f.grid().reservation_count({30, 30}) == 1);
}

TEST_CASE("only an army that may leave the ground in play goes beyond it", "[motion][route][mission]") {
    for (const bool free : {false, true}) {
        CAPTURE(free);
        RouteFixture f;
        f.sim.add_army("Order", "Order").set_ignores_playable_rect(free);
        REQUIRE(f.sim.set_playable_rect(0, 0, 64, 32));
        Unit& leaves = f.tank({10.5f, 0, 20.5f});
        Unit& outside = f.tank({50.5f, 0, 40.5f}); // where its mission has put it
        osc::sim::UnitCommand move;
        move.type = osc::sim::CommandType::Move;
        move.target_pos = {10.5f, 0, 50.5f};
        CHECK(osc::sim::accepts_order(f.sim, leaves, move, true) == free);
        f.order(leaves, move.target_pos);
        if (free) f.order(outside, {50.5f, 0, 55.5f});
        float farthest = 0, longest = 0;
        for (int t = 0; t < 300 && !(leaves.command_queue().empty() && outside.command_queue().empty()); ++t) {
            const auto before = outside.position();
            f.sim.tick();
            farthest = std::max(farthest, leaves.position().z);
            longest = std::max(longest, std::hypot(outside.position().x - before.x, outside.position().z - before.z));
        }
        CHECK(longest < 1.f); // it walks, and is not set down at the edge
        if (free) {
            CHECK(f.at(leaves) == osc::map::Ogrid{10, 50});
            CHECK(f.at(outside) == osc::map::Ogrid{50, 55});
        } else {
            CHECK(farthest <= 32.f);
        }
    }
}
