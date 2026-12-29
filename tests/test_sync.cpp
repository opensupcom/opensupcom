// The checksum by which two programs notice that they differ.

#include <catch2/catch_test_macros.hpp>

#include "sim/army_brain.hpp"
#include "sim/manipulator.hpp"
#include "sim/shield.hpp"
#include "sim/sim_state.hpp"
#include "sim/unit.hpp"
#include "sim/weapon.hpp"

extern "C" {
#include <lua.h>
#include <lauxlib.h>
}

#include <memory>

using osc::sim::SimState;
using osc::sim::Unit;

namespace {

struct LuaGuard {
    lua_State* L = lua_open();
    ~LuaGuard() { lua_close(L); }
};

// The same units each time.
void populate(SimState& sim) {
    sim.add_army("ARMY_1", "ARMY_1");
    sim.add_army("ARMY_2", "ARMY_2");
    for (int army = 0; army < 2; ++army) {
        auto u = std::make_unique<Unit>();
        u->set_army(army);
        u->add_category("COMMAND");
        u->set_health(1000.0f);
        u->set_max_speed(5.0f);
        u->set_motion_type("RULEUMT_Land"); // else no order moves it
        u->set_position({static_cast<osc::f32>(army * 50), 0.0f, 0.0f});
        sim.entity_registry().register_entity(std::move(u));
    }
}

void attach_lua_state(lua_State* L, Unit& unit, bool reverse) {
    lua_newtable(L);
    auto set_number = [&](const char* key, lua_Number value) {
        lua_pushstring(L, key);
        lua_pushnumber(L, value);
        lua_rawset(L, -3);
    };
    if (reverse) {
        set_number("target", 17);
        set_number("phase", 3);
    } else {
        set_number("phase", 3);
        set_number("target", 17);
    }
    lua_pushstring(L, "nested");
    lua_newtable(L);
    set_number("wait", 5);
    lua_rawset(L, -3);
    unit.set_lua_table_ref(luaL_ref(L, LUA_REGISTRYINDEX));
}

} // namespace

TEST_CASE("Identical sims produce identical checksums", "[sync]") {
    LuaGuard ga, gb;
    SimState a(ga.L, nullptr);
    SimState b(gb.L, nullptr);
    populate(a);
    populate(b);

    CHECK(a.compute_sync_checksum() == b.compute_sync_checksum());

    for (int i = 0; i < 20; ++i) {
        a.tick();
        b.tick();
    }
    CHECK(a.compute_sync_checksum() == b.compute_sync_checksum());
}

TEST_CASE("A state divergence changes the checksum", "[sync]") {
    LuaGuard ga, gb;
    SimState a(ga.L, nullptr);
    SimState b(gb.L, nullptr);
    populate(a);
    populate(b);
    REQUIRE(a.compute_sync_checksum() == b.compute_sync_checksum());

    SECTION("position drift") {
        auto* u = static_cast<Unit*>(a.entity_registry().find(1));
        REQUIRE(u != nullptr);
        u->set_position({1.0f, 0.0f, 0.0f});
        CHECK(a.compute_sync_checksum() != b.compute_sync_checksum());
    }
    SECTION("health drift") {
        auto* u = static_cast<Unit*>(a.entity_registry().find(1));
        REQUIRE(u != nullptr);
        u->set_health(999.0f);
        CHECK(a.compute_sync_checksum() != b.compute_sync_checksum());
    }
    SECTION("a destroyed unit") {
        a.entity_registry().find(2)->mark_destroyed();
        CHECK(a.compute_sync_checksum() != b.compute_sync_checksum());
    }
    SECTION("tick count") {
        a.tick();
        CHECK(a.compute_sync_checksum() != b.compute_sync_checksum());
    }
}

TEST_CASE("twin sims match named expanded digests",
          "[sync][determinism]") {
    LuaGuard ga, gb;
    SimState a(ga.L, nullptr);
    SimState b(gb.L, nullptr);
    populate(a);
    populate(b);
    a.set_seed(0x161);
    b.set_seed(0x161);

    auto* ua = static_cast<Unit*>(a.entity_registry().find(1));
    auto* ub = static_cast<Unit*>(b.entity_registry().find(1));
    REQUIRE(ua != nullptr);
    REQUIRE(ub != nullptr);
    attach_lua_state(ga.L, *ua, false);
    attach_lua_state(gb.L, *ub, true); // same table, opposite insertion order

    auto wa = std::make_unique<osc::sim::Weapon>();
    auto wb = std::make_unique<osc::sim::Weapon>();
    wa->label = wb->label = "TwinGun";
    wa->fire_cooldown_ticks = wb->fire_cooldown_ticks = 7;
    ua->add_weapon(std::move(wa));
    ub->add_weapon(std::move(wb));

    osc::sim::ScheduledCommand sa, sb;
    sa.exec_tick = sb.exec_tick = 25;
    sa.source = sb.source = 2;
    sa.unit_ids = sb.unit_ids = {1};
    sa.command.type = sb.command.type = osc::sim::CommandType::Move;
    sa.command.target_pos = sb.command.target_pos = {20, 0, 30};
    a.command_scheduler().submit(sa);
    b.command_scheduler().submit(sb);

    for (int tick = 0; tick < 100; ++tick) {
        if ((tick % 10) == 0) {
            const auto da = a.compute_sync_digest();
            const auto db = b.compute_sync_digest();
            INFO("tick " << tick);
            CHECK(da.first_difference(db) == nullptr);
            CHECK(da.aggregate() == db.aggregate());
        }
        a.tick();
        b.tick();
    }
    CHECK(ua->position().z > 1.0f); // the order was carried out
}

TEST_CASE("digest reports the first differing component",
          "[sync][determinism]") {
    LuaGuard ga, gb;
    SimState a(ga.L, nullptr);
    SimState b(gb.L, nullptr);
    populate(a);
    populate(b);

    SECTION("RNG and next-id state") {
        a.sim_rand();
        CHECK(std::string(a.compute_sync_digest().first_difference(
                  b.compute_sync_digest())) == "clock_rng_ids");
    }
    SECTION("pending scheduler state") {
        osc::sim::ScheduledCommand command;
        command.exec_tick = 50;
        command.source = 1;
        command.command.type = osc::sim::CommandType::Stop;
        a.command_scheduler().submit(command);
        CHECK(std::string(a.compute_sync_digest().first_difference(
                  b.compute_sync_digest())) == "scheduler");
    }
    SECTION("unit command queue") {
        osc::sim::UnitCommand command;
        command.type = osc::sim::CommandType::Move;
        command.target_pos = {5, 0, 6};
        static_cast<Unit*>(a.entity_registry().find(1))
            ->push_command(command, true);
        CHECK(std::string(a.compute_sync_digest().first_difference(
                  b.compute_sync_digest())) == "unit_orders");
    }
    SECTION("weapon runtime state") {
        auto wa = std::make_unique<osc::sim::Weapon>();
        auto wb = std::make_unique<osc::sim::Weapon>();
        wa->fire_cooldown_ticks = 2;
        wb->fire_cooldown_ticks = 3;
        static_cast<Unit*>(a.entity_registry().find(1))->add_weapon(std::move(wa));
        static_cast<Unit*>(b.entity_registry().find(1))->add_weapon(std::move(wb));
        CHECK(std::string(a.compute_sync_digest().first_difference(
                  b.compute_sync_digest())) == "weapons");
    }
    SECTION("economy event state") {
        a.create_economy_event(1, 10, 20, 3);
        CHECK(std::string(a.compute_sync_digest().first_difference(
                  b.compute_sync_digest())) == "economy_events");
    }
    SECTION("Lua instance state") {
        auto* ua = static_cast<Unit*>(a.entity_registry().find(1));
        auto* ub = static_cast<Unit*>(b.entity_registry().find(1));
        attach_lua_state(ga.L, *ua, false);
        attach_lua_state(gb.L, *ub, false);
        lua_rawgeti(ga.L, LUA_REGISTRYINDEX, ua->lua_table_ref());
        lua_pushstring(ga.L, "phase");
        lua_pushnumber(ga.L, 4);
        lua_rawset(ga.L, -3);
        lua_pop(ga.L, 1);
        CHECK(std::string(a.compute_sync_digest().first_difference(
                  b.compute_sync_digest())) == "lua_state");
    }
}
