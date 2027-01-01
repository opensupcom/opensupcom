// Functions of the interface for the match and the options: SessionIsMultiplayer,
// SessionIsReplay, SessionEndGame, GetOptions, PrefetchSession, and GetEconData of a unit. By
// what they do.

#include <catch2/catch_test_macros.hpp>
#include <catch2/catch_approx.hpp>

#include <memory>
#include <set>

#include "hostile_bytes.hpp" // LogLines

#include "lua/lua_state.hpp"
#include "lua/moho_bindings.hpp"
#include "lua/engine_bindings.hpp"
#include "lua/blueprint_bindings.hpp"
#include "lua/sim_bindings.hpp"
#include "lua/bindings/moho_internal.hpp"   // l_ui_* declarations
#include "core/game_state.hpp"
#include "core/preferences.hpp"
#include "lua/sync_channel.hpp"
#include "sim/army_brain.hpp"
#include "sim/sim_state.hpp"
#include "sim/unit.hpp"
#include "sim/entity_registry.hpp"
#include "sim/manipulator.hpp"   // Unit holds unique_ptr<Manipulator>: needs the type
#include "ui/console_command.hpp"
#include "ui/ui_control.hpp"
#include "ui/wld_ui_provider.hpp"

extern "C" {
#include <lua.h>
#include <lauxlib.h>
}

using Catch::Approx;

namespace {

/// In the program's order. The simple answers come last and must not replace the real ones.
struct UiSessionFixture {
    osc::lua::LuaState lua;
    osc::sim::SimState sim{lua.raw(), nullptr};
    osc::ui::UIControlRegistry registry;
    osc::core::Preferences prefs;

    UiSessionFixture() {
        osc::lua::register_init_bindings(lua);
        osc::lua::register_blueprint_bindings(lua);
        osc::lua::register_blueprint_store_bindings(lua);
        osc::lua::register_moho_bindings(lua, sim);
        osc::lua::register_ui_bindings(lua, registry);
        osc::lua::register_front_end_fallback_bindings(lua);

        // As main.cpp does it.
        lua_State* L = lua.raw();
        lua_pushstring(L, "__osc_preferences");
        lua_pushlightuserdata(L, &prefs);
        lua_rawset(L, LUA_REGISTRYINDEX);
        lua_pushstring(L, "__osc_preferences_path");
        lua_pushstring(L, "/tmp/osc_test_session_globals_prefs.json");
        lua_rawset(L, LUA_REGISTRYINDEX);
    }

    /// Without an error. Returns how many results there are.
    int run(const char* code) {
        auto r = lua.do_string(code);
        REQUIRE(r.ok());
        return lua_gettop(lua.raw());
    }

    bool bool_global(const char* name) {
        lua_State* L = lua.raw();
        lua_getglobal(L, name);
        bool v = lua_toboolean(L, -1) != 0;
        lua_pop(L, 1);
        return v;
    }

    std::string str_global(const char* name) {
        lua_State* L = lua.raw();
        lua_getglobal(L, name);
        std::string v = lua_isstring(L, -1) ? lua_tostring(L, -1) : "";
        lua_pop(L, 1);
        return v;
    }
};

/// The simulation's state, as in the program.
struct SimSessionFixture {
    osc::lua::LuaState lua;
    osc::sim::SimState sim{lua.raw(), nullptr};

    SimSessionFixture() {
        osc::lua::register_init_bindings(lua);
        osc::lua::register_blueprint_bindings(lua);
        osc::lua::register_blueprint_store_bindings(lua);
        osc::lua::register_moho_bindings(lua, sim);
        osc::lua::register_sim_bindings(lua, sim);
    }

    void run(const char* code) {
        auto r = lua.do_string(code);
        REQUIRE(r.ok());
    }

    bool bool_global(const char* name) {
        lua_State* L = lua.raw();
        lua_getglobal(L, name);
        bool v = lua_toboolean(L, -1) != 0;
        lua_pop(L, 1);
        return v;
    }
};

osc::sim::Unit* make_unit(osc::sim::SimState& sim) {
    auto u = std::make_unique<osc::sim::Unit>();
    u->set_army(0);
    u->set_position({100.0f, 0.0f, 100.0f});
    auto* ptr = static_cast<osc::sim::Unit*>(
        sim.entity_registry().find(sim.entity_registry().register_entity(std::move(u))));
    return ptr;
}

} // namespace

TEST_CASE("UI SessionIsMultiplayer follows the sim's network sink", "[session-globals]") {
    UiSessionFixture f;

    // Not in a match alone.
    f.run("__probe = SessionIsMultiplayer()");
    REQUIRE_FALSE(f.bool_global("__probe"));

    // In a network match.
    f.sim.set_network_sink([](const osc::sim::SimInput&) {});
    f.run("__probe = SessionIsMultiplayer()");
    REQUIRE(f.bool_global("__probe"));

    // And not any more afterwards.
    f.sim.clear_network_sink();
    f.run("__probe = SessionIsMultiplayer()");
    REQUIRE_FALSE(f.bool_global("__probe"));
}

TEST_CASE("UI SessionIsReplay says whether the match is played from a recording", "[session-globals]") {
    UiSessionFixture f;
    f.run("__probe = SessionIsReplay()");
    CHECK_FALSE(f.bool_global("__probe"));
    f.sim.set_replay(true);
    f.run("__probe = SessionIsReplay()");
    CHECK(f.bool_global("__probe"));
}

TEST_CASE("what a beat has for the interface is taken away in the match's time and heard in the interface's", "[session]") {
    osc::lua::LuaState sim, ui;
    REQUIRE(sim.do_string("Sync = {Beat = 1} function ResetSyncTable() Sync = {} end").ok());
    REQUIRE(ui.do_string("heard = '' function OnSync() heard = heard .. (Sync.Beat or '-') .. (PreviousSync and PreviousSync.Beat or '-') .. ' ' end").ok());
    // Three beats of the match one after the other, and only then the interface.
    std::vector<osc::lua::LuaValue> beats;
    for (int beat = 1; beat <= 3; ++beat) {
        auto sync = osc::lua::gather_sync(sim.raw());
        REQUIRE(sync);
        beats.push_back(std::move(*sync));
        REQUIRE(sim.do_string("assert(next(Sync) == nil) Sync.Beat = " + std::to_string(beat + 1)).ok());
    }
    for (const auto& sync : beats) osc::lua::deliver_sync(ui.raw(), sync);
    REQUIRE(ui.do_string("assert(heard == '1- 21 32 ', heard)").ok());
    // What OnSync itself has done to the match comes with the next beat and is not lost.
    REQUIRE(sim.do_string("Sync = {}").ok());
    osc::lua::deliver_sync(ui.raw(), *osc::lua::gather_sync(sim.raw()));
    REQUIRE(sim.do_string("Sync.Beat = 9").ok());
    osc::lua::sync_beat(sim.raw(), ui.raw());
    REQUIRE(ui.do_string("assert(Sync.Beat == 9)").ok());
    // Before the simulation has a table there is nothing.
    osc::lua::LuaState young;
    CHECK_FALSE(osc::lua::gather_sync(young.raw()));
}

TEST_CASE("A pause comes to the interface's scripts with the next beat", "[session-globals]") {
    UiSessionFixture f;
    osc::GameStateManager state;
    lua_pushstring(f.lua.raw(), "__osc_game_state_mgr");
    lua_pushlightuserdata(f.lua.raw(), &state);
    lua_rawset(f.lua.raw(), LUA_REGISTRYINDEX);
    osc::lua::LuaState sim;
    REQUIRE(sim.do_string("Sync = {} function ResetSyncTable() sent, Sync = Sync, {} end").ok());
    f.run(R"(
        heard, Sync = '', {}
        __modules = {
            ['/lua/ui/game/gamemain.lua'] = {
                OnUserPause = function(pause) heard = heard .. (pause and 'asks ' or 'lets go ') end,
            },
            ['/lua/ui/uimain.lua'] = {StartGameUI = function() end},
        }
        function CreateGameInterface() SessionResume() end -- as worldview.lua does it
        function OnSync() -- by the same two fields as UserSync.lua
            if Sync.PausedBy and not PreviousSync.PausedBy then
                heard = heard .. 'paused by ' .. Sync.PausedBy .. ', ' .. Sync.TimeoutsRemaining .. ' left. '
            elseif PreviousSync.PausedBy and not Sync.PausedBy then
                heard = heard .. 'on. '
            end
        end
    )");
    const auto after = [&](const char* code) {
        f.run("heard = ''");
        f.run(code);
        for (int beat = 0; beat < 3; ++beat) osc::lua::sync_beat(sim.raw(), f.lua.raw());
        return f.str_global("heard");
    };
    osc::ui::WldUIProvider interface;
    interface.create_game_interface(f.lua.raw(), false);
    CHECK(f.str_global("heard") == ""); // nobody has asked for that
    CHECK(after("") == "");

    SECTION("alone, as often as one likes") {
        for (int time = 0; time < 5; ++time) {
            CHECK(after("SessionRequestPause()") == "asks paused by 1, -1 left. ");
            CHECK(state.paused());
            CHECK(after("SessionRequestPause()") == "asks "); // a second time is no other pause
            CHECK(after("SessionResume()") == "lets go on. ");
            CHECK_FALSE(state.paused());
        }
    }
    SECTION("with others, as often as the lobby says") {
        state.set_timeouts(2);
        CHECK(after("SessionRequestPause()") == "asks paused by 1, 1 left. ");
        CHECK(after("SessionResume()") == "lets go on. ");
        CHECK(after("SessionRequestPause()") == "asks paused by 1, 0 left. ");
        CHECK(after("SessionResume()") == "lets go on. ");
        CHECK(after("SessionRequestPause()") == "asks ");
        CHECK_FALSE(state.paused());
    }
    SECTION("nobody pauses a replay, but it stands") {
        f.sim.set_replay(true);
        f.sim.set_local_source(osc::sim::kNoSource);
        CHECK(after("SessionRequestPause()") == "asks ");
        CHECK(state.paused());
        CHECK(after("SessionResume()") == "lets go ");
        CHECK_FALSE(state.paused());
    }
    SECTION("the end of a match is no pause") {
        state.set_paused(true);
        CHECK(after("") == "");
    }
    // The match itself knows nothing of it, or a recording would become another one.
    REQUIRE(sim.do_string("assert(next(sent) == nil and next(Sync) == nil)").ok());
}

TEST_CASE("UI SessionEndGame is registered for real and returns without raising", "[session-globals]") {
    UiSessionFixture f;
    f.run("__probe = SessionEndGame()");
    REQUIRE(f.bool_global("__probe") == false); // no return value, no raise

    // The real function and not the simple answer, which would only log.
    lua_State* L = f.lua.raw();
    lua_getglobal(L, "SessionEndGame");
    REQUIRE(lua_iscfunction(L, -1));
    CHECK(lua_tocfunction(L, -1) == osc::lua::l_ui_SessionEndGame);
    lua_pop(L, 1);
}

TEST_CASE("UI GetOptions round-trips a stored option and falls back to nil", "[session-globals]") {
    UiSessionFixture f;

    // nil if nothing is saved: the scripts then take their own.
    f.run("__probe = (GetOptions('bogus_key_xyz') == nil)");
    REQUIRE(f.bool_global("__probe"));

    // Saved as prefs.lua does it, and read back.
    f.run(R"(
        SetPreference("profile.current", 1)
        SetPreference("profile.profiles.1.options.quick_exit", "true")
        SetPreference("profile.profiles.1.options.my_float", 3.5)
        __probe = GetOptions("quick_exit")
        __probe2 = GetOptions("my_float")
        __probe3 = GetOptions("absent_key")
    )");
    REQUIRE(f.str_global("__probe") == "true");

    lua_State* L = f.lua.raw();
    lua_getglobal(L, "__probe2");
    REQUIRE(lua_isnumber(L, -1));
    CHECK(lua_tonumber(L, -1) == Approx(3.5));
    lua_pop(L, 1);
    lua_getglobal(L, "__probe3");
    REQUIRE(lua_isnil(L, -1));
    lua_pop(L, 1);
}

TEST_CASE("UI PrefetchSession is registered for real and accepts the call-site signature", "[session-globals]") {
    UiSessionFixture f;
    // As lobby.lua calls it.
    f.run("__probe = PrefetchSession('/maps/SCMP_009/SCMP_009_scenario.lua', {}, true)");
    REQUIRE(f.bool_global("__probe") == false); // no return value, no raise

    // The real one.
    lua_State* L = f.lua.raw();
    lua_getglobal(L, "PrefetchSession");
    REQUIRE(lua_iscfunction(L, -1));
    CHECK(lua_tocfunction(L, -1) == osc::lua::l_ui_PrefetchSession);
    lua_pop(L, 1);
}

TEST_CASE("What the shipped scripts say in every game, and which does nothing here, is not logged",
          "[session-globals]") {
    UiSessionFixture f;
    osc::test::LogLines log;
    // As FAF's hook calls it, through a local.
    f.run("local send = GpgNetSend send('GameState', 'Lobby') send('PlayerOption', 1, 'Team', -1)");
    lua_State* L = f.lua.raw();
    // options.lua, each time it shows Primary Adapter.
    CHECK(osc::ui::console_execute(L, "SC_SecondaryAdapter false") ==
          osc::ui::ConsoleResult::Ran);
    CHECK(log.all().empty());
    // One that is really missing still says so, or this would prove nothing.
    CHECK(osc::ui::console_execute(L, "SC_PrimaryAdapter 1024,768,60") ==
          osc::ui::ConsoleResult::NotImplemented);
    CHECK(log.naming("SC_PrimaryAdapter") == 1);
}

TEST_CASE("Sim SessionIsMultiplayer follows the sim's network sink", "[session-globals]") {
    SimSessionFixture f;

    f.run("__probe = SessionIsMultiplayer()");
    REQUIRE_FALSE(f.bool_global("__probe"));

    f.sim.set_network_sink([](const osc::sim::SimInput&) {});
    f.run("__probe = SessionIsMultiplayer()");
    REQUIRE(f.bool_global("__probe"));
}

TEST_CASE("SetArmyAIPersonality says who is a person, and an empty one says nothing", "[session-globals]") {
    // As a mission's save file has them: '' for nearly everybody, 'Human' for the tutorial's player.
    SimSessionFixture f;
    auto& army = f.sim.add_army("Player", "Player");
    REQUIRE(f.lua.do_string("ScenarioInfo = { ArmySetup = { Player = { AIPersonality = 'as given' } } } "
                            "SetArmyAIPersonality('Player', '')").ok());
    CHECK(army.is_human());
    REQUIRE(f.lua.do_string("SetArmyAIPersonality('Player', 'rush')").ok());
    CHECK_FALSE(army.is_human());
    CHECK(army.ai_personality() == "rush");
    REQUIRE(f.lua.do_string("SetArmyAIPersonality(1, 'human')").ok()); // small letters do, exe 0x00ae3ad5
    CHECK(army.is_human());
    CHECK(army.ai_personality().empty());
    CHECK(f.lua.do_string("assert(ScenarioInfo.ArmySetup.Player.AIPersonality == 'as given')").ok());
}

TEST_CASE("Sim SessionIsReplay says whether the match is played from a recording", "[session-globals]") {
    SimSessionFixture f;
    f.run("__probe = SessionIsReplay()");
    CHECK_FALSE(f.bool_global("__probe"));
    f.sim.set_replay(true);
    f.run("__probe = SessionIsReplay()");
    CHECK(f.bool_global("__probe"));
}

TEST_CASE("GetEconData answers the six keys selectedinfo.lua reads", "[session-globals]") {
    UiSessionFixture f;

    auto* unit = make_unit(f.sim);
    REQUIRE(unit != nullptr);

    // The same numbers that the ...PerSecond functions give.
    unit->economy().production_mass = 12.0;
    unit->economy().production_energy = 34.0;
    unit->economy().consumption_mass = 5.0;
    unit->economy().consumption_energy = 6.0;

    // The unit as the interface gets it.
    lua_State* L = f.lua.raw();
    osc::lua::push_unit_for_ui(L, unit);
    lua_pushstring(L, "__probe_unit");
    lua_pushvalue(L, -2);
    lua_rawset(L, LUA_GLOBALSINDEX);
    lua_pop(L, 1);

    auto r = f.lua.do_string(R"(
        __econ = __probe_unit:GetEconData()
        __probe_mp = __econ.massProduced
        __probe_me = __econ.energyProduced
        __probe_mc = __econ.massConsumed
        __probe_ec = __econ.energyConsumed
        __probe_mr = __econ.massRequested
        __probe_er = __econ.energyRequested
        __probe_keys = (__econ.energyConsumed ~= nil) and
                       (__econ.energyProduced ~= nil) and
                       (__econ.energyRequested ~= nil) and
                       (__econ.massConsumed ~= nil) and
                       (__econ.massProduced ~= nil) and
                       (__econ.massRequested ~= nil)
    )");
    REQUIRE(r.ok());

    auto num_global = [&](const char* name) {
        lua_getglobal(L, name);
        double v = lua_tonumber(L, -1);
        lua_pop(L, 1);
        return v;
    };
    CHECK(num_global("__probe_mp") == Approx(12.0));
    CHECK(num_global("__probe_me") == Approx(34.0));
    CHECK(num_global("__probe_mc") == Approx(5.0));
    CHECK(num_global("__probe_ec") == Approx(6.0));
    CHECK(num_global("__probe_mr") == Approx(5.0));
    CHECK(num_global("__probe_er") == Approx(6.0));

    // With a share of what it asks for it makes that share, unless its blueprint says
    // NaturalProducer (exe 0x006b1592, 0x006b1769), and the player is shown what it makes.
    const auto produced = [&] {
        REQUIRE(f.lua.do_string("__probe_mp = __probe_unit:GetEconData().massProduced").ok());
        return num_global("__probe_mp");
    };
    unit->economy().consumption_active = true;
    unit->economy().share = 0.25f;
    CHECK(produced() == Approx(3.0));
    unit->economy().natural_producer = true;
    CHECK(produced() == Approx(12.0));

    lua_getglobal(L, "__probe_keys");
    CHECK(lua_toboolean(L, -1) != 0);
    lua_pop(L, 1);
}

TEST_CASE("GetEconData on a unit that is gone raises, as retail does", "[session-globals]") {
    UiSessionFixture f;
    lua_State* L = f.lua.raw();

    auto* unit = make_unit(f.sim);
    REQUIRE(unit != nullptr);
    osc::lua::push_unit_for_ui(L, unit);
    lua_pushstring(L, "__probe_unit");
    lua_pushvalue(L, -2);
    lua_rawset(L, LUA_GLOBALSINDEX);
    lua_pop(L, 1);

    // The object is gone. Retail raises an error (exe 0x00828720). The scripts do not get
    // there, because a dead unit has left the selection before (ui/selection_events.hpp).
    auto* reg = &f.sim.entity_registry();
    const auto id = unit->entity_id();
    reg->unregister_entity(id);

    auto r = f.lua.do_string(R"(
        ok, res = pcall(function()
            return __probe_unit:GetEconData()
        end)
        __probe = not ok and __probe_unit:IsDead()
    )");
    REQUIRE(r.ok());
    lua_getglobal(L, "__probe");
    CHECK(lua_toboolean(L, -1) != 0);
    lua_pop(L, 1);
}

// -- GetFocus --
// What a unit is working on (exe 0x008ca400): what the script has set by SetFocusEntity, or
// nil.

TEST_CASE("GetFocus returns the entity SetFocusEntity set", "[session-globals]") {
    UiSessionFixture f;
    lua_State* L = f.lua.raw();

    auto* unit = make_unit(f.sim);
    auto* target = make_unit(f.sim);
    REQUIRE(unit != nullptr);
    REQUIRE(target != nullptr);

    // The same table has to come back.
    osc::lua::push_unit_for_ui(L, target);
    target->set_lua_table_ref(luaL_ref(L, LUA_REGISTRYINDEX));
    lua_rawgeti(L, LUA_REGISTRYINDEX, target->lua_table_ref());
    lua_pushstring(L, "__probe_target");
    lua_pushvalue(L, -2);
    lua_rawset(L, LUA_GLOBALSINDEX);
    lua_pop(L, 1);

    osc::lua::push_unit_for_ui(L, unit);
    lua_pushstring(L, "__probe_unit");
    lua_pushvalue(L, -2);
    lua_rawset(L, LUA_GLOBALSINDEX);
    lua_pop(L, 1);

    // Set in the simulation and read by the interface.
    unit->set_focus_entity_id(target->entity_id());
    auto r = f.lua.do_string(R"(
        __focus = __probe_unit:GetFocus()
        __probe_set = (__focus ~= nil)
        __probe_same = rawequal(__focus, __probe_target)
        __probe_id = __focus and __focus._entity_id or -1
    )");
    if (!r.ok()) INFO(r.error().message);
    REQUIRE(r.ok());

    lua_getglobal(L, "__probe_set");
    CHECK(lua_toboolean(L, -1) != 0);
    lua_pop(L, 1);
    lua_getglobal(L, "__probe_same");
    CHECK(lua_toboolean(L, -1) != 0);
    lua_pop(L, 1);
    lua_getglobal(L, "__probe_id");
    CHECK(static_cast<osc::u32>(lua_tonumber(L, -1)) == target->entity_id());
    lua_pop(L, 1);
}

TEST_CASE("GetFocus is nil when no focus was set", "[session-globals]") {
    UiSessionFixture f;
    lua_State* L = f.lua.raw();

    auto* unit = make_unit(f.sim);
    REQUIRE(unit != nullptr);
    osc::lua::push_unit_for_ui(L, unit);
    lua_pushstring(L, "__probe_unit");
    lua_pushvalue(L, -2);
    lua_rawset(L, LUA_GLOBALSINDEX);
    lua_pop(L, 1);

    // nil when there is none.
    auto r = f.lua.do_string(R"(
        __focus = __probe_unit:GetFocus()
        __probe_nil = (__focus == nil)
    )");
    REQUIRE(r.ok());
    lua_getglobal(L, "__probe_nil");
    CHECK(lua_toboolean(L, -1) != 0);
    lua_pop(L, 1);
}

TEST_CASE("GetFocus is nil when the focused entity is gone", "[session-globals]") {
    UiSessionFixture f;
    lua_State* L = f.lua.raw();

    auto* unit = make_unit(f.sim);
    auto* target = make_unit(f.sim);
    REQUIRE(unit != nullptr);
    REQUIRE(target != nullptr);

    osc::lua::push_unit_for_ui(L, target);
    target->set_lua_table_ref(luaL_ref(L, LUA_REGISTRYINDEX));
    unit->set_focus_entity_id(target->entity_id());

    osc::lua::push_unit_for_ui(L, unit);
    lua_pushstring(L, "__probe_unit");
    lua_pushvalue(L, -2);
    lua_rawset(L, LUA_GLOBALSINDEX);
    lua_pop(L, 1);

    // And when it has died.
    target->mark_destroyed();

    auto r = f.lua.do_string(R"(
        __focus = __probe_unit:GetFocus()
        __probe_nil = (__focus == nil)
    )");
    REQUIRE(r.ok());
    lua_getglobal(L, "__probe_nil");
    CHECK(lua_toboolean(L, -1) != 0);
    lua_pop(L, 1);
}
