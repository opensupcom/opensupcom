// In retail the functions for senses, and GetParent, GetHeading and Kill, belong to Entity, so
// that a bare Entity{} has them too, as a radar is one. They must not be on Unit alone, nor on
// both. tools/audit_binding_placement.py checks it for all.

#include <catch2/catch_test_macros.hpp>

#include "lua/lua_state.hpp"
#include "lua/moho_bindings.hpp"
#include "sim/sim_state.hpp"

extern "C" {
#include <lua.h>
}

using osc::lua::LuaState;

TEST_CASE("Entity-class binding family is registered on entity_methods",
          "[lua][bindings]") {
    LuaState state;
    osc::sim::SimState sim(state.raw(), nullptr);
    osc::lua::register_moho_bindings(state, sim);

    // The tables as they are before they are joined.
    auto result = state.do_string(R"LUA(
        local family = {
            'InitIntel', 'EnableIntel', 'DisableIntel', 'IsIntelEnabled',
            'GetIntelRadius', 'SetIntelRadius', 'GetParent', 'GetHeading', 'Kill',
        }
        local e = moho.entity_methods
        local u = moho.unit_methods
        local function isfn(tbl, k)
            return type(tbl) == 'table' and type(rawget(tbl, k)) == 'function'
        end
        local missing_on_entity = ''
        local pinned_on_unit = ''
        for _, m in ipairs(family) do
            if not isfn(e, m) then
                missing_on_entity = missing_on_entity .. m .. ' '
            end
            if isfn(u, m) then
                pinned_on_unit = pinned_on_unit .. m .. ' '
            end
        end
        entity_methods_ok = type(e) == 'table'
        unit_methods_ok = type(u) == 'table'
    )LUA");
    REQUIRE(result.ok());

    lua_State* L = state.raw();

    auto global_bool = [&](const char* name) {
        lua_getglobal(L, name);
        bool v = lua_toboolean(L, -1) != 0;
        lua_pop(L, 1);
        return v;
    };
    auto global_string = [&](const char* name) {
        lua_getglobal(L, name);
        std::string v = lua_type(L, -1) == LUA_TSTRING ? lua_tostring(L, -1) : "";
        lua_pop(L, 1);
        return v;
    };

    REQUIRE(global_bool("entity_methods_ok"));
    REQUIRE(global_bool("unit_methods_ok"));

    std::string missing = global_string("missing_on_entity");
    std::string pinned = global_string("pinned_on_unit");
    UNSCOPED_INFO("Entity family missing from entity_methods: " << missing);
    UNSCOPED_INFO("Entity family still pinned on unit_methods:  " << pinned);
    CHECK(missing.empty());
    CHECK(pinned.empty());
}
