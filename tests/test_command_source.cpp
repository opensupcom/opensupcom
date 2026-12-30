// Who gives an order: four functions answer that, and the scripts use one with the other, as in
// SessionGetCommandSourceNames()[SessionGetLocalCommandSource()]. So they have to agree,
// whatever the number is.

#include <catch2/catch_test_macros.hpp>

#include "lua/lua_state.hpp"
#include "lua/moho_bindings.hpp"
#include "lua/sim_bindings.hpp"
#include "sim/army_brain.hpp"
#include "sim/sim_state.hpp"
#include "ui/ui_control.hpp"

extern "C" {
#include <lua.h>
}

#include <string>

namespace {

/// Fails with an error of the script.
double eval_number(osc::lua::LuaState& lua, const std::string& expr) {
    auto r = lua.do_string("__t = " + expr);
    REQUIRE(r.ok());
    lua_State* L = lua.raw();
    lua_pushstring(L, "__t");
    lua_rawget(L, LUA_GLOBALSINDEX);
    REQUIRE(lua_isnumber(L, -1));
    const double v = lua_tonumber(L, -1);
    lua_pop(L, 1);
    return v;
}

std::string eval_string(osc::lua::LuaState& lua, const std::string& expr) {
    auto r = lua.do_string("__t = " + expr);
    REQUIRE(r.ok());
    lua_State* L = lua.raw();
    lua_pushstring(L, "__t");
    lua_rawget(L, LUA_GLOBALSINDEX);
    REQUIRE(lua_isstring(L, -1));
    std::string v = lua_tostring(L, -1);
    lua_pop(L, 1);
    return v;
}

bool eval_bool(osc::lua::LuaState& lua, const std::string& expr) {
    auto r = lua.do_string("__t = " + expr);
    REQUIRE(r.ok());
    lua_State* L = lua.raw();
    lua_pushstring(L, "__t");
    lua_rawget(L, LUA_GLOBALSINDEX);
    const bool v = lua_toboolean(L, -1) != 0;
    lua_pop(L, 1);
    return v;
}

} // namespace

TEST_CASE("the command-source bindings agree with each other", "[session][lua]") {
    osc::lua::LuaState lua;
    osc::sim::SimState sim(lua.raw(), nullptr);
    osc::ui::UIControlRegistry ui_registry;

    auto& human = sim.add_army("ARMY_1", "ARMY_1");
    human.set_human(true);
    human.set_nickname("Player");
    auto& ai = sim.add_army("ARMY_2", "ARMY_2");
    ai.set_human(false);
    ai.set_nickname("Yare (AI: Easy)");
    ai.set_command_sources(0); // as the session does for a computer

    osc::lua::register_moho_bindings(lua, sim);
    osc::lua::register_ui_bindings(lua, ui_registry);

    // The player's.
    lua_State* L = lua.raw();
    lua_pushstring(L, "__osc_focus_army");
    lua_pushnumber(L, 0);
    lua_rawset(L, LUA_REGISTRYINDEX);

    SECTION("the local source is a source a real session hands out") {
        // From 1 on; 0 is nobody.
        REQUIRE(eval_number(lua, "SessionGetLocalCommandSource()") >= 1.0);
    }

    SECTION("the names table answers for the local source") {
        // As tabs.lua asks for it when the game is paused.
        REQUIRE(eval_string(
            lua,
            "SessionGetCommandSourceNames()[SessionGetLocalCommandSource()]")
                == "Player");
    }

    SECTION("the client record carries the same source and the same name") {
        REQUIRE(eval_number(lua, "table.getn(GetSessionClients())") == 1.0);
        // chat.lua:546 calls table.getn on this field; nil would raise.
        REQUIRE(eval_number(
            lua, "table.getn(GetSessionClients()[1].authorizedCommandSources)")
                == 1.0);
        REQUIRE(eval_number(
            lua, "GetSessionClients()[1].authorizedCommandSources[1]")
                == eval_number(lua, "SessionGetLocalCommandSource()"));
        REQUIRE(eval_string(lua, "GetSessionClients()[1].name") == "Player");
        // connectivity.lua formats both with %d.
        REQUIRE(eval_number(lua, "GetSessionClients()[1].ping") == 0.0);
        REQUIRE(eval_number(lua, "GetSessionClients()[1].quiet") == 0.0);
        REQUIRE(eval_bool(lua, "GetSessionClients()[1].connected"));
        // `local` is a Lua keyword — the field is only reachable by index.
        REQUIRE(eval_bool(lua, "GetSessionClients()[1]['local']"));
        // Present and empty: disconnect.lua walks it.
        REQUIRE(eval_number(lua, "table.getn(GetSessionClients()[1].ejectedBy)")
                == 0.0);
    }

    SECTION("an army has the fields of the original, and only those") {
        // As in retail (exe 0x008496e4 to 0x008498df). FAF's window for making units and its
        // marks at the start positions ask for `name`.
        human.set_color({255, 128, 0});
        human.set_icon_color({1, 2, 0xab});
        REQUIRE(lua.do_string(R"(
            wrong = ''
            for i, army in GetArmiesTable().armiesTable do
                local left = {}
                for field in army do left[field] = true end
                for _, field in { 'name', 'nickname', 'faction', 'color', 'iconColor', 'showScore',
                                  'civilian', 'human', 'outOfGame', 'authorizedCommandSources' } do
                    if not left[field] then wrong = wrong .. ' no ' .. field end
                    left[field] = nil
                end
                for field in left do wrong = wrong .. ' ' .. field end
            end
        )").ok());
        CHECK(eval_string(lua, "wrong") == "");
        CHECK(eval_string(lua, "GetArmiesTable().armiesTable[1].name") == "ARMY_1");
        CHECK(eval_string(lua, "GetArmiesTable().armiesTable[2].name") == "ARMY_2");
        CHECK(eval_string(lua, "GetArmiesTable().armiesTable[1].color") == "ffff8000");
        CHECK(eval_string(lua, "GetArmiesTable().armiesTable[1].iconColor") == "ff0102ab");
        human.set_color({0, 0, 1}); // as the sim's SetArmyColor does: both
        CHECK(eval_string(lua, "GetArmiesTable().armiesTable[1].iconColor") == "ff000001");
    }

    SECTION("armies carry the field chat.lua iterates, on every army") {
        // Every army needs the field, because the scripts go through all of them.
        REQUIRE(eval_number(
            lua,
            "table.getn(GetArmiesTable().armiesTable[1].authorizedCommandSources)")
                == 1.0);
        REQUIRE(eval_number(
            lua,
            "GetArmiesTable().armiesTable[1].authorizedCommandSources[1]")
                == eval_number(lua, "SessionGetLocalCommandSource()"));
        REQUIRE(eval_number(
            lua,
            "table.getn(GetArmiesTable().armiesTable[2].authorizedCommandSources)")
                == 0.0);
    }
}

TEST_CASE("the interface shows of an army what a mission has set for it", "[session][lua][mission]") {
    osc::lua::LuaState lua;
    osc::sim::SimState sim(lua.raw(), nullptr);
    osc::ui::UIControlRegistry ui_registry;
    sim.add_army("Player", "Player");
    sim.add_army("Order", "Order");
    osc::lua::register_moho_bindings(lua, sim);
    osc::lua::register_sim_bindings(lua, sim);
    osc::lua::register_ui_bindings(lua, ui_registry);

    SECTION("its faction, which the scripts set from 0 and the brain counts from 1") {
        REQUIRE(lua.do_string("SetArmyFactionIndex('Player', 0) SetArmyFactionIndex(2, 3)").ok());
        CHECK(sim.army_at(0)->faction() == 1);
        CHECK(sim.army_at(1)->faction() == 4);
        CHECK(eval_number(lua, "GetArmiesTable().armiesTable[1].faction") == 0.0);
        CHECK(eval_number(lua, "GetArmiesTable().armiesTable[2].faction") == 3.0);
    }

    SECTION("whether it has a row in the score") {
        CHECK(eval_bool(lua, "GetArmiesTable().armiesTable[2].showScore"));
        REQUIRE(lua.do_string("SetArmyShowScore('Order', false)").ok());
        CHECK(eval_bool(lua, "GetArmiesTable().armiesTable[1].showScore"));
        CHECK_FALSE(eval_bool(lua, "GetArmiesTable().armiesTable[2].showScore"));
        REQUIRE(lua.do_string("SetArmyShowScore(2, true)").ok());
        CHECK(eval_bool(lua, "GetArmiesTable().armiesTable[2].showScore"));
    }

    SECTION("a film that is not there lasts no time") {
        CHECK(eval_number(lua, "GetMovieDuration('/movies/nobody_has_filmed_this.sfd')") == 0.0);
    }
}

TEST_CASE("the sim stamps queries with the source the UI recognises",
          "[session][lua]") {
    // A question from the simulation is answered by the source that it names, so both states
    // have to have the same number, at the machine of the first player and of the second.
    for (const osc::u32 player : {0u, 1u}) {
        osc::lua::LuaState sim_lua, ui_lua;
        osc::sim::SimState sim(sim_lua.raw(), nullptr);
        osc::ui::UIControlRegistry ui_registry;
        osc::lua::register_moho_bindings(sim_lua, sim);
        osc::lua::register_sim_bindings(sim_lua, sim);
        osc::lua::register_moho_bindings(ui_lua, sim);
        osc::lua::register_ui_bindings(ui_lua, ui_registry);
        lua_pushstring(ui_lua.raw(), "osc_sim_state");
        lua_pushlightuserdata(ui_lua.raw(), &sim);
        lua_rawset(ui_lua.raw(), LUA_REGISTRYINDEX);

        sim.set_local_source(player);
        REQUIRE(sim_lua.do_string("import = function() return {DoCallback = function() "
                                  "from = GetCurrentCommandSource() end} end").ok());
        sim.send_input({.what = osc::sim::SimInput::Callback{"Ask", {}}});
        CHECK(eval_number(sim_lua, "from") == player + 1);
        CHECK(eval_number(ui_lua, "SessionGetLocalCommandSource()") == player + 1);
        CHECK(eval_bool(ui_lua, "SessionGetCommandSourceNames()[SessionGetLocalCommandSource()] ~= nil"));

        // Who only watches gives no orders (0 in the original too), and what they send is lost.
        sim.set_local_source(osc::sim::kNoSource);
        REQUIRE(sim_lua.do_string("from = 0").ok());
        sim.send_input({.what = osc::sim::SimInput::Callback{"Ask", {}}});
        CHECK(eval_number(sim_lua, "from") == 0);
        CHECK(eval_number(ui_lua, "SessionGetLocalCommandSource()") == 0);
    }
}

TEST_CASE("SessionIsGameOver follows the sim, not a constant",
          "[session][lua]") {
    osc::lua::LuaState lua;
    osc::sim::SimState sim(lua.raw(), nullptr);
    osc::ui::UIControlRegistry ui_registry;

    osc::lua::register_moho_bindings(lua, sim);
    osc::lua::register_ui_bindings(lua, ui_registry);

    // Some keys of the game ask for this.
    REQUIRE_FALSE(eval_bool(lua, "SessionIsGameOver()"));
    sim.set_game_ended(true);
    REQUIRE(eval_bool(lua, "SessionIsGameOver()"));
}
