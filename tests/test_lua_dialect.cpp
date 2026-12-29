// The Lua of the games is 5.0.1 with changes of its own. Each test is something that their
// scripts use. Not in ours: debug.trackallocations, debug.allobjects, debug.profiledata (only a
// developers' profiler asks for it), and what writes a whole Lua state into a saved game.

#include <catch2/catch_test_macros.hpp>

#include "lua/lua_state.hpp"

#include <limits>

extern "C" {
#include <lua.h>
}

using osc::lua::LuaState;

namespace {

/// It has to run without an error.
void accepts(const char* code) {
    LuaState s;
    auto r = s.do_string(code);
    if (!r.ok()) UNSCOPED_INFO(std::string("raised: ") + r.error().message);
    REQUIRE(r.ok());
}

} // namespace

TEST_CASE("retail Lua numeric contract is binary32", "[lua][dialect]") {
    STATIC_REQUIRE(sizeof(lua_Number) == 4);
    STATIC_REQUIRE(std::numeric_limits<lua_Number>::is_iec559);
    STATIC_REQUIRE(std::numeric_limits<lua_Number>::digits == 24);

    // Numbers are floats of 32 bits, and this is the first whole number that has no next one.
    accepts("assert(16777216 + 1 == 16777216)");
    accepts("assert(16777215 + 1 == 16777216)");
}

TEST_CASE("the GPG dialect the shipped Lua is written in", "[lua][dialect]") {
    SECTION("continue — 79 sites vanilla, 152 FAF") {
        accepts("n = 0 for i = 1, 4 do if i == 2 then continue end n = n + 1 end "
                "assert(n == 3)");
    }

    SECTION("!= as an alias for ~= — 479 sites vanilla, 217 FAF") {
        // != is ~=. SupComDataPath.lua uses it before anything else.
        accepts("assert((1 != 2) == true) assert((2 != 2) == false)");
    }

    SECTION("# line comments — 12375 sites in vanilla") {
        // # begins a comment, in vanilla's scripts.
        accepts("# a comment\nx = 1\nassert(x == 1)");
    }

    SECTION("bitwise operators — | alone is 670 sites in FAF") {
        accepts("assert((6 & 3) == 2)");
        accepts("assert((6 | 3) == 7)");
        accepts("assert((1 << 4) == 16)");
        accepts("assert((16 >> 4) == 1)");
    }

    SECTION("^ is XOR here, not exponentiation — 13 vanilla, 64 FAF") {
        // ^ is exclusive or, not a power.
        accepts("assert((6 ^ 3) == 5)");
    }

    SECTION("values of different types are ordered by their type") {
        // Types can be compared, in this order (exe 0x00994c9e): nil, boolean, number, string,
        // table, function.
        accepts("assert(3 > nil and nil < 0 and nil < -1 and 3 >= nil and nil <= 3)");
        accepts("assert(not (nil > 3) and not (3 < nil) and not (3 <= nil) and not (nil >= 3))");
        accepts("assert(nil < false and true < 0 and 99 < '1' and 'z' < {} and {} < print)");
        accepts("u = nil top = nil for _, v in {2, 5, 3} do if v > top then top = v end end assert(top == 5)");
    }

    SECTION("for-in over nil is an empty loop") {
        // A loop over nil does nothing. See test_lua_state.cpp.
        accepts("n = 0 for k, v in nil do n = n + 1 end assert(n == 0)");
    }

    SECTION("for-in over an EXPRESSION — 50 FAF sites, 0 vanilla") {
        // A loop over a table without pairs(), and over an expression, as in `for k, v in tbl
        // or {} do`, which FAF writes often.
        accepts("t = {'a', 'b', 'c'} n = 0 "
                "for k, v in t or {} do n = n + 1 end assert(n == 3)");
        // With nil that is an empty loop.
        accepts("u = nil n = 0 "
                "for k, v in u or {} do n = n + 1 end assert(n == 0)");
        // In parentheses,
        accepts("t2 = {'x'} n = 0 "
                "for k, v in (t2) do n = n + 1 end assert(n == 1)");
        // and the whole expression in them.
        accepts("t3 = {'p', 'q'} n = 0 "
                "for k, v in (t3 or {}) do n = n + 1 end assert(n == 2)");
    }
}

TEST_CASE("values without fields share those of their type", "[lua][dialect]") {
    // One table for each type (exe 0x0098fba0): read, written and forbidden through it.
    SECTION("what is written into one is read from all of the type, and of no other") {
        accepts("local a = false a.zz = 7 local b = true assert(b.zz == 7 and a == false)\n"
                "local n, m = 1, {} assert(n.zz == nil and m.zz == nil and (''):len() == 0)\n"
                "local f, g = function() end, function() return 1 end f.zz = {8}\n"
                "collectgarbage()\n"
                "assert(g.zz[1] == 8 and print.zz == nil, 'and a C function is a type of its own')\n"
                "tostring.zz = 9 assert(print.zz == 9 and g.zz[1] == 8)");
    }
    SECTION("getmetatable gives it, and its own metatable decides, as in config.lua") {
        accepts("for _, v in {{nil}, {0}, {''}, {false}} do\n"
                "  local name = type(v[1])\n"
                "  setmetatable(getmetatable(v[1]), {__newindex = function(t, key, value)\n"
                "    error(\"Attempt to set attribute '\" .. key .. \"' on \" .. name, 2) end})\n"
                "  local ok, why = pcall(function()\n"
                "    local a = v[1]\n"
                "    a.zz = 7 end)\n"
                "  assert(not ok and string.find(why, \":7: Attempt to set attribute 'zz' on \" .. name), why)\n"
                "  local b = v[1] assert(b.zz == nil)\n"
                "end\n"
                "assert(('x'):rep(3) == 'xxx' and getmetatable('') == string)");
    }
    SECTION("a thread takes its methods from there") {
        accepts("local mt = {Destroy = function(t) return type(t) end} mt.__index = mt\n"
                "setmetatable(getmetatable(coroutine.create(function() end)), mt)\n"
                "assert(coroutine.create(function() end):Destroy() == 'thread')");
    }
    SECTION("the key is looked at first") {
        accepts("setmetatable(getmetatable(nil), {__newindex = function() error('too late') end})\n"
                "local ok, why = pcall(function() local a a[nil] = 1 end)\n"
                "assert(not ok and string.find(why, 'index is nil'), why)\n"
                "ok, why = pcall(function() local a a[0/0] = 1 end)\n"
                "assert(not ok and string.find(why, 'index is NaN'), why)");
    }
}

TEST_CASE("dialect features that must NOT be over-tolerated", "[lua][dialect]") {
    // And what is wrong is refused, or we would not notice it.
    LuaState s;

    SECTION("a number is not iterable") {
        REQUIRE_FALSE(s.do_string("for k, v in 42 do end").ok());
    }

    SECTION("a string is not iterable") {
        REQUIRE_FALSE(s.do_string("for k, v in 'abc' do end").ok());
    }
}
