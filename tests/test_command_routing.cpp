// The way of an order: a player's goes through the gate (SimState::take_input), which asks
// whose the units are, and in a network match to the others first. The simulation's own goes to
// the unit.

#include <catch2/catch_test_macros.hpp>

#include "sim/manipulator.hpp"
#include "sim/shield.hpp"
#include "sim/sim_state.hpp"
#include "sim/unit.hpp"
#include "sim/unit_command.hpp"

extern "C" {
#include <lauxlib.h>
#include <lua.h>
}

#include <vector>

using osc::sim::CommandType;
using osc::sim::SimInput;
using osc::sim::SimState;
using osc::sim::Unit;
using osc::sim::UnitCommand;

namespace {

struct LuaGuard {
    lua_State* L = lua_open();
    ~LuaGuard() { lua_close(L); }
};

/// Two players, 0 with army 0 and 1 with army 1, and the first of them sits here.
struct Match {
    LuaGuard g;
    SimState sim{g.L, nullptr};

    Match() {
        for (osc::u32 army : {0u, 1u}) sim.add_army("ARMY", "ARMY").set_command_sources(1u << army);
        sim.set_players(2);
    }
    osc::u32 spawn(osc::i32 army = 0) {
        auto u = std::make_unique<Unit>();
        u->set_army(army);
        u->set_motion_type("RULEUMT_Land");
        u->set_max_speed(5.0f);
        u->add_command_cap("RULEUCC_Pause");
        u->snapshot_command_caps();
        return sim.entity_registry().register_entity(std::move(u));
    }
    Unit& unit(osc::u32 id) { return *static_cast<Unit*>(sim.entity_registry().find(id)); }
    const auto& queue(osc::u32 id) { return unit(id).command_queue(); }

    /// From the interface of this machine.
    void order(std::vector<osc::u32> ids, UnitCommand c, bool clear = true) {
        sim.send_input({.unit_ids = std::move(ids), .what = SimInput::Order{std::move(c), clear}});
    }
    void pause(osc::u32 id) {
        sim.send_input({.unit_ids = {id}, .what = SimInput::ProcessInfo{"SetPaused", "true"}});
    }
    /// How many orders have had a number since this was asked for the last time.
    osc::u32 numbers() {
        const osc::u32 now = sim.next_command_id(), before = std::exchange(last_number, now);
        return now - before - 1;
    }
    osc::u32 last_number = sim.next_command_id();
};

UnitCommand move_to(osc::f32 x, osc::f32 z) {
    UnitCommand c{};
    c.type = CommandType::Move;
    c.target_pos = {x, 0.0f, z};
    return c;
}

UnitCommand of_type(CommandType type) {
    UnitCommand c{};
    c.type = type;
    return c;
}

/// What goes to the others.
struct Sent {
    std::vector<SimInput> all;
    explicit Sent(SimState& sim) {
        sim.set_network_sink([this](const SimInput& input) { all.push_back(input); });
    }
    const SimInput::Order& order(size_t i) const { return std::get<SimInput::Order>(all.at(i).what); }
};

} // namespace

TEST_CASE("Without a network a player's order is there at once", "[routing]") {
    Match m;
    const auto id = m.spawn();
    REQUIRE_FALSE(m.sim.multiplayer());
    m.order({id}, move_to(100, 0));
    REQUIRE(m.queue(id).size() == 1);
    CHECK(m.queue(id).front().type == CommandType::Move);
    m.order({id}, of_type(CommandType::Stop));
    CHECK(m.queue(id).empty());
}

TEST_CASE("In a network match a player's order goes to the others, and waits", "[routing]") {
    Match m;
    const auto id = m.spawn();
    m.order({id}, move_to(100, 0));
    Sent sent(m.sim);
    REQUIRE(m.sim.multiplayer());

    m.order({id}, move_to(250, 0));
    m.order({id}, of_type(CommandType::Stop), false);
    REQUIRE(sent.all.size() == 2);
    CHECK(sent.all[0].unit_ids == std::vector<osc::u32>{id});
    CHECK(sent.all[0].source == 0);
    CHECK(sent.order(0).command.type == CommandType::Move);
    CHECK(sent.order(0).clear_existing);
    CHECK(sent.order(1).command.type == CommandType::Stop);
    CHECK_FALSE(sent.order(1).clear_existing);
    REQUIRE(m.queue(id).size() == 1);
    CHECK(m.queue(id).front().target_pos.x == 100);

    m.sim.clear_network_sink();
    CHECK_FALSE(m.sim.multiplayer());
    m.order({id}, move_to(400, 0));
    CHECK(m.queue(id).front().target_pos.x == 400);
}

TEST_CASE("The simulation's own order goes to the unit, whoever has it", "[routing]") {
    // Every machine works it out by itself, so it is not sent.
    Match m;
    Sent sent(m.sim);
    const auto own = m.spawn(0), other = m.spawn(1);
    m.sim.route_command({own, other}, move_to(300, 0), true);
    CHECK(sent.all.empty());
    CHECK(m.queue(own).size() == 1);
    CHECK(m.queue(other).size() == 1);
}

// -- Whose it is --

TEST_CASE("An order is carried out by the sender's units only", "[routing]") {
    Match m;
    const auto own = m.spawn(0), enemy = m.spawn(1);
    m.order({enemy}, move_to(100, 0));
    CHECK(m.queue(enemy).empty());
    m.order({own, enemy}, move_to(100, 0));
    CHECK(m.queue(own).size() == 1);
    CHECK(m.queue(enemy).empty());

    // Nor is the enemy's sent.
    Sent sent(m.sim);
    m.order({enemy}, move_to(200, 0));
    m.order({own, enemy}, move_to(200, 0));
    REQUIRE(sent.all.size() == 1);
    CHECK(sent.all[0].unit_ids == std::vector<osc::u32>{own});
}

TEST_CASE("Whose input it is does not go by the army on the screen", "[routing]") {
    Match m;
    const auto own = m.spawn(0), other = m.spawn(1);
    for (const osc::i32 watched : {1, -1}) {
        m.sim.set_focus_army(watched);
        const auto x = static_cast<osc::f32>(200 + watched);
        m.order({own, other}, move_to(x, 0));
        REQUIRE(m.queue(own).size() == 1);
        CHECK(m.queue(own).front().target_pos.x == x);
        CHECK(m.queue(other).empty());
    }
    m.pause(own);
    m.pause(other);
    CHECK(m.unit(own).is_paused());
    CHECK_FALSE(m.unit(other).is_paused());
}

TEST_CASE("Who only watches changes nothing, whatever is on the screen", "[routing]") {
    Match m;
    m.sim.set_cheats_enabled(true); // not even then
    m.sim.set_local_source(osc::sim::kNoSource);
    const auto id = m.spawn(0);
    m.sim.set_focus_army(0);
    m.order({id}, move_to(100, 0));
    m.pause(id);
    CHECK(m.queue(id).empty());
    CHECK_FALSE(m.unit(id).is_paused());
    CHECK(m.numbers() == 0);
}

TEST_CASE("An order from another machine is for the units of its sender only", "[routing]") {
    Match m;
    const auto own = m.spawn(0), other = m.spawn(1);
    m.order({own}, move_to(100, 0));
    m.sim.schedule_command(1, {own, other}, move_to(300, 0), true);
    m.sim.tick();
    REQUIRE(m.queue(own).size() == 1);
    CHECK(m.queue(own).front().target_pos.x == 100);
    REQUIRE(m.queue(other).size() == 1);
    CHECK(m.queue(other).front().target_pos.x == 300);
}

TEST_CASE("Nobody commands an army that is out of the game", "[routing]") {
    Match m;
    const auto id = m.spawn(0);
    m.sim.army_at(0)->set_out_of_game();
    m.order({id}, move_to(100, 0));
    CHECK(m.queue(id).empty());
}

TEST_CASE("Nobody changes the order of another army", "[routing]") {
    Match m;
    const auto own = m.spawn(0), enemy = m.spawn(1);
    m.sim.route_command({enemy}, move_to(100, 0), true);
    const auto number = static_cast<osc::u32>(m.queue(enemy).front().made);
    CHECK(m.sim.find_order(number, 1).units == std::vector<osc::u32>{enemy});
    CHECK(m.sim.find_order(number, 0).order == nullptr);

    for (auto type : {CommandType::SetTarget, CommandType::Withdraw})
        for (const auto& ids : {std::vector<osc::u32>{enemy}, std::vector<osc::u32>{own}}) {
            auto change = move_to(300, 0);
            change.type = type;
            change.command_id = number;
            m.order(ids, change, false);
            REQUIRE(m.queue(enemy).size() == 1);
            CHECK(m.queue(enemy).front().target_pos.x == 100);
        }
}

// -- Its number --

TEST_CASE("The gate gives an order its number, and a refused one takes none", "[routing]") {
    Match m;
    const auto own = m.spawn(0), enemy = m.spawn(1);
    m.numbers();
    m.order({enemy}, move_to(100, 0));
    CHECK(m.numbers() == 0);
    m.order({own}, move_to(100, 0));
    const auto first = m.queue(own).back().command_id;
    CHECK(m.numbers() == 1);
    m.order({own}, move_to(200, 0), false);
    CHECK(m.queue(own).back().command_id > first);
    CHECK(m.numbers() == 1);

    // What is about an order that is there has none of its own.
    auto change = of_type(CommandType::Withdraw);
    change.command_id = static_cast<osc::u32>(m.queue(own).back().made);
    m.order({own}, change, false);
    CHECK(m.queue(own).size() == 1);
    CHECK(m.numbers() == 0);
}

TEST_CASE("Five of a kind at one click are one order", "[routing]") {
    Match m;
    const auto id = m.spawn(0);
    m.unit(id).add_category("FACTORY");
    m.order({id}, move_to(100, 0));
    m.numbers();
    auto build = of_type(CommandType::BuildFactory);
    build.blueprint_id = "uel0201";
    m.sim.send_input({.unit_ids = {id}, .what = SimInput::Order{build, true, 5}});
    REQUIRE(m.queue(id).size() == 5); // the first took the place of the move, the others did not
    for (const auto& order : m.queue(id)) CHECK(order.command_id == m.queue(id).front().command_id);
    CHECK(m.numbers() == 1);
}

// -- Who leaves --

TEST_CASE("An army is abandoned when the last who commands it has gone", "[routing]") {
    Match m;
    auto* L = m.g.L;
    lua_newtable(L);
    lua_pushstring(L, "AbandonedByPlayer");
    lua_pushcfunction(L, [](lua_State* l) -> int {
        lua_pushnumber(l, 1);
        lua_setglobal(l, "abandoned");
        return 0;
    });
    lua_rawset(L, -3);
    m.sim.army_at(1)->set_lua_table_ref(luaL_ref(L, LUA_REGISTRYINDEX));
    const auto abandoned = [&] {
        lua_getglobal(L, "abandoned");
        const bool is = lua_isnumber(L, -1);
        lua_pop(L, 1);
        return is;
    };
    m.sim.army_at(1)->set_obeys(0, true); // shared, as FAF can
    const auto id = m.spawn(1);
    m.sim.take_input({1, {}, SimInput::Departure{}});
    CHECK_FALSE(abandoned());
    m.sim.take_input({1, {id}, SimInput::Order{move_to(100, 0)}});
    CHECK(m.queue(id).empty());
    m.order({id}, move_to(100, 0));
    CHECK(m.queue(id).size() == 1);
    m.sim.take_input({0, {}, SimInput::Departure{}});
    CHECK(abandoned());
}
