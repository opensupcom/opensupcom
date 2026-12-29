// Rect(x0, y0, x1, y1) is a table with these names, and GetUnitsInRect and
// GetReclaimablesInRect read them. The rectangles here are made by Rect() itself.

#include <catch2/catch_test_macros.hpp>

#include "lua/engine_bindings.hpp"
#include "lua/lua_shape.hpp"
#include "lua/lua_state.hpp"
#include "lua/moho_bindings.hpp"
#include "lua/sim_bindings.hpp"
#include "sim/entity_registry.hpp"
#include "sim/manipulator.hpp"
#include "sim/shield.hpp"
#include "sim/sim_state.hpp"
#include "sim/unit.hpp"

extern "C" {
#include <lauxlib.h>
#include <lua.h>
}

#include <memory>
#include <string>

namespace {

/// With a table for the scripts, because others are passed over.
osc::u32 spawn_visible_unit(osc::lua::LuaState& lua, osc::sim::SimState& sim,
                            osc::f32 x, osc::f32 z) {
    auto u = std::make_unique<osc::sim::Unit>();
    u->set_army(0);
    u->set_position({x, 0.0f, z});
    const auto id = sim.entity_registry().register_entity(std::move(u));

    lua_State* L = lua.raw();
    lua_newtable(L);
    const int ref = luaL_ref(L, LUA_REGISTRYINDEX);
    sim.entity_registry().find(id)->set_lua_table_ref(ref);
    return id;
}

/// As a global, with the table that the engine makes.
void bind_unit_handle(osc::lua::LuaState& lua, osc::sim::SimState& sim,
                      osc::f32 x, osc::f32 z, const char* global) {
    auto u = std::make_unique<osc::sim::Unit>();
    u->set_army(0);
    u->set_position({x, 0.0f, z});
    const auto id = sim.entity_registry().register_entity(std::move(u));
    auto* e = sim.entity_registry().find(id);

    lua_State* L = lua.raw();
    lua_newtable(L);
    lua_pushstring(L, "_c_object"); lua_pushlightuserdata(L, e); lua_rawset(L, -3);
    lua_pushstring(L, "EntityId"); lua_pushnumber(L, id); lua_rawset(L, -3);
    lua_pushstring(L, "_c_sim_gen");
    lua_pushnumber(L, osc::sim::SimState::sim_generation());
    lua_rawset(L, -3);
    lua_pushvalue(L, -1);
    e->set_lua_table_ref(luaL_ref(L, LUA_REGISTRYINDEX));
    lua_setglobal(L, global);
}

double count_of(osc::lua::LuaState& lua, const std::string& expr) {
    auto r = lua.do_string("__n = table.getn(" + expr + " or {})");
    REQUIRE(r.ok());
    lua_State* L = lua.raw();
    lua_pushstring(L, "__n");
    lua_rawget(L, LUA_GLOBALSINDEX);
    REQUIRE(lua_isnumber(L, -1));
    const double n = lua_tonumber(L, -1);
    lua_pop(L, 1);
    return n;
}

} // namespace

TEST_CASE("rect queries accept the Rect the shipped Lua builds", "[sim][lua]") {
    osc::lua::LuaState lua;
    osc::sim::SimState sim(lua.raw(), nullptr);
    osc::lua::register_init_bindings(lua);
    // Rect() is registered here, as in the program.
    osc::lua::register_blueprint_bindings(lua);
    osc::lua::register_moho_bindings(lua, sim);
    osc::lua::register_sim_bindings(lua, sim);

    spawn_visible_unit(lua, sim, 100.0f, 100.0f);
    spawn_visible_unit(lua, sim, 400.0f, 400.0f);

    SECTION("Rect() really does use named fields") {
        // It has these names,
        REQUIRE(lua.do_string("r = Rect(1, 2, 3, 4)").ok());
        REQUIRE(count_of(lua, "{r.x0, r.y0, r.x1, r.y1}") == 4.0);
        // and no numbers.
        REQUIRE(count_of(lua, "{r[1], r[2], r[3], r[4]}") == 0.0);
    }

    SECTION("the table form finds what the four-number form finds") {
        // By a Rect and by four numbers it is the same.
        const double by_numbers = count_of(lua, "GetUnitsInRect(0, 0, 512, 512)");
        const double by_rect = count_of(lua, "GetUnitsInRect(Rect(0, 0, 512, 512))");
        REQUIRE(by_numbers == 2.0);
        REQUIRE(by_rect == by_numbers);
    }

    SECTION("the rectangle still bounds the answer") {
        // And only what is inside.
        REQUIRE(count_of(lua, "GetUnitsInRect(Rect(0, 0, 200, 200))") == 1.0);
        REQUIRE(count_of(lua, "GetUnitsInRect(Rect(600, 600, 900, 900))") == 0.0);
    }

    SECTION("an array-shaped table is still read") {
        // A list of four works, too.
        REQUIRE(count_of(lua, "GetUnitsInRect({0, 0, 512, 512})") == 2.0);
    }

    SECTION("GetReclaimablesInRect reads the same rectangle") {
        // No props here, and units do not count.
        REQUIRE(count_of(lua, "GetReclaimablesInRect(Rect(0, 0, 512, 512))") == 0.0);
    }
}

TEST_CASE("an unreadable rect shape is reported, once", "[sim][lua][shape]") {
    // A table of another shape gives nothing, and the log says so once.
    osc::lua::LuaState lua;
    osc::sim::SimState sim(lua.raw(), nullptr);
    osc::lua::register_init_bindings(lua);
    osc::lua::register_blueprint_bindings(lua);
    osc::lua::register_moho_bindings(lua, sim);
    osc::lua::register_sim_bindings(lua, sim);

    spawn_visible_unit(lua, sim, 100.0f, 100.0f);
    osc::lua::reset_shape_warnings();

    SECTION("a shape we cannot read warns") {
        // With other names.
        REQUIRE(lua.do_string(
            "GetUnitsInRect({left=0, top=0, right=512, bottom=512})").ok());
        REQUIRE(osc::lua::shape_warning_count() == 1);
    }

    SECTION("it warns ONCE, not once per call") {
        // Once, although the AI asks all the time.
        for (int i = 0; i < 5; ++i) {
            REQUIRE(lua.do_string("GetUnitsInRect({left=0, right=512})").ok());
        }
        REQUIRE(osc::lua::shape_warning_count() == 1);
    }

    SECTION("the shapes we DO read stay quiet") {
        REQUIRE(lua.do_string("GetUnitsInRect(Rect(0, 0, 512, 512))").ok());
        REQUIRE(lua.do_string("GetUnitsInRect({0, 0, 512, 512})").ok());
        REQUIRE(lua.do_string("GetUnitsInRect(0, 0, 512, 512)").ok());
        REQUIRE(osc::lua::shape_warning_count() == 0);
    }

    SECTION("an EMPTY table is not a shape mismatch") {
        // {} is no mistake.
        REQUIRE(lua.do_string("GetUnitsInRect({})").ok());
        REQUIRE(osc::lua::shape_warning_count() == 0);
    }

    SECTION("each binding reports separately") {
        REQUIRE(lua.do_string("GetUnitsInRect({left=1, right=2})").ok());
        REQUIRE(lua.do_string("GetReclaimablesInRect({left=1, right=2})").ok());
        REQUIRE(osc::lua::shape_warning_count() == 2);
    }
}

TEST_CASE("shape warnings cover positions, entities and categories",
          "[sim][lua][shape]") {
    // The same for three other kinds of tables.
    osc::lua::LuaState lua;
    osc::sim::SimState sim(lua.raw(), nullptr);
    osc::lua::register_init_bindings(lua);
    osc::lua::register_blueprint_bindings(lua);
    osc::lua::register_moho_bindings(lua, sim);
    osc::lua::register_sim_bindings(lua, sim);
    spawn_visible_unit(lua, sim, 10.0f, 10.0f);
    osc::lua::reset_shape_warnings();

    SECTION("a position that is not a position") {
        // {x=, y=, z=} works, so this is another one.
        REQUIRE(lua.do_string(
            "IssueMove({}, {east=10, north=20})").ok());
        REQUIRE(osc::lua::shape_warning_count() == 1);
    }

    SECTION("a real position stays quiet, in both spellings") {
        REQUIRE(lua.do_string("IssueMove({}, {10, 0, 20})").ok());
        REQUIRE(lua.do_string("IssueMove({}, Vector(10, 0, 20))").ok());
        REQUIRE(osc::lua::shape_warning_count() == 0);
    }

    // There is none about entities.

    SECTION("a table that is not a category") {
        bind_unit_handle(lua, sim, 30.0f, 30.0f, "real_unit");
        REQUIRE(lua.do_string(
            "EntityCategoryContains({kind='tank'}, real_unit)").ok());
        REQUIRE(osc::lua::shape_warning_count() == 1);
    }

    SECTION("real categories stay quiet") {
        bind_unit_handle(lua, sim, 40.0f, 40.0f, "real_unit");
        REQUIRE(lua.do_string(
            "EntityCategoryContains({__name='COMMAND'}, real_unit)").ok());
        REQUIRE(osc::lua::shape_warning_count() == 0);
    }
}
