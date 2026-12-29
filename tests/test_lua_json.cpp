#include <catch2/catch_test_macros.hpp>
#include "lua/lua_json.hpp"
#include "lua/lua_state.hpp"

#include <filesystem>

extern "C" {
#include <lua.h>
}

using osc::lua::LuaState;
using osc::lua::lua_value_to_json;
using osc::lua::push_json_value;

TEST_CASE("lua_value_to_json converts scalars", "[lua][json]") {
    LuaState state;
    lua_State* L = state.raw();

    lua_pushboolean(L, 1);
    REQUIRE(lua_value_to_json(L, -1) == true);
    lua_pop(L, 1);

    lua_pushnumber(L, 42);
    REQUIRE(lua_value_to_json(L, -1) == 42);
    REQUIRE(lua_value_to_json(L, -1).is_number_integer());
    lua_pop(L, 1);

    lua_pushnumber(L, 1.5);
    REQUIRE(lua_value_to_json(L, -1) == 1.5);
    lua_pop(L, 1);

    lua_pushstring(L, "hello");
    REQUIRE(lua_value_to_json(L, -1) == "hello");
    lua_pop(L, 1);

    lua_pushnil(L);
    REQUIRE(lua_value_to_json(L, -1).is_null());
    lua_pop(L, 1);
}

TEST_CASE("lua_value_to_json: dense arrays become JSON arrays", "[lua][json]") {
    LuaState state;
    REQUIRE(state.do_string("return {10, 20, 30}").ok());
    lua_State* L = state.raw();
    auto j = lua_value_to_json(L, -1);
    lua_pop(L, 1);

    REQUIRE(j.is_array());
    REQUIRE(j.size() == 3);
    REQUIRE(j[0] == 10);
    REQUIRE(j[2] == 30);
}

TEST_CASE("lua_value_to_json: string keys become objects", "[lua][json]") {
    LuaState state;
    REQUIRE(state.do_string(
        "return {foo = 1, nested = {a = {1, 2}}, flag = true}").ok());
    lua_State* L = state.raw();
    auto j = lua_value_to_json(L, -1);
    lua_pop(L, 1);

    REQUIRE(j.is_object());
    REQUIRE(j["foo"] == 1);
    REQUIRE(j["flag"] == true);
    REQUIRE(j["nested"]["a"].is_array());
    REQUIRE(j["nested"]["a"][1] == 2);
}

TEST_CASE("lua_value_to_json: non-dense numeric keys stringify", "[lua][json]") {
    LuaState state;
    // From 0 on it is no list, so it becomes an object.
    REQUIRE(state.do_string("return {[0] = 'zero', [1] = 'one'}").ok());
    lua_State* L = state.raw();
    auto j = lua_value_to_json(L, -1);
    lua_pop(L, 1);

    REQUIRE(j.is_object());
    REQUIRE(j["0"] == "zero");
    REQUIRE(j["1"] == "one");
}

TEST_CASE("lua_value_to_json: cycles terminate instead of recursing",
          "[lua][json]") {
    LuaState state;
    REQUIRE(state.do_string(
        "local t = {name = 'x'}\n"
        "t.self = t\n"
        "return t").ok());
    lua_State* L = state.raw();
    auto j = lua_value_to_json(L, -1);
    lua_pop(L, 1);

    REQUIRE(j.is_object());
    REQUIRE(j["name"] == "x");
    // A table in itself ends as null at some depth.
    REQUIRE(j["self"].is_null());
}

TEST_CASE("lua JSON round-trip preserves profile-shaped data", "[lua][json]") {
    LuaState state;
    REQUIRE(state.do_string(R"(
        return {
            current = 1,
            profiles = {
                { Name = 'Player', options = { foo = 1, nested = { a = {1, 2} } } },
                { Name = 'AI', MenuTutorialPrompt = true },
            },
        }
    )").ok());
    lua_State* L = state.raw();
    auto j = lua_value_to_json(L, -1);
    lua_pop(L, 1);

    REQUIRE(j["current"] == 1);
    REQUIRE(j["profiles"].is_array());
    REQUIRE(j["profiles"].size() == 2);
    REQUIRE(j["profiles"][0]["Name"] == "Player");
    REQUIRE(j["profiles"][0]["options"]["nested"]["a"][1] == 2);

    // And back again.
    push_json_value(L, j);
    lua_setglobal(L, "__rt");
    REQUIRE(state.do_string(R"(
        local t = rawget(_G, '__rt')
        assert(t.current == 1)
        assert(table.getn(t.profiles) == 2)
        assert(t.profiles[1].Name == 'Player')
        assert(t.profiles[1].options.foo == 1)
        assert(t.profiles[1].options.nested.a[2] == 2)
        assert(t.profiles[2].MenuTutorialPrompt == true)
    )").ok());
}

TEST_CASE("lua JSON round-trip: 0-based table keeps numeric keys", "[lua][json]") {
    LuaState state;
    REQUIRE(state.do_string("return {[0] = 'zero', [1] = 'one'}").ok());
    lua_State* L = state.raw();
    auto j = lua_value_to_json(L, -1);
    lua_pop(L, 1);

    push_json_value(L, j);
    lua_setglobal(L, "__rt0");
    REQUIRE(state.do_string(R"(
        local t = rawget(_G, '__rt0')
        assert(t[0] == 'zero')
        assert(t[1] == 'one')
    )").ok());
}
