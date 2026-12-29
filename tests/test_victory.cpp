// Who has won is for the game's scripts to say. What is left to the engine is to say nothing
// itself, to take note of what they announce, and to tell a brain that its player has gone.

#include <catch2/catch_test_macros.hpp>

#include "lua/lua_state.hpp"
#include "sim/army_brain.hpp"
#include "sim/manipulator.hpp"
#include "sim/shield.hpp"
#include "sim/sim_state.hpp"
#include "sim/unit.hpp"

#include <memory>

extern "C" {
#include <lauxlib.h>
#include <lua.h>
}

using osc::sim::BrainState;
using osc::sim::SimState;

namespace {
struct Match {
    osc::lua::LuaState lua;
    SimState sim{lua.raw(), nullptr};
    Match() {
        sim.add_army("ARMY_1", "ARMY_1");
        sim.add_army("ARMY_2", "ARMY_2");
    }
    void announce(const char* results) {
        REQUIRE(lua.do_string(std::string("Sync = { GameResult = { ") + results + " } }").ok());
        sim.tick();
    }
};
} // namespace

TEST_CASE("The engine takes no army out of the game by itself", "[victory]") {
    Match m;
    auto unit = std::make_unique<osc::sim::Unit>();
    unit->set_army(1);
    unit->add_category("COMMAND");
    const auto commander = m.sim.entity_registry().register_entity(std::move(unit));
    for (int i = 0; i < 60; ++i) m.sim.tick();
    m.sim.entity_registry().find(commander)->mark_destroyed();
    for (int i = 0; i < 60; ++i) m.sim.tick();
    for (int army : {0, 1}) {
        CHECK(m.sim.get_army(army)->state() == BrainState::InProgress);
        CHECK_FALSE(m.sim.get_army(army)->is_out_of_game());
    }
    CHECK_FALSE(m.sim.game_ended());
    CHECK(m.sim.result_of(0) == 0);
}

TEST_CASE("The result is what the scripts announced, once they end the game", "[victory]") {
    Match m;
    SECTION("the first army wins, in FAF's words") {
        m.announce("{ 2, 'defeat -10' }, { 1, 'victory 10' }");
        CHECK(m.sim.get_army(0)->state() == BrainState::Victory);
        CHECK(m.sim.get_army(1)->state() == BrainState::Defeat);
        CHECK(m.sim.result_of(0) == 0);
        m.sim.set_game_ended(true);
        CHECK(m.sim.result_of(0) == 1);
        CHECK(m.sim.result_of(1) == 2);
        CHECK(m.sim.winners() == "ARMY_1 WINS");
    }
    SECTION("another wins, in vanilla's") {
        m.announce("{ 1, 'defeat' }");
        m.announce("{ 2, 'victory' }");
        m.sim.set_game_ended(true);
        CHECK(m.sim.get_army(0)->state() == BrainState::Defeat);
        // Who plays the second army has won.
        CHECK(m.sim.result_of(0) == 2);
        CHECK(m.sim.result_of(1) == 1);
        CHECK(m.sim.result_of(-1) == 2); // who only looks on, has not
        CHECK(m.sim.winners() == "ARMY_2 WINS");
    }
    SECTION("nobody wins") {
        m.announce("{ 1, 'defeat' }, { 2, 'defeat' }");
        m.sim.set_game_ended(true);
        CHECK(m.sim.result_of(1) == 3);
        CHECK(m.sim.winners() == "DRAW");
    }
    SECTION("rows that name no army are passed over") {
        m.announce("{ 7, 'victory' }, { 'x' }, { 1, 'draw 0' }");
        CHECK(m.sim.get_army(0)->state() == BrainState::Draw);
    }
}

TEST_CASE("A brain is told that its player has gone", "[victory]") {
    Match m;
    REQUIRE(m.lua.do_string("brain = { AbandonedByPlayer = function(self) self.told = (self.told or 0) + 1 end }").ok());
    lua_getglobal(m.lua.raw(), "brain");
    m.sim.get_army(1)->set_lua_table_ref(luaL_ref(m.lua.raw(), LUA_REGISTRYINDEX));
    m.sim.abandon_army(1);
    m.sim.abandon_army(0); // no script
    m.sim.abandon_army(9);
    CHECK(m.lua.do_string("assert(brain.told == 1)").ok());
}
