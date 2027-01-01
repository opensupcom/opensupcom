#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include "one_tick.hpp"

#include "lua/lua_state.hpp"
#include "sim/manipulator.hpp"
#include "sim/sim_state.hpp"
#include "sim/unit.hpp"
extern "C" {
#include <lua.h>
#include <lauxlib.h>
}

namespace {
struct FuelFixture {
    osc::lua::LuaState lua;
    osc::sim::SimState sim{lua.raw(), nullptr};
    osc::sim::Unit* plane;
    osc::sim::Unit* platform;
    FuelFixture() {
        auto make = [&] {
            auto p = std::make_unique<osc::sim::Unit>();
            auto* u = p.get();
            u->set_health(100); u->set_max_health(100);
            sim.entity_registry().register_entity(std::move(p));
            return u;
        };
        plane = make(); platform = make();
        REQUIRE(sim.entity_registry().count() == 2);
        plane->set_motion_type("RULEUMT_Air");
        plane->set_layer("Air");
        plane->set_current_altitude(20);
        plane->set_position({0,20,0}); // physical body and altitude must agree
        plane->set_auto_land_time(1000);
        plane->set_fuel_use_time(100);
        plane->set_fuel_recharge_rate(2);
        plane->set_fuel_ratio(0.25f);
        platform->set_refueling_multiplier(20);
        platform->add_command_cap("RULEUCC_Transport");
        platform->snapshot_command_caps();
        // In the air, so its height has to be that of the carrier.
        platform->set_position({0,20,0});
        REQUIRE(lua.do_string(R"(
            plane = {
                starts=0, empty=0, got=0,
                OnStartRefueling=function(s) s.starts=s.starts+1 end,
                OnRunOutOfFuel=function(s) s.empty=s.empty+1 end,
                OnGotFuel=function(s) s.got=s.got+1 end,
            }
        )").ok());
        lua_getglobal(lua.raw(), "plane");
        plane->set_lua_table_ref(luaL_ref(lua.raw(), LUA_REGISTRYINDEX));
    }
    void tick() {
        osc::sim::SimContext ctx{sim.entity_registry(), lua.raw(), nullptr,
                                 nullptr, nullptr, nullptr, &sim};
        one_tick(*plane, 0.1, ctx);
    }
    void check(const char* code) { REQUIRE(lua.do_string(code).ok()); }
};
}

TEST_CASE("staging attachments restore fuel at the authored rate", "[air][fuel]") {
    for (auto category : {"AIRSTAGINGPLATFORM", "PODSTAGINGPLATFORM"}) {
        DYNAMIC_SECTION(category) {
            FuelFixture f;
            f.platform->add_category(category);
            f.plane->set_transport_id(f.platform->entity_id());
            // In whatever layer the carrier has put it: it is its way of moving that says it
            // has fuel.
            f.plane->set_layer("Water");
            const auto before = f.plane->fuel_ratio();
            const float gain = f.plane->fuel_recharge_rate() /
                f.plane->fuel_use_time() * 0.1f * f.platform->refueling_multiplier();
            f.tick();
            CHECK(f.plane->fuel_ratio() == Catch::Approx(before + gain));
            f.check("assert(plane.starts==1 and plane.empty==0 and plane.got==0)");
            f.tick();
            CHECK(f.plane->fuel_ratio() == Catch::Approx(before + 2 * gain));
            f.check("assert(plane.starts==1)");
            for (int i=0; i<100; ++i) f.tick();
            CHECK(f.plane->fuel_ratio() == 1.0f);
            f.check("assert(plane.starts==1)");

            f.plane->set_transport_id(0);
            f.tick();
            CHECK(f.plane->fuel_ratio() < 1.0f);
            f.plane->set_transport_id(f.platform->entity_id());
            f.tick();
            f.check("assert(plane.starts==2)");
        }
    }
}

TEST_CASE("flight drains, touchdown recharges, and empty edges fire once", "[air][fuel]") {
    FuelFixture f;
    f.plane->set_fuel_ratio(0.0001f);
    f.tick(); f.tick();
    CHECK(f.plane->fuel_ratio() == 0);
    CHECK_FALSE(f.plane->is_killed());
    f.check("assert(plane.empty==1 and plane.got==0)");
    f.plane->set_current_altitude(0);
    f.plane->set_position({0,0,0});
    f.plane->set_velocity({});
    // Held in its place, because this is about the fuel and not about landing.
    f.plane->set_stunned_seconds(1.f);
    const float gain = f.plane->fuel_recharge_rate() /
        f.plane->fuel_use_time() * 0.1f * 0.1f;
    f.tick();
    CHECK(f.plane->fuel_ratio() == Catch::Approx(gain));
    f.tick();
    CHECK(f.plane->fuel_ratio() == Catch::Approx(2 * gain));
    f.check("assert(plane.got==1 and plane.empty==1 and plane.starts==0)");
}

TEST_CASE("ordinary cargo and non-fuel units do not acquire staging fuel", "[air][fuel]") {
    FuelFixture f;
    SECTION("ordinary transport") {
        f.plane->set_transport_id(f.platform->entity_id());
    }
    SECTION("infinite fuel sentinel") {
        f.plane->set_fuel_ratio(-1);
    }
    SECTION("no fuel controller") {
        f.plane->set_fuel_use_time(0);
    }
    SECTION("land unit carried in air layer") {
        f.plane->set_motion_type("RULEUMT_Land");
        f.platform->add_category("AIRSTAGINGPLATFORM");
        f.plane->set_transport_id(f.platform->entity_id());
    }
    SECTION("destroyed staging parent") {
        f.platform->add_category("AIRSTAGINGPLATFORM");
        f.platform->mark_destroyed();
        f.plane->set_transport_id(f.platform->entity_id());
    }
    const float before = f.plane->fuel_ratio();
    f.tick();
    CHECK(f.plane->fuel_ratio() == before);
    f.check("assert(plane.starts==0 and plane.empty==0 and plane.got==0)");
}

TEST_CASE("Air task transitions integrate motion once per simulation tick",
          "[air][motion]") {
    FuelFixture f;
    f.plane->set_position({100,20,100});
    f.plane->set_elevation_target(20);
    f.plane->set_max_airspeed(10);
    f.plane->set_current_airspeed(10);
    f.plane->set_air_winged(true);
    f.plane->set_orientation(osc::sim::euler_to_quat(0, 0, 0));
    auto& nav = f.plane->navigator();
    nav.begin_motion_tick();
    nav.set_goal({100,20,101});
    REQUIRE_FALSE(nav.update_air(*f.plane, 0.1, nullptr)); // goal arrived
    const auto after_first = f.plane->position();
    REQUIRE(after_first.z > 100);
    SECTION("next patrol leg changes goal but not transform") {
        nav.set_goal({100,20,150});
        REQUIRE(nav.update_air(*f.plane, 0.1, nullptr));
    }
    SECTION("empty queue cannot add an idle step after arrival") {
        nav.update_air_idle(*f.plane, 0.1, nullptr);
    }
    CHECK(f.plane->position().x == after_first.x);
    CHECK(f.plane->position().y == after_first.y);
    CHECK(f.plane->position().z == after_first.z);
    nav.begin_motion_tick();
    if (nav.is_moving()) nav.update_air(*f.plane, 0.1, nullptr);
    else nav.update_air_idle(*f.plane, 0.1, nullptr);
    CHECK((f.plane->position().x != after_first.x ||
           f.plane->position().z != after_first.z));
}
