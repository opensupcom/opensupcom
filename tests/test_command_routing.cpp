// SimState::route_command: by itself an order goes to the unit, and in a network match a
// player's goes to the others first.

#include <catch2/catch_test_macros.hpp>

#include "sim/manipulator.hpp"
#include "sim/shield.hpp"
#include "sim/sim_state.hpp"
#include "sim/unit.hpp"
#include "sim/unit_command.hpp"

extern "C" {
#include <lua.h>
}

#include <vector>

using osc::sim::CommandType;
using osc::sim::SimState;
using osc::sim::Unit;
using osc::sim::UnitCommand;

namespace {

struct LuaGuard {
    lua_State* L = lua_open();
    ~LuaGuard() { lua_close(L); }
};

osc::u32 spawn_unit(SimState& sim, osc::i32 army = 0) {
    auto u = std::make_unique<Unit>();
    u->set_army(army);
    u->set_motion_type("RULEUMT_Land");
    return sim.entity_registry().register_entity(std::move(u));
}

UnitCommand move_to(osc::f32 x, osc::f32 z) {
    UnitCommand c;
    c.type = CommandType::Move;
    c.target_pos = {x, 0.0f, z};
    return c;
}

Unit* unit_of(SimState& sim, osc::u32 id) {
    return static_cast<Unit*>(sim.entity_registry().find(id));
}

} // namespace

TEST_CASE("route_command applies directly in single-player", "[routing]") {
    LuaGuard g;
    SimState sim(g.L, nullptr);
    auto id = spawn_unit(sim);

    REQUIRE_FALSE(sim.multiplayer());
    sim.route_command({id}, move_to(100.0f, 0.0f), true);

    // Without a network it is there at once.
    CHECK(unit_of(sim, id)->command_queue().size() == 1);
    CHECK(unit_of(sim, id)->command_queue().front().type == CommandType::Move);
}

TEST_CASE("route_command sends local human orders to the sink in multiplayer",
          "[routing]") {
    LuaGuard g;
    SimState sim(g.L, nullptr);
    auto id = spawn_unit(sim);

    std::vector<osc::u32> captured_ids;
    UnitCommand captured_cmd;
    bool captured_clear = false;
    int sink_calls = 0;
    sim.set_local_command_sink(
        [&](const std::vector<osc::u32>& ids, const UnitCommand& cmd, bool clear) {
            captured_ids = ids;
            captured_cmd = cmd;
            captured_clear = clear;
            ++sink_calls;
        });

    REQUIRE(sim.multiplayer());

    // A player's is handed on, and comes back at its tick.
    sim.set_human_input_active(true);
    sim.route_command({id}, move_to(250.0f, 0.0f), true);

    CHECK(sink_calls == 1);
    CHECK(captured_ids == std::vector<osc::u32>{id});
    CHECK(captured_cmd.type == CommandType::Move);
    CHECK(captured_clear == true);
    CHECK(unit_of(sim, id)->command_queue().empty()); // not applied locally
}

TEST_CASE("route_command keeps AI/sim orders direct even in multiplayer",
          "[routing]") {
    LuaGuard g;
    SimState sim(g.L, nullptr);
    auto id = spawn_unit(sim);

    int sink_calls = 0;
    sim.set_local_command_sink(
        [&](const std::vector<osc::u32>&, const UnitCommand&, bool) {
            ++sink_calls;
        });
    REQUIRE(sim.multiplayer());

    // The AI's is not: every program works it out by itself.
    sim.set_human_input_active(false);
    sim.route_command({id}, move_to(300.0f, 0.0f), true);

    CHECK(sink_calls == 0);
    CHECK(unit_of(sim, id)->command_queue().size() == 1);
}

TEST_CASE("route_command Stop clears the queue directly in single-player",
          "[routing]") {
    LuaGuard g;
    SimState sim(g.L, nullptr);
    auto id = spawn_unit(sim);

    // Give the unit an order, then Stop it.
    sim.route_command({id}, move_to(100.0f, 0.0f), true);
    REQUIRE(unit_of(sim, id)->command_queue().size() == 1);

    UnitCommand stop;
    stop.type = CommandType::Stop;
    sim.route_command({id}, stop, true);

    // A stop clears the list.
    CHECK(unit_of(sim, id)->command_queue().empty());
}

TEST_CASE("route_command Stop goes to the sink for a networked human", "[routing]") {
    LuaGuard g;
    SimState sim(g.L, nullptr);
    auto id = spawn_unit(sim);
    sim.route_command({id}, move_to(100.0f, 0.0f), true);

    CommandType captured_type = CommandType::Move;
    int sink_calls = 0;
    sim.set_local_command_sink(
        [&](const std::vector<osc::u32>&, const UnitCommand& cmd, bool) {
            captured_type = cmd.type;
            ++sink_calls;
        });
    sim.set_human_input_active(true);

    UnitCommand stop;
    stop.type = CommandType::Stop;
    sim.route_command({id}, stop, true);

    // It is handed on as well.
    CHECK(sink_calls == 1);
    CHECK(captured_type == CommandType::Stop);
    CHECK(unit_of(sim, id)->command_queue().size() == 1);
}

TEST_CASE("clear_local_command_sink returns to single-player behavior",
          "[routing]") {
    LuaGuard g;
    SimState sim(g.L, nullptr);
    auto id = spawn_unit(sim);

    sim.set_local_command_sink(
        [&](const std::vector<osc::u32>&, const UnitCommand&, bool) {});
    sim.set_human_input_active(true);
    REQUIRE(sim.multiplayer());

    sim.clear_local_command_sink();
    CHECK_FALSE(sim.multiplayer());
    sim.route_command({id}, move_to(400.0f, 0.0f), true);
    CHECK(unit_of(sim, id)->command_queue().size() == 1); // direct again
}

// -- Units of others --
// They can be selected, so the order asks whose they are. Only a player's order does.

TEST_CASE("route_command refuses a human order to an enemy unit", "[routing]") {
    LuaGuard g;
    SimState sim(g.L, nullptr); // focus_army defaults to 0
    auto enemy = spawn_unit(sim, 1);

    sim.set_human_input_active(true);
    sim.route_command({enemy}, move_to(100.0f, 0.0f), true);
    sim.set_human_input_active(false);

    CHECK(unit_of(sim, enemy)->command_queue().empty());
}

TEST_CASE("route_command filters a mixed selection down to owned units",
          "[routing]") {
    LuaGuard g;
    SimState sim(g.L, nullptr);
    auto own = spawn_unit(sim, 0);
    auto enemy = spawn_unit(sim, 1);

    sim.set_human_input_active(true);
    sim.route_command({own, enemy}, move_to(100.0f, 0.0f), true);
    sim.set_human_input_active(false);

    CHECK(unit_of(sim, own)->command_queue().size() == 1);
    CHECK(unit_of(sim, enemy)->command_queue().empty());
}

TEST_CASE("route_command does not ownership-filter AI/sim orders", "[routing]") {
    LuaGuard g;
    SimState sim(g.L, nullptr);
    auto id = spawn_unit(sim, 1); // not the focus army

    // The AI commands its own units, whoever is watched.
    sim.route_command({id}, move_to(100.0f, 0.0f), true);

    CHECK(unit_of(sim, id)->command_queue().size() == 1);
}

TEST_CASE("route_command refuses ALL units for an observer's human input",
          "[routing]") {
    LuaGuard g;
    SimState sim(g.L, nullptr);
    sim.set_focus_army(-1); // observer: may select anyone, command nobody
    auto id = spawn_unit(sim, 0);

    sim.set_human_input_active(true);
    sim.route_command({id}, move_to(100.0f, 0.0f), true);
    sim.set_human_input_active(false);

    CHECK(unit_of(sim, id)->command_queue().empty());
}

TEST_CASE("route_command drops enemy ids before the multiplayer sink",
          "[routing]") {
    LuaGuard g;
    SimState sim(g.L, nullptr);
    auto own = spawn_unit(sim, 0);
    auto enemy = spawn_unit(sim, 1);

    std::vector<osc::u32> captured_ids;
    int sink_calls = 0;
    sim.set_local_command_sink(
        [&](const std::vector<osc::u32>& ids, const UnitCommand&, bool) {
            captured_ids = ids;
            ++sink_calls;
        });
    sim.set_human_input_active(true);
    sim.route_command({own, enemy}, move_to(100.0f, 0.0f), true);

    // The enemy's is not handed on.
    CHECK(sink_calls == 1);
    CHECK(captured_ids == std::vector<osc::u32>{own});
    CHECK(unit_of(sim, own)->command_queue().empty());  // MP: scheduled later
    CHECK(unit_of(sim, enemy)->command_queue().empty());
}

TEST_CASE("Nobody changes the order of another army", "[routing]") {
    LuaGuard g;
    SimState sim(g.L, nullptr);
    auto own = spawn_unit(sim, 0);
    auto enemy = spawn_unit(sim, 1);
    sim.route_command({enemy}, move_to(100.0f, 0.0f), true);
    const auto number = static_cast<osc::u32>(unit_of(sim, enemy)->command_queue().front().made);
    CHECK(sim.find_order(number, 1).units == std::vector<osc::u32>{enemy});
    CHECK(sim.find_order(number, 0).order == nullptr);

    for (auto type : {CommandType::SetTarget, CommandType::Withdraw})
        for (const auto& ids : {std::vector<osc::u32>{enemy}, std::vector<osc::u32>{own}}) {
            auto change = move_to(300.0f, 0.0f);
            change.type = type;
            change.command_id = number;
            sim.set_human_input_active(true);
            sim.route_command(ids, change, false);
            sim.set_human_input_active(false);
            const auto& q = unit_of(sim, enemy)->command_queue();
            REQUIRE(q.size() == 1);
            CHECK(q.front().target_pos.x == 100.0f);
        }
}
