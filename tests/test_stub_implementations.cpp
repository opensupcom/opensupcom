// GetVolume and SetVolume, GetAntiAliasingOptions, ConExecuteSave and DebugGetSelection, by
// what the scripts do with the answers.

#include <catch2/catch_test_macros.hpp>

#include "audio/sound_manager.hpp"
#include "core/game_state.hpp"
#include "lua/lua_state.hpp"
#include "lua/moho_bindings.hpp"
#include "lua/sim_bindings.hpp"
#include "sim/sim_state.hpp"
#include "ui/saved_options.hpp"
#include "ui/ui_control.hpp"

extern "C" {
#include <lua.h>
}

#include <string>

namespace {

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

} // namespace

TEST_CASE("the volume mixer round-trips per category", "[options][audio][lua]") {
    osc::lua::LuaState lua;
    osc::sim::SimState sim(lua.raw(), nullptr);
    osc::ui::UIControlRegistry ui_registry;
    osc::lua::register_moho_bindings(lua, sim);
    osc::lua::register_ui_bindings(lua, ui_registry);

    SECTION("each category keeps its own value") {
        // Four volumes, each for itself.
        REQUIRE(lua.do_string(
            "SetVolume('Global', 0.25) SetVolume('Music', 0.5)").ok());
        REQUIRE(eval_number(lua, "GetVolume('Global')") == 0.25);
        REQUIRE(eval_number(lua, "GetVolume('Music')") == 0.5);
        // The others are full.
        REQUIRE(eval_number(lua, "GetVolume('VO')") == 1.0);
    }

    SECTION("the options screen's save-and-cancel round-trip") {
        // As options.lua does it for "cancel".
        REQUIRE(lua.do_string("SetVolume('Global', 0.4)").ok());
        REQUIRE(lua.do_string("saved = GetVolume('Global')").ok());
        REQUIRE(lua.do_string("SetVolume('Global', 90 / 100)").ok());
        // As a float of 32 bits, which is what Lua has.
        REQUIRE(eval_number(lua, "GetVolume('Global')") ==
                static_cast<double>(static_cast<lua_Number>(0.9)));
        REQUIRE(lua.do_string("SetVolume('Global', saved)").ok());
        REQUIRE(eval_number(lua, "GetVolume('Global')") ==
                static_cast<double>(static_cast<lua_Number>(0.4)));
    }

    SECTION("zero is reachable — FAF asks whether music is muted") {
        // UserMusic.lua asks whether it is 0.
        REQUIRE(lua.do_string("SetVolume('Music', 0)").ok());
        REQUIRE(eval_number(lua, "GetVolume('Music')") == 0.0);
    }

    SECTION("out-of-range values clamp rather than pass through") {
        REQUIRE(lua.do_string("SetVolume('World', 5) ").ok());
        REQUIRE(eval_number(lua, "GetVolume('World')") == 1.0);
        REQUIRE(lua.do_string("SetVolume('World', -3)").ok());
        REQUIRE(eval_number(lua, "GetVolume('World')") == 0.0);
    }
}

TEST_CASE("the sound mixer maps banks to the sliders players move",
          "[audio]") {
    using osc::audio::SoundManager;

    // Without sounds, because only the numbers matter.
    SoundManager mgr(std::filesystem::path("/nonexistent-sounds-dir"));

    REQUIRE(std::string(SoundManager::category_for_bank("Interface")) == "Interface");
    REQUIRE(std::string(SoundManager::category_for_bank("Music")) == "Music");
    REQUIRE(std::string(SoundManager::category_for_bank("Op_Briefing")) == "VO");
    REQUIRE(std::string(SoundManager::category_for_bank("Briefings")) == "VO");
    // Everything else is of the world.
    REQUIRE(std::string(SoundManager::category_for_bank("UELWeapon")) == "World");
    // Without a SupCom.xgs. With one the bank says it, see test_audio.cpp.
    REQUIRE(mgr.categories_of("Music", 2) == std::vector<std::string>{"Music", "Global"});

    // One that nobody knows is full, so that a mod is not silent.
    REQUIRE(mgr.category_volume("NoSuchCategory") == 1.0f);

    mgr.set_category_volume("Music", 0.5f);
    REQUIRE(mgr.category_volume("Music") == 0.5f);
    mgr.set_category_volume("Music", 4.0f);
    REQUIRE(mgr.category_volume("Music") == 1.0f);
    mgr.set_category_volume("Music", -1.0f);
    REQUIRE(mgr.category_volume("Music") == 0.0f);
}

TEST_CASE("GetAntiAliasingOptions answers a list, not nil", "[options][lua]") {
    osc::lua::LuaState lua;
    osc::sim::SimState sim(lua.raw(), nullptr);
    osc::ui::UIControlRegistry ui_registry;
    osc::lua::register_moho_bindings(lua, sim);
    osc::lua::register_ui_bindings(lua, ui_registry);

    // As the presets of options.lua use the list: the last one, and one from the middle.
    REQUIRE(lua.do_string(R"(
        samples = GetAntiAliasingOptions()
        count = table.getn(samples)
        most, middle = samples[count], samples[math.ceil(count / 2)]
    )").ok());
    // Without a picture there is only "Off".
    REQUIRE(eval_number(lua, "count") == 1.0);
    REQUIRE(eval_number(lua, "most") == 0.0);

    // What the chip can do, each count as the original writes it: the quality is in five bits.
    osc::ui::offer_samples(lua.raw(), {1, 2, 4});
    REQUIRE(lua.do_string(R"(
        samples = GetAntiAliasingOptions()
        count = table.getn(samples)
        off, two, four = samples[1], samples[2], samples[3]
    )").ok());
    REQUIRE(eval_number(lua, "count") == 3.0);
    REQUIRE(eval_number(lua, "off") == 0.0);
    REQUIRE(eval_number(lua, "two") == 2 << 5);
    REQUIRE(eval_number(lua, "four") == 4 << 5);
}

TEST_CASE("ConExecuteSave both executes and saves", "[console][lua]") {
    osc::lua::LuaState lua;
    osc::sim::SimState sim(lua.raw(), nullptr);
    osc::ui::UIControlRegistry ui_registry;
    osc::lua::register_moho_bindings(lua, sim);
    osc::lua::register_ui_bindings(lua, ui_registry);

    osc::GameStateManager mgr;
    lua_State* L = lua.raw();
    lua_pushstring(L, "__osc_game_state_mgr");
    lua_pushlightuserdata(L, &mgr);
    lua_rawset(L, LUA_REGISTRYINDEX);

    // Everything that is typed into the console comes this way.
    REQUIRE(mgr.speed() == 1.0);
    REQUIRE(lua.do_string("ConExecuteSave('WLD_GameSpeed 3')").ok());
    REQUIRE(mgr.game_speed() == 3);

    // And it is kept.
    lua_pushstring(L, "__osc_console_stack");
    lua_rawget(L, LUA_REGISTRYINDEX);
    REQUIRE(lua_istable(L, -1));
    lua_rawgeti(L, -1, 1);
    REQUIRE(lua_isstring(L, -1));
    REQUIRE(std::string(lua_tostring(L, -1)) == "WLD_GameSpeed 3");
    lua_pop(L, 2);
}

TEST_CASE("DebugGetSelection is iterable with nothing selected", "[sim][lua]") {
    osc::lua::LuaState lua;
    osc::sim::SimState sim(lua.raw(), nullptr);
    osc::lua::register_moho_bindings(lua, sim);
    osc::lua::register_sim_bindings(lua, sim);

    // As Buff.lua goes through it. Without a selection it is an empty list.
    REQUIRE(lua.do_string(R"(
        count = 0
        for k, unit in DebugGetSelection() do
            count = count + 1
        end
    )").ok());
    REQUIRE(eval_number(lua, "count") == 0.0);
}
