// How a unit dies: Kill() calls the script's OnKilled, which plays the death, and the script
// itself then calls Destroy(). All that the engine does is to call OnKilled.

#include <catch2/catch_test_macros.hpp>

#include "one_tick.hpp"

#include "lua/lua_state.hpp"
#include "lua/moho_bindings.hpp"
#include "lua/sim_bindings.hpp"
#include "map/heightmap.hpp"
#include "map/terrain.hpp"
#include "sim/sim_state.hpp"
#include "sim/unit.hpp"

extern "C" {
#include <lua.h>
}

using namespace osc;
using namespace osc::sim;

namespace {

struct DeathFixture {
    osc::lua::LuaState lua;
    SimState sim{lua.raw(), nullptr};

    DeathFixture() {
        osc::lua::register_moho_bindings(lua, sim);
        osc::lua::register_sim_bindings(lua, sim);
        // Kill() asks the script first, and there is none here.
        REQUIRE(lua.do_string(
            "moho.unit_methods.CheckCanBeKilled = function() return true end").ok());
        osc::map::Heightmap hm(256, 256, 0.0078125f,
                               std::vector<osc::u16>(257 * 257, 3200));
        sim.set_terrain(
            std::make_unique<osc::map::Terrain>(std::move(hm), 17.5f, true));
        sim.add_army("ARMY_1", "ARMY_1");
    }

    /// With an OnKilled that counts, on the unit's own table, because the game's scripts are
    /// not loaded.
    Unit* spawn(const char* global, bool with_on_killed = true) {
        std::string src = std::string(global) +
                          " = CreateUnit('uel0201', 1, 50.0, 25.0, 50.0, "
                          "0, 0, 0, 1)\n";
        // And with the engine's methods behind it, Unit's and below them Entity's, which the
        // game's classes would join.
        src += "setmetatable(moho.unit_methods, "
               "{__index = moho.entity_methods})\n";
        src += "setmetatable(" + std::string(global) +
               ", {__index = moho.unit_methods})\n";
        if (with_on_killed) {
            src += "killed = 0\n";
            src += std::string(global) +
                   ".OnKilled = function(self, inst, dtype, overkill)\n"
                   "  killed = killed + 1\n"
                   "  self.Dead = true\n"
                   "  lastType = dtype\n"
                   "end\n";
        }
        src += "return true";
        auto r = lua.do_string(src.c_str());
        if (!r) INFO(r.error().message);
        REQUIRE(r.ok());

        lua_State* L = lua.raw();
        lua_getglobal(L, global);
        lua_pushstring(L, "_entity_id");
        lua_gettable(L, -2);
        auto id = static_cast<osc::u32>(lua_tonumber(L, -1));
        lua_pop(L, 2);
        auto* e = sim.entity_registry().find(id);
        REQUIRE(e != nullptr);
        REQUIRE(e->is_unit());
        return static_cast<Unit*>(e);
    }

    int number(const char* global) {
        lua_State* L = lua.raw();
        lua_getglobal(L, global);
        int v = static_cast<int>(lua_tonumber(L, -1));
        lua_pop(L, 1);
        return v;
    }

    bool truthy(const char* expr) {
        auto r = lua.do_string((std::string("return ") + expr).c_str());
        REQUIRE(r.ok());
        lua_State* L = lua.raw();
        bool v = lua_toboolean(L, -1) != 0;
        lua_pop(L, 1);
        return v;
    }
};

} // namespace

TEST_CASE("Kill dispatches OnKilled and does NOT destroy",
          "[death][onkilled]") {
    DeathFixture fx;
    auto* u = fx.spawn("tank");

    CHECK_FALSE(u->is_killed());
    REQUIRE(osc::lua::kill_entity_through_lua(fx.lua.raw(), *u));

    CHECK(u->is_killed());
    CHECK(fx.number("killed") == 1);
    // The engine does not take it away; when it goes is up to the script.
    CHECK_FALSE(u->destroyed());
    // The script sets self.Dead in OnKilled, and the AI asks for that everywhere.
    CHECK(fx.truthy("tank.Dead"));
    // Nobody aims at it any more.
    CHECK(u->do_not_target());
}

TEST_CASE("OnKilled runs exactly once no matter how often Kill is called",
          "[death][onkilled]") {
    DeathFixture fx;
    auto* u = fx.spawn("tank");

    // Killed once more, as happens in a fight: OnKilled is called only once.
    REQUIRE(osc::lua::kill_entity_through_lua(fx.lua.raw(), *u));
    CHECK(fx.number("killed") == 1);

    CHECK_FALSE(osc::lua::kill_entity_through_lua(fx.lua.raw(), *u));
    CHECK_FALSE(osc::lua::kill_entity_through_lua(fx.lua.raw(), *u));
    CHECK(fx.number("killed") == 1);
}

TEST_CASE("a unit whose script says no is not killed", "[death][onkilled]") {
    DeathFixture fx;
    auto* u = fx.spawn("tank");
    REQUIRE(fx.lua.do_string("tank.CheckCanBeKilled = function() return false end\n"
                             "return true").ok());
    CHECK_FALSE(osc::lua::kill_entity_through_lua(fx.lua.raw(), *u));
    CHECK_FALSE(u->is_killed());
    CHECK(fx.number("killed") == 0);
    REQUIRE(fx.lua.do_string("tank.CheckCanBeKilled = nil return true").ok());
    CHECK(osc::lua::kill_entity_through_lua(fx.lua.raw(), *u));
    CHECK(fx.number("killed") == 1);
}

TEST_CASE("the damage type reaches OnKilled", "[death][onkilled]") {
    DeathFixture fx;
    auto* u = fx.spawn("tank");
    REQUIRE(osc::lua::kill_entity_through_lua(fx.lua.raw(), *u, nullptr,
                                              "Reclaimed"));
    CHECK(fx.truthy("lastType == 'Reclaimed'"));
}

TEST_CASE("a killed unit stops running its command queue",
          "[death][onkilled]") {
    DeathFixture fx;
    auto* u = fx.spawn("tank");
    UnitCommand cmd;
    cmd.type = CommandType::Move;
    cmd.target_pos = {80.0f, 25.0f, 80.0f};
    u->push_command(cmd, false);
    REQUIRE(u->command_queue().size() == 1);

    REQUIRE(osc::lua::kill_entity_through_lua(fx.lua.raw(), *u));

    lua_State* L = fx.lua.raw();
    SimContext ctx{fx.sim.entity_registry(), L, fx.sim.terrain(),
                   nullptr, nullptr, nullptr, &fx.sim};
    const auto before = u->position();
    for (int i = 0; i < 20; ++i) one_tick(*u, 0.1, ctx);

    // Its orders stay, for the script to read, but it does not carry them out.
    CHECK(u->position().x == before.x);
    CHECK(u->position().z == before.z);
}

TEST_CASE("an entity with no OnKilled is removed rather than left alive",
          "[death][onkilled]") {
    DeathFixture fx;
    auto* u = fx.spawn("rock", /*with_on_killed=*/false);

    // Something without an OnKilled, such as a prop, is simply destroyed.
    REQUIRE(osc::lua::kill_entity_through_lua(fx.lua.raw(), *u));
    CHECK(u->destroyed());
}
