// All 35 functions of retail's CAiPersonality. By a template made here: what goes in, and what
// retail makes of it.

#include <catch2/catch_test_macros.hpp>

#include "lua/bindings/moho_internal.hpp"
#include "lua/engine_bindings.hpp"
#include "lua/lua_state.hpp"
#include "lua/moho_bindings.hpp"
#include "lua/sim_bindings.hpp"
#include "sim/army_brain.hpp"
#include "sim/sim_state.hpp"

extern "C" {
#include <lauxlib.h>
#include <lua.h>
}

#include <set>
#include <sstream>
#include <string>

namespace {

using osc::lua::MethodEntry;

std::set<std::string> names_from(const char* text) {
    std::istringstream stream(text);
    std::set<std::string> result;
    for (std::string name; stream >> name;)
        result.insert(std::move(name));
    return result;
}

void push_method(lua_State* L, const char* name) {
    lua_getglobal(L, "moho");
    lua_pushstring(L, "aipersonality_methods");
    lua_rawget(L, -2);
    lua_pushstring(L, name);
    lua_rawget(L, -2);
    lua_remove(L, -2);
    lua_remove(L, -2);
}

struct Fixture {
    osc::lua::LuaState lua;
    osc::sim::SimState sim{lua.raw(), nullptr};
    osc::sim::ArmyBrain* brain = nullptr;

    Fixture() {
        osc::lua::register_init_bindings(lua);
        osc::lua::register_moho_bindings(lua, sim);
        osc::lua::register_sim_bindings(lua, sim);
        brain = &sim.add_army("ARMY_1", "ARMY_1");

        lua_State* L = lua.raw();
        lua_newtable(L);
        lua_pushstring(L, "_c_object");
        lua_pushlightuserdata(L, brain);
        lua_rawset(L, -3);
        lua_pushvalue(L, -1);
        brain->set_lua_table_ref(luaL_ref(L, LUA_REGISTRYINDEX));
        lua_setglobal(L, "brain");

        REQUIRE(run("setmetatable(brain,{__index=moho.aibrain_methods})"));
    }

    bool run(const char* source) {
        auto result = lua.do_string(source);
        if (!result) UNSCOPED_INFO(result.error().message);
        return result.ok();
    }
};

} // namespace

TEST_CASE("tranche 6 names exactly 35 CAiPersonality contracts",
          "[binding][contract][personality]") {
    const auto expected = names_from(R"(
AdjustDelay GetAirUnitsEmphasis GetArmySize GetAttackFrequency
GetBotUnitsEmphasis GetChatFrequency GetChatPersonality
GetCoordinatedAttacks GetCounterForces GetDefenseDriven GetDifficulty
GetDirectDamageEmphasis GetEconomyDriven GetExpansionDriven GetFactoryTycoon
GetFavouriteStructures GetFavouriteUnits GetFormationUse
GetInDirectDamageEmphasis GetIntelBuildingTycoon GetIntelGathering
GetPersonalityName GetPlatoonSize GetQuittingTendency
GetRepeatAttackFrequency GetSeaUnitsEmphasis GetSpecialtyForcesEmphasis
GetSuperWeaponTendency GetSupportUnitsEmphasis GetSurvivalEmphasis
GetTankUnitsEmphasis GetTargetSpread GetTeamSupport GetTechAdvancement
GetUpgradesDriven
)");

    std::set<std::string> actual;
    std::size_t count = 0;
    for (const MethodEntry* method = osc::lua::aipersonality_methods;
         method->name; ++method) {
        ++count;
        CHECK(method->retail_arity_mask != 0);
        REQUIRE(method->retail_contract != nullptr);
        CHECK(std::string(method->retail_contract).find("0x5c") == 0);
        CHECK(actual.insert(method->name).second);
    }
    CHECK(count == 35);
    CHECK(expected.size() == 35);
    CHECK(actual == expected);
}

TEST_CASE("audited CAiPersonality methods enforce recovered stack counts",
          "[binding][contract][personality][arity]") {
    Fixture fixture;
    lua_State* L = fixture.lua.raw();
    for (const MethodEntry* method = osc::lua::aipersonality_methods;
         method->name; ++method) {
        const int accepted = std::string(method->name) == "AdjustDelay" ? 3 : 1;
        CHECK(method->retail_arity_mask == (osc::u64{1} << accepted));

        push_method(L, method->name);
        REQUIRE(lua_pcall(L, 0, LUA_MULTRET, 0) != 0);
        REQUIRE(lua_tostring(L, -1) != nullptr);
        CHECK(std::string(lua_tostring(L, -1)).find(
                  "takes this many arguments") != std::string::npos);
        lua_settop(L, 0);

        push_method(L, method->name);
        lua_newtable(L);
        for (int i = 1; i < accepted; ++i) lua_pushnumber(L, i);
        CHECK(lua_pcall(L, accepted, LUA_MULTRET, 0) == 0);
        lua_settop(L, 0);

        push_method(L, method->name);
        lua_newtable(L);
        for (int i = 1; i <= accepted; ++i) lua_pushnumber(L, i);
        REQUIRE(lua_pcall(L, accepted + 1, LUA_MULTRET, 0) != 0);
        REQUIRE(lua_tostring(L, -1) != nullptr);
        CHECK(std::string(lua_tostring(L, -1)).find(
                  "takes this many arguments") != std::string::npos);
        lua_settop(L, 0);
    }
}

TEST_CASE("CAiPersonality getters preserve the mounted template relation",
          "[binding][contract][personality][relation]") {
    Fixture fixture;
    REQUIRE(fixture.run(R"(
local average = {'AverageJoe', 'SyntheticChat'}
for index = 3, 33 do
    average[index] = {index * 3 - 1, index * 5 + 2}
end
average[18] = {'structure-one', 'structure-two'}
average[27] = {'unit-one', 'unit-two', 'unit-three'}
AIPersonalityTemplate = {{'Decoy'}, average}

local personality = brain:GetPersonality()
assert(personality == brain:GetPersonality())
assert(rawget(personality, 'GetDifficulty') == nil)
assert(personality.GetDifficulty == moho.aipersonality_methods.GetDifficulty)
assert(personality:GetPersonalityName() == average[1])
assert(personality:GetChatPersonality() == average[2])

local pairs = {
    {'GetArmySize', 3}, {'GetPlatoonSize', 4},
    {'GetAttackFrequency', 5}, {'GetRepeatAttackFrequency', 6},
    {'GetCounterForces', 7}, {'GetIntelGathering', 8},
    {'GetCoordinatedAttacks', 9}, {'GetExpansionDriven', 10},
    {'GetTechAdvancement', 11}, {'GetUpgradesDriven', 12},
    {'GetDefenseDriven', 13}, {'GetEconomyDriven', 14},
    {'GetFactoryTycoon', 15}, {'GetIntelBuildingTycoon', 16},
    {'GetSuperWeaponTendency', 17}, {'GetAirUnitsEmphasis', 19},
    {'GetTankUnitsEmphasis', 20}, {'GetBotUnitsEmphasis', 21},
    {'GetSeaUnitsEmphasis', 22}, {'GetSpecialtyForcesEmphasis', 23},
    {'GetSupportUnitsEmphasis', 24}, {'GetDirectDamageEmphasis', 25},
    {'GetInDirectDamageEmphasis', 26}, {'GetSurvivalEmphasis', 28},
    {'GetTeamSupport', 29}, {'GetFormationUse', 30},
    {'GetTargetSpread', 31}, {'GetQuittingTendency', 32},
    {'GetChatFrequency', 33},
}
local difficulty = personality:GetDifficulty()
for _, descriptor in pairs do
    local value = personality[descriptor[1]](personality)
    local source = average[descriptor[2]]
    assert(value == (1 - difficulty) * source[1] + difficulty * source[2])
    assert(2 * value == source[1] + source[2])
end

local structures = personality:GetFavouriteStructures()
local units = personality:GetFavouriteUnits()
assert(structures ~= average[18] and units ~= average[27])
assert(table.getn(structures) == table.getn(average[18]))
assert(table.getn(units) == table.getn(average[27]))
for index, value in average[18] do assert(structures[index] == value) end
for index, value in average[27] do assert(units[index] == value) end
structures[1] = 'changed'
units[1] = 'changed'
assert(average[18][1] ~= structures[1] and average[27][1] ~= units[1])

local base, divisor = 10, 1
assert(personality:AdjustDelay(base, divisor) ==
       base + (1 - difficulty) * base * divisor)
)"));
}
