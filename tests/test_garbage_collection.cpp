// The scripts of a match see their garbage go at fixed ticks and at no other moment: FAF counts
// what lies dead in its weak tables.
#include <catch2/catch_test_macros.hpp>

#include "lua/lua_state.hpp"
#include "sim/sim_state.hpp"

using osc::lua::LuaState;
using osc::sim::SimState;

namespace {

constexpr osc::u32 kEvery = SimState::TICKS_BETWEEN_COLLECTIONS;

/// A table that only a weak one holds stays there until the next collection.
void leave_something_dead(LuaState& lua) {
    REQUIRE(lua.do_string("dead = setmetatable({{}}, {__mode = 'v'})").ok());
}
bool still_there(LuaState& lua) { return lua.do_string("assert(dead[1])").ok(); }

/// Many times what the state holds.
void make_garbage(LuaState& lua) {
    REQUIRE(lua.do_string("for i = 1, 50000 do local t = {i, {}} end").ok());
}

} // namespace

TEST_CASE("the scripts' garbage goes at the end of every so many ticks", "[sim][lua]") {
    LuaState lua;
    SimState sim(lua.raw(), nullptr);
    for (int round = 1; round <= 2; ++round) {
        leave_something_dead(lua);
        while (sim.tick_count() < round * kEvery - 1) sim.tick();
        CHECK(still_there(lua));
        sim.tick();
        CHECK_FALSE(still_there(lua));
    }
}

TEST_CASE("no amount of garbage makes Lua collect by itself", "[sim][lua]") {
    LuaState lua;
    SimState sim(lua.raw(), nullptr);
    SECTION("before the first tick, while a match is loaded") {}
    SECTION("between two ticks") { sim.tick(); }
    SECTION("after a collection") {
        while (sim.tick_count() < kEvery) sim.tick();
    }
    SECTION("after a script has collected") {
        leave_something_dead(lua);
        REQUIRE(lua.do_string("collectgarbage()").ok());
        CHECK_FALSE(still_there(lua));
        sim.tick();
    }
    leave_something_dead(lua);
    make_garbage(lua);
    CHECK(still_there(lua));
}
