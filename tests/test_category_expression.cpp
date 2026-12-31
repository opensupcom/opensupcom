// Categories written as a text. The game's own way has commas and blanks (exe 0x0055bdc0):
// 'STRUCTURE ECONOMIC, MOBILE' is both of the first or the last. Ours, which
// category_expression writes, has + - * and parentheses.

#include <catch2/catch_test_macros.hpp>

#include "core/category_index.hpp"
#include "lua/category_utils.hpp"
#include "lua/lua_state.hpp"
#include "lua/sim_bindings.hpp"
#include "sim/manipulator.hpp"
#include "sim/unit.hpp"

extern "C" {
#include <lua.h>
}

#include <random>
#include <string>
#include <unordered_set>
#include <vector>

using osc::lua::push_category_expression;
using osc::lua::push_parsed_category;
using osc::lua::categories_match;

namespace {

/// Does `expr` fit a unit with `cats`?
bool matches(lua_State* L, const char* expr,
             const std::unordered_set<std::string>& cats,
             void (*push)(lua_State*, const char*) = push_parsed_category) {
    push(L, expr);
    const bool r = categories_match(L, lua_gettop(L), cats);
    // By number it has to be the same.
    const osc::CategorySet numbered(cats.begin(), cats.end());
    CHECK(categories_match(L, lua_gettop(L), numbered) == r);
    lua_pop(L, 1);
    return r;
}

} // namespace

TEST_CASE("category strings are read as retail reads them",
          "[category][ai]") {
    osc::lua::LuaState state;
    lua_State* L = state.raw();
    REQUIRE(L != nullptr);
    // With their table of methods, as in the program.

    const std::unordered_set<std::string> mex   = {"STRUCTURE", "ECONOMIC",
                                                   "MASSEXTRACTION", "TECH1"};
    const std::unordered_set<std::string> tank  = {"MOBILE", "LAND", "TECH1"};
    const std::unordered_set<std::string> engie = {"MOBILE", "LAND", "ENGINEER",
                                                   "TECH1"};
    const std::unordered_set<std::string> acu   = {"MOBILE", "LAND", "ENGINEER",
                                                   "COMMAND"};

    SECTION("single name") {
        CHECK(matches(L, "STRUCTURE", mex));
        CHECK_FALSE(matches(L, "STRUCTURE", tank));
    }

    SECTION("space is intersection") {
        CHECK(matches(L, "STRUCTURE ECONOMIC", mex));
        CHECK_FALSE(matches(L, "STRUCTURE MOBILE", mex));
    }

    SECTION("comma is union — the case that broke the AI") {
        // The shape that builders of the AI use: narrow groups, then the wide one.
        const char* e = "MOBILE NAVAL, ECONOMIC STRUCTURE, STRUCTURE";
        CHECK(matches(L, e, mex));      // via the second and the third
        CHECK_FALSE(matches(L, e, tank)); // a tank is no kind of structure
    }

    SECTION("comma unions independent intersections") {
        const char* e = "EXPERIMENTAL MOBILE LAND, EXPERIMENTAL MOBILE AIR";
        CHECK(matches(L, e, {"EXPERIMENTAL", "MOBILE", "LAND"}));
        CHECK(matches(L, e, {"EXPERIMENTAL", "MOBILE", "AIR"}));
        CHECK_FALSE(matches(L, e, {"MOBILE", "LAND"})); // not experimental
    }

    SECTION("intersection binds tighter than union") {
        // STRUCTURE (ECONOMIC) , MOBILE  ->  (STRUCTURE ECONOMIC) OR MOBILE
        const char* e = "STRUCTURE ECONOMIC, MOBILE";
        CHECK(matches(L, e, mex));
        CHECK(matches(L, e, tank));
        CHECK_FALSE(matches(L, e, {"STRUCTURE", "DEFENSE"}));
    }

    SECTION("ALLUNITS matches anything") {
        CHECK(matches(L, "ALLUNITS", tank));
        CHECK(matches(L, "ALLUNITS", mex));
    }

    SECTION("degenerate input does not match everything") {
        // One that makes no sense fits nothing.
        CHECK_FALSE(matches(L, "", tank));
        CHECK_FALSE(matches(L, ",", tank));
        CHECK_FALSE(matches(L, "NOSUCHCATEGORY", tank));
    }
}

TEST_CASE("our own category expressions read back", "[category]") {
    osc::lua::LuaState state;
    lua_State* L = state.raw();
    const std::unordered_set<std::string> tank  = {"MOBILE", "LAND", "TECH1"};
    const std::unordered_set<std::string> engie = {"MOBILE", "LAND", "ENGINEER",
                                                   "TECH1"};
    const std::unordered_set<std::string> acu   = {"MOBILE", "LAND", "ENGINEER",
                                                   "COMMAND"};

    SECTION("minus is difference") {
        CHECK(matches(L, "ENGINEER - COMMAND", engie, push_category_expression));
        CHECK_FALSE(matches(L, "ENGINEER - COMMAND", acu, push_category_expression));
    }

    SECTION("plus is union") {
        CHECK(matches(L, "COMMAND + UPGRADE", acu, push_category_expression));
        CHECK_FALSE(matches(L, "COMMAND + UPGRADE", tank, push_category_expression));
    }

    SECTION("parentheses group") {
        CHECK(matches(L, "(ENGINEER - COMMAND)", engie, push_category_expression));
        CHECK_FALSE(matches(L, "(ENGINEER - COMMAND)", acu, push_category_expression));
    }

    SECTION("plus and minus associate left, as in Lua") {
        // (COMMAND + UPGRADE) - CIVILIAN
        const char* e = "COMMAND + UPGRADE - CIVILIAN";
        CHECK(matches(L, e, acu, push_category_expression));
        CHECK_FALSE(matches(L, e, {"COMMAND", "CIVILIAN"}, push_category_expression));
    }

    SECTION("a unit's id keeps its small letters") {
        osc::lua::push_category_name(L, "uel0201");
        const std::string text = osc::lua::category_expression(L, -1);
        lua_pop(L, 1);
        CHECK(matches(L, text.c_str(), {"uel0201", "LAND"},
                      push_category_expression));
    }
}

TEST_CASE("names no blueprint carries are passed over", "[category]") {
    osc::lua::LuaState state;
    lua_State* L = state.raw();
    REQUIRE(state.do_string(
        "__blueprints = {uaa0304 = {Categories = {'AIR', 'MOBILE', 'BOMBER'}},\n"
        "  uea0101 = {Categories = {'AIR', 'MOBILE', 'INTELLIGENCE'}}}").ok());
    const auto of = [&](const char* id) {
        return osc::lua::blueprint_categories(L, id);
    };
    const auto bomber = of("uaa0304"), scout = of("UEA0101");
    // FAF's carriers; no unit has ANTIGROUND.
    CHECK(matches(L, "MOBILE AIR ANTIGROUND", bomber));
    // Vanilla's interceptors: there is no minus.
    CHECK(matches(L, "AIR MOBILE -INTELLIGENCE", scout));
    CHECK(matches(L, "AIR + MOBILE", scout));
    CHECK_FALSE(matches(L, "BOMBER + INTELLIGENCE", scout));
    // Nothing but such names is nothing, and so is a part of one.
    CHECK_FALSE(matches(L, "ANTIGROUND", bomber));
    CHECK(matches(L, "ANTIGROUND, BOMBER", bomber));
    CHECK_FALSE(matches(L, "ANTIGROUND, BOMBER", scout));
    // A blueprint's id is a name, in its own letters.
    CHECK(matches(L, "uea0101", scout));
    CHECK_FALSE(matches(L, "uea0101", bomber));
    CHECK_FALSE(matches(L, "UEA0101", scout));
    CHECK_FALSE(matches(L, "air", bomber));
}

TEST_CASE("a category that is looked up says what working it out says", "[category]") {
    osc::lua::LuaState state;
    lua_State* L = state.raw();
    std::mt19937 random(812);
    const std::vector<std::string> names = {"LAND", "AIR",  "MOBILE",  "STRUCTURE", "TECH1",
                                            "TECH2", "NAVAL", "ALLUNITS", "", "uel0001"};
    const auto any = [&](size_t n) { return static_cast<size_t>(random() % n); };
    // Expressions as scripts make them: from names, from strings, from each other.
    std::vector<int> made;
    for (int i = 0; i < 60; ++i) {
        REQUIRE(lua_checkstack(L, 8));
        if (made.size() < 6 || any(4) == 0) {
            osc::lua::push_category_name(L, names[any(names.size())].c_str());
        } else {
            const char* const ops[] = {"union", "intersection", "difference"};
            int left = made[any(made.size())], right = made[any(made.size())];
            const bool text = any(5) == 0;
            if (text) {
                lua_pushstring(L, names[any(names.size())].c_str());
                right = lua_gettop(L);
            }
            osc::lua::push_category_op(L, ops[any(3)], left, right);
            if (text) lua_remove(L, right);
        }
        made.push_back(lua_gettop(L));
    }
    int yes = 0;
    for (int round = 0; round < 40; ++round) {
        std::unordered_set<std::string> cats;
        for (const auto& name : names)
            if (name != "ALLUNITS" && any(2) == 0) cats.insert(name);
        osc::CategorySet numbered(cats.begin(), cats.end());
        for (const int at : made) {
            const bool worked_out = osc::lua::unit_matches_category(L, at, cats);
            INFO(osc::lua::category_expression(L, at));
            CHECK(osc::lua::unit_matches_category(L, at, numbered) == worked_out);
            yes += worked_out;
        }
        // One more name is another set.
        numbered.insert("AEON");
        osc::lua::push_category_name(L, "AEON");
        CHECK(osc::lua::unit_matches_category(L, -1, numbered));
        CHECK_FALSE(osc::lua::unit_matches_category(L, -1, cats));
        lua_pop(L, 1);
    }
    CHECK((yes > 200 && yes < 2200));
}

TEST_CASE("a constant asks what the name asks, also after a category came", "[category]") {
    osc::sim::Unit unit;
    const osc::CategoryName naval{"NAVAL"}, air{"AIR"};
    CHECK_FALSE(unit.has_category(naval));
    unit.add_category("AIR");
    CHECK(unit.has_category(air));
    CHECK_FALSE(unit.has_category(naval));
    unit.add_category("NAVAL");
    CHECK(unit.has_category(naval));
}

TEST_CASE("what the interface asks about categories leaves the match's numbers alone", "[category]") {
    osc::lua::LuaState match, interface;
    osc::lua::set_category_side(interface.raw(), osc::Side::Watcher);
    // Names that no other test has, or the numbers would be there already.
    const auto category = [](lua_State* L) {
        osc::lua::push_category_name(L, "SIDES A");
        osc::lua::push_category_name(L, "SIDES B");
        osc::lua::push_category_op(L, "difference", -2, -1);
    };
    const auto next_number = [](osc::Side side) {
        static int made = 0;
        return osc::CategoryIndex::of(side).name("SIDES " + std::to_string(++made));
    };
    const osc::CategorySet unit{"SIDES A", "SIDES C"}, other{"SIDES A", "SIDES B"};

    const osc::u32 before = next_number(osc::Side::Match);
    category(interface.raw());
    CHECK(categories_match(interface.raw(), -1, unit));
    CHECK_FALSE(categories_match(interface.raw(), -1, other));
    CHECK(next_number(osc::Side::Match) == before + 1);

    const osc::u32 watched = next_number(osc::Side::Watcher);
    category(match.raw());
    CHECK(categories_match(match.raw(), -1, unit));
    CHECK_FALSE(categories_match(match.raw(), -1, other));
    CHECK(next_number(osc::Side::Watcher) == watched + 1);

    // Two sets that are equal have one number on a side, whoever asked first.
    auto& index = osc::CategoryIndex::of(osc::Side::Watcher);
    CHECK(osc::CategorySet{"SIDES C", "SIDES A"}.number_in(index) == unit.number_in(index));
}

TEST_CASE("a category string is read once for each set of blueprints", "[category]") {
    osc::lua::LuaState state;
    lua_State* L = state.raw();
    const int top = lua_gettop(L);
    REQUIRE(state.do_string("__blueprints = {a = {Categories = {'AIR', 'BOMBER'}}}").ok());
    const std::unordered_set<std::string> plane = {"AIR"};
    push_parsed_category(L, "AIR BOMBER");
    push_parsed_category(L, "AIR BOMBER");
    CHECK(lua_rawequal(L, -1, -2));
    CHECK_FALSE(categories_match(L, -1, plane));
    push_parsed_category(L, "BOMBER");
    CHECK_FALSE(lua_rawequal(L, -1, -2));
    // Among other blueprints BOMBER is no name any more and is passed over.
    REQUIRE(state.do_string("__blueprints = {a = {Categories = {'AIR'}}}").ok());
    push_parsed_category(L, "AIR BOMBER");
    CHECK(categories_match(L, -1, plane));
    CHECK(lua_gettop(L) == top + 4);
}
