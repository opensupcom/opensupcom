// How units move: a ship goes where its bow points, an aircraft in range goes on flying, and
// one with nothing to do comes down after AutoLandTime.

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "one_tick.hpp"

#include "core/game_profile.hpp"
#include "lua/lua_state.hpp"
#include "map/heightmap.hpp"
#include "map/terrain.hpp"
#include "sim/manipulator.hpp"
#include "sim/sim_state.hpp"
#include "sim/unit.hpp"
#include "sim/unit_command.hpp"
#include "sim/weapon.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <memory>
#include <string>
#include <vector>

extern "C" {
#include <lauxlib.h>
#include <lua.h>
}

using Catch::Approx;
using osc::f32;
using osc::sim::CommandType;
using osc::sim::SimContext;
using osc::sim::SimState;
using osc::sim::Unit;
using osc::sim::UnitCommand;
using osc::sim::Vector3;
using osc::sim::Weapon;

namespace {

void configure_air(Unit& unit) {
    unit.set_layer("Air");
    unit.set_motion_type("RULEUMT_Air");
    unit.set_max_speed(12.0f);
    unit.set_max_airspeed(12.0f);
    unit.set_accel_rate(100.0f);
    unit.set_turn_rate_rad(0.8f);
    unit.set_climb_rate(10.0f);
    unit.set_elevation_target(20.0f);
    unit.set_attack_elevation(20.0f);
    unit.set_current_altitude(20.0f);
    unit.set_position({0.0f, 20.0f, 0.0f});
}

Unit* add_unit(SimState& sim, std::unique_ptr<Unit> unit) {
    const auto id = sim.entity_registry().register_entity(std::move(unit));
    return static_cast<Unit*>(sim.entity_registry().find(id));
}

SimContext context(SimState& sim, lua_State* L) {
    return {sim.entity_registry(), L, sim.terrain(), nullptr, nullptr, nullptr,
            &sim};
}

} // namespace

TEST_CASE("a unit lies on the slope and steers as on level ground", "[sim][motion]") {
    using osc::sim::Quaternion;
    using osc::sim::quat_rotate;
    // Level up to x = 32, then a rise of one in two along x.
    std::vector<osc::u16> heights(65 * 65);
    for (int z = 0; z < 65; ++z)
        for (int x = 0; x < 65; ++x)
            heights[z * 65 + x] = static_cast<osc::u16>(x > 32 ? 100 + (x - 32) * 5 : 100);
    const osc::map::Terrain terrain(osc::map::Heightmap(64, 64, 0.1f, std::move(heights)), 0, false);

    Unit unit;
    unit.set_motion_type("RULEUMT_Land");
    unit.set_layer("Land");
    unit.set_blueprint_size(1, 1, 2);
    const auto level = osc::sim::euler_to_quat(0.7f, 0, 0);
    unit.set_orientation(level);

    unit.set_position({16, 0, 32});
    unit.lie_on_ground(terrain);
    CHECK(unit.position().y == Approx(10));
    CHECK(unit.orientation() == level); // to the last bit

    unit.set_position({48, 0, 32});
    unit.lie_on_ground(terrain);
    CHECK(unit.position().y == Approx(18));
    const Vector3 up = quat_rotate(unit.orientation(), {0, 1, 0});
    CHECK(up.x == Approx(-0.4472136f).margin(1e-5)); // the normal of one in two
    CHECK(up.y == Approx(0.8944272f).margin(1e-5));
    CHECK(up.z == Approx(0).margin(1e-5));
    CHECK(unit.level_orientation() == level);

    // However long it lies there and wherever it goes, its bearing does not drift.
    const f32 heading = unit.heading();
    CHECK(heading == Approx(0.7f));
    for (int k = 0; k < 500; ++k) {
        unit.set_position({40 + static_cast<f32>(k % 16), 0, 32});
        unit.lie_on_ground(terrain);
    }
    CHECK(unit.heading() == heading);
    unit.set_position({16, 0, 32});
    unit.lie_on_ground(terrain);
    CHECK(unit.orientation() == level);

    // Turning on the spot, on the edge of the slope, it lies as it then looks.
    unit.set_orientation({});
    unit.set_position({32, 0, 32});
    unit.lie_on_ground(terrain);
    CHECK(unit.position().y == Approx(10.125f)); // half an ogrid of it over the slope
    unit.set_level_orientation(osc::sim::euler_to_quat(1.5707964f, 0, 0));
    unit.lie_on_ground(terrain);
    CHECK(unit.position().y == Approx(10.25f)); // and now a whole one
    // A turn that is no number is not taken.
    const auto before = unit.level_orientation();
    unit.set_level_orientation({0, std::numeric_limits<f32>::quiet_NaN(), 0, 1});
    CHECK(unit.level_orientation() == before);
    unit.set_position({16, 0, 32});

    // One that a carrier let go of, lying anyhow, keeps its turn and nothing else.
    const auto thrown = osc::sim::quat_multiply(Quaternion{0.2f, 0, 0, std::sqrt(0.96f)}, level);
    unit.set_orientation(thrown);
    CHECK(unit.level_orientation() == thrown);
    unit.lie_on_ground(terrain);
    CHECK(unit.heading() == Approx(0.7f));
    CHECK(quat_rotate(unit.orientation(), {0, 1, 0}).y == Approx(1));

    // Upright, and lower by a quarter of the difference of its corners.
    unit.set_stance(true, false);
    unit.set_orientation({});
    unit.set_position({48, 0, 32});
    unit.lie_on_ground(terrain);
    CHECK(unit.orientation() == Quaternion{});
    CHECK(unit.position().y == Approx(18 - 0.25f * 0.5f)); // a unit wide: half an ogrid

    // What hovers is that much higher, over the same slope.
    Unit floater;
    floater.set_motion_type("RULEUMT_Hover");
    floater.set_blueprint_size(1, 1, 2);
    floater.set_elevation_target(0.25f);
    floater.set_position({48, 0, 32});
    floater.lie_on_ground(terrain);
    CHECK(floater.position().y == Approx(18.25f));
    CHECK(quat_rotate(floater.orientation(), {0, 1, 0}).x == Approx(up.x).margin(1e-5));
}

TEST_CASE("naval and land displacement follows the bounded heading",
          "[motion][naval]") {
    for (const char* motion : {"RULEUMT_Water", "RULEUMT_Land"}) {
        Unit unit;
        unit.set_motion_type(motion);
        unit.set_layer(motion == std::string("RULEUMT_Water") ? "Water"
                                                               : "Land");
        unit.set_turn_rate_rad(0.5f); // deliberately slow: 0.05 rad this tick
        unit.set_max_speed(10.0f);
        unit.set_position({0.0f, 0.0f, 0.0f});
        unit.navigator().set_goal({100.0f, 0.0f, 0.0f}); // due east, broadside

        REQUIRE(unit.navigator().update(unit, unit.max_speed(), 0.1, nullptr));

        const Vector3 delta = unit.position();
        const f32 forward_x = std::sin(unit.heading());
        const f32 forward_z = std::cos(unit.heading());
        const f32 cross = delta.x * forward_z - delta.z * forward_x;
        const f32 along = delta.x * forward_x + delta.z * forward_z;

        INFO("motion type: " << motion);
        CHECK(std::abs(cross) < 1e-4f);
        CHECK(along > 0.0f);
        CHECK(unit.heading() == Approx(0.05f).margin(1e-4f));

        // It gets there, and does not go round and round.
        for (int tick = 0; tick < 400 && unit.navigator().is_moving(); ++tick)
            unit.navigator().update(unit, unit.max_speed(), 0.1, nullptr);
        CHECK_FALSE(unit.navigator().is_moving());
        // It stays where it has stopped.
        CHECK(std::hypot(unit.position().x - 100.f, unit.position().z) <= 0.1f);
    }
}

TEST_CASE("spline heading turns toward the chord without a velocity blend",
          "[motion][profile][heading]") {
    Unit unit;
    unit.set_motion_type("RULEUMT_Land");
    unit.set_layer("Land");
    unit.set_turn_rate_rad(100.0f); // enough to face the chord in one step
    unit.set_max_speed(10.0f);
    unit.navigator().set_goal({100.0f, 0.0f, 0.0f});

    REQUIRE(unit.navigator().update(unit, unit.max_speed(), 0.1, nullptr));
    CHECK(unit.heading() == Approx(1.57079632679f).margin(1e-5f));
}

TEST_CASE("follow-up: Physics acceleration and brake shape the arc speed",
          "[motion][profile][kinematics]") {
    Unit unit;
    unit.set_motion_type("RULEUMT_Land");
    unit.set_layer("Land");
    unit.set_turn_rate_rad(100.0f);
    unit.set_max_speed(10.0f);
    unit.set_max_acceleration(2.0f);
    unit.set_max_brake(4.0f);
    unit.navigator().set_goal({100.0f, 0.0f, 0.0f});

    REQUIRE(unit.navigator().update(unit, unit.max_speed(), 0.5, nullptr));
    // In the first step from rest it is the brake that counts (Moho 0x101a2add).
    const float first_speed = unit.max_brake() * .5f;
    CHECK(unit.navigator().current_speed() == Approx(first_speed));
    CHECK(std::hypot(unit.position().x, unit.position().z) == Approx(first_speed * .5f));

    for (int tick = 0; tick < 4; ++tick)
        REQUIRE(unit.navigator().update(unit, unit.max_speed(), 0.5, nullptr));
    const f32 cruising = unit.navigator().current_speed();
    REQUIRE(cruising == Approx(first_speed + 4 * unit.max_acceleration() * .5f));

    // Straight ahead and so near that it has to brake, v²/(2*max(a,b)).
    const auto p = unit.position();
    const auto forward = osc::sim::quat_rotate(unit.orientation(), {0, 0, 1});
    const float remaining = cruising * cruising /
        (2 * std::max(unit.max_acceleration(), unit.max_brake())) * .9f;
    unit.navigator().set_goal({p.x + forward.x * remaining, p.y,
                              p.z + forward.z * remaining});
    REQUIRE(unit.navigator().update(unit, unit.max_speed(), 0.1, nullptr));
    CHECK(unit.navigator().current_speed() < cruising);
}

TEST_CASE("follow-up: amphibious-floating shoreline speed fades by depth",
          "[motion][profile][water]") {
    osc::map::Heightmap hm(16, 16, 0.1f,
                           std::vector<osc::u16>(17 * 17, 0));
    osc::map::Terrain terrain(std::move(hm), 1.0f, true);

    Unit unit;
    unit.set_motion_type("RULEUMT_AmphibiousFloating");
    unit.set_layer("Water");
    unit.set_layer_change_offset_height(-1.0f);
    unit.set_turn_rate_rad(100.0f);
    unit.set_max_speed(10.0f);
    unit.set_position({4.0f, 1.0f, 4.0f}); // depth=1 inside a 3-unit fade
    unit.navigator().set_goal({4.0f, 1.0f, 14.0f});

    REQUIRE(unit.navigator().update(unit, unit.max_speed(), 0.1, &terrain));
    // A third of the full depth, but never slower than half.
    CHECK(unit.navigator().current_speed() == Approx(5.0f));
    CHECK(unit.position().z == Approx(4.5f));
}

TEST_CASE("a factory rally clears an air product from the build pad",
          "[motion][air][factory]") {
    osc::lua::LuaState lua;
    SimState sim(lua.raw(), nullptr);

    auto factory_owner = std::make_unique<Unit>();
    factory_owner->set_motion_type("RULEUMT_None");
    factory_owner->set_position({0.0f, 0.0f, 0.0f});
    Unit* factory = add_unit(sim, std::move(factory_owner));

    auto product_owner = std::make_unique<Unit>();
    configure_air(*product_owner);
    product_owner->set_footprint_size(2.0f, 2.0f);
    Unit* product = add_unit(sim, std::move(product_owner));

    osc::sim::UnitCommand rally;
    rally.type = CommandType::Move;
    rally.target_pos = {30.0f, 20.0f, 0.0f};
    factory->add_factory_order(rally);
    factory->set_build_target_id(product->entity_id());
    factory->finish_build(sim.entity_registry(), lua.raw(), true, nullptr);

    REQUIRE_FALSE(product->command_queue().empty());
    REQUIRE(product->command_queue().front().type == CommandType::Move);
    auto ctx = context(sim, lua.raw());
    for (int tick = 0; tick < 10; ++tick) one_tick(*product, 0.1, ctx);

    const f32 dx = product->position().x - factory->position().x;
    const f32 dz = product->position().z - factory->position().z;
    const f32 pad_radius = 0.5f * std::max(product->footprint_size_x(),
                                           product->footprint_size_z());
    CHECK(dx * dx + dz * dz > pad_radius * pad_radius);
}

TEST_CASE("an order routes an air transport through the air controller",
          "[motion][air][transport]") {
    osc::lua::LuaState lua;
    SimState sim(lua.raw(), nullptr);
    auto transport = std::make_unique<Unit>();
    configure_air(*transport);
    Unit* air = add_unit(sim, std::move(transport));

    // A move: a ferry needs its beacon, and that a unit blueprint.
    UnitCommand move{};
    move.type = CommandType::Move;
    move.target_pos = {100.0f, 0.0f, 0.0f};
    air->push_command(move, true);

    auto ctx = context(sim, lua.raw());
    one_tick(*air, 0.1, ctx);

    CHECK(air->current_airspeed() > 0.0f);
    CHECK(air->current_altitude() == Approx(20.0f));
    CHECK(air->position().y == Approx(20.0f));
    // One without wings leans over one step later.
    one_tick(*air, 0.1, ctx);
    CHECK(std::abs(air->bank_angle()) > 0.0f);
}

TEST_CASE("an aircraft in weapon range keeps an attack pattern",
          "[motion][air][attack]") {
    osc::lua::LuaState lua;
    SimState sim(lua.raw(), nullptr);

    auto attacker_owner = std::make_unique<Unit>();
    configure_air(*attacker_owner);
    attacker_owner->set_min_airspeed(6.0f);
    attacker_owner->set_army(0);
    auto weapon = std::make_unique<Weapon>();
    weapon->max_range = 30.0f;
    // No damage, because this is about moving.
    attacker_owner->add_weapon(std::move(weapon));
    Unit* attacker = add_unit(sim, std::move(attacker_owner));

    auto target_owner = std::make_unique<Unit>();
    target_owner->set_army(1);
    target_owner->set_layer("Land");
    target_owner->set_position({10.0f, 0.0f, 0.0f}); // already in range
    Unit* target = add_unit(sim, std::move(target_owner));

    UnitCommand attack{};
    attack.type = CommandType::Attack;
    attack.target_id = target->entity_id();
    attack.target_pos = target->position();
    attacker->push_command(attack, true);

    const Vector3 start = attacker->position();
    auto ctx = context(sim, lua.raw());
    f32 farthest2 = 0.0f;
    for (int tick = 0; tick < 20; ++tick) {
        one_tick(*attacker, 0.1, ctx);
        const f32 dx = attacker->position().x - start.x;
        const f32 dz = attacker->position().z - start.z;
        farthest2 = std::max(farthest2, dx * dx + dz * dz);
    }

    CHECK(farthest2 > 1.0f);
    CHECK(attacker->current_airspeed() > 0.0f);
    REQUIRE_FALSE(attacker->command_queue().empty());
    CHECK(attacker->command_queue().front().type == CommandType::Attack);
    // It goes round the target (exe 0x006c4960), 0.6 to 0.9 of its range away, give or take
    // half a second of its flight.
    f32 nearest = 1e9f, farthest = 0;
    for (int tick = 0; tick < 200; ++tick) {
        one_tick(*attacker, 0.1, ctx);
        const f32 away = std::hypot(attacker->position().x - target->position().x,
                                    attacker->position().z - target->position().z);
        if (tick < 60) continue;
        nearest = std::min(nearest, away);
        farthest = std::max(farthest, away);
    }
    CHECK(attacker->current_airspeed() > 0.0f);
    CHECK(nearest > 30.0f * 0.6f - 6.0f);
    CHECK(farthest < 30.0f * 0.9f + 6.0f);
}

TEST_CASE("a winged aircraft passes the target before breaking off",
          "[motion][air][attack][winged]") {
    osc::lua::LuaState lua;
    SimState sim(lua.raw(), nullptr);

    auto attacker_owner = std::make_unique<Unit>();
    configure_air(*attacker_owner);
    attacker_owner->set_air_winged(true);
    // Measured in three dimensions (exe 0x006c3bd0): 9 along the ground from 20 up.
    attacker_owner->set_break_off_trigger(22.0f);
    attacker_owner->set_break_off_distance(12.0f);
    attacker_owner->set_army(0);
    auto weapon = std::make_unique<Weapon>();
    weapon->max_range = 30.0f;
    attacker_owner->add_weapon(std::move(weapon));
    Unit* attacker = add_unit(sim, std::move(attacker_owner));

    auto target_owner = std::make_unique<Unit>();
    target_owner->set_army(1);
    target_owner->set_layer("Land");
    target_owner->set_position({0.0f, 0.0f, 10.0f});
    Unit* target = add_unit(sim, std::move(target_owner));

    UnitCommand attack{};
    attack.type = CommandType::Attack;
    attack.target_id = target->entity_id();
    attack.target_pos = target->position();
    attacker->push_command(attack, true);

    auto ctx = context(sim, lua.raw());
    f32 farthest_past_target = 0.0f;
    for (int tick = 0; tick < 30; ++tick) {
        one_tick(*attacker, 0.1, ctx);
        farthest_past_target =
            std::max(farthest_past_target, attacker->position().z - 10.0f);
    }

    // One with wings flies over the target and on, until there is room to turn.
    CHECK(farthest_past_target > 5.0f);
    CHECK(attacker->speed() > 0.0f);
    REQUIRE_FALSE(attacker->command_queue().empty());
    CHECK(attacker->command_queue().front().type == CommandType::Attack);
}

TEST_CASE("SetElevation changes an active aircraft flight level",
          "[motion][air][elevation]") {
    Unit air;
    configure_air(air);
    air.set_elevation_override(35.0f);
    air.navigator().set_goal({0.0f, 0.0f, 100.0f});

    osc::sim::AirFlightState reference_state;
    osc::sim::AirFlightInput reference;
    reference.position=air.position();reference.orientation=air.orientation();
    reference.target={0,0,100};reference.elevation=air.elevation_override();
    reference.max_speed=air.max_airspeed();reference.turn_speed=air.turn_rate_rad();
    reference.mass=air.collision_mass();reference.winged=air.air_winged();

    for (int tick = 0; tick < 20; ++tick) {
        // In the program Unit::take_orders does this.
        air.navigator().begin_motion_tick();
        air.navigator().update_air(air, 0.1, nullptr);
        const auto step=osc::sim::step_air_flight(air.air_destination_parameters(),
            reference_state,reference,.1f);
        reference.position=step.position;reference.velocity=step.velocity;
        reference.orientation=step.orientation;
    }

    CHECK(air.current_altitude() == Approx(reference.position.y).margin(1e-4f));
    CHECK(air.position().y == Approx(reference.position.y).margin(1e-4f));
}

TEST_CASE("an idle aircraft auto-lands instead of hovering",
          "[motion][air][landing]") {
    Unit retail_default;
    configure_air(retail_default);
    retail_default.set_auto_land_time(0.0f);
    retail_default.navigator().update_air_idle(retail_default, 0.1, nullptr);
    CHECK(retail_default.current_altitude() == retail_default.elevation_target());

    osc::lua::LuaState lua;
    SimState sim(lua.raw(), nullptr);
    auto owner = std::make_unique<Unit>();
    configure_air(*owner);
    owner->set_auto_land_time(1.0f);
    Unit* air = add_unit(sim, std::move(owner));

    osc::sim::AirFlightState reference_state;
    osc::sim::AirFlightInput reference;
    reference.position=air->position();reference.orientation=air->orientation();
    reference.target=reference.position;reference.elevation=air->elevation_target();
    reference.max_speed=air->max_airspeed();reference.turn_speed=air->turn_rate_rad();
    reference.mass=air->collision_mass();reference.winged=air->air_winged();
    float idle=0;
    const auto reference_tick=[&] {
        idle+=.1f;
        reference.landing=idle>air->auto_land_time();
        const auto step=osc::sim::step_air_flight(air->air_destination_parameters(),
            reference_state,reference,.1f);
        reference.position=step.position;reference.velocity=step.velocity;
        reference.orientation=step.orientation;
    };

    auto ctx = context(sim, lua.raw());
    for (int tick = 0; tick < 5; ++tick) { one_tick(*air, 0.1, ctx);reference_tick(); }

    // 0 means never (Moho 0x1029dd11).
    CHECK(air->current_altitude() == Approx(20.0f).margin(1e-4f));

    for (int tick = 0; tick < 30; ++tick) { one_tick(*air, 0.1, ctx);reference_tick(); }

    CHECK(air->current_altitude() == Approx(reference.position.y).margin(1e-4f));
    CHECK(air->position().y == Approx(reference.position.y).margin(1e-4f));
    CHECK(air->current_airspeed() == Approx(std::hypot(reference.velocity.x,reference.velocity.z)).margin(1e-4f));
}

// -- The event of turning --
// OnMotionTurnEventChange goes by how much the way has changed since the last tick, with limits
// at 0.5 and 0.95: Straight, Turn, SharpTurn. FAF's program has it switched off. An aircraft
// only.
namespace {

struct TurnEventProfileGuard {
    osc::GameProfile saved = osc::game_profile();
    ~TurnEventProfileGuard() { osc::set_game_profile(saved); }
};

/// One that has to turn hard, and a script that writes down what it hears.
struct TurnEventFixture {
    osc::lua::LuaState lua;
    SimState sim{lua.raw(), nullptr};
    Unit* air = nullptr;

    TurnEventFixture() {
        auto owner = std::make_unique<Unit>();
        configure_air(*owner);
        owner->set_air_winged(true); // this fixture tests turning flight, not sideways hover
        owner->set_turn_rate_rad(8.0f);
        // It turns quickly.
        owner->air_destination_parameters().turn=100;
        owner->air_destination_parameters().turn_damping=10;
        owner->air_destination_parameters().move=10;
        owner->air_destination_parameters().move_damping=10;
        air = add_unit(sim, std::move(owner));

        auto r = lua.do_string(R"(
            __osc_turn_events = {}
            local t = {}
            function t:OnMotionTurnEventChange(new, old)
                table.insert(__osc_turn_events, tostring(new) .. '>' .. tostring(old))
            end
            return t
        )");
        if (!r.ok()) FAIL("recorder do_string: " + r.error().message);
        lua_State* L = lua.raw();
        air->set_lua_table_ref(luaL_ref(L, LUA_REGISTRYINDEX));

        UnitCommand move{};
        move.type = CommandType::Move;
        move.target_pos = {40.0f, 20.0f, -30.0f}; // ~127 degrees off bow
        air->push_command(move, true);
    }

    void fly(int ticks) {
        auto ctx = context(sim, lua.raw());
        for (int i = 0; i < ticks; ++i) one_tick(*air, 0.1f, ctx);
    }

    /// What it has heard, and how often the new one was the same as the old one.
    std::vector<std::string> events() {
        std::vector<std::string> out;
        lua_State* L = lua.raw();
        lua_getglobal(L, "__osc_turn_events");
        if (lua_istable(L, -1)) {
            const int n = luaL_getn(L, -1);
            for (int i = 1; i <= n; ++i) {
                lua_rawgeti(L, -1, i);
                out.push_back(lua_tostring(L, -1));
                lua_pop(L, 1);
            }
        }
        lua_pop(L, 1);
        return out;
    }
};

} // namespace

TEST_CASE("air turn events fire on vanilla and never on FAF",
          "[motion][air][turn][profile]") {
    TurnEventProfileGuard guard;

    // Vanilla: it is heard, by the names of retail, and only when it changes.
    {
        osc::set_game_profile(osc::GameProfile::VanillaExe);
        TurnEventFixture f;
        f.fly(30);
        auto ev = f.events();
        INFO("vanilla events: " << [&] {
            std::string s;
            for (auto& e : ev) s += e + " ";
            return s;
        }());
        REQUIRE_FALSE(ev.empty());
        bool saw_turn = false;
        const auto legal = [](const std::string& s) {
            return s == "Straight" || s == "Turn" || s == "SharpTurn";
        };
        for (const auto& e : ev) {
            const auto gt = e.rfind('>');
            const std::string nev = e.substr(0, gt), old = e.substr(gt + 1);
            CHECK(legal(nev));
            CHECK(legal(old));
            CHECK(nev != old); // change-gated: no dispatch without a change
            if (nev == "Turn") saw_turn = true;
        }
        CHECK(saw_turn);

        // Stopped by hand. Then it is Straight again.
        f.air->set_stunned_seconds(1.f);
        f.fly(1);
        ev = f.events();
        REQUIRE_FALSE(ev.empty());
        CHECK(ev.back().substr(0, ev.back().rfind('>')) == "Straight");
    }

    // FAF: never.
    {
        osc::set_game_profile(osc::GameProfile::FafExe);
        TurnEventFixture f;
        f.fly(30);
        CHECK(f.events().empty());
    }
}

TEST_CASE("turn events are air-only, a ground unit never fires them",
          "[motion][air][turn]") {
    TurnEventProfileGuard guard;
    osc::set_game_profile(osc::GameProfile::VanillaExe);

    osc::lua::LuaState lua;
    SimState sim(lua.raw(), nullptr);
    auto owner = std::make_unique<Unit>();
    owner->set_motion_type("RULEUMT_Land");
    owner->set_layer("Land");
    owner->set_turn_rate_rad(6.0f);
    owner->set_max_speed(10.0f);
    Unit* tank = add_unit(sim, std::move(owner));

    auto r = lua.do_string(R"(
        __osc_turn_events = {}
        local t = {}
        function t:OnMotionTurnEventChange(new, old)
            table.insert(__osc_turn_events, tostring(new))
        end
        return t
    )");
    REQUIRE(r.ok());
    tank->set_lua_table_ref(luaL_ref(lua.raw(), LUA_REGISTRYINDEX));

    UnitCommand move{};
    move.type = CommandType::Move;
    move.target_pos = {40.0f, 0.0f, -30.0f};
    tank->push_command(move, true);

    auto ctx = context(sim, lua.raw());
    for (int i = 0; i < 30; ++i) one_tick(*tank, 0.1f, ctx);

    lua_State* L = lua.raw();
    lua_getglobal(L, "__osc_turn_events");
    CHECK(luaL_getn(L, -1) == 0);
    lua_pop(L, 1);
}
