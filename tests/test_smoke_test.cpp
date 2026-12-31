#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include "blueprints/blueprint_store.hpp"
#include "lua/smoke_test.hpp"
#include "lua/lua_state.hpp"
#include "lua/moho_bindings.hpp"
#include "lua/sim_bindings.hpp"
#include "map/terrain.hpp"
#include "map/visibility_grid.hpp"
#include "sim/army_brain.hpp"
#include "sim/sim_state.hpp"
#include "sim/unit.hpp"
#include "any_target.hpp"
#include "sim/manipulator.hpp"
#include "sim/weapon.hpp"
#include "sim/projectile.hpp"
#include "sim/entity_registry.hpp"

#include "registered_entity.hpp"

#include <algorithm>
#include <iterator>
#include <new>

extern "C" {
#include <lua.h>
}

TEST_CASE("SmokeTestHarness records and deduplicates entries", "[smoke]") {
    osc::lua::SmokeTestHarness harness;

    harness.record(osc::lua::SmokeCategory::MissingGlobal, "FooFunc", "test.lua:10");
    harness.record(osc::lua::SmokeCategory::MissingGlobal, "FooFunc", "test.lua:20");
    harness.record(osc::lua::SmokeCategory::MissingMethod, "unit.BarMethod", "unit.lua:5");
    harness.record(osc::lua::SmokeCategory::PcallError, "attempt to index nil", "sim.lua:99");

    auto report = harness.generate_report();

    // FooFunc counts once.
    REQUIRE(report.size() == 3);

    bool found_foo = false;
    for (auto& e : report) {
        if (e.name == "FooFunc") {
            REQUIRE(e.category == osc::lua::SmokeCategory::MissingGlobal);
            REQUIRE(e.count == 2);
            REQUIRE(e.first_location == "test.lua:10");
            found_foo = true;
        }
    }
    REQUIRE(found_foo);
}

TEST_CASE("SmokeTestHarness total_count sums all occurrences", "[smoke]") {
    osc::lua::SmokeTestHarness harness;
    harness.record(osc::lua::SmokeCategory::MissingGlobal, "A", "a.lua:1");
    harness.record(osc::lua::SmokeCategory::MissingGlobal, "A", "a.lua:2");
    harness.record(osc::lua::SmokeCategory::MissingMethod, "B", "b.lua:1");
    REQUIRE(harness.total_count() == 3);
}

TEST_CASE("SmokeTestHarness intercepts missing globals", "[smoke]") {
    osc::lua::LuaState state;
    osc::lua::SmokeTestHarness harness;
    harness.install_global_interceptor(state.raw());

    // An unknown one is noted, and is nil.
    auto result = state.do_string("local x = SomeMissingGlobal\nreturn type(x)");
    REQUIRE(result.ok());

    auto report = harness.generate_report();
    bool found = false;
    for (auto& e : report) {
        if (e.name == "SomeMissingGlobal" &&
            e.category == osc::lua::SmokeCategory::MissingGlobal) {
            found = true;
        }
    }
    REQUIRE(found);
}

TEST_CASE("Sim GetFocusArmy defaults to first playable army", "[focus]") {
    osc::lua::LuaState state;
    osc::blueprints::BlueprintStore store(state.raw());
    osc::sim::SimState sim(state.raw(), &store);
    osc::lua::register_sim_bindings(state, sim);

    auto result = state.do_string("return GetFocusArmy()");
    REQUIRE(result.ok());
    REQUIRE(lua_tonumber(state.raw(), -1) == 1.0);
    lua_pop(state.raw(), 1);

    // SetFocusArmy counts from 0 and GetFocusArmy from 1, as in retail, so 2 comes back as 3.
    result = state.do_string("SetFocusArmy(2); return GetFocusArmy()");
    REQUIRE(result.ok());
    REQUIRE(lua_tonumber(state.raw(), -1) == 3.0);
    lua_pop(state.raw(), 1);

    // -1 is nobody, and is -1 both ways.
    result = state.do_string("SetFocusArmy(-1); return GetFocusArmy()");
    REQUIRE(result.ok());
    REQUIRE(lua_tonumber(state.raw(), -1) == -1.0);
    lua_pop(state.raw(), 1);
}

TEST_CASE("Global interceptor does not log existing globals", "[smoke]") {
    osc::lua::LuaState state;
    osc::lua::SmokeTestHarness harness;

    // One that is there before.
    state.do_string("MyGlobal = 42");
    harness.install_global_interceptor(state.raw());

    state.do_string("local x = MyGlobal");
    REQUIRE(harness.total_count() == 0);
}

TEST_CASE("SmokeTestHarness intercepts missing moho methods", "[smoke]") {
    osc::lua::LuaState state;
    osc::lua::SmokeTestHarness harness;

    lua_State* L = state.raw();

    lua_newtable(L);
    int mt = lua_gettop(L);
    lua_pushstring(L, "__index");
    lua_pushvalue(L, mt);
    lua_rawset(L, mt); // mt.__index = mt

    // with one real method
    lua_pushstring(L, "RealMethod");
    lua_pushcfunction(L, [](lua_State* L) -> int {
        lua_pushnumber(L, 42);
        return 1;
    });
    lua_rawset(L, mt);

    lua_pushstring(L, "__osc_test_mt");
    lua_pushvalue(L, mt);
    lua_rawset(L, LUA_REGISTRYINDEX);
    lua_pop(L, 1); // pop mt

    // watched from here on
    harness.install_method_interceptor(L, "__osc_test_mt", "TestObj");

    lua_newtable(L);
    lua_pushstring(L, "__osc_test_mt");
    lua_rawget(L, LUA_REGISTRYINDEX);
    lua_setmetatable(L, -2);
    lua_setglobal(L, "test_obj");

    // the real one works
    state.do_string("local r = test_obj:RealMethod()");
    REQUIRE(harness.total_count() == 0);

    // one that is not there is noted, and does nothing
    state.do_string("test_obj:FakeMethod()");
    auto report = harness.generate_report();
    REQUIRE(report.size() == 1);
    REQUIRE(report[0].name == "TestObj.FakeMethod");
    REQUIRE(report[0].category == osc::lua::SmokeCategory::MissingMethod);
}

TEST_CASE("Smoke interceptors outlive their harness", "[smoke]") {
    // After --smoke-test the two states go on without it.
    osc::lua::LuaState state;
    lua_State* L = state.raw();
    lua_newtable(L);
    lua_pushstring(L, "__index");
    lua_pushvalue(L, -2);
    lua_rawset(L, -3);
    lua_pushstring(L, "__osc_test_mt");
    lua_pushvalue(L, -2);
    lua_rawset(L, LUA_REGISTRYINDEX);
    lua_newtable(L);
    lua_insert(L, -2);
    lua_setmetatable(L, -2);
    lua_setglobal(L, "test_obj");

    using Harness = osc::lua::SmokeTestHarness;
    alignas(Harness) unsigned char room[sizeof(Harness)];
    auto* harness = new (room) Harness;
    harness->install_global_interceptor(L);
    harness->install_method_interceptor(L, "__osc_test_mt", "TestObj");
    state.do_string("local a = NotThere; test_obj:NorThis()");
    CHECK(harness->total_count() == 2);
    harness->~Harness();
    std::fill(std::begin(room), std::end(room), 0xA5);

    CHECK(state.do_string("local a = NotThereEither; test_obj:NorThat()"));
    CHECK(std::all_of(std::begin(room), std::end(room),
                      [](unsigned char byte) { return byte == 0xA5; }));
}

TEST_CASE("SmokeTestHarness panic handler prevents abort", "[smoke]") {
    osc::lua::LuaState state;
    osc::lua::SmokeTestHarness harness;
    harness.install_panic_handler(state.raw());

    // An error does not end the program.
    auto result = state.do_string("error('test error')");
    // It is returned.
    REQUIRE_FALSE(result.ok());
}

TEST_CASE("SmokeTestHarness pcall error recording", "[smoke]") {
    osc::lua::LuaState state;
    osc::lua::SmokeTestHarness harness;
    harness.install_panic_handler(state.raw());

    // And written down.
    harness.do_string_logged(state.raw(), "local x = nil; x.foo()");

    auto report = harness.generate_report();
    REQUIRE(report.size() >= 1);
    bool found_pcall = false;
    for (auto& e : report) {
        if (e.category == osc::lua::SmokeCategory::PcallError) found_pcall = true;
    }
    REQUIRE(found_pcall);
}

TEST_CASE("ArmyBrain build restriction add/remove/check", "[m154]") {
    osc::sim::ArmyBrain brain;
    const auto& r = brain.build_restrictions();
    REQUIRE_FALSE(r.restricts_expression("TECH1 LAND FACTORY"));
    brain.add_build_restriction("TECH1 LAND FACTORY");
    REQUIRE(r.restricts_expression("TECH1 LAND FACTORY"));
    brain.remove_build_restriction("TECH1 LAND FACTORY");
    REQUIRE_FALSE(r.restricts_expression("TECH1 LAND FACTORY"));
}

namespace {

using Catch::Approx;

void register_test_unit_blueprint(osc::lua::LuaState& state,
                                  osc::blueprints::BlueprintStore& store,
                                  const char* blueprint_id,
                                  std::initializer_list<const char*> categories,
                                  double build_rate = 10.0) {
    lua_State* L = state.raw();

    lua_newtable(L);
    int bp = lua_gettop(L);

    lua_pushstring(L, "BlueprintId");
    lua_pushstring(L, blueprint_id);
    lua_rawset(L, bp);

    lua_pushstring(L, "CategoriesHash");
    lua_newtable(L);
    int cats = lua_gettop(L);
    for (const char* category : categories) {
        lua_pushstring(L, category);
        lua_pushboolean(L, 1);
        lua_rawset(L, cats);
    }
    lua_rawset(L, bp);

    lua_pushstring(L, "Economy");
    lua_newtable(L);
    int economy = lua_gettop(L);
    lua_pushstring(L, "BuildRate");
    lua_pushnumber(L, build_rate);
    lua_rawset(L, economy);
    lua_pushstring(L, "BuildTime");
    lua_pushnumber(L, 10);
    lua_rawset(L, economy);
    lua_pushstring(L, "BuildCostMass");
    lua_pushnumber(L, 10);
    lua_rawset(L, economy);
    lua_pushstring(L, "BuildCostEnergy");
    lua_pushnumber(L, 10);
    lua_rawset(L, economy);
    lua_rawset(L, bp);

    lua_pushstring(L, "Defense");
    lua_newtable(L);
    lua_pushstring(L, "MaxHealth");
    lua_pushnumber(L, 100);
    lua_rawset(L, -3);
    lua_rawset(L, bp);

    store.register_blueprint(L, osc::blueprints::BlueprintType::Unit, bp);
    lua_pop(L, 1);
}

struct BuildRuleHarness {
    osc::lua::LuaState state;
    osc::blueprints::BlueprintStore store;
    osc::sim::SimState sim;

    BuildRuleHarness() : store(state.raw()), sim(state.raw(), &store) {
        osc::lua::register_moho_bindings(state, sim);
        osc::lua::register_sim_bindings(state, sim);
        sim.add_army("ARMY_1", "ARMY_1");

        register_test_unit_blueprint(
            state, store, "test_factory", {"STRUCTURE", "FACTORY"}, 20);
        register_test_unit_blueprint(
            state, store, "test_tank", {"MOBILE", "LAND", "TECH1"}, 1);
        register_test_unit_blueprint(
            state, store, "test_experimental",
            {"MOBILE", "LAND", "EXPERIMENTAL"}, 1);
        store.expose_to_lua(state.raw());
    }
};

} // namespace

TEST_CASE("Factory build obeys army unit cap", "[session][rules]") {
    BuildRuleHarness h;
    h.sim.get_army(0)->set_unit_cap(1);

    auto result = h.state.do_string(
        "local factory = CreateUnit('test_factory', 1, 0, 0, 0)\n"
        "IssueBuildFactory({factory}, 'test_tank', 1)\n");
    REQUIRE(result);
    REQUIRE(h.sim.entity_registry().count() == 1);

    h.sim.tick();

    CHECK(h.sim.entity_registry().count() == 1);
    CHECK(h.sim.get_army(0)->live_unit_count(h.sim.entity_registry()) == 1);
}

TEST_CASE("Factory build obeys lobby restricted categories", "[session][rules]") {
    BuildRuleHarness h;
    h.sim.get_army(0)->add_build_restriction("EXPERIMENTAL");

    auto result = h.state.do_string(
        "local factory = CreateUnit('test_factory', 1, 0, 0, 0)\n"
        "IssueBuildFactory({factory}, 'test_experimental', 1)\n");
    REQUIRE(result);
    REQUIRE(h.sim.entity_registry().count() == 1);

    h.sim.tick();

    CHECK(h.sim.entity_registry().count() == 1);
    CHECK(h.sim.get_army(0)->live_unit_count(h.sim.entity_registry()) == 1);
}

TEST_CASE("SimState generation increments on construction", "[m155]") {
    osc::u32 gen_before = osc::sim::SimState::sim_generation();
    osc::sim::SimState::increment_sim_generation();
    REQUIRE(osc::sim::SimState::sim_generation() == gen_before + 1);
}

TEST_CASE("SimState playable rect stores and returns bounds", "[m154]") {
    osc::lua::LuaState state;
    osc::sim::SimState sim(state.raw(), nullptr);

    // By itself it is the whole map.
    REQUIRE_FALSE(sim.has_playable_rect());

    sim.set_playable_rect(10.0f, 20.0f, 500.0f, 480.0f);
    REQUIRE(sim.has_playable_rect());
    REQUIRE(sim.playable_x0() == 10.0f);
    REQUIRE(sim.playable_z0() == 20.0f);
    REQUIRE(sim.playable_x1() == 500.0f);
    REQUIRE(sim.playable_z1() == 480.0f);
}

TEST_CASE("Navigator::update_air moves unit along heading", "[m157]") {
    osc::sim::Unit unit;
    unit.set_layer("Air");
    unit.set_max_airspeed(10.0f);
    unit.set_turn_rate_rad(3.14f); // fast turn for test
    unit.set_accel_rate(100.0f);   // instant accel for test
    unit.set_elevation_target(20.0f);
    unit.set_climb_rate(100.0f);   // fast climb for test
    unit.set_position({0, 0, 0});

    auto& nav = unit.navigator();
    nav.set_goal({100, 0, 100}); // straight-line goal

    // For some ticks.
    for (int i = 0; i < 20; i++) {
        nav.begin_motion_tick(); // direct caller owns the tick boundary of Unit::take_orders
        nav.update_air(unit, 0.1, nullptr);
    }

    // It has moved,
    CHECK(unit.position().x > 0);
    CHECK(unit.position().z > 0);
    // gone up,
    CHECK(unit.current_altitude() > 0);
    // and has a speed.
    CHECK(unit.current_airspeed() > 0);
}

TEST_CASE("retail air arrival tolerance: winged = v, non-winged = v/4",
          "[m157][retail]") {
    // How near is there, by retail's CUnitMotion::AtTarget (Moho 0x102980c0): with wings
    // max(0.25, MaxAirspeed * SpeedMult), without a quarter of that.
    osc::sim::Unit u;
    u.set_max_airspeed(10.0f);
    u.set_speed_mult(1.0f);
    u.set_air_winged(true);
    const float winged = osc::sim::Navigator::air_arrival_tolerance(u);
    u.set_air_winged(false);
    const float non_winged = osc::sim::Navigator::air_arrival_tolerance(u);

    CHECK(winged == Approx(10.0f));
    CHECK(non_winged == Approx(u.max_airspeed()*u.speed_mult()*.25f));
    CHECK(winged / non_winged == Approx(4.0f));

    // SpeedMult counts.
    u.set_air_winged(true);
    u.set_speed_mult(0.7f); // a loaded transport's ReduceTransportSpeed
    CHECK(osc::sim::Navigator::air_arrival_tolerance(u) == Approx(7.0f));

    // Never less than that.
    u.set_speed_mult(1.0f);
    u.set_max_airspeed(0.1f);
    CHECK(osc::sim::Navigator::air_arrival_tolerance(u) == Approx(0.25f));
    u.set_air_winged(false);
    CHECK(osc::sim::Navigator::air_arrival_tolerance(u) == Approx(0.25f));
}

TEST_CASE("winged air unit arrives at a waypoint inside its turn circle", "[m157]") {
    osc::sim::Unit unit;
    unit.set_layer("Air");
    unit.set_max_airspeed(10.0f);
    unit.set_speed_mult(1.0f);
    unit.set_air_winged(true);
    unit.set_turn_rate_rad(1.5f); // uea0103's authored TurnSpeed
    unit.set_accel_rate(100.0f);  // instant accel for test
    unit.set_elevation_target(20.0f);
    unit.set_climb_rate(100.0f);
    unit.set_position({0, 0, 0});
    unit.set_orientation(osc::sim::euler_to_quat(0.0f, 0, 0)); // facing east

    auto& nav = unit.navigator();
    nav.set_goal({0, 0, 10.0f / 1.5f}); // one turn radius north

    int ticks = 0;
    for (; ticks < 600 && nav.is_moving(); ticks++) {
        nav.update_air(unit, 0.1, nullptr);
    }
    // It is there. With half of its speed it would fly round it for ever.
    CHECK_FALSE(nav.is_moving());
    // At once, because the circle it can fly is smaller than that.
    CHECK(ticks <= 1);
}

TEST_CASE("SetNavigatorPersonalPosMaxDistance binds and stores",
          "[sim][binding]") {
    // FAF calls SetNavigatorPersonalPosMaxDistance(9999) at the start of each match. In retail
    // it is 50 by itself (exe 0x005b63a5). Ours always looks for a path for each unit, which is
    // what 9999 means, so the number is kept and changes nothing.
    osc::lua::LuaState lua;
    osc::sim::SimState sim{lua.raw(), nullptr};
    osc::lua::register_moho_bindings(lua, sim); // installs the sim registry key
    osc::lua::register_sim_bindings(lua, sim);

    CHECK(sim.navigator_personal_pos_max_distance() == Approx(50.0f));
    auto r = lua.do_string(
        "SetNavigatorPersonalPosMaxDistance(9999) return true");
    if (!r.ok()) INFO(r.error().message);
    REQUIRE(r.ok());
    CHECK(sim.navigator_personal_pos_max_distance() == Approx(9999.0f));

    // Twice is fine.
    REQUIRE(lua.do_string("SetNavigatorPersonalPosMaxDistance(9999)").ok());
}

TEST_CASE("Weapon layer targeting filters correctly", "[m158]") {
    // Retail's numbers: Land 1, Seabed 2, Sub 4, Water 8, Air 0x10, Orbit 0x20.
    CHECK(osc::sim::layer_to_bit("Land") == 0x01);
    CHECK(osc::sim::layer_to_bit("Seabed") == 0x02);
    CHECK(osc::sim::layer_to_bit("Sub") == 0x04);
    CHECK(osc::sim::layer_to_bit("Water") == 0x08);
    CHECK(osc::sim::layer_to_bit("Air") == 0x10);
    CHECK(osc::sim::layer_to_bit("Orbit") == 0x20);

    // Against aircraft: only Air.
    uint8_t aa_caps = osc::sim::layer_to_bit("Air");
    CHECK((aa_caps & osc::sim::layer_to_bit("Air")) != 0);
    CHECK((aa_caps & osc::sim::layer_to_bit("Land")) == 0);

    // Land and Water.
    uint8_t df_caps = osc::sim::layer_to_bit("Land") | osc::sim::layer_to_bit("Water") | osc::sim::layer_to_bit("Seabed");
    CHECK((df_caps & osc::sim::layer_to_bit("Air")) == 0);
    CHECK((df_caps & osc::sim::layer_to_bit("Land")) != 0);
    CHECK((df_caps & osc::sim::layer_to_bit("Water")) != 0);

    // Water, Sub and Seabed.
    uint8_t an_caps = osc::sim::layer_to_bit("Water") | osc::sim::layer_to_bit("Sub") | osc::sim::layer_to_bit("Seabed");
    CHECK((an_caps & osc::sim::layer_to_bit("Water")) != 0);
    CHECK((an_caps & osc::sim::layer_to_bit("Sub")) != 0);
    CHECK((an_caps & osc::sim::layer_to_bit("Air")) == 0);
    CHECK((an_caps & osc::sim::layer_to_bit("Land")) == 0);
}

TEST_CASE("Weapons do not auto-target cloaked units without omni", "[cloak]") {
    osc::sim::SimState sim(nullptr, nullptr);
    sim.add_army("ARMY_1", "a");
    sim.add_army("ARMY_2", "a");
    sim.set_alliance(0, 1, osc::sim::Alliance::Enemy);
    sim.set_terrain(std::make_unique<osc::map::Terrain>(
        osc::map::Heightmap(256, 256, 0.1f,
                            std::vector<osc::u16>(257 * 257, 0)),
        0.0f, false));
    sim.build_visibility_grid();

    const auto place = [&](int army, float x) -> osc::sim::Unit& {
        auto owned = std::make_unique<osc::sim::Unit>();
        auto& unit = *owned;
        unit.set_army(army);
        unit.add_category("VISIBLETORECON");
        unit.set_motion_type("RULEUMT_Land");
        unit.set_position({x, 0.0f, 100.0f});
        sim.entity_registry().register_entity(std::move(owned));
        return unit;
    };
    auto& owner = place(0, 100.0f);
    auto& target = place(1, 120.0f);
    auto& weapon = osc::test::armed(owner);
    weapon.max_range = 100.0f;
    weapon.damage = 10.0f;
    weapon.fire_cooldown_ticks = 10;
    weapon.target_check_interval = 0.0f; // it looks every time it is asked
    const std::unique_ptr<lua_State, decltype(&lua_close)> state(lua_open(),
                                                                 &lua_close);
    takes_any_unit(weapon, state.get());

    const auto aims_at = [&] {
        for (osc::u32 army = 0; army < 2; ++army) sim.tick_recon(army);
        weapon.update(0.0, owner, sim.entity_registry(), state.get(),
                      sim.terrain(), &sim);
        return weapon.target_entity_id;
    };
    CHECK(aims_at() == 0); // nothing sees it
    sim.visibility_grid()->paint_circle(0, 120.0f, 100.0f, 10.0f,
                                        osc::map::VisFlag::Vision);
    CHECK(aims_at() == target.entity_id());
    target.set_cloaked(true);
    CHECK(aims_at() == 0);
    sim.visibility_grid()->paint_circle(0, 120.0f, 100.0f, 10.0f,
                                        osc::map::VisFlag::Omni);
    CHECK(aims_at() == target.entity_id());
}

TEST_CASE("Air unit fields initialize correctly", "[m157]") {
    osc::sim::Unit unit;
    // An aircraft is what moves like one, whatever its layer is.
    unit.set_motion_type("RULEUMT_Air");
    unit.set_layer("Air");
    unit.set_max_airspeed(15.0f);
    unit.set_turn_rate_rad(1.5f);
    unit.set_elevation_target(20.0f);
    unit.set_accel_rate(7.5f);

    CHECK(unit.is_air_unit());
    CHECK(unit.max_airspeed() == 15.0f);
    CHECK(unit.turn_rate_rad() == 1.5f);
    CHECK(unit.elevation_target() == 20.0f);
    CHECK(unit.heading() == 0.0f);
    CHECK(unit.current_airspeed() == 0.0f);
    CHECK(unit.current_altitude() == 0.0f);

    // A tank in a transport is in the air and is no aircraft.
    osc::sim::Unit passenger;
    passenger.set_motion_type("RULEUMT_Land");
    passenger.set_layer("Air");
    CHECK(passenger.layer() == "Air");
    CHECK_FALSE(passenger.is_air_unit());
}

// -- How units move, by their blueprint's word --

TEST_CASE("Naval unit motion type helpers", "[m160]") {
    osc::sim::Unit water_unit;
    water_unit.set_motion_type("RULEUMT_Water");
    water_unit.set_elevation_target(-3.0f);
    CHECK(water_unit.is_naval());
    CHECK_FALSE(water_unit.is_amphibious());
    CHECK_FALSE(water_unit.is_hover());
    CHECK_FALSE(water_unit.is_air_unit());
    CHECK(water_unit.elevation_target() == -3.0f);

    osc::sim::Unit hover_unit;
    hover_unit.set_motion_type("RULEUMT_Hover");
    CHECK(hover_unit.is_hover());
    CHECK_FALSE(hover_unit.is_naval());
    CHECK_FALSE(hover_unit.is_amphibious());

    osc::sim::Unit amphib_unit;
    amphib_unit.set_motion_type("RULEUMT_Amphibious");
    CHECK(amphib_unit.is_amphibious());
    CHECK_FALSE(amphib_unit.is_naval());
    CHECK_FALSE(amphib_unit.is_hover());

    osc::sim::Unit sub_unit;
    sub_unit.set_motion_type("RULEUMT_SurfacingSub");
    CHECK(sub_unit.is_naval());
}

TEST_CASE("Naval sub unit Y positioning target", "[m160]") {
    osc::sim::Unit unit;
    unit.set_layer("Sub");
    unit.set_motion_type("RULEUMT_SurfacingSub");
    unit.set_elevation_target(-3.0f);
    unit.set_position({100, 25, 100});

    // 25 - 3 = 22.
    osc::f32 water_elev = 25.0f;
    osc::f32 target_y = water_elev + unit.elevation_target();
    CHECK(target_y == 22.0f);

    CHECK_FALSE(unit.is_amphibious());
    CHECK_FALSE(unit.is_hover());
}

TEST_CASE("Amphibious unit layer transition logic", "[m161]") {
    osc::sim::Unit unit;
    unit.set_motion_type("RULEUMT_Amphibious");
    unit.set_layer("Land");

    CHECK(unit.is_amphibious());
    CHECK(unit.layer() == "Land");

    // Is it one that goes on land and in water?
    osc::sim::Unit amphib_float;
    amphib_float.set_motion_type("RULEUMT_AmphibiousFloating");
    CHECK(amphib_float.is_amphibious());

    // One that hovers is not.
    osc::sim::Unit hover;
    hover.set_motion_type("RULEUMT_Hover");
    CHECK_FALSE(hover.is_amphibious());
    CHECK(hover.is_hover());
}

TEST_CASE("Projectile homing tracks toward target", "[m160]") {
    osc::sim::EntityRegistry registry;

    // At (0, 0, 50).
    auto target = std::make_unique<osc::sim::Unit>();
    target->set_position({0, 0, 50});
    osc::u32 tid = registry.register_entity(std::move(target));

    osc::sim::Projectile proj;
    proj.set_position({0, 0, 0});
    proj.velocity = {10, 0, 0}; // moving +X
    proj.set_orientation(osc::sim::orientation_facing(proj.velocity));
    proj.tracking = true;
    proj.turn_rate = 360.0f; // fast turn for test
    proj.max_speed = 10.0f;
    proj.set_lifetime(5.0f, 0);
    proj.target_entity_id = tid;

    // It has turned.
    proj.update(0.1, registry, nullptr, nullptr);
    CHECK(proj.velocity.z > 0.0f);
    // It keeps its part along the new facing, 36 degrees on
    float spd = std::sqrt(proj.velocity.x * proj.velocity.x +
                        proj.velocity.y * proj.velocity.y +
                        proj.velocity.z * proj.velocity.z);
    CHECK(std::abs(spd - 10 * std::cos(36 * 3.14159265f / 180)) < 0.01f);
}

TEST_CASE("A unit counts what each attacker did to it", "[m162]") {
    osc::sim::Unit u;
    CHECK(u.damage_contributions().empty());

    // From two.
    u.record_damage(100, 50.0f);
    u.record_damage(200, 30.0f);
    u.record_damage(100, 20.0f); // same attacker — should accumulate
    REQUIRE(u.damage_contributions().size() == 2);
    CHECK(u.damage_contributions()[0].first == 100);
    CHECK(u.damage_contributions()[0].second == 70.0f); // 50 + 20
    CHECK(u.damage_contributions()[1].first == 200);
    CHECK(u.damage_contributions()[1].second == 30.0f);

    u.clear_damage_contributions();
    CHECK(u.damage_contributions().empty());
}
