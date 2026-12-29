// EntityCategoryContains takes the name of a blueprint as well (exe 0x00760fa0), as in
// EntityCategoryContains(categories.TECH1, bp.BlueprintId). In any case, and an unknown name is
// no error.

#include <catch2/catch_test_macros.hpp>

#include "lua/lua_state.hpp"
#include "lua/engine_bindings.hpp"
#include "lua/blueprint_bindings.hpp"
#include "lua/moho_bindings.hpp"
#include "lua/sim_bindings.hpp"
#include "lua/category_utils.hpp"

extern "C" {
#include <lua.h>
}

#include "sim/sim_state.hpp"

namespace {

/// The simulation's state.
struct IntelCategoryFixture {
    osc::lua::LuaState lua;
    osc::sim::SimState sim{lua.raw(), nullptr};

    IntelCategoryFixture() {
        osc::lua::register_init_bindings(lua);
        osc::lua::register_blueprint_bindings(lua);
        osc::lua::register_blueprint_store_bindings(lua);
        osc::lua::register_moho_bindings(lua, sim);
        osc::lua::register_sim_bindings(lua, sim);        // Two blueprints: one carries CategoriesHash, one only the legacy
        // One blueprint with a list of categories and one with a table. Names of blueprints are
        // the same in any case.
        auto r = lua.do_string(
            "__blueprints = {\n"
            "  ueb0101 = { CategoriesHash = { LAND = true, STRUCTURE = true,\n"
            "                                 MASSEXTRACTION = true } },\n"
            "  ual0101 = { Categories = { 'LAND', 'MOBILE', 'TECH1' } },\n"
            "}\n");
        REQUIRE(r.ok());
    }

    bool contains(const char* code) {
        auto r = lua.do_string(code);
        if (!r.ok()) return false;
        lua_State* L = lua.raw();
        lua_getglobal(L, "__probe");
        const bool v = lua_toboolean(L, -1) != 0;
        lua_pop(L, 1);
        return v;
    }
};

} // namespace

TEST_CASE("EntityCategoryContains accepts a BlueprintId string",
          "[intel][category]") {
    IntelCategoryFixture f;

    // As the scripts write it. First one that is true.
    CHECK(f.contains(
        "__probe = EntityCategoryContains(categories.MASSEXTRACTION, "
        "'UEB0101')"));

    // A category that it does not have.
    CHECK_FALSE(f.contains(
        "__probe = EntityCategoryContains(categories.NAVAL, 'UEB0101')"));

    // With a list only.
    CHECK(f.contains(
        "__probe = EntityCategoryContains(categories.TECH1, 'ual0101')"));
    CHECK(f.contains(
        "__probe = EntityCategoryContains(categories.MOBILE, 'UAL0101')"));

    // One that is unknown.
    CHECK_FALSE(f.contains(
        "__probe = EntityCategoryContains(categories.LAND, 'uxx9999')"));

    // And nil.
    CHECK_FALSE(f.contains(
        "__probe = EntityCategoryContains(categories.LAND, nil)"));
}

TEST_CASE("blueprint_categories resolver contract", "[intel][category]") {
    IntelCategoryFixture f;
    lua_State* L = f.lua.raw();

    SECTION("CategoriesHash wins when present") {
        auto cats = osc::lua::blueprint_categories(L, "ueb0101");
        REQUIRE(cats.size() == 4); // and its id
        CHECK(cats.count("ueb0101") == 1);
        CHECK(cats.count("LAND") == 1);
        CHECK(cats.count("STRUCTURE") == 1);
        CHECK(cats.count("MASSEXTRACTION") == 1);
    }
    SECTION("unknown id is an empty set, not an error") {
        auto cats = osc::lua::blueprint_categories(L, "nope0001");
        CHECK(cats.empty());
    }
    SECTION("stack stays balanced across calls") {
        int top = lua_gettop(L);
        (void)osc::lua::blueprint_categories(L, "ueb0101");
        (void)osc::lua::blueprint_categories(L, "missing0001");
        CHECK(lua_gettop(L) == top);
    }
}
