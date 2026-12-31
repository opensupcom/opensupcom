#include <catch2/catch_test_macros.hpp>

#include "one_tick.hpp"
#include "registered_entity.hpp"
#include <catch2/catch_approx.hpp>
#include "blueprints/blueprint_store.hpp"
#include "core/front_end_data.hpp"
#include "core/game_profile.hpp"
#include "map/heightmap.hpp"
#include "map/pathfinder.hpp"
#include "map/terrain.hpp"
#include "sim/army_brain.hpp"
#include "sim/entity_registry.hpp"
#include "sim/manipulator.hpp"
#include "sim/order_rules.hpp"
#include "sim/shield.hpp"
#include "sim/sim_state.hpp"
#include "sim/unit.hpp"
#include "lua/lua_handles.hpp"
#include "lua/lua_state.hpp"
#include "lua/moho_bindings.hpp"
#include "lua/sim_bindings.hpp"
#include "lua/session_manager.hpp"
#include "ui/ui_control.hpp"
#include "vfs/virtual_file_system.hpp"

extern "C" {
#include <lua.h>
}

#include <memory>
#include <string_view>

TEST_CASE("ArmyBrain stat storage", "[army][stats]") {
    osc::sim::ArmyBrain brain;
    SECTION("default stat returns default value") {
        REQUIRE(brain.get_stat("Units_Built", 0.0) == 0.0);
        REQUIRE(brain.get_stat("Mass_Collected", 42.0) == 42.0);
    }
    SECTION("set and get stat") {
        brain.set_stat("Units_Built", 5.0);
        REQUIRE(brain.get_stat("Units_Built") == 5.0);
    }
    SECTION("add_stat accumulates") {
        brain.add_stat("Units_Killed", 1.0);
        brain.add_stat("Units_Killed", 1.0);
        brain.add_stat("Units_Killed", 1.0);
        REQUIRE(brain.get_stat("Units_Killed") == 3.0);
    }
}

TEST_CASE("ArmyBrain cap cost total sums General.CapCost, not units",
          "[army][unitcap]") {
    osc::sim::EntityRegistry registry;
    osc::sim::ArmyBrain brain;
    brain.set_index(0);

    // Without General.CapCost it is 1.0.
    auto normal = std::make_unique<osc::sim::Unit>();
    normal->set_army(0);
    registry.register_entity(std::move(normal));

    // A piece of wall is a tenth.
    auto wall = std::make_unique<osc::sim::Unit>();
    wall->set_army(0);
    wall->set_cap_cost(0.1f);
    registry.register_entity(std::move(wall));

    // A drone or a satellite is nothing.
    auto drone = std::make_unique<osc::sim::Unit>();
    drone->set_army(0);
    drone->set_cap_cost(0.0f);
    registry.register_entity(std::move(drone));

    // Of another army.
    auto foreign = std::make_unique<osc::sim::Unit>();
    foreign->set_army(1);
    foreign->set_cap_cost(1.0f);
    registry.register_entity(std::move(foreign));

    // One that is gone.
    auto dead = std::make_unique<osc::sim::Unit>();
    dead->set_army(0);
    dead->mark_destroyed();
    registry.register_entity(std::move(dead));

    // Three live units, but the cap total is 1.0 + 0.1 + 0.0 = 1.1.
    CHECK(brain.live_unit_count(registry) == 3);
    CHECK(brain.army_cap_cost_total(registry) == Catch::Approx(1.1f));
}

TEST_CASE("Cloak intel drives cloak flag", "[cloak][economy]") {
    osc::sim::Unit unit;

    // InitIntel names a kind, and EnableIntel only switches on what was named.

    // Otherwise nothing happens, as in retail.

    unit.init_intel("Cloak", 10.0f);

    unit.enable_intel("Cloak");
    REQUIRE(unit.is_cloaked());

    unit.disable_intel("Cloak");
    REQUIRE_FALSE(unit.is_cloaked());
}

// When energy runs out the engine only gives everybody a smaller part. What is switched off is
// up to the scripts: aibrain.lua asks to be called when Economy_Ratio_Energy is 0
// (SetArmyStatsTrigger). So the engine has to report it once and to leave everything on.
TEST_CASE("Energy stall fires the registered EnergyDepleted trigger, once",
          "[economy][stats-trigger]") {
    osc::sim::EntityRegistry registry;
    osc::sim::ArmyBrain brain;
    brain.set_index(0);
    brain.set_stored_resources(0.0, 0.0);

    auto drain = std::make_unique<osc::sim::Unit>();
    drain->set_army(0);
    drain->economy().maintenance_active = true;
    drain->economy().energy_maintenance_override = 100.0;
    registry.register_entity(std::move(drain));

    brain.set_stats_trigger({"Economy_Ratio_Energy", "EnergyDepleted",
                             "LessThanOrEqual", 0.0});

    brain.update_economy(registry, 1.0);

    REQUIRE(brain.energy_efficiency() == 0.0);
    REQUIRE(brain.get_stat("Economy_Ratio_Energy") == Catch::Approx(0.0));

    auto fired = brain.take_fired_stats_triggers();
    REQUIRE(fired.size() == 1);
    REQUIRE(fired[0].trigger_name == "EnergyDepleted");

    // A trigger works once. The script sets the opposite one when it is called.
    brain.update_economy(registry, 1.0);
    REQUIRE(brain.take_fired_stats_triggers().empty());
}

TEST_CASE("Energy stall does not force-disable intel, cloak or shields",
          "[intel][shield][economy]") {
    osc::sim::EntityRegistry registry;
    osc::sim::ArmyBrain brain;
    brain.set_index(0);
    brain.set_stored_resources(0.0, 0.0);

    auto cloaked = std::make_unique<osc::sim::Unit>();
    cloaked->set_army(0);
    cloaked->set_cloaked(true);
    // First named, then switched on.
    cloaked->init_intel("Cloak", 10.0f);
    cloaked->enable_intel("Cloak");
    for (std::string_view intel : {"Radar", "Sonar", "Omni", "Jammer",
                                   "RadarStealth", "SonarStealth"}) {
        cloaked->init_intel(std::string(intel), 10.0f);
        cloaked->enable_intel(std::string(intel));
    }
    cloaked->economy().maintenance_active = true;
    cloaked->economy().energy_maintenance_override = 100.0;
    auto owner_id = registry.register_entity(std::move(cloaked));

    auto shield = std::make_unique<osc::sim::Shield>();
    shield->set_army(0);
    shield->owner_id = owner_id;
    shield->is_on = true;
    auto shield_id = registry.register_entity(std::move(shield));
    static_cast<osc::sim::Unit*>(registry.find(owner_id))
        ->set_shield_entity_id(shield_id);

    brain.update_economy(registry, 1.0);

    auto* unit = static_cast<osc::sim::Unit*>(registry.find(owner_id));
    auto* sh = static_cast<osc::sim::Shield*>(registry.find(shield_id));
    REQUIRE(unit != nullptr);
    REQUIRE(sh != nullptr);
    REQUIRE(brain.energy_efficiency() == 0.0);

    // As the script left it.
    REQUIRE(unit->is_intel_enabled("Cloak"));
    REQUIRE(unit->is_cloaked());
    REQUIRE(unit->is_intel_enabled("Radar"));
    REQUIRE(unit->is_intel_enabled("Omni"));
    REQUIRE(unit->has_radar_stealth());
    REQUIRE(unit->has_sonar_stealth());
    REQUIRE(sh->is_on);
    REQUIRE(unit->economy().maintenance_active);
}

TEST_CASE("The trend is income without what was used, reckoned as the original does", "[economy]") {
    // One asks for both and one for energy alone; {energy, mass} a second.
    osc::sim::EntityRegistry registry;
    osc::sim::ArmyBrain brain;
    brain.set_index(0);
    const auto add = [&](double energy, double mass, double makes_energy, double makes_mass) {
        auto unit = std::make_unique<osc::sim::Unit>();
        unit->set_army(0);
        auto& e = unit->economy();
        e.consumption_active = energy > 0 || mass > 0;
        e.consumption_energy = energy;
        e.consumption_mass = mass;
        e.production_active = !e.consumption_active;
        e.production_energy = makes_energy;
        e.production_mass = makes_mass;
        registry.register_entity(std::move(unit));
    };
    const double both = 10, alone = 30, mass = 4;
    add(both, mass, 0, 0);
    add(alone, 0, 0, 0);
    const auto is = [&](const char* kind, double in, double used) {
        INFO(kind);
        CHECK(brain.get_economy_income(kind) == Catch::Approx(in).margin(1e-5));
        CHECK(brain.get_economy_usage(kind) == Catch::Approx(used).margin(1e-5));
        CHECK(brain.get_economy_trend(kind) == Catch::Approx(in - used).margin(1e-5));
    };
    SECTION("plenty of both") {
        brain.set_stored_resources(1000, 1000);
        brain.update_economy(registry, 1.0);
        is("ENERGY", 0, both + alone);
        is("MASS", 0, mass);
    }
    SECTION("short of mass") {
        brain.set_stored_resources(0, 1000);
        add(0, 0, 0, 1);
        brain.update_economy(registry, 1.0);
        is("MASS", 1, 1);
        is("ENERGY", 0, both * (1 / mass) + alone);
    }
    SECTION("short of energy: who asks for it alone counts whole") {
        brain.set_stored_resources(1000, 0);
        add(0, 0, both, 0);
        brain.update_economy(registry, 1.0);
        const double part = both / (both + alone);
        is("MASS", 0, mass * part);
        is("ENERGY", both, both * part + alone);
        CHECK(brain.get_stat("Economy_Output_Energy") == Catch::Approx(both));
    }
}

TEST_CASE("Fabricator output scales with the energy fraction",
          "[economy][fabricator]") {
    osc::sim::EntityRegistry registry;
    osc::sim::ArmyBrain brain;
    brain.set_index(0);
    brain.set_stored_resources(0.0, 0.0);

    // Burns energy to make mass, with no energy income to pay for it.
    auto fab = std::make_unique<osc::sim::Unit>();
    fab->set_army(0);
    fab->economy().production_active = true;
    fab->economy().production_mass = 10.0;
    fab->economy().consumption_active = true;
    fab->economy().consumption_energy = 100.0;
    registry.register_entity(std::move(fab));

    brain.update_economy(registry, 1.0);

    // No energy, no mass.
    REQUIRE(brain.energy_efficiency() == Catch::Approx(0.0));
    REQUIRE(brain.get_economy_income("MASS") == Catch::Approx(0.0));
}

// By the names that retail has: EnableIntel, DisableIntel and IsIntelEnabled, with the kind as
// a text.
TEST_CASE("EnableIntel/DisableIntel drive cloak and stealth state",
          "[intel][lua]") {
    osc::lua::LuaState lua;
    osc::sim::SimState sim(lua.raw(), nullptr);
    osc::lua::register_moho_bindings(lua, sim);

    auto& unit = osc::test::registered<osc::sim::Unit>(sim);
    lua_State* L = lua.raw();
    lua_newtable(L);
    lua_pushstring(L, "_c_object");
    lua_pushlightuserdata(L, &unit);
    lua_rawset(L, -3);
    lua_setglobal(L, "unit");

    auto result = lua.do_string(R"(
        -- InitIntel names a kind and its radius, and EnableIntel only switches on what was
        -- named, as in retail. The scripts ask for every kind for every unit.
        moho.entity_methods.InitIntel(unit, 1, 'Cloak', 10)
        moho.entity_methods.InitIntel(unit, 1, 'RadarStealth', 10)
        moho.entity_methods.InitIntel(unit, 1, 'SonarStealth', 10)
        moho.entity_methods.EnableIntel(unit, 'Cloak')
        moho.entity_methods.EnableIntel(unit, 'RadarStealth')
        moho.entity_methods.EnableIntel(unit, 'SonarStealth')
        cloak_enabled = moho.entity_methods.IsIntelEnabled(unit, 'Cloak')
    )");
    REQUIRE(result.ok());

    // And read back.
    lua_getglobal(L, "cloak_enabled");
    REQUIRE(lua_toboolean(L, -1) != 0);
    lua_pop(L, 1);

    REQUIRE(unit.is_cloaked());
    REQUIRE(unit.is_intel_enabled("Cloak"));
    REQUIRE(unit.has_radar_stealth());
    REQUIRE(unit.is_intel_enabled("RadarStealth"));
    REQUIRE(unit.has_sonar_stealth());
    REQUIRE(unit.is_intel_enabled("SonarStealth"));

    result = lua.do_string(R"(
        moho.entity_methods.DisableIntel(unit, 'Cloak')
        moho.entity_methods.DisableIntel(unit, 'RadarStealth')
        moho.entity_methods.DisableIntel(unit, 'SonarStealth')
    )");
    REQUIRE(result.ok());

    REQUIRE_FALSE(unit.is_cloaked());
    REQUIRE_FALSE(unit.is_intel_enabled("Cloak"));
    REQUIRE_FALSE(unit.has_radar_stealth());
    REQUIRE_FALSE(unit.is_intel_enabled("RadarStealth"));
    REQUIRE_FALSE(unit.has_sonar_stealth());
    REQUIRE_FALSE(unit.is_intel_enabled("SonarStealth"));
}

TEST_CASE("LaunchSinglePlayerSession accepts GameOptions ScenarioFile", "[launch][lua]") {
    osc::lua::LuaState lua;
    osc::sim::SimState sim(lua.raw(), nullptr);
    osc::ui::UIControlRegistry ui_registry;
    osc::FrontEndData front_end_data;

    osc::lua::register_moho_bindings(lua, sim);
    osc::lua::register_ui_bindings(lua, ui_registry);

    lua_State* L = lua.raw();
    lua_pushstring(L, "__osc_front_end_data");
    lua_pushlightuserdata(L, &front_end_data);
    lua_rawset(L, LUA_REGISTRYINDEX);

    auto result = lua.do_string(R"(
        LaunchSinglePlayerSession({
            GameOptions = {
                ScenarioFile = '/maps/the_pass/the_pass_scenario.lua',
            },
            PlayerOptions = {
                [1] = { Human = true, Faction = 1, Team = 1, StartSpot = 1 },
            },
        })
    )");
    REQUIRE(result.ok());

    lua_pushstring(L, "__osc_launch_requested");
    lua_rawget(L, LUA_REGISTRYINDEX);
    bool launch_requested = lua_toboolean(L, -1) != 0;
    lua_pop(L, 1);

    lua_pushstring(L, "__osc_launch_scenario");
    lua_rawget(L, LUA_REGISTRYINDEX);
    std::string scenario = lua_type(L, -1) == LUA_TSTRING ? lua_tostring(L, -1) : "";
    lua_pop(L, 1);

    REQUIRE(launch_requested);
    REQUIRE(scenario == "/maps/the_pass/the_pass_scenario.lua");

    front_end_data.clear(L);
}

TEST_CASE("LaunchSinglePlayerSession takes a mission and refuses the tutorial", "[launch][lua]") {
    osc::lua::LuaState lua;
    osc::sim::SimState sim(lua.raw(), nullptr);
    osc::ui::UIControlRegistry ui_registry;
    osc::lua::register_moho_bindings(lua, sim);
    osc::lua::register_ui_bindings(lua, ui_registry);
    const auto asked = [L = lua.raw()](const char* key) {
        lua_pushstring(L, key);
        lua_rawget(L, LUA_REGISTRYINDEX);
        std::string text = lua_type(L, -1) == LUA_TSTRING ? lua_tostring(L, -1) : "";
        lua_pop(L, 1);
        return text;
    };

    REQUIRE(lua.do_string("LaunchSinglePlayerSession({ scenarioInfo = { file = '/maps/t', tutorial = true }, "
                          "teamInfo = { { ArmyName = 'Player', Human = true } } })").ok());
    CHECK(asked("__osc_launch_scenario") == "");
    CHECK(asked("__osc_unsupported") != "");
    REQUIRE(lua.do_string("LaunchSinglePlayerSession({ scenarioInfo = { file = '/maps/m/m_scenario.lua' }, "
                          "teamInfo = { { ArmyName = 'Player', Human = true } } })").ok());
    CHECK(asked("__osc_launch_scenario") == "/maps/m/m_scenario.lua");
}

// ExitGame() only asks; the frame loop ends the match (app/session_runtime.hpp).
TEST_CASE("ExitGame asks for the end of a session, and only if there is one",
          "[score][lua]") {
    osc::lua::LuaState lua;
    osc::sim::SimState sim(lua.raw(), nullptr);
    osc::ui::UIControlRegistry ui_registry;

    osc::lua::register_moho_bindings(lua, sim);
    osc::lua::register_ui_bindings(lua, ui_registry);

    lua_State* L = lua.raw();
    auto asked = [L] {
        lua_pushstring(L, "__osc_exit_game_requested");
        lua_rawget(L, LUA_REGISTRYINDEX);
        const bool yes = lua_toboolean(L, -1) != 0;
        lua_pop(L, 1);
        return yes;
    };
    auto set_sim = [L](osc::sim::SimState* s) {
        lua_pushstring(L, "osc_sim_state");
        lua_pushlightuserdata(L, s);
        lua_rawset(L, LUA_REGISTRYINDEX);
    };

    set_sim(nullptr); // the main menu
    REQUIRE(lua.do_string("ExitGame()").ok());
    CHECK_FALSE(asked());

    set_sim(&sim);
    REQUIRE(lua.do_string("ExitGame()").ok());
    CHECK(asked());
}

TEST_CASE("Front-end fallback bindings preserve real UI globals", "[frontend][lua]") {
    osc::lua::LuaState lua;
    osc::sim::SimState sim(lua.raw(), nullptr);
    osc::ui::UIControlRegistry ui_registry;

    osc::lua::register_moho_bindings(lua, sim);
    osc::lua::register_ui_bindings(lua, ui_registry);

    lua_State* L = lua.raw();
    // By the function, because the watched army is kept in SimState.
    sim.add_army("ARMY_1", "One");
    sim.add_army("ARMY_2", "Two");
    sim.set_cheats_enabled(true);
    REQUIRE(lua.do_string("SetFocusArmy(2)").ok());

    osc::lua::register_front_end_fallback_bindings(lua);

    auto result = lua.do_string("focus_army = GetFocusArmy()");
    REQUIRE(result.ok());

    lua_getglobal(L, "focus_army");
    double focus_army = lua_isnumber(L, -1) ? lua_tonumber(L, -1) : 0.0;
    lua_pop(L, 1);

    REQUIRE(focus_army == 2.0);
}

TEST_CASE("UI SetFocusArmy updates focus army registry state", "[frontend][lua]") {
    osc::lua::LuaState lua;
    osc::sim::SimState sim(lua.raw(), nullptr);
    osc::ui::UIControlRegistry ui_registry;

    osc::lua::register_moho_bindings(lua, sim);
    osc::lua::register_ui_bindings(lua, ui_registry);
    osc::lua::register_front_end_fallback_bindings(lua);

    for (const char* name : {"ARMY_1", "ARMY_2", "ARMY_3"}) sim.add_army(name, name);
    sim.set_cheats_enabled(true);
    auto result = lua.do_string(R"(
        SetFocusArmy(3)
        focus_army = GetFocusArmy()
    )");
    REQUIRE(result.ok());

    lua_State* L = lua.raw();
    lua_getglobal(L, "focus_army");
    double focus_army = lua_isnumber(L, -1) ? lua_tonumber(L, -1) : 0.0;
    lua_pop(L, 1);

    REQUIRE(focus_army == 3.0);
}

TEST_CASE("Which army may be on the screen", "[frontend][lua]") {
    osc::lua::LuaState lua;
    osc::sim::SimState sim(lua.raw(), nullptr);
    osc::ui::UIControlRegistry ui_registry;
    osc::lua::register_moho_bindings(lua, sim);
    osc::lua::register_ui_bindings(lua, ui_registry);
    for (const char* name : {"ARMY_1", "ARMY_2", "ARMY_3"}) sim.add_army(name, name);
    sim.set_players(1); // ARMY_1 is the player's, and the others are computers
    for (size_t i = 0; i < 3; ++i) sim.army_at(i)->set_command_sources(i == 0 ? 1 : 0);

    // By the console, from 0, as the score panel does it, and by the function, from 1. What is on the
    // screen then, from 1.
    const auto after = [&](const std::string& call) {
        REQUIRE(lua.do_string(call).ok());
        lua_State* L = lua.raw();
        REQUIRE(lua.do_string("return GetFocusArmy()").ok());
        const int army = static_cast<int>(lua_tonumber(L, -1));
        lua_settop(L, 0);
        return army;
    };
    REQUIRE(after("") == 1);
    SECTION("a player looks at their own only") {
        CHECK(after("ConExecute('SetFocusArmy 1')") == 1);
        CHECK(after("ConExecute('SetFocusArmy -1')") == 1);
        CHECK(after("SetFocusArmy(3)") == 1);
        CHECK(after("SetFocusArmy(-1)") == 1);
    }
    const auto anybody = [&] {
        CHECK(after("ConExecute('SetFocusArmy 1')") == 2);
        CHECK(after("ConExecute('SetFocusArmy -1')") == -1);
        CHECK(after("SetFocusArmy(3)") == 3);
        CHECK(after("SetFocusArmy(-1)") == -1);
        CHECK(after("ConExecute('SetFocusArmy 0')") == 1);
        CHECK(after("ConExecute('SetFocusArmy 3')") == 1); // there are three
        CHECK(after("ConExecute('SetFocusArmy')") == 1);
        CHECK_FALSE(lua.do_string("SetFocusArmy(0)").ok());
        CHECK_FALSE(lua.do_string("SetFocusArmy(4)").ok());
    };
    SECTION("who watches a replay, at any") {
        sim.set_local_source(osc::sim::kNoSource);
        anybody();
    }
    SECTION("so with cheats") {
        sim.set_cheats_enabled(true);
        anybody();
    }
    SECTION("and when the game is over") {
        sim.set_game_ended(true);
        anybody();
    }
}

TEST_CASE("The interface asks how armies stand by number or name, and an army that is not there is an error",
          "[frontend][lua]") {
    osc::lua::LuaState lua;
    osc::sim::SimState sim(lua.raw(), nullptr);
    osc::ui::UIControlRegistry ui_registry;
    osc::lua::register_moho_bindings(lua, sim);
    osc::lua::register_ui_bindings(lua, ui_registry);
    for (const char* name : {"ARMY_1", "ARMY_2"}) sim.add_army(name, name);
    sim.set_alliance(0, 1, osc::sim::Alliance::Enemy);
    CHECK(lua.do_string("assert(IsEnemy(1, 2) and not IsAlly(1, 2) and not IsNeutral(2, 1))").ok());
    CHECK(lua.do_string("assert(IsEnemy('army_1', 'ARMY_2'))").ok());
    // Who only looks on has the focus army -1.
    for (const char* call : {"IsAlly(-1, 1)", "IsEnemy(1, 0)", "IsNeutral(1, 3)", "IsAlly('ARMY_9', 1)"})
        CHECK_FALSE(lua.do_string(call).ok());
}

TEST_CASE("UI focus army preserves observer mode", "[frontend][lua]") {
    osc::lua::LuaState lua;
    osc::sim::SimState sim(lua.raw(), nullptr);
    sim.set_cheats_enabled(true);
    osc::ui::UIControlRegistry ui_registry;

    osc::lua::register_moho_bindings(lua, sim);
    osc::lua::register_ui_bindings(lua, ui_registry);

    auto result = lua.do_string(R"(
        SetFocusArmy(-1)
        focus_army = GetFocusArmy()
    )");
    REQUIRE(result.ok());

    lua_State* L = lua.raw();
    lua_getglobal(L, "focus_army");
    double focus_army = lua_isnumber(L, -1) ? lua_tonumber(L, -1) : 0.0;
    lua_pop(L, 1);

    REQUIRE(focus_army == -1.0);
}

TEST_CASE("SessionManager slot configs override AI and setup defaults", "[session][config]") {
    osc::lua::SessionManager mgr;

    std::vector<osc::lua::ArmySlotConfig> slots(2);
    slots[0].configured = true;
    slots[0].human = true;
    slots[0].faction = 3;
    slots[0].team = 2;
    slots[0].slot = 4;
    slots[0].player_color = 6;
    slots[0].army_color = 7;

    slots[1].configured = true;
    slots[1].human = false;
    slots[1].faction = 2;
    slots[1].team = 2;
    slots[1].slot = 1;
    slots[1].ai_personality = "rushcheat";

    mgr.set_army_slot_configs(slots);

    REQUIRE_FALSE(mgr.is_ai_army(0));
    REQUIRE(mgr.is_ai_army(1));

    auto first = mgr.slot_config_for_army(0);
    REQUIRE(first != nullptr);
    REQUIRE(first->faction == 3);
    REQUIRE(first->team == 2);
    REQUIRE(first->slot == 4);
    REQUIRE(first->player_color == 6);
    REQUIRE(first->army_color == 7);

    auto second = mgr.slot_config_for_army(1);
    REQUIRE(second != nullptr);
    REQUIRE(second->ai_personality == "rushcheat");
}

TEST_CASE("SessionManager is_ai_army ORs slot configs with the explicit AI list",
          "[session][config]") {
    osc::lua::SessionManager mgr;

    // The slot says human and the list says AI: the list counts.
    std::vector<osc::lua::ArmySlotConfig> slots(2);
    slots[0].configured = true;
    slots[0].human = true;
    slots[1].configured = true;
    slots[1].human = true;

    mgr.set_army_slot_configs(slots);
    mgr.set_ai_armies({0, 1});

    REQUIRE(mgr.is_ai_army(0));
    REQUIRE(mgr.is_ai_army(1));

    // Not in the list, and the slot says human.
    osc::lua::SessionManager mgr2;
    mgr2.set_army_slot_configs(slots);
    REQUIRE_FALSE(mgr2.is_ai_army(0));
    REQUIRE_FALSE(mgr2.is_ai_army(1));
}

TEST_CASE("SessionManager applies lobby game option overrides", "[session][config]") {
    osc::lua::LuaState lua;
    osc::sim::SimState sim(lua.raw(), nullptr);
    osc::lua::SessionManager mgr;
    osc::lua::ScenarioMetadata meta;

    auto setup = lua.do_string("ScenarioInfo = {}");
    REQUIRE(setup.ok());

    osc::lua::GameOptionsConfig options;
    options.configured = true;
    options.set_string("Victory", "sandbox");
    options.set_string("FogOfWar", "none");
    options.set_number("UnitCap", 750);
    options.set_string("PrebuiltUnits", "On");
    options.set_bool("CheatsEnabled", true);
    options.set_number("CheatMult", 3.5);
    options.set_number("BuildMult", 4.25);
    options.restricted_categories = {"NUKE", "EXPERIMENTAL"};
    mgr.set_game_options(options);

    auto result = mgr.start_session(lua, osc::vfs::VirtualFileSystem{}, sim, meta);
    REQUIRE(result.ok());

    auto check_string = [&](const char* key) {
        lua_getglobal(lua.raw(), "ScenarioInfo");
        lua_pushstring(lua.raw(), "Options");
        lua_rawget(lua.raw(), -2);
        lua_pushstring(lua.raw(), key);
        lua_rawget(lua.raw(), -2);
        std::string value = lua_type(lua.raw(), -1) == LUA_TSTRING
            ? lua_tostring(lua.raw(), -1)
            : "";
        lua_pop(lua.raw(), 3);
        return value;
    };

    auto check_number = [&](const char* key) {
        lua_getglobal(lua.raw(), "ScenarioInfo");
        lua_pushstring(lua.raw(), "Options");
        lua_rawget(lua.raw(), -2);
        lua_pushstring(lua.raw(), key);
        lua_rawget(lua.raw(), -2);
        double value = lua_isnumber(lua.raw(), -1) ? lua_tonumber(lua.raw(), -1) : 0.0;
        lua_pop(lua.raw(), 3);
        return value;
    };

    auto check_bool = [&](const char* key) {
        lua_getglobal(lua.raw(), "ScenarioInfo");
        lua_pushstring(lua.raw(), "Options");
        lua_rawget(lua.raw(), -2);
        lua_pushstring(lua.raw(), key);
        lua_rawget(lua.raw(), -2);
        bool value = lua_toboolean(lua.raw(), -1) != 0;
        lua_pop(lua.raw(), 3);
        return value;
    };

    CHECK(check_string("Victory") == "sandbox");
    CHECK(check_string("FogOfWar") == "none");
    CHECK(check_string("PrebuiltUnits") == "On");
    CHECK(check_number("UnitCap") == 750);
    CHECK(check_bool("CheatsEnabled"));
    CHECK(check_number("CheatMult") == 3.5);
    CHECK(check_number("BuildMult") == 4.25);

    lua_getglobal(lua.raw(), "ScenarioInfo");
    lua_pushstring(lua.raw(), "Options");
    lua_rawget(lua.raw(), -2);
    lua_pushstring(lua.raw(), "RestrictedCategories");
    lua_rawget(lua.raw(), -2);
    lua_rawgeti(lua.raw(), -1, 1);
    CHECK(std::string(lua_tostring(lua.raw(), -1)) == "NUKE");
    lua_pop(lua.raw(), 1);
    lua_rawgeti(lua.raw(), -1, 2);
    CHECK(std::string(lua_tostring(lua.raw(), -1)) == "EXPERIMENTAL");
    lua_pop(lua.raw(), 4);
}

TEST_CASE("SessionManager seeds native lobby build rules", "[session][rules]") {
    osc::lua::LuaState lua;
    osc::sim::SimState sim(lua.raw(), nullptr);
    osc::lua::SessionManager mgr;
    osc::lua::ScenarioMetadata meta;
    meta.armies = {"ARMY_1", "ARMY_2"};
    sim.add_army("ARMY_1", "ARMY_1");
    sim.add_army("ARMY_2", "ARMY_2");

    auto setup = lua.do_string("ScenarioInfo = {}");
    REQUIRE(setup.ok());

    osc::lua::GameOptionsConfig options;
    options.configured = true;
    options.set_number("UnitCap", 42);
    options.restricted_categories = {"NUKE", "EXPERIMENTAL"};
    mgr.set_game_options(options);

    auto result = mgr.start_session(lua, osc::vfs::VirtualFileSystem{}, sim, meta);
    REQUIRE(result.ok());

    // The lobbies of both games give it as text.
    options.values.clear();
    options.set_string("UnitCap", "42");
    osc::sim::SimState as_text(lua.raw(), nullptr);
    as_text.add_army("ARMY_1", "ARMY_1");
    as_text.add_army("ARMY_2", "ARMY_2");
    mgr.set_game_options(options);
    REQUIRE(mgr.start_session(lua, osc::vfs::VirtualFileSystem{}, as_text, meta).ok());
    CHECK(as_text.get_army(0)->unit_cap() == 42);

    for (int army = 0; army < 2; ++army) {
        auto* brain = sim.get_army(army);
        REQUIRE(brain != nullptr);
        CHECK(brain->unit_cap() == 42);
        CHECK(brain->build_restrictions().restricts_expression("NUKE"));
        CHECK(brain->build_restrictions().restricts_expression(
            "EXPERIMENTAL"));
    }
}

TEST_CASE("GameOptions parser preserves lobby scalar values and restrictions", "[session][config]") {
    osc::lua::LuaState lua;
    auto setup = lua.do_string(R"(
        options = {
            ScenarioFile = '/maps/example/example_scenario.lua',
            Victory = 'sandbox',
            UnitCap = 500,
            CheatsEnabled = true,
            CheatMult = 2.75,
            RestrictedCategories = {'NUKE', 'EXPERIMENTAL'},
        }
    )");
    REQUIRE(setup.ok());

    lua_getglobal(lua.raw(), "options");
    auto options = osc::lua::read_game_options(lua.raw(), lua_gettop(lua.raw()));
    lua_pop(lua.raw(), 1);

    REQUIRE(options.configured);
    REQUIRE(options.restricted_categories.size() == 2);
    CHECK(options.restricted_categories[0] == "NUKE");
    CHECK(options.restricted_categories[1] == "EXPERIMENTAL");

    bool saw_victory = false;
    bool saw_unit_cap = false;
    bool saw_cheats = false;
    bool saw_cheat_mult = false;
    bool saw_scenario = false;
    for (const auto& [key, value] : options.values) {
        if (key == "Victory") {
            saw_victory = value.type == osc::lua::GameOptionValue::Type::String &&
                          value.string_value == "sandbox";
        } else if (key == "UnitCap") {
            saw_unit_cap = value.type == osc::lua::GameOptionValue::Type::Number &&
                           value.number_value == 500;
        } else if (key == "CheatsEnabled") {
            saw_cheats = value.type == osc::lua::GameOptionValue::Type::Boolean &&
                         value.bool_value;
        } else if (key == "CheatMult") {
            saw_cheat_mult = value.type == osc::lua::GameOptionValue::Type::Number &&
                             value.number_value == 2.75;
        } else if (key == "ScenarioFile") {
            saw_scenario = true;
        }
    }

    CHECK(saw_victory);
    CHECK(saw_unit_cap);
    CHECK(saw_cheats);
    CHECK(saw_cheat_mult);
    CHECK_FALSE(saw_scenario);
}

TEST_CASE("FindPlaceToBuild answers the nearest free place of the template",
          "[placement][ai]") {
    osc::lua::LuaState lua;
    osc::sim::SimState sim(lua.raw(), nullptr);
    sim.set_terrain(std::make_unique<osc::map::Terrain>(
        osc::map::Heightmap(256, 256, 0.1f, std::vector<osc::u16>(257 * 257, 0)), 0.0f, false));
    osc::lua::register_moho_bindings(lua, sim);
    auto& brain = sim.add_army("ARMY_1", "ARMY_1");
    brain.set_start_position({200.5f, 0.0f, 250.5f}); // near the south edge

    lua_State* L = lua.raw();
    lua_newtable(L);
    lua_pushstring(L, "_c_object");
    lua_pushlightuserdata(L, &brain);
    lua_rawset(L, -3);
    lua_pushvalue(L, -1);
    brain.set_lua_table_ref(luaL_ref(L, LUA_REGISTRYINDEX));
    lua_setglobal(L, "brain");
    REQUIRE(lua.do_string(R"(
        setmetatable(brain, {__index = moho.aibrain_methods})
        __blueprints = {
            -- an 8 by 8 skirt round a footprint of 5
            factory = { Categories = {'STRUCTURE'}, Footprint = {SizeX = 5, SizeZ = 5},
                Physics = { BuildOnLayerCaps = {LAYER_Land = true}, SkirtSizeX = 8, SkirtSizeZ = 8,
                            SkirtOffsetX = -1.5, SkirtOffsetZ = -1.5 } },
        }
        template = {
            { {'Wall'}, {0, 0, 0} },
            { {'T1AirFactory', 't1landfactory'},
              {-30, 0, 0}, {0, 20, 0}, {-12, 0, 0}, {-16, 0, 0}, {-19, 0, 0}, {0, -40, 0} },
        }
        function find(x, z)
            local at = brain:FindPlaceToBuild('T1LandFactory', 'factory', template, true, nil, nil, x, z)
            return at and at[1] .. ',' .. at[2] or 'none'
        end
    )").ok());
    const auto find = [&](const char* args) {
        const auto r = lua.do_string(std::string("answer = find(") + args + ")");
        REQUIRE(r.ok());
        lua_getglobal(L, "answer");
        const std::string s = lua_tostring(L, -1);
        lua_pop(L, 1);
        return s;
    };
    const auto build = [&](float x, float z) {
        auto unit = std::make_unique<osc::sim::Unit>();
        unit->set_blueprint_id("factory");
        unit->set_army(0);
        unit->add_category("STRUCTURE");
        unit->set_footprint_size(5, 5);
        unit->set_skirt(8, 8, -1.5f, -1.5f);
        unit->set_position({x, 0, z});
        sim.entity_registry().register_entity(std::move(unit));
    };
    // The order of the template does not count, only how near a place is.
    CHECK(find("") == "-12,0");
    CHECK(find("") == "-12,0"); // and asking does not use it up
    CHECK(find("100.5, 100.5") == "-12,0");
    // The next one is 4 off, the one after that 7: their skirts would overlap.
    build(188.5f, 250.5f);
    CHECK(find("") == "-30,0");
    build(170.5f, 250.5f);
    // {0, 20} would stand off the map.
    CHECK(find("") == "0,-40");
    build(200.5f, 210.5f);
    CHECK(find("") == "none");
    // Skirts may touch: 8 apart.
    REQUIRE(lua.do_string("table.insert(template[2], {-20, 0, 0})").ok());
    CHECK(find("") == "-20,0");
    CHECK_FALSE(lua.do_string("brain:FindPlaceToBuild('T1LandFactory', 'factory', nil, true, nil)").ok());
}

TEST_CASE("start_build snaps the build site to terrain height",
          "[placement][y]") {
    osc::lua::LuaState lua;
    osc::sim::SimState sim(lua.raw(), nullptr);
    osc::lua::register_moho_bindings(lua, sim);
    osc::lua::register_sim_bindings(lua, sim);

    osc::map::Heightmap hm(256, 256, 0.0078125f,
                           std::vector<osc::u16>(257 * 257, 3200));
    sim.set_terrain(
        std::make_unique<osc::map::Terrain>(std::move(hm), 17.5f, true));
    sim.add_army("ARMY_1", "ARMY_1");

    auto cr = lua.do_string(
        "build_unit_id = CreateUnit('uel0001', 1, 50.0, 25.0, 50.0, 0, 0, 0, 1)._entity_id\n"
        "return true");
    if (!cr) INFO(cr.error().message);
    REQUIRE(cr.ok());

    lua_State* L = lua.raw();
    lua_getglobal(L, "build_unit_id");
    REQUIRE(lua_isnumber(L, -1));
    osc::u32 builder_id = static_cast<osc::u32>(lua_tonumber(L, -1));
    lua_pop(L, 1);
    auto* builder_e = sim.entity_registry().find(builder_id);
    REQUIRE(builder_e != nullptr);
    REQUIRE(builder_e->is_unit());
    auto* builder = static_cast<osc::sim::Unit*>(builder_e);

    // On the ground: at 25 and not at 0.
    osc::sim::UnitCommand cmd;
    cmd.type = osc::sim::CommandType::BuildMobile;
    cmd.target_pos = {80.0f, 0.0f, 80.0f};
    cmd.blueprint_id = "ueb1101";
    REQUIRE(builder->start_build(cmd, sim.entity_registry(), L));

    auto* target = sim.entity_registry().find(builder->build_target_id());
    REQUIRE(target != nullptr);
    REQUIRE(target->position().y == Catch::Approx(25.0f).margin(0.01));
    REQUIRE(target->position().y > 17.5f); // not "underwater"
}

TEST_CASE("amphibious layer follows terrain height, not unit Y",
          "[placement][y]") {
    // A commander on high ground is on Land, and in the hollow under the water on Water.
    osc::lua::LuaState lua;
    osc::sim::SimState sim(lua.raw(), nullptr);
    osc::lua::register_moho_bindings(lua, sim);
    osc::lua::register_sim_bindings(lua, sim);

    // Plateau at 18.2 (raw ~2330), water at 17.5
    osc::map::Heightmap hm(256, 256, 0.0078125f,
                           std::vector<osc::u16>(257 * 257, 2330));
    sim.set_terrain(
        std::make_unique<osc::map::Terrain>(std::move(hm), 17.5f, true));
    sim.add_army("ARMY_1", "ARMY_1");

    auto cr = lua.do_string(
        "acu_id = CreateUnit('uel0001', 1, 50.0, 18.2, 50.0, 0, 0, 0, 1)._entity_id\n"
        "return true");
    if (!cr) INFO(cr.error().message);
    REQUIRE(cr.ok());

    lua_State* L = lua.raw();
    lua_getglobal(L, "acu_id");
    REQUIRE(lua_isnumber(L, -1));
    auto* acu_e = sim.entity_registry().find(
        static_cast<osc::u32>(lua_tonumber(L, -1)));
    lua_pop(L, 1);
    REQUIRE(acu_e != nullptr);
    auto* acu = static_cast<osc::sim::Unit*>(acu_e);
    acu->set_motion_type("RULEUMT_Amphibious"); // no blueprint store in test

    // One tick: 18.2 is above the water.
    osc::sim::SimContext ctx{sim.entity_registry(), L, sim.terrain(),
                             nullptr, nullptr, nullptr, &sim};
    one_tick(*acu, 0.1, ctx);
    REQUIRE(acu->layer() == "Land");
}

// IssueMove returns an order, and IsCommandDone says when it is over. Vanilla's factories wait
// for that (RolloffBody in defaultunits.lua) before they build the next unit.
TEST_CASE("IssueMove returns a command that IsCommandDone can retire",
          "[command][rolloff]") {
    osc::lua::LuaState lua;
    osc::sim::SimState sim(lua.raw(), nullptr);
    osc::lua::register_moho_bindings(lua, sim);
    osc::lua::register_sim_bindings(lua, sim);

    osc::map::Heightmap hm(256, 256, 0.0078125f,
                           std::vector<osc::u16>(257 * 257, 3200));
    sim.set_terrain(
        std::make_unique<osc::map::Terrain>(std::move(hm), 17.5f, true));
    sim.add_army("ARMY_1", "ARMY_1");

    // Without files nobody says that it can walk.
    REQUIRE(lua.do_string("u = CreateUnit('uel0001', 1, 50, 25, 50, 0, 0, 0, 1)").ok());
    auto* unit = static_cast<osc::sim::Unit*>(
        sim.entity_registry().find(sim.entity_registry().ordered_ids().front()));
    unit->set_motion_type("RULEUMT_Land");
    unit->add_command_cap("RULEUCC_Move");
    auto r = lua.do_string(R"(
        cmd = IssueMove({u}, {200.0, 25.0, 200.0})
        -- The script only waits if there is an order.
        assert(cmd, 'IssueMove must return a command')
        assert(not IsCommandDone(cmd),
               'a just-issued move must not report itself done')
        return true
    )");
    if (!r) INFO(r.error().message);
    REQUIRE(r.ok());

    // Taken off its list, as in a match.
    lua_State* L = lua.raw();
    sim.entity_registry().for_each([](osc::sim::Entity& e) {
        if (e.is_unit()) static_cast<osc::sim::Unit&>(e).clear_commands();
    });
    auto r2 = lua.do_string(
        "assert(IsCommandDone(cmd), 'a retired move must report done')\n"
        "return true");
    if (!r2) INFO(r2.error().message);
    REQUIRE(r2.ok());
    (void)L;
}

TEST_CASE("IsCommandDone treats an unknown command as done, never as busy",
          "[command][rolloff]") {
    // An order that nobody knows is over, or the factory would wait for ever.
    osc::lua::LuaState lua;
    osc::sim::SimState sim(lua.raw(), nullptr);
    osc::lua::register_moho_bindings(lua, sim);
    osc::lua::register_sim_bindings(lua, sim);

    auto r = lua.do_string(R"(
        assert(IsCommandDone(999999), 'unknown id must read as done')
        assert(IsCommandDone(0), 'zero must read as done')
        assert(IsCommandDone(nil), 'nil must read as done')
        return true
    )");
    if (!r) INFO(r.error().message);
    REQUIRE(r.ok());
}

// Unit:CanPathTo asks by the unit's own footprint, as the route does. FAF's engineers cross
// water, and without a yes here the AI does not send them at all.
TEST_CASE("CanPathTo lets an amphibious unit cross water",
          "[pathfinding][amphibious]") {
    osc::lua::LuaState lua;
    osc::sim::SimState sim(lua.raw(), nullptr);

    // Land, a hollow under the water, land. The ground goes down slowly, because nobody could
    // walk down a cliff.
    const osc::u32 kMap = 64;
    const osc::u16 kLand = 1200, kBed = 900;
    std::vector<osc::u16> hm((kMap + 1) * (kMap + 1), kLand);
    auto height_at_x = [&](osc::u32 x) -> osc::u16 {
        if (x >= 28 && x <= 36) return kBed;            // channel floor
        if (x >= 24 && x < 28)                          // west ramp
            return static_cast<osc::u16>(kLand - (kLand - kBed) * (x - 23) / 5);
        if (x > 36 && x <= 40)                          // east ramp
            return static_cast<osc::u16>(kBed + (kLand - kBed) * (x - 36) / 5);
        return kLand;
    };
    for (osc::u32 z = 0; z <= kMap; ++z)
        for (osc::u32 x = 0; x <= kMap; ++x)
            hm[z * (kMap + 1) + x] = height_at_x(x);
    osc::map::Heightmap heights(kMap, kMap, 1.0f / 128.0f, hm);
    // Water level above the channel floor but below the banks.
    sim.set_terrain(std::make_unique<osc::map::Terrain>(
        std::move(heights), 1000.0f / 128.0f, /*has_water=*/true));
    sim.build_pathfinding_grid();
    REQUIRE(sim.pathfinding_grid() != nullptr);
    osc::lua::register_moho_bindings(lua, sim);

    auto make = [&](const char* motion_type, const char* global) {
        auto u = std::make_unique<osc::sim::Unit>();
        u->set_army(0);
        u->set_position({8.0f, 0.0f, 32.0f});
        u->set_layer("Land");
        u->set_motion_type(motion_type);
        // As in the game's footprints.lua.
        const auto layers = osc::map::walked_layers(motion_type);
        const bool wades = (layers & osc::map::kLayerWater) != 0;
        u->set_ground_needs(layers, 0.75f, wades ? 0.1f : 0.0f, wades ? 1.0f : 0.05f);
        auto id = sim.entity_registry().register_entity(std::move(u));
        auto* raw = static_cast<osc::sim::Unit*>(sim.entity_registry().find(id));
        lua_State* L = lua.raw();
        lua_newtable(L);
        lua_pushstring(L, "_c_object");
        lua_pushlightuserdata(L, raw);
        lua_rawset(L, -3);
        lua_pushvalue(L, -1);
        raw->set_lua_table_ref(luaL_ref(L, LUA_REGISTRYINDEX));
        lua_setglobal(L, global);
        auto r = lua.do_string(
            std::string("setmetatable(") + global +
            ", {__index = moho.unit_methods})\nreturn true");
        REQUIRE(r.ok());
    };

    make("RULEUMT_AmphibiousFloating", "amphib");
    make("RULEUMT_Land", "walker");

    // The engineer can cross, and the tank cannot.
    auto r = lua.do_string(R"(
        local dest = {56, 0, 32}
        local amphib_ok = amphib:CanPathTo(dest)
        local walker_ok = walker:CanPathTo(dest)
        return { amphib_ok, walker_ok }
    )");
    REQUIRE(r.ok());

    lua_State* L = lua.raw();
    lua_getglobal(L, "amphib");
    lua_pushstring(L, "CanPathTo");
    lua_gettable(L, -2);
    REQUIRE(lua_isfunction(L, -1));
    lua_pop(L, 2);

    // The first question begins the work, and the ticks finish it.
    for (int t = 0; t < 40; ++t) sim.pathfinder()->tick();

    auto ask = [&](const char* who) {
        auto res = lua.do_string(std::string("local ok = ") + who +
                                 ":CanPathTo({56, 0, 32}); return ok");
        REQUIRE(res.ok());
        lua_State* S = lua.raw();
        bool v = lua_toboolean(S, -1) != 0;
        lua_pop(S, 1);
        return v;
    };

    // The engineer.
    CHECK(ask("amphib"));
    // And still not the tank.
    CHECK_FALSE(ask("walker"));
}

// An aircraft that falls tells its script when it is down (OnImpact), with 'Terrain' or
// 'Water'. Only that starts its end in FAF; without it the unit would stay for ever.
namespace {

struct BallisticFixture {
    osc::lua::LuaState lua;
    osc::sim::SimState sim{lua.raw(), nullptr};

    BallisticFixture(osc::u16 raw_height, osc::f32 water_elev) {
        osc::lua::register_moho_bindings(lua, sim);
        osc::lua::register_sim_bindings(lua, sim);
        // Kill() asks the script first, and there is none here.
        REQUIRE(lua.do_string(
            "moho.unit_methods.CheckCanBeKilled = function() return true end").ok());
        osc::map::Heightmap hm(256, 256, 0.0078125f,
                               std::vector<osc::u16>(257 * 257, raw_height));
        sim.set_terrain(
            std::make_unique<osc::map::Terrain>(std::move(hm), water_elev, true));
        sim.add_army("ARMY_1", "ARMY_1");
    }

    /// An aircraft in the air that is shot down.
    osc::sim::Unit* spawn_falling(osc::f32 y) {
        auto r = lua.do_string(
            "plane = CreateUnit('uea0102', 1, 50.0, 60.0, 50.0, 0, 0, 0, 1)\n"
            "return true");
        if (!r) INFO(r.error().message);
        REQUIRE(r.ok());
        lua_State* L = lua.raw();
        lua_getglobal(L, "plane");
        lua_pushstring(L, "_entity_id");
        lua_gettable(L, -2);
        auto id = static_cast<osc::u32>(lua_tonumber(L, -1));
        lua_pop(L, 2);
        auto* e = sim.entity_registry().find(id);
        REQUIRE(e != nullptr);
        REQUIRE(e->is_unit());
        auto* u = static_cast<osc::sim::Unit*>(e);
        u->set_layer("Air");
        u->set_position({50.0f, y, 50.0f});
        u->set_motion_type("RULEUMT_Air");
        u->mark_killed();
        u->set_motion_ballistic(true);
        return u;
    }

    /// Until it is down. Returns the ticks.
    int fall(osc::sim::Unit* u, int max_ticks = 600) {
        lua_State* L = lua.raw();
        osc::sim::SimContext ctx{sim.entity_registry(), L, sim.terrain(),
                                 nullptr, nullptr, nullptr, &sim};
        int n = 0;
        for (; n < max_ticks; ++n) {
            one_tick(*u, 0.1, ctx);
            if (!u->motion_ballistic()) break;
        }
        return n;
    }

    void tick(osc::sim::Unit* u, int n) {
        lua_State* L = lua.raw();
        osc::sim::SimContext ctx{sim.entity_registry(), L, sim.terrain(),
                                 nullptr, nullptr, nullptr, &sim};
        for (int i = 0; i < n; ++i) one_tick(*u, 0.1, ctx);
    }
};

/// Its script, which counts.
void install_recorder(osc::lua::LuaState& lua) {
    auto r = lua.do_string(R"(
        impact_with = nil
        impact_count = 0
        plane.OnImpact = function(self, with)
            impact_with = with
            impact_count = impact_count + 1
        end
        return true
    )");
    REQUIRE(r.ok());
}

std::string recorded_with(osc::lua::LuaState& lua) {
    lua_State* L = lua.raw();
    lua_getglobal(L, "impact_with");
    std::string v = lua_isstring(L, -1) ? lua_tostring(L, -1) : "<nil>";
    lua_pop(L, 1);
    return v;
}

int recorded_count(osc::lua::LuaState& lua) {
    lua_State* L = lua.raw();
    lua_getglobal(L, "impact_count");
    int v = static_cast<int>(lua_tonumber(L, -1));
    lua_pop(L, 1);
    return v;
}

} // namespace

TEST_CASE("a crashing plane dispatches OnImpact('Terrain') exactly once",
          "[air][crash][onimpact]") {
    // Terrain at 25.0 (raw 3200), water at 17.5 — dry land.
    BallisticFixture fx(3200, 17.5f);
    auto* plane = fx.spawn_falling(60.0f);
    install_recorder(fx.lua);

    const int ticks = fx.fall(plane);
    CHECK(ticks < 600);                 // it actually landed
    CHECK_FALSE(plane->motion_ballistic());
    CHECK(plane->position().y == Catch::Approx(25.0f).margin(0.01));

    // It was told.
    CHECK(recorded_count(fx.lua) == 1);
    CHECK(recorded_with(fx.lua) == "Terrain");

    // Once, and not again later.
    fx.tick(plane, 20);
    CHECK(recorded_count(fx.lua) == 1);
}

TEST_CASE("a plane that hits water is told 'Water', not 'Terrain'",
          "[air][crash][onimpact]") {
    // It meets the water first, at 17.5, and the ground is at 10. FAF's script needs to hear
    // 'Water'.
    BallisticFixture fx(1280, 17.5f);
    auto* plane = fx.spawn_falling(60.0f);
    install_recorder(fx.lua);

    fx.fall(plane);
    CHECK_FALSE(plane->motion_ballistic());
    CHECK(plane->position().y == Catch::Approx(17.5f).margin(0.01));
    CHECK(recorded_count(fx.lua) == 1);
    CHECK(recorded_with(fx.lua) == "Water");
}

TEST_CASE("no OnImpact handler still tears the unit down",
          "[air][crash][onimpact]") {
    // Without a script the engine takes it away itself.
    BallisticFixture fx(3200, 17.5f);
    auto* plane = fx.spawn_falling(60.0f);
    auto r = fx.lua.do_string("plane.OnImpact = nil\nreturn true");
    REQUIRE(r.ok());
    REQUIRE_FALSE(plane->destroyed());

    fx.fall(plane);
    CHECK(plane->destroyed());
}

// An empty tank does not kill an aircraft. The engine calls OnRunOutOfFuel and OnGotFuel, and
// the scripts make it slower.
TEST_CASE("an empty tank dispatches OnRunOutOfFuel and does not kill",
          "[air][fuel][onimpact]") {
    BallisticFixture fx(3200, 17.5f);
    auto r0 = fx.lua.do_string(
        "plane = CreateUnit('uea0102', 1, 50.0, 40.0, 50.0, 0, 0, 0, 1)\n"
        "outoffuel = 0\n"
        "gotfuel = 0\n"
        "plane.OnRunOutOfFuel = function(self) outoffuel = outoffuel + 1 end\n"
        "plane.OnGotFuel = function(self) gotfuel = gotfuel + 1 end\n"
        "return true");
    if (!r0) INFO(r0.error().message);
    REQUIRE(r0.ok());

    lua_State* L = fx.lua.raw();
    lua_getglobal(L, "plane");
    lua_pushstring(L, "_entity_id");
    lua_gettable(L, -2);
    auto* e = fx.sim.entity_registry().find(
        static_cast<osc::u32>(lua_tonumber(L, -1)));
    lua_pop(L, 2);
    REQUIRE(e != nullptr);
    auto* plane = static_cast<osc::sim::Unit*>(e);
    // The way it moves says that it has fuel, not its layer: a tank in a transport is in the
    // air as well.
    plane->set_motion_type("RULEUMT_Air");
    plane->set_layer("Air");
    plane->set_fuel_use_time(1.0f);
    plane->set_fuel_ratio(0.15f); // ~1.5 ticks of fuel left
    plane->set_current_altitude(20.0f);
    plane->set_auto_land_time(100.0f); // this test exercises flight, not recharge

    auto count = [&](const char* g) {
        lua_State* S = fx.lua.raw();
        lua_getglobal(S, g);
        int v = static_cast<int>(lua_tonumber(S, -1));
        lua_pop(S, 1);
        return v;
    };

    fx.tick(plane, 10);

    // It is alive.
    CHECK_FALSE(plane->is_killed());
    CHECK_FALSE(plane->destroyed());
    CHECK(plane->fuel_ratio() == 0.0f);
    // Once, when it becomes empty, or the script would slow it down again and again.
    CHECK(count("outoffuel") == 1);
    CHECK(count("gotfuel") == 0);

    // And the other way round.
    plane->set_fuel_ratio(1.0f);
    fx.tick(plane, 1);
    CHECK(count("gotfuel") == 1);
    CHECK(count("outoffuel") == 1);
}

// -- What an army counts --
// By blueprint, and only when something happens to a unit: created, finished, destroyed. Each
// is checked by the sum and by the row of the blueprint. Two things that look wrong are
// retail's: a unit with a CapCost of 0 is never in Units_Active, and if it was built it stays
// in Units_BeingBuilt.
namespace {

using osc::sim::ArmyBrain;
using osc::sim::Unit;

/// Some blueprints with the CapCost that they have in the game. Walls that can be built have
/// 0.1, which counts.
struct StatBlueprints {
    osc::blueprints::BlueprintStore store;

    explicit StatBlueprints(lua_State* L) : store(L) {
        //            id         CapCost  mass  energy  category
        add(L, "ueb1103",   1.0,     360,  2400, "STRUCTURE"); // T1 mass ext
        add(L, "ueb1302",   1.0,    1980, 24000, "STRUCTURE"); // T2 mass ext
        add(L, "uel0001",   1.0,    5400, 92000, "COMMAND");   // ACU
        add(L, "uea0001",   0.0,       0,     0, "AIR");       // eng. drone
        add(L, "ueb5101",   0.1,      15,    30, "WALL");      // buildable wall
        add(L, "xec9001",   0.0,       0,     0, "BENIGN");    // civilian wall
    }

    void add(lua_State* L, const char* id, double cap_cost, double mass,
             double energy, const char* category) {
        lua_newtable(L);
        int bp = lua_gettop(L);

        lua_pushstring(L, "BlueprintId");
        lua_pushstring(L, id);
        lua_rawset(L, bp);

        lua_pushstring(L, "General");
        lua_newtable(L);
        lua_pushstring(L, "CapCost");
        lua_pushnumber(L, cap_cost);
        lua_rawset(L, -3);
        lua_rawset(L, bp);

        lua_pushstring(L, "Economy");
        lua_newtable(L);
        lua_pushstring(L, "BuildCostMass");
        lua_pushnumber(L, mass);
        lua_rawset(L, -3);
        lua_pushstring(L, "BuildCostEnergy");
        lua_pushnumber(L, energy);
        lua_rawset(L, -3);
        lua_pushstring(L, "BuildTime");
        lua_pushnumber(L, 10);
        lua_rawset(L, -3);
        lua_rawset(L, bp);

        lua_pushstring(L, "CategoriesHash");
        lua_newtable(L);
        lua_pushstring(L, category);
        lua_pushboolean(L, 1);
        lua_rawset(L, -3);
        lua_rawset(L, bp);

        store.register_blueprint(L, osc::blueprints::BlueprintType::Unit, bp);
        lua_pop(L, 1);
    }
};

struct StatFixture {
    osc::lua::LuaState lua;
    StatBlueprints bps{lua.raw()};
    osc::sim::SimState sim{lua.raw(), &bps.store};

    StatFixture() {
        osc::lua::register_moho_bindings(lua, sim);
        osc::lua::register_sim_bindings(lua, sim);
        // Kill() asks the script first, and there is none here.
        REQUIRE(lua.do_string(
            "moho.unit_methods.CheckCanBeKilled = function() return true end").ok());
        osc::map::Heightmap hm(256, 256, 0.0078125f,
                               std::vector<osc::u16>(257 * 257, 3200));
        sim.set_terrain(
            std::make_unique<osc::map::Terrain>(std::move(hm), 17.5f, true));
        sim.add_army("ARMY_1", "ARMY_1");
        sim.add_army("ARMY_2", "ARMY_2");
    }

    /// The unit of a global.
    Unit* unit_from_global(const char* global) {
        lua_State* L = lua.raw();
        lua_getglobal(L, global);
        REQUIRE(lua_istable(L, -1));
        lua_pushstring(L, "_entity_id");
        lua_gettable(L, -2);
        auto id = static_cast<osc::u32>(lua_tonumber(L, -1));
        lua_pop(L, 2);
        auto* e = sim.entity_registry().find(id);
        REQUIRE(e != nullptr);
        REQUIRE(e->is_unit());
        return static_cast<Unit*>(e);
    }

    /// By CreateUnit: finished at once.
    Unit* create_complete(const char* global, const char* bp, int army_1based,
                          osc::f32 x = 50.0f, osc::f32 z = 50.0f) {
        std::string src = std::string(global) + " = CreateUnit('" + bp + "', " +
                          std::to_string(army_1based) + ", " +
                          std::to_string(x) + ", 25.0, " + std::to_string(z) +
                          ", 0, 0, 0, 1)\nreturn true";
        auto r = lua.do_string(src.c_str());
        if (!r) INFO(r.error().message);
        REQUIRE(r.ok());
        return unit_from_global(global);
    }

    ArmyBrain& brain(int army_0based) {
        auto* b = sim.get_army(army_0based);
        REQUIRE(b != nullptr);
        return *b;
    }

    /// 0 if there is none, as in retail (Moho 0x10179324).
    double bp_stat(int army_0based, const char* bp, const char* stat) {
        const auto& rows = brain(army_0based).blueprint_stats();
        auto it = rows.find(bp);
        return it == rows.end() ? 0.0 : it->second.get(stat);
    }
    double total(int army_0based, const char* stat) {
        return brain(army_0based).blueprint_stat_total(stat);
    }

    /// By start_build, so that all happens as in a match.
    Unit* build(Unit& builder, const char* bp, osc::f32 x, osc::f32 z) {
        osc::sim::UnitCommand cmd;
        cmd.type = osc::sim::CommandType::BuildMobile;
        cmd.target_pos = {x, 0.0f, z};
        cmd.blueprint_id = bp;
        REQUIRE(builder.start_build(cmd, sim.entity_registry(), lua.raw()));
        auto* t = sim.entity_registry().find(builder.build_target_id());
        REQUIRE(t != nullptr);
        REQUIRE(t->is_unit());
        return static_cast<Unit*>(t);
    }

    void complete(Unit& builder) {
        builder.finish_build(sim.entity_registry(), lua.raw(), true, nullptr);
    }
    void cancel(Unit& builder) {
        builder.finish_build(sim.entity_registry(), lua.raw(), false, nullptr);
    }

    /// With its methods, as `brain`.
    void bind_brain_global() {
        lua_State* L = lua.raw();
        auto& b = brain(0);
        lua_newtable(L);
        lua_pushstring(L, "_c_object");
        lua_pushlightuserdata(L, &b);
        lua_rawset(L, -3);
        lua_pushvalue(L, -1);
        b.set_lua_table_ref(luaL_ref(L, LUA_REGISTRYINDEX));
        lua_setglobal(L, "brain");
        auto r = lua.do_string(
            "setmetatable(brain, {__index = moho.aibrain_methods})\n"
            "return true");
        REQUIRE(r.ok());
    }

    /// A number from one of them.
    double brain_call(const char* expr) {
        std::string src = std::string("__osc_r = brain:") + expr +
                          "\nreturn true";
        auto r = lua.do_string(src.c_str());
        if (!r) { UNSCOPED_INFO(r.error().message); }
        REQUIRE(r.ok());
        lua_State* L = lua.raw();
        lua_getglobal(L, "__osc_r");
        double v = lua_tonumber(L, -1);
        lua_pop(L, 1);
        return v;
    }
};

} // namespace

TEST_CASE("a unit created complete counts itself, without its costs",
          "[army][stats][units_active]") {
    StatFixture fx;
    CHECK(fx.total(0, "Units_Active") == 0);

    auto* acu = fx.create_complete("acu", "uel0001", 1);
    REQUIRE(acu != nullptr);

    // The row and the sum.
    CHECK(fx.bp_stat(0, "uel0001", "Units_Active") == 1);
    CHECK(fx.total(0, "Units_Active") == 1);
    CHECK(fx.bp_stat(0, "uel0001", "Units_History") == 1);
    // It was never being built.
    CHECK(fx.total(0, "Units_BeingBuilt") == 0);
    // Nobody has built it, so it adds nothing to that value (exe 0x006ad0be to 0x006ad1cc).
    CHECK(fx.brain(0).get_stat("Units_MassValue_Built") == 0.0);
    CHECK(fx.brain(0).get_stat("Units_EnergyValue_Built") == 0.0);
    CHECK(fx.total(1, "Units_Active") == 0);
}

TEST_CASE("CapCost == 0 excludes a unit from Units_Active",
          "[army][stats][capcost]") {
    StatFixture fx;
    // A drone of the UEF, with a CapCost of 0.
    auto* drone = fx.create_complete("drone", "uea0001", 1);
    REQUIRE(drone != nullptr);
    CHECK(drone->cap_cost() == 0.0f);
    CHECK_FALSE(drone->counts_towards_army_stats());

    CHECK(fx.total(0, "Units_Active") == 0);
    CHECK(fx.total(0, "Units_History") == 0);
    CHECK(fx.brain(0).get_stat("Units_MassValue_Built") == 0.0);
    // So taking it away subtracts nothing.
    CHECK(drone->stat_membership() == Unit::StatMembership::None);
    drone->destroy_through_lua(fx.lua.raw(), fx.sim.entity_registry());
    CHECK(fx.total(0, "Units_Active") == 0);
}

TEST_CASE("CapCost 0.1 still counts, the buildable walls are not free",
          "[army][stats][capcost]") {
    StatFixture fx;
    // A wall with 0.1 counts as one.
    auto* wall = fx.create_complete("wall", "ueb5101", 1);
    REQUIRE(wall != nullptr);
    CHECK(wall->cap_cost() == 0.1f);
    CHECK(wall->counts_towards_army_stats());
    CHECK(fx.bp_stat(0, "ueb5101", "Units_Active") == 1);
    CHECK(fx.total(0, "Units_Active") == 1);
}

TEST_CASE("a unit under construction counts as BeingBuilt, not Active",
          "[army][stats][units_beingbuilt]") {
    StatFixture fx;
    auto* acu = fx.create_complete("acu", "uel0001", 1);
    acu->set_build_rate(10.0f);

    auto* mex = fx.build(*acu, "ueb1103", 80.0f, 80.0f);
    REQUIRE(mex->is_being_built());

    CHECK(fx.bp_stat(0, "ueb1103", "Units_BeingBuilt") == 1);
    CHECK(fx.bp_stat(0, "ueb1103", "Units_Active") == 0);
    CHECK(fx.total(0, "Units_Active") == 1); // still just the ACU
    CHECK(mex->stat_membership() == Unit::StatMembership::BeingBuilt);
}

TEST_CASE("completing a build moves the unit BeingBuilt -> Active",
          "[army][stats][units_active]") {
    StatFixture fx;
    auto* acu = fx.create_complete("acu", "uel0001", 1);
    acu->set_build_rate(10.0f);
    auto* mex = fx.build(*acu, "ueb1103", 80.0f, 80.0f);
    const double mass_before = fx.brain(0).get_stat("Units_MassValue_Built");

    fx.complete(*acu);

    CHECK_FALSE(mex->is_being_built());
    CHECK(fx.bp_stat(0, "ueb1103", "Units_BeingBuilt") == 0);
    CHECK(fx.bp_stat(0, "ueb1103", "Units_Active") == 1);
    CHECK(fx.bp_stat(0, "ueb1103", "Units_History") == 1);
    CHECK(fx.total(0, "Units_Active") == 2); // ACU + mex
    CHECK(mex->stat_membership() == Unit::StatMembership::Active);
    // When it is finished, not when it is begun.
    CHECK(fx.brain(0).get_stat("Units_MassValue_Built") - mass_before == 360.0);
    // For the army and not for the blueprint (exe 0x006b0c62).
    CHECK(fx.bp_stat(0, "ueb1103", "Units_MassValue_Built") == 0);

    // Once, however often finish_build is called.
    fx.complete(*acu);
    CHECK(fx.bp_stat(0, "ueb1103", "Units_Active") == 1);
    CHECK(fx.bp_stat(0, "ueb1103", "Units_History") == 1);
}

TEST_CASE("a cancelled construction keeps counting until it is destroyed",
          "[army][stats][units_beingbuilt]") {
    // When the order is given up the building stays, unfinished, and is still counted. It goes
    // with the building (Moho 0x10286692).
    StatFixture fx;
    auto* acu = fx.create_complete("acu", "uel0001", 1);
    acu->set_build_rate(10.0f);
    auto* site = fx.build(*acu, "ueb1103", 80.0f, 80.0f);
    REQUIRE(fx.bp_stat(0, "ueb1103", "Units_BeingBuilt") == 1);

    fx.cancel(*acu);

    CHECK(acu->build_target_id() == 0);                      // order dropped
    CHECK(site->is_being_built());                           // site still there
    CHECK(fx.bp_stat(0, "ueb1103", "Units_BeingBuilt") == 1);
    CHECK(fx.bp_stat(0, "ueb1103", "Units_Active") == 0);

    site->destroy_through_lua(fx.lua.raw(), fx.sim.entity_registry());

    CHECK(fx.bp_stat(0, "ueb1103", "Units_BeingBuilt") == 0);
    CHECK(fx.bp_stat(0, "ueb1103", "Units_Active") == 0);
    // It was never counted as active, so History never moved either.
    CHECK(fx.bp_stat(0, "ueb1103", "Units_History") == 0);
    CHECK(fx.total(0, "Units_Active") == 1); // the ACU, untouched
}

TEST_CASE("a CapCost == 0 unit that completes LEAKS Units_BeingBuilt",
          "[army][stats][units_beingbuilt][retail-quirk]") {
    // As in retail: with a CapCost of 0 it is counted when it is begun (Moho 0x1028604d) and
    // never taken off again (0x1028970d).
    StatFixture fx;
    auto* acu = fx.create_complete("acu", "uel0001", 1);
    acu->set_build_rate(10.0f);
    auto* drone = fx.build(*acu, "uea0001", 80.0f, 80.0f);
    REQUIRE(fx.bp_stat(0, "uea0001", "Units_BeingBuilt") == 1);

    fx.complete(*acu);

    CHECK(fx.bp_stat(0, "uea0001", "Units_Active") == 0);    // gated out
    CHECK(fx.bp_stat(0, "uea0001", "Units_BeingBuilt") == 1); // THE LEAK
    CHECK(drone->stat_membership() == Unit::StatMembership::None);

    // Nor when it is destroyed.
    drone->destroy_through_lua(fx.lua.raw(), fx.sim.entity_registry());
    CHECK(fx.bp_stat(0, "uea0001", "Units_BeingBuilt") == 1);
}

TEST_CASE("leaving the sim by any path decrements Units_Active",
          "[army][stats][units_active]") {
    StatFixture fx;
    auto* mex = fx.create_complete("mex", "ueb1103", 1);
    REQUIRE(fx.total(0, "Units_Active") == 1);

    SECTION("killed but not yet destroyed still counts") {
        // It counts until it is gone and not only until it dies (Moho 0x102865f6). Its script
        // has an OnKilled, or it would be destroyed at once.
        REQUIRE(fx.lua.do_string(
                    "setmetatable(moho.unit_methods, "
                    "{__index = moho.entity_methods})\n"
                    "setmetatable(mex, {__index = moho.unit_methods})\n"
                    "mex.OnKilled = function(self) end\n"
                    "return true").ok());
        REQUIRE(osc::lua::kill_entity_through_lua(fx.lua.raw(), *mex));
        CHECK(mex->is_killed());
        CHECK_FALSE(mex->destroyed());
        CHECK(fx.total(0, "Units_Active") == 1);
        CHECK(fx.bp_stat(0, "ueb1103", "Units_Active") == 1);
    }

    SECTION("teardown decrements, and a second teardown is a no-op") {
        mex->destroy_through_lua(fx.lua.raw(), fx.sim.entity_registry());
        CHECK(fx.total(0, "Units_Active") == 0);
        CHECK(fx.bp_stat(0, "ueb1103", "Units_Active") == 0);
        CHECK(mex->stat_membership() == Unit::StatMembership::None);
        // This one never goes down.
        CHECK(fx.bp_stat(0, "ueb1103", "Units_History") == 1);
    }
}

TEST_CASE("a T1->T2 upgrade moves the row, not just the total",
          "[army][stats][upgrade]") {
    // An upgrade is a new unit, and the old one is destroyed: the sum stays, the rows change.
    StatFixture fx;
    auto* acu = fx.create_complete("acu", "uel0001", 1);
    acu->set_build_rate(10.0f);
    auto* t1 = fx.create_complete("t1", "ueb1103", 1, 60.0f, 60.0f);
    REQUIRE(fx.bp_stat(0, "ueb1103", "Units_Active") == 1);

    auto* t2 = fx.build(*acu, "ueb1302", 90.0f, 90.0f);
    fx.complete(*acu);
    t1->destroy_through_lua(fx.lua.raw(), fx.sim.entity_registry());

    CHECK(fx.bp_stat(0, "ueb1103", "Units_Active") == 0);
    CHECK(fx.bp_stat(0, "ueb1302", "Units_Active") == 1);
    CHECK(fx.total(0, "Units_Active") == 2); // ACU + T2
    // Both were built.
    CHECK(fx.bp_stat(0, "ueb1103", "Units_History") == 1);
    CHECK(fx.bp_stat(0, "ueb1302", "Units_History") == 1);
    CHECK(t2->stat_membership() == Unit::StatMembership::Active);
}

TEST_CASE("ChangeUnitArmy clones onto the new army, and the count follows",
          "[army][stats][transfer]") {
    // Given to another army it is a new unit there, and the old one is destroyed (Moho
    // 0x10315c00).
    StatFixture fx;
    auto* mex = fx.create_complete("mex", "ueb1103", 1);
    REQUIRE(fx.total(0, "Units_Active") == 1);
    const osc::u32 old_id = mex->entity_id();

    auto r = fx.lua.do_string("mex = ChangeUnitArmy(mex, 2)\nreturn true");
    if (!r) INFO(r.error().message);
    REQUIRE(r.ok());

    // Another one, on army 2. The old one goes when the tick is over.
    REQUIRE(fx.sim.entity_registry().find(old_id) != nullptr);
    CHECK(fx.sim.entity_registry().find(old_id)->destroyed());
    fx.sim.tick();
    auto* moved = fx.unit_from_global("mex");
    CHECK(moved->entity_id() != old_id);
    CHECK(moved->army() == 1); // 0-based
    CHECK(fx.sim.entity_registry().find(old_id) == nullptr);

    // And the count with it.
    CHECK(fx.bp_stat(0, "ueb1103", "Units_Active") == 0);
    CHECK(fx.bp_stat(1, "ueb1103", "Units_Active") == 1);
    CHECK(fx.total(0, "Units_Active") == 0);
    CHECK(fx.total(1, "Units_Active") == 1);
    // Both have had one.
    CHECK(fx.bp_stat(0, "ueb1103", "Units_History") == 1);
    CHECK(fx.bp_stat(1, "ueb1103", "Units_History") == 1);
    // And nobody has lost one.
    CHECK(fx.bp_stat(0, "ueb1103", "Units_Killed") == 0);

    // When the new one goes nothing is left.
    moved->destroy_through_lua(fx.lua.raw(), fx.sim.entity_registry());
    CHECK(fx.bp_stat(0, "ueb1103", "Units_Active") == 0);
    CHECK(fx.bp_stat(1, "ueb1103", "Units_Active") == 0);
}

TEST_CASE("vanilla refuses a commander; FAF permits one, "
          "because FAF's CommonArmy is built on transferring the ACU",
          "[army][stats][transfer][profile]") {
    // A commander cannot be given away in vanilla: retail refuses it (exe 0x00762da6). FAF's
    // program has that jump taken out (0x0075b816), and FAF's own scripts decide.
    struct ProfileGuard {
        osc::GameProfile saved = osc::game_profile();
        ~ProfileGuard() { osc::set_game_profile(saved); }
    } guard;

    for (const auto profile : {osc::GameProfile::VanillaExe,
                               osc::GameProfile::FafExe}) {
        osc::set_game_profile(profile);
        const bool faf = profile == osc::GameProfile::FafExe;
        SECTION(faf ? "faf permits, so CommonArmy can move the ACU"
                    : "vanilla refuses, and the unit is left exactly as it was") {
            StatFixture fx;
            auto* acu = fx.create_complete("acu", "uel0001", 1);
            const osc::u32 acu_id = acu->entity_id();

            auto called = fx.lua.do_string(
                "__osc_r = ChangeUnitArmy(acu, 2)\nreturn true");
            REQUIRE(called.ok());
            lua_State* L = fx.lua.raw();
            lua_getglobal(L, "__osc_r");
            // nil, or the new unit.
            CHECK(lua_isnil(L, -1) == !faf);
            lua_pop(L, 1);

            fx.sim.tick();  // the old one goes when the tick is over
            if (faf) {
                // Really gone from army 1.
                CHECK(fx.bp_stat(0, "uel0001", "Units_Active") == 0);
                CHECK(fx.bp_stat(1, "uel0001", "Units_Active") == 1);
            } else {
                REQUIRE(fx.sim.entity_registry().find(acu_id) != nullptr);
                CHECK(acu->army() == 0);
                CHECK(fx.bp_stat(0, "uel0001", "Units_Active") == 1);
                CHECK(fx.bp_stat(1, "uel0001", "Units_Active") == 0);
            }

            // A third argument changes nothing. It is for FAF's script, and the engine does not
            // see it.
            StatFixture fx2;
            auto* acu2 = fx2.create_complete("acu", "uel0001", 1);
            const osc::u32 acu2_id = acu2->entity_id();
            auto with_flag = fx2.lua.do_string(
                "__osc_r = ChangeUnitArmy(acu, 2, true)\nreturn true");
            REQUIRE(with_flag.ok());
            lua_State* L2 = fx2.lua.raw();
            lua_getglobal(L2, "__osc_r");
            CHECK(lua_isnil(L2, -1) == !faf);
            lua_pop(L2, 1);
            fx2.sim.tick();
            if (faf) {
                CHECK(fx2.bp_stat(0, "uel0001", "Units_Active") == 0);
                CHECK(fx2.bp_stat(1, "uel0001", "Units_Active") == 1);
            } else {
                REQUIRE(fx2.sim.entity_registry().find(acu2_id) != nullptr);
                CHECK(acu2->army() == 0);
                CHECK(fx2.bp_stat(0, "uel0001", "Units_Active") == 1);
                CHECK(fx2.bp_stat(1, "uel0001", "Units_Active") == 0);
            }
        }
    }
}

TEST_CASE("FAF's engine patch is SIX NOPS, not a rewrite, it removes "
          "the self-COMMAND refusal and leaves the CARGO refusal standing",
          "[army][stats][transfer][profile]") {
    // A transport with a commander aboard is refused in both games: FAF has not taken out that
    // jump (exe 0x00762e4f, FAF 0x0075b8bf). With another unit aboard it can be given.
    struct ProfileGuard {
        osc::GameProfile saved = osc::game_profile();
        ~ProfileGuard() { osc::set_game_profile(saved); }
    } guard;

    auto load_transport = [](StatFixture& fx, const char* passenger_bp) {
        auto* carrier = fx.create_complete("carrier", "ueb1103", 1);
        carrier->set_transport_capacity(4);
        auto* pax = fx.create_complete("pax", passenger_bp, 1, 60.0f, 60.0f);
        carrier->add_cargo(pax->entity_id());
        pax->set_transport_id(carrier->entity_id());
        return std::pair<Unit*, Unit*>{carrier, pax};
    };

    for (const auto profile : {osc::GameProfile::VanillaExe,
                               osc::GameProfile::FafExe}) {
        osc::set_game_profile(profile);
        const bool faf = profile == osc::GameProfile::FafExe;
        CAPTURE(faf);

        // With a commander.
        {
            StatFixture fx;
            auto [carrier, pax] = load_transport(fx, "uel0001");
            const osc::u32 carrier_id = carrier->entity_id();
            const osc::u32 pax_id = pax->entity_id();

            REQUIRE(fx.lua.do_string(
                        "__osc_r = ChangeUnitArmy(carrier, 2)\nreturn true")
                        .ok());
            lua_State* L = fx.lua.raw();
            lua_getglobal(L, "__osc_r");
            CHECK(lua_isnil(L, -1));
            lua_pop(L, 1);

            // Nothing has changed.
            REQUIRE(fx.sim.entity_registry().find(carrier_id) != nullptr);
            REQUIRE(fx.sim.entity_registry().find(pax_id) != nullptr);
            CHECK(carrier->army() == 0);
            CHECK(pax->army() == 0);
            CHECK(fx.bp_stat(0, "ueb1103", "Units_Active") == 1);
            CHECK(fx.bp_stat(1, "ueb1103", "Units_Active") == 0);
            CHECK(fx.bp_stat(1, "uel0001", "Units_Active") == 0);
        }

        // The same transport with somebody else.
        {
            StatFixture fx;
            load_transport(fx, "ueb1302");
            REQUIRE(fx.lua.do_string(
                        "__osc_r = ChangeUnitArmy(carrier, 2)\nreturn true")
                        .ok());
            lua_State* L = fx.lua.raw();
            lua_getglobal(L, "__osc_r");
            CHECK(lua_istable(L, -1));
            lua_pop(L, 1);
            fx.sim.tick();
            CHECK(fx.bp_stat(0, "ueb1103", "Units_Active") == 0);
            CHECK(fx.bp_stat(1, "ueb1103", "Units_Active") == 1);
        }
    }
}

TEST_CASE("a paused unit goes on reclaiming, and in FAF it does not",
          "[reclaim][pause][profile]") {
    // A pause stops building and missiles, and in FAF reclaiming as well
    // (StopReclaimWhenPaused.cpp, 0x0061ff7b), but not in vanilla.
    struct ProfileGuard {
        osc::GameProfile saved = osc::game_profile();
        ~ProfileGuard() { osc::set_game_profile(saved); }
    } guard;

    for (const auto profile : {osc::GameProfile::VanillaExe,
                               osc::GameProfile::FafExe}) {
        osc::set_game_profile(profile);
        StatFixture fx;
        auto* eng = fx.create_complete("eng", "uel0001", 1, 50.0f, 50.0f);
        auto* tgt = fx.create_complete("tgt", "uel0001", 1, 52.0f, 50.0f);
        // Unfinished, or it would be taken apart first. Two seconds of it.
        tgt->set_is_being_built(true);
        REQUIRE(fx.lua.do_string(
            "eng.GetReclaimCosts = function(self, what) return 2, 0, 100 end\n"
            "return true").ok());

        osc::sim::UnitCommand cmd;
        cmd.type = osc::sim::CommandType::Reclaim;
        cmd.target_id = tgt->entity_id();
        eng->push_command(cmd, false);
        eng->add_command_cap("RULEUCC_Pause");
        eng->snapshot_command_caps();
        eng->set_paused(true);
        REQUIRE(eng->is_paused());

        osc::sim::SimContext ctx{fx.sim.entity_registry(), fx.lua.raw(),
                                 fx.sim.terrain(),
                                 nullptr, nullptr, nullptr, &fx.sim};
        for (int i = 0; i < 10; ++i) one_tick(*eng, 0.1, ctx);
        const osc::f32 paused = tgt->fraction_complete();
        INFO("fraction " << paused);
        if (profile == osc::GameProfile::VanillaExe) CHECK(paused < 1.0f);
        else CHECK(paused == 1.0f);

        eng->set_paused(false);
        one_tick(*eng, 0.1, ctx);
        CHECK(std::abs(paused - tgt->fraction_complete() - 0.05f) < 0.001f);
    }
}

TEST_CASE("Only what is RECLAIMABLE is reclaimed, and what is not finished", "[reclaim]") {
    // The order asks it (exe 0x006f70f3, 0x006f7105) and so does the task (0x00625df0,
    // 0x00625df9), which a patrol and a guard come to without an order.
    for (const bool reclaimable : {false, true})
        for (const bool finished : {false, true}) {
            StatFixture fx;
            auto* eng = fx.create_complete("eng", "uel0001", 1, 50.0f, 50.0f);
            auto* tgt = fx.create_complete("tgt", "ueb1103", 1, 52.0f, 50.0f);
            eng->add_category("RECLAIM");
            if (reclaimable) tgt->add_category("RECLAIMABLE");
            REQUIRE(tgt->has_category("RECLAIMABLE") == reclaimable);
            tgt->set_max_health(1000);
            tgt->set_health(1000);
            tgt->set_is_being_built(!finished);
            REQUIRE(fx.lua.do_string("eng.GetReclaimCosts = function(self, what) return 2, 0, 100 end\n"
                                     "return true").ok());
            osc::sim::UnitCommand cmd;
            cmd.type = osc::sim::CommandType::Reclaim;
            cmd.target_id = tgt->entity_id();
            const bool may = reclaimable || !finished;
            INFO("reclaimable " << reclaimable << ", finished " << finished);
            CHECK(osc::sim::accepts_order(fx.sim, *eng, cmd, false) == may);

            eng->push_command(cmd, false);
            osc::sim::SimContext ctx{fx.sim.entity_registry(), fx.lua.raw(), fx.sim.terrain(),
                                     nullptr, nullptr, nullptr, &fx.sim};
            const auto left = [&] { return tgt->health() / tgt->max_health() * tgt->fraction_complete(); };
            const osc::f32 before = left();
            for (int i = 0; i < 10; ++i) one_tick(*eng, 0.1, ctx);
            CHECK((left() < before) == may);
            CHECK(eng->command_queue().empty() == !may);
        }
}

namespace {
/// A builder two ogrids from the site of a mass extractor, on which something lies.
struct SiteFixture : StatFixture {
    static constexpr osc::f32 kX = 54, kZ = 50;
    Unit* eng = create_complete("eng", "uel0001", 1, 52.0f, kZ);
    osc::sim::Entity* there = nullptr;
    osc::sim::SimContext ctx{sim.entity_registry(), lua.raw(), sim.terrain(), nullptr, nullptr, nullptr, &sim};

    SiteFixture() {
        bps.store.expose_to_lua(lua.raw());
        eng->add_category("RECLAIM");
        eng->set_build_rate(0.01f);
        REQUIRE(lua.do_string("eng.GetReclaimCosts = function(self, what) return 0.5, 0, 100 end\n"
                              "eng.GetRebuildBonus = function(self, bp) asked = bp.BlueprintId return 0.4 end\n"
                              "asked = false\n"
                              "__blueprints.ueb1103.Economy.RebuildBonusIds = {'ueb1302', 'UEB1103'}\n"
                              "__blueprints.ueb1103.Footprint = {SizeX = 2, SizeZ = 2}\n"
                              "return true").ok());
    }
    /// The wreck of `of`, or with "" something else; `left` of it.
    void lay(const char* of, osc::f32 x, const char* category, osc::f32 left = 1) {
        REQUIRE(lua.do_string("lies = CreateProp({" + std::to_string(x) + ", 25, 50}, '/props/thing_prop.bp')\n" +
                              (*of ? "lies.AssociatedBP = '" + std::string(of) + "'\n" : "") + "return true").ok());
        lua_getglobal(lua.raw(), "lies");
        there = osc::lua::check_entity(lua.raw(), -1);
        lua_pop(lua.raw(), 1);
        REQUIRE(there);
        there->add_category("RECLAIMABLE");
        there->add_category(category);
        there->set_reclaimable(true);
        osc::sim::CollisionShape shape;
        shape.type = osc::sim::CollisionShapeType::BOX;
        shape.sx = shape.sy = shape.sz = 0.4f;
        there->set_collision_shape(shape);
        there->set_fraction_complete(left);
    }
    void order() {
        osc::sim::UnitCommand cmd;
        cmd.type = osc::sim::CommandType::BuildMobile;
        cmd.blueprint_id = "ueb1103";
        cmd.target_pos = {kX, 25, kZ};
        cmd.made = 7;
        eng->push_command(cmd, false);
    }
    /// What it puts up, once it has begun.
    Unit* begun(bool& reclaimed) {
        reclaimed = false;
        for (int i = 0; i < 40 && !eng->is_building(); ++i) {
            one_tick(*eng, 0.1, ctx);
            reclaimed = reclaimed || eng->is_reclaiming();
        }
        auto* e = sim.entity_registry().find(eng->build_target_id());
        return e && e->is_unit() ? static_cast<Unit*>(e) : nullptr;
    }
    bool bonus_asked() {
        lua_getglobal(lua.raw(), "asked");
        const bool yes = lua_isstring(lua.raw(), -1) && std::string(lua_tostring(lua.raw(), -1)) == "ueb1103";
        lua_pop(lua.raw(), 1);
        return yes;
    }
};
} // namespace

TEST_CASE("what lies on a site is reclaimed first, but for a wreck of the same kind",
          "[reclaim][build][profile]") {
    struct ProfileGuard {
        osc::GameProfile saved = osc::game_profile();
        ~ProfileGuard() { osc::set_game_profile(saved); }
    } guard;
    struct Case {
        const char* of;
        osc::f32 x;
        const char* category;
        bool reclaimed_vanilla, reclaimed_faf;
        osc::f32 share;
    };
    for (const auto& c : {Case{"ueb1103", 54, "OBSTRUCTSBUILDING", false, false, 0.2f},
                          Case{"ueb1302", 54, "OBSTRUCTSBUILDING", false, false, 0.2f},
                          Case{"ueb5101", 54, "OBSTRUCTSBUILDING", true, true, 0},
                          Case{"ueb1103", 54.5f, "OBSTRUCTSBUILDING", true, true, 0},
                          Case{"", 54, "TREE", true, false, 0},
                          Case{"ueb5101", 56, "OBSTRUCTSBUILDING", false, false, 0}})
        for (const auto profile : {osc::GameProfile::VanillaExe, osc::GameProfile::FafExe}) {
            osc::set_game_profile(profile);
            CAPTURE(c.of, c.x, c.category, osc::game_profile_name());
            SiteFixture fx;
            fx.lay(c.of, c.x, c.category, 0.5f); // half of it is left
            fx.order();
            bool reclaimed = false;
            const Unit* building = fx.begun(reclaimed);
            REQUIRE(building);
            CHECK(reclaimed == (profile == osc::GameProfile::FafExe ? c.reclaimed_faf : c.reclaimed_vanilla));
            CHECK(fx.bonus_asked() == (c.share > 0));
            CHECK(std::abs(building->fraction_complete() - c.share) < 0.01f);
            CHECK(fx.there->destroyed() == (reclaimed || c.share > 0));
        }
}

TEST_CASE("a wreck to build on goes also when the order is moved away from it first",
          "[reclaim][build]") {
    // The task forgets it only when it has begun something (exe 0x005fec18).
    SiteFixture fx;
    fx.lay("ueb1103", fx.kX, "OBSTRUCTSBUILDING");
    fx.order();
    fx.eng->set_builder_ready(false); // its arm is still on its way
    one_tick(*fx.eng, 0.1, fx.ctx);
    REQUIRE(fx.bonus_asked());
    REQUIRE_FALSE(fx.eng->is_building());
    REQUIRE_FALSE(fx.there->destroyed());

    osc::sim::UnitCommand to;
    to.target_pos = {fx.kX, 25, fx.kZ + 4};
    fx.eng->set_order_target(7, to, fx.lua.raw(), fx.sim.entity_registry(), nullptr);
    bool reclaimed = false;
    for (int i = 0; i < 40 && !fx.eng->is_building(); ++i) {
        fx.eng->set_builder_ready(true);
        one_tick(*fx.eng, 0.1, fx.ctx);
    }
    const Unit* building = fx.begun(reclaimed);
    REQUIRE(building);
    CHECK(building->position().z == fx.kZ + 4);
    CHECK(std::abs(building->fraction_complete() - 0.4f) < 0.01f);
    CHECK(fx.there->destroyed());
}

TEST_CASE("a paused unit does not advance a NON-reclaim command",
          "[reclaim][pause]") {
    // Everything else waits.
    StatFixture fx;
    auto* u = fx.create_complete("mover", "uel0001", 1, 50.0f, 50.0f);
    const auto start = u->position();

    osc::sim::UnitCommand cmd;
    cmd.type = osc::sim::CommandType::Move;
    cmd.target_pos = {80.0f, 25.0f, 80.0f};
    u->push_command(cmd, false);
    u->set_paused(true);

    lua_State* L = fx.lua.raw();
    osc::sim::SimContext ctx{fx.sim.entity_registry(), L, fx.sim.terrain(),
                             nullptr, nullptr, nullptr, &fx.sim};
    for (int i = 0; i < 50; ++i) one_tick(*u, 0.1, ctx);

    CHECK(u->position().x == start.x);
    CHECK(u->position().z == start.z);
}

TEST_CASE("GetBlueprintStat filters by category, and needs one",
          "[army][stats][lua][getblueprintstat]") {
    // GetBlueprintStat adds up a category, like GetCurrentUnits, and needs exactly three
    // arguments (Moho 0x10179240).
    StatFixture fx;
    auto* acu = fx.create_complete("acu", "uel0001", 1);
    acu->set_build_rate(10.0f);
    fx.create_complete("mex", "ueb1103", 1, 60.0f, 60.0f);
    fx.build(*acu, "ueb1302", 90.0f, 90.0f); // under construction
    fx.bind_brain_global();

    CHECK(fx.brain_call(
              "GetBlueprintStat('Units_Active', categories.STRUCTURE)") == 1);
    CHECK(fx.brain_call(
              "GetBlueprintStat('Units_Active', categories.COMMAND)") == 1);
    CHECK(fx.brain_call(
              "GetBlueprintStat('Units_Active', categories.AIR)") == 0);
    CHECK(fx.brain_call(
              "GetBlueprintStat('Units_BeingBuilt', categories.STRUCTURE)") == 1);
    CHECK(fx.brain_call(
              "GetBlueprintStat('Units_BeingBuilt', categories.COMMAND)") == 0);
    // One that was never written is 0 (Moho 0x10179324).
    CHECK(fx.brain_call(
              "GetBlueprintStat('Enemies_Killed', categories.STRUCTURE)") == 0);

    // An error with too few.
    auto bad = fx.lua.do_string(
        "return brain:GetBlueprintStat('Units_Active')");
    CHECK_FALSE(bad.ok());
}

TEST_CASE("an air crash tears the unit out of Units_Active",
          "[army][stats][air][crash]") {
    // One that is shot down is taken off when it is gone.
    BallisticFixture fx(3200, 17.5f);
    auto* plane = fx.spawn_falling(60.0f);
    auto* brain = fx.sim.get_army(0);
    REQUIRE(brain != nullptr);
    // Without a blueprint it is 1.0.
    REQUIRE(brain->units_active_total() == 1);

    fx.fall(plane);
    fx.tick(plane, 30); // let the death path run all the way to teardown

    CHECK(plane->destroyed());
    CHECK(brain->units_active_total() == 0);
    CHECK(brain->blueprint_stat_total("Units_Active") == 0);
}

TEST_CASE("a death is scored exactly once, under retail's names",
          "[army][stats][killcredit]") {
    // A death is counted once. The names are odd: Units_Killed is what an army has lost (FAF
    // 0x006a84b6), and Enemies_Killed what it has killed, only of enemies (0x006a85bd).
    StatFixture fx;
    fx.sim.set_alliance(0, 1, osc::sim::Alliance::Enemy);
    auto* victim = fx.create_complete("victim", "ueb1103", 1);
    auto* killer = fx.create_complete("killer", "ueb1103", 2);
    victim->record_damage(killer->entity_id(), 360.0f);
    REQUIRE(fx.lua.do_string(
                "setmetatable(moho.unit_methods, "
                "{__index = moho.entity_methods})\n"
                "setmetatable(victim, {__index = moho.unit_methods})\n"
                "return true").ok());
    REQUIRE(osc::lua::kill_entity_through_lua(fx.lua.raw(), *victim, killer));
    REQUIRE(victim->destroyed());

    CHECK_FALSE(osc::lua::kill_entity_through_lua(fx.lua.raw(), *victim, killer));
    victim->destroy_through_lua(fx.lua.raw(), fx.sim.entity_registry());
    fx.sim.tick();

    CHECK(fx.total(0, "Units_Killed") == 1);    // victim army charged a loss
    CHECK(fx.total(1, "Enemies_Killed") == 1);  // killer army credited a kill
    CHECK(fx.total(0, "Enemies_Killed") == 0);
    CHECK(fx.total(1, "Units_Killed") == 0);
    // There is no such name.
    CHECK(fx.total(0, "Units_Lost") == 0);
    CHECK(fx.total(1, "Units_Lost") == 0);

    // By an ally it is a loss and no kill.
    auto* victim2 = fx.create_complete("victim2", "ueb1103", 1);
    auto* ally = fx.create_complete("ally", "ueb1103", 2);
    fx.sim.set_alliance(0, 1, osc::sim::Alliance::Ally);
    victim2->record_damage(ally->entity_id(), 360.0f);
    REQUIRE(fx.lua.do_string(
                "setmetatable(victim2, {__index = moho.unit_methods})\n"
                "return true").ok());
    REQUIRE(osc::lua::kill_entity_through_lua(fx.lua.raw(), *victim2, ally));
    REQUIRE(victim2->destroyed());
    fx.sim.tick();
    CHECK(fx.total(0, "Units_Killed") == 2);    // the loss still counts
    CHECK(fx.total(1, "Enemies_Killed") == 1);  // but no kill is credited

    // The kill is for whoever has done it, not for whoever has done the most damage (FAF
    // 0x006a8592). That needs a third army.
    fx.sim.add_army("ARMY_3", "ARMY_3");
    fx.sim.set_alliance(0, 2, osc::sim::Alliance::Enemy);
    auto* victim3 = fx.create_complete("victim3", "ueb1103", 1);
    auto* softener = fx.create_complete("softener", "ueb1103", 2);
    auto* finisher = fx.create_complete("finisher", "ueb1103", 3);
    // Army 2 has done 360 of 400.
    victim3->record_damage(softener->entity_id(), 360.0f);
    victim3->record_damage(finisher->entity_id(), 40.0f);
    REQUIRE(fx.lua.do_string(
                "setmetatable(victim3, {__index = moho.unit_methods})\n"
                "return true").ok());
    // What was counted before.
    const double softener_before = fx.total(1, "Enemies_Killed");
    const double finisher_before = fx.total(2, "Enemies_Killed");
    // But another one kills it.
    REQUIRE(osc::lua::kill_entity_through_lua(fx.lua.raw(), *victim3,
                                              finisher));
    REQUIRE(victim3->destroyed());
    fx.sim.tick();
    CHECK(fx.total(0, "Units_Killed") == 3);    // the loss always counts
    CHECK(fx.total(2, "Enemies_Killed") ==
          finisher_before + 1);                 // the FINISHER is credited
    CHECK(fx.total(1, "Enemies_Killed") ==
          softener_before);                     // top damage is NOT credited
}

TEST_CASE("KILLS is the engine's only veterancy write, on the "
          "instigator, after the dispatch",
          "[army][stats][vetfeed]") {
    // The killer's stat KILLS goes up by one after OnKilled (exe 0x00698af3, FAF 0x00692063),
    // if the armies differ and the dead one is not BENIGN. Vanilla's scripts make veterans by
    // that, and FAF's by mass.
    StatFixture fx;
    auto* victim = fx.create_complete("victim", "ueb1103", 1);
    auto* killer = fx.create_complete("killer", "uel0001", 2);
    auto* bystander = fx.create_complete("bystander", "uel0001", 2);
    victim->record_damage(killer->entity_id(), 360.0f);
    REQUIRE(fx.lua.do_string(
                "setmetatable(moho.unit_methods, "
                "{__index = moho.entity_methods})\n"
                "setmetatable(victim, {__index = moho.unit_methods})\n"
                "return true").ok());
    REQUIRE(osc::lua::kill_entity_through_lua(fx.lua.raw(), *victim, killer));
    REQUIRE(victim->destroyed());

    // One, and none for the unit beside it.
    CHECK(killer->get_stat("KILLS", 0.0) == 1.0);
    CHECK(bystander->get_stat("KILLS", 0.0) == 0.0);

    // Not for whoever has done the most damage.
    fx.sim.add_army("ARMY_3", "ARMY_3");
    auto* victim2 = fx.create_complete("victim2", "ueb1103", 1);
    auto* softener = fx.create_complete("softener", "uel0001", 3);
    auto* finisher = fx.create_complete("finisher", "uel0001", 2);
    victim2->record_damage(softener->entity_id(), 300.0f);
    victim2->record_damage(finisher->entity_id(), 60.0f);
    REQUIRE(fx.lua.do_string(
                "setmetatable(victim2, {__index = moho.unit_methods})\n"
                "return true").ok());
    REQUIRE(osc::lua::kill_entity_through_lua(fx.lua.raw(), *victim2,
                                              finisher));
    REQUIRE(victim2->destroyed());
    CHECK(finisher->get_stat("KILLS", 0.0) == 1.0);
    CHECK(softener->get_stat("KILLS", 0.0) == 0.0);

    // Not within one army.
    auto* victim3 = fx.create_complete("victim3", "ueb1103", 1);
    auto* own_army = fx.create_complete("own_army", "uel0001", 1);
    REQUIRE(fx.lua.do_string(
                "setmetatable(victim3, {__index = moho.unit_methods})\n"
                "return true").ok());
    REQUIRE(osc::lua::kill_entity_through_lua(fx.lua.raw(), *victim3,
                                              own_army));
    REQUIRE(victim3->destroyed());
    CHECK(own_army->get_stat("KILLS", 0.0) == 0.0);

    // Nor for a BENIGN one (exe 0x00698a74).
    auto* civilian = fx.create_complete("civilian", "xec9001", 1);
    auto* killer2 = fx.create_complete("killer2", "uel0001", 2);
    REQUIRE(fx.lua.do_string(
                "setmetatable(civilian, {__index = moho.unit_methods})\n"
                "return true").ok());
    REQUIRE(osc::lua::kill_entity_through_lua(fx.lua.raw(), *civilian,
                                              killer2));
    REQUIRE(civilian->destroyed());
    CHECK(killer2->get_stat("KILLS", 0.0) == 0.0);

    // For an ally's, yes: here only the armies have to differ.
    auto* victim4 = fx.create_complete("victim4", "ueb1103", 1);
    auto* ally = fx.create_complete("ally", "uel0001", 2);
    fx.sim.set_alliance(0, 1, osc::sim::Alliance::Ally);
    const double army2_kills_before = fx.total(1, "Enemies_Killed");
    REQUIRE(fx.lua.do_string(
                "setmetatable(victim4, {__index = moho.unit_methods})\n"
                "return true").ok());
    REQUIRE(osc::lua::kill_entity_through_lua(fx.lua.raw(), *victim4, ally));
    REQUIRE(victim4->destroyed());
    CHECK(ally->get_stat("KILLS", 0.0) == 1.0);
    // But that is no Enemies_Killed.
    CHECK(fx.total(1, "Enemies_Killed") == army2_kills_before);
}
