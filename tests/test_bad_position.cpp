// A position that is no number. Scripts can make one (0/0), and so can a step of ours; the log
// has to say whose it was.

#include "one_tick.hpp"
#include "hostile_bytes.hpp"
#include "registered_entity.hpp"

#include "lua/lua_state.hpp"
#include "lua/moho_bindings.hpp"
#include "lua/sim_bindings.hpp"
#include "sim/manipulator.hpp"
#include "sim/projectile.hpp"
#include "sim/sim_state.hpp"
#include "sim/unit.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <limits>
#include <string>

extern "C" {
#include <lua.h>
}

using namespace osc;
using osc::test::LogLines;

namespace {

struct Field {
    lua::LuaState lua;
    sim::SimState sim{lua.raw(), nullptr};

    Field() {
        lua::register_moho_bindings(lua, sim);
        lua::register_sim_bindings(lua, sim);
        sim.entity_registry().init_spatial_grid(512, 512);
    }
    template <typename T> T& make(const char* name, const char* blueprint) {
        T& entity = osc::test::registered<T>(sim);
        entity.set_blueprint_id(blueprint);
        entity.set_position({100, 20, 200});
        lua_State* L = lua.raw();
        lua_newtable(L);
        lua_pushstring(L, "_c_object");
        lua_pushlightuserdata(L, static_cast<sim::Entity*>(&entity));
        lua_rawset(L, -3);
        lua_setglobal(L, name);
        return entity;
    }
};

bool stands_at(const sim::Entity& e, f32 x, f32 z) {
    return e.position().x == x && e.position().z == z;
}

} // namespace

TEST_CASE("A script's 0/0 stops at the unit it was for, and the log names it",
          "[sim]") {
    Field f;
    auto& tank = f.make<sim::Unit>("tank", "uel0201");
    auto& other = f.make<sim::Unit>("other", "url0107");
    sim::UnitCommand order{};
    order.type = sim::CommandType::Move;
    order.target_pos = {300, 20, 40};
    tank.push_command(order, true);

    LogLines log;
    for (int i = 0; i < 20; ++i)
        REQUIRE(f.lua.do_string("Warp(tank, {0/0, 20, 200})").ok());
    CHECK(stands_at(tank, 100, 200));
    CHECK(log.all().size() == 1);
    CHECK(log.naming("uel0201", "Its order is Move to (300.0, 20.0, 40.0)") == 1);
    CHECK(log.naming("#" + std::to_string(tank.entity_id()), "is no position") == 1);
    CHECK(f.sim.entity_registry().bad_positions() == 20);
    // It is still found where it stands, and can go on from there.
    const auto near = f.sim.entity_registry().collect_in_radius(100, 200, 5);
    CHECK(std::count(near.begin(), near.end(), tank.entity_id()) == 1);
    REQUIRE(f.lua.do_string("Warp(tank, {110, 20, 210})").ok());
    CHECK(stands_at(tank, 110, 210));

    // Another blueprint has a line of its own; infinity is no position either.
    other.set_position({1, std::numeric_limits<f32>::infinity(), 1});
    CHECK(stands_at(other, 100, 200));
    CHECK(log.naming("url0107", "It has no order") == 1);
}

TEST_CASE("A shot whose speed is no number does not leave the map's numbers",
          "[sim]") {
    Field f;
    auto& shot = f.make<sim::Projectile>("shot", "/projectiles/x/x_proj.bp");
    shot.launcher_id = 77;
    shot.velocity = {std::numeric_limits<f32>::quiet_NaN(), 0, 5};
    LogLines log;
    for (int i = 0; i < 5; ++i) shot.update(0.1, f.sim.entity_registry(), f.lua.raw());
    CHECK(std::isfinite(shot.position().x));
    CHECK(std::isfinite(shot.position().z));
    CHECK(log.naming("x_proj.bp", "from #77") == 1);
    CHECK(std::isfinite(shot.velocity.x)); // and it stops trying
}

TEST_CASE("An aircraft whose speed is no number flies on, and falls when it dies",
          "[sim]") {
    Field f;
    const f32 nan = std::numeric_limits<f32>::quiet_NaN();
    auto& plane = f.make<sim::Unit>("plane", "uea0102");
    plane.set_motion_type("RULEUMT_Air");
    plane.set_layer("Air");
    plane.set_air_winged(true);
    plane.set_max_airspeed(15);
    plane.set_turn_rate_rad(1);
    plane.set_velocity({nan, 0, 3});
    plane.navigator().set_goal({160, 20, 200});
    LogLines log;
    for (int i = 0; i < 60; ++i) {
        plane.navigator().begin_motion_tick();
        plane.navigator().update_air(plane, .1);
    }
    CHECK(std::isfinite(plane.velocity().x));
    CHECK(plane.position().x > 105); // on its way
    CHECK(std::isfinite(plane.position().y));
    CHECK(log.naming("uea0102", "is no") == 1);

    plane.mark_killed();
    plane.set_motion_ballistic(true);
    plane.set_velocity({3, nan, 0});
    plane.set_angular_velocity(1, 0, 0);
    sim::SimContext ctx{f.sim.entity_registry(), f.lua.raw(), nullptr, nullptr,
                        nullptr, nullptr, &f.sim};
    int ticks = 0;
    for (; ticks < 200 && plane.motion_ballistic(); ++ticks) one_tick(plane, 0.1, ctx);
    CHECK(ticks > 5);
    CHECK(ticks < 200);
    CHECK(plane.position().y == 0); // on the ground, which is at 0 without a map
}

TEST_CASE("What drives or swims goes on after a speed that is no number", "[sim]") {
    const f32 nan = std::numeric_limits<f32>::quiet_NaN();
    for (const char* motion : {"RULEUMT_Land", "RULEUMT_Water"})
        for (const bool shoved : {false, true}) {
            CAPTURE(motion, shoved);
            Field f;
            auto& unit = f.make<sim::Unit>("unit", "uel0201");
            unit.set_motion_type(motion);
            unit.set_max_speed(4);
            unit.set_max_acceleration(2);
            unit.set_max_brake(2);
            unit.set_turn_rate_rad(2);
            unit.set_footprint_size(1, 1);
            unit.navigator().set_goal({130, 20, 200});
            const auto drive = [&](int ticks) {
                for (int i = 0; i < ticks; ++i)
                    unit.navigator().update(unit, unit.max_speed(), .1, nullptr);
            };
            LogLines log;
            if (shoved) unit.add_surface_impulse(.1f, 0, unit.max_speed());
            unit.set_velocity({nan, 0, 0});
            drive(160);
            CHECK(std::isfinite(unit.velocity().x));
            CHECK(unit.position().x == Catch::Approx(130).margin(1.5)); // it is there
            // A way that is planned does without the speed; a push is made of it.
            CHECK(log.naming("uel0201", "is no position") == (shoved ? 1 : 0));
        }
}

TEST_CASE("A shot that would begin nowhere is not made, and the log says whose",
          "[sim]") {
    Field f;
    const f32 nan = std::numeric_limits<f32>::quiet_NaN();
    auto& tank = f.make<sim::Unit>("tank", "uel0201");
    LogLines log;
    // The turn that would make every bone no place is not taken.
    CHECK_FALSE(tank.set_orientation({nan, 0, 0, 1}));
    CHECK(tank.orientation().w == 1);
    CHECK(log.naming("uel0201", "is no orientation") == 1);

    const u32 before = static_cast<u32>(f.sim.entity_registry().count());
    const auto made = f.lua.do_string("return moho.entity_methods.CreateProjectile("
                                      "tank, '/projectiles/x/x_proj.bp', 0, 0/0, 0)");
    REQUIRE_FALSE(made.ok());
    CHECK(made.error().message.find("'uel0201' of army") != std::string::npos);
    CHECK(f.sim.entity_registry().count() == before);
}
