#include "scripts/embedded_script.hpp"

#include <catch2/catch_test_macros.hpp>

extern "C" {
#include <lauxlib.h>
#include <lualib.h>
}

using osc::scripts::EmbeddedScript;

namespace {

struct Vm {
    lua_State* L = lua_open();
    Vm() { luaopen_base(L); lua_settop(L, 0); }
    ~Vm() { lua_close(L); }
};

} // namespace

TEST_CASE("an embedded script gets its values as arguments", "[scripts]") {
    Vm vm;
    const EmbeddedScript script{"@a/b.lua", "return function(n, name, yes) return name .. n, yes end"};
    // What would end a string if it were pasted into the text.
    REQUIRE_FALSE(osc::scripts::call(vm.L, script, 2, 7, "it's", true));
    CHECK(std::string(lua_tostring(vm.L, -2)) == "it's7");
    CHECK(lua_toboolean(vm.L, -1));
}

TEST_CASE("an error in an embedded script names file and line, and leaves nothing behind", "[scripts]") {
    Vm vm;
    const auto error = osc::scripts::run(vm.L, {"@a/b.lua", "local x = 1\nerror('no')"});
    REQUIRE(error);
    CHECK(error->find("a/b.lua:2") != std::string::npos);
    CHECK(osc::scripts::run(vm.L, {"@a/c.lua", "local = 1"}));
    CHECK(osc::scripts::call(vm.L, {"@a/d.lua", "return 1"}, 0) == "a/d.lua does not return a function");
    CHECK(lua_gettop(vm.L) == 0);
}

TEST_CASE("an embedded script takes values that Lua has already", "[scripts]") {
    Vm vm;
    const EmbeddedScript script{"@a/b.lua", "return function(t, kept, f) return t.x + kept.x + f() end"};
    lua_newtable(vm.L);
    lua_pushstring(vm.L, "x");
    lua_pushnumber(vm.L, 5);
    lua_rawset(vm.L, 1);
    lua_pushvalue(vm.L, 1);
    const int ref = luaL_ref(vm.L, LUA_REGISTRYINDEX);
    const lua_CFunction two = [](lua_State* L) { lua_pushnumber(L, 2); return 1; };
    REQUIRE_FALSE(osc::scripts::call(vm.L, script, 1, osc::scripts::OnStack{1}, osc::scripts::InRegistry{ref}, two));
    CHECK(lua_tonumber(vm.L, -1) == 12);
}
