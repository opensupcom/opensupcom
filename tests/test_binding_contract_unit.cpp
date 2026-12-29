// 101 functions of retail's Unit that the games' scripts call. The other 24 are named in
// sim_unit.cpp.

#include <catch2/catch_approx.hpp>

#include "registered_entity.hpp"
#include <catch2/catch_test_macros.hpp>

#include "lua/bindings/moho_internal.hpp"
#include "lua/lua_state.hpp"
#include "lua/moho_bindings.hpp"
#include "sim/entity.hpp"
#include "sim/manipulator.hpp"
#include "sim/sim_state.hpp"
#include "sim/unit.hpp"

extern "C" {
#include <lauxlib.h>
#include <lua.h>
}

#include <memory>
#include <set>
#include <sstream>
#include <string>

namespace {

using osc::lua::MethodEntry;

struct Fixture {
    osc::lua::LuaState lua;
    osc::sim::SimState sim{lua.raw(), nullptr};
    Fixture() { osc::lua::register_moho_bindings(lua, sim); }
};

void publish_unit(lua_State* L, const char* name, osc::sim::Unit* unit) {
    lua_newtable(L);
    lua_pushstring(L, "_c_object");
    lua_pushlightuserdata(L, unit);
    lua_rawset(L, -3);
    lua_setglobal(L, name);
}

void publish_manipulator(lua_State* L, const char* name,
                         osc::sim::Manipulator* manipulator) {
    lua_newtable(L);
    lua_pushstring(L, "_c_object");
    lua_pushlightuserdata(L, manipulator);
    lua_rawset(L, -3);
    lua_setglobal(L, name);
}

std::set<std::string> contract_names(const MethodEntry* methods,
                                     std::size_t& total) {
    std::set<std::string> result;
    total = 0;
    for (const MethodEntry* method = methods; method->name; ++method) {
        if (!method->retail_contract)
            continue;
        ++total;
        CHECK(method->retail_arity_mask != 0);
        CHECK(std::string(method->retail_contract).size() >= 12);
        CHECK(result.insert(method->name).second);
    }
    return result;
}

std::set<std::string> expected_contract_names() {
    static constexpr const char* names = R"(
AddBuildRestriction AddCommandCap AddToggleCap AddUnitToStorage
AlterArmor CalculateWorldPositionFromRelative CanBuild CanPathTo ClearFocusEntity
GetArmorMult GetBlip GetBuildRate GetCargo GetCommandQueue
GetConsumptionPerSecondEnergy GetConsumptionPerSecondMass GetCurrentLayer
GetFireState GetFocusUnit GetFuelRatio GetFuelUseTime GetGuardedUnit GetGuards
GetHealth GetNavigator GetNukeSiloAmmoCount GetNumBuildOrders
GetProductionPerSecondEnergy GetProductionPerSecondMass GetRallyPoint
GetResourceConsumed GetScriptBit GetShieldRatio GetStat
GetTacticalSiloAmmoCount GetTargetEntity GetUnitId GetVelocity GetWeapon
GetWeaponCount GetWorkProgress GiveNukeSiloAmmo GiveTacticalSiloAmmo HideBone
IsBeingBuilt IsCapturable IsIdleState IsMobile IsMoving IsOverchargePaused
IsPaused IsStunned IsUnitState IsValidTarget KillManipulator
RemoveBuildRestriction RemoveCommandCap RemoveNukeSiloAmmo
RemoveTacticalSiloAmmo RemoveToggleCap RestoreBuildRestrictions
RestoreCommandCaps RestoreToggleCaps RevertCollisionShape RevertElevation
RevertRegenRate SetAccMult SetAutoMode
SetBlockCommandQueue SetBreakOffDistanceMult SetBreakOffTriggerMult SetBuildRate
SetBusy SetCapturable SetConsumptionActive SetConsumptionPerSecondEnergy
SetConsumptionPerSecondMass SetCreator SetCustomName SetDoNotTarget SetElevation
SetFireState SetFocusEntity SetFuelRatio SetFuelUseTime SetImmobile
SetOverchargePaused SetPaused SetProductionActive SetProductionPerSecondEnergy
SetProductionPerSecondMass SetIsValidTarget SetReclaimable SetRegenRate SetScriptBit
SetShieldRatio SetSpeedMult SetStat SetStunned SetTurnMult SetUnSelectable
SetUnitState SetWorkProgress ShowBone StopSiloBuild TestCommandCaps
TestToggleCaps ToggleFireState ToggleScriptBit TransportDetachAllUnits TransportHasAvailableStorage
TransportHasSpaceFor
)";
    std::istringstream stream(names);
    std::set<std::string> result;
    for (std::string name; stream >> name;)
        result.insert(std::move(name));
    return result;
}

void check_registered_arities(lua_State* L) {
    for (const MethodEntry* method = osc::lua::unit_methods; method->name;
         ++method) {
        if (!method->retail_contract)
            continue;

        lua_getglobal(L, "moho");
        lua_pushstring(L, "unit_methods");
        lua_rawget(L, -2);
        lua_pushstring(L, method->name);
        lua_rawget(L, -2);
        lua_remove(L, -2);
        lua_remove(L, -2);
        REQUIRE(lua_pcall(L, 0, LUA_MULTRET, 0) != 0);
        const char* error = lua_tostring(L, -1);
        REQUIRE(error != nullptr);
        CHECK(std::string(error).find("takes this many arguments") !=
              std::string::npos);
        lua_settop(L, 0);

        for (int count = 1; count < 64; ++count) {
            if ((method->retail_arity_mask & (osc::u64{1} << count)) == 0)
                continue;
            lua_getglobal(L, "moho");
            lua_pushstring(L, "unit_methods");
            lua_rawget(L, -2);
            lua_pushstring(L, method->name);
            lua_rawget(L, -2);
            lua_remove(L, -2);
            lua_remove(L, -2);
            lua_newtable(L); // receiver-shaped dead handle
            for (int arg = 1; arg < count; ++arg)
                lua_pushnumber(L, 0);
            CHECK(lua_pcall(L, count, LUA_MULTRET, 0) == 0);
            lua_settop(L, 0);
        }
    }
}

} // namespace

TEST_CASE("cover exactly 112 recovered Unit rows",
          "[binding][contract][unit]") {
    std::size_t count = 0;
    const auto actual = contract_names(osc::lua::unit_methods, count);
    const auto expected = expected_contract_names();
    CHECK(count == 112);
    CHECK(expected.size() == 112);
    CHECK(actual == expected);

    // What we do not have is missing, so that a script that calls it is told.
    static constexpr const char* class_c[] = {
        "CanPathToRect", "EnableManipulators", "GetAttacker",
        "GetCurrentMoveLocation", "GetTransportFerryBeacon",
        "HasMeleeSpaceAroundTarget", "HasValidTeleportDest",
        "KillManipulators", "MeleeWarpAdjacentToTarget",
        "PrintCommandQueue", "RecoilImpulse", "ScaleGetBuiltEmitter",
        "SetStrategicUnderlay",
    };
    for (const char* name : class_c) {
        bool registered = false;
        for (const MethodEntry* method = osc::lua::unit_methods; method->name;
             ++method) {
            if (std::string(method->name) == name) registered = true;
        }
        CHECK_FALSE(registered);
    }
}

TEST_CASE("audited Unit methods enforce retail stack counts",
          "[binding][contract][unit][arity]") {
    Fixture fixture;
    check_registered_arities(fixture.lua.raw());

    // GetStat may be asked without a second value, and TransportHasAvailableStorage without a
    // unit.
    REQUIRE(
        fixture.lua
            .do_string(
                "local u={}; setmetatable(u,{__index=moho.unit_methods})\n"
                "assert(pcall(function() u:GetStat('KILLS') end))\n"
                "assert(pcall(function() u:GetStat('KILLS',0) end))\n"
                "assert(not pcall(function() u:GetStat() end))\n"
                "assert(pcall(function() u:TransportHasAvailableStorage() "
                "end))\n"
                "assert(not pcall(function() u:TransportHasAvailableStorage(1) "
                "end))\n")
            .ok());
}

TEST_CASE("Unit relative positions use the full orientation",
          "[binding][contract][unit][transform]") {
    Fixture fixture;
    auto& unit = osc::test::registered<osc::sim::Unit>(fixture.sim);
    unit.set_position({10.0f, 20.0f, 30.0f});
    constexpr float root_half = 0.7071067811865476f;
    unit.set_orientation({0.0f, root_half, 0.0f, root_half}); // +90 degrees Y
    publish_unit(fixture.lua.raw(), "u", &unit);

    REQUIRE(fixture.lua
                .do_string("setmetatable(u,{__index=moho.unit_methods})\n"
                           "p=u:CalculateWorldPositionFromRelative({0,3,2})\n")
                .ok());
    lua_State* L = fixture.lua.raw();
    lua_getglobal(L, "p");
    REQUIRE(lua_istable(L, -1));
    lua_rawgeti(L, -1, 1);
    lua_rawgeti(L, -2, 2);
    lua_rawgeti(L, -3, 3);
    CHECK(lua_tonumber(L, -3) == Catch::Approx(12.0));
    CHECK(lua_tonumber(L, -2) == Catch::Approx(23.0));
    CHECK(lua_tonumber(L, -1) == Catch::Approx(30.0));
    lua_pop(L, 4);
}

TEST_CASE("Unit command caps and CanPathTo preserve return contracts",
          "[binding][contract][unit][shape]") {
    Fixture fixture;
    auto& unit = osc::test::registered<osc::sim::Unit>(fixture.sim);
    publish_unit(fixture.lua.raw(), "u", &unit);

    REQUIRE(fixture.lua
                .do_string(R"(
        setmetatable(u,{__index=moho.unit_methods})
        u:AddCommandCap('RULEUCC_Dive')
        assert(u:TestCommandCaps('RULEUCC_Dive') == true)
        u:RemoveCommandCap('RULEUCC_Dive')
        assert(u:TestCommandCaps('RULEUCC_Dive') == false)

        local values = {u:CanPathTo({7,8,9})}
        assert(table.getn(values) == 2)
        assert(values[1] == true)
        assert(values[2][1] == 7 and values[2][2] == 8 and values[2][3] == 9)
    )")
                .ok());
}

TEST_CASE("Unit GetVelocity remains ogrids per simulation tick",
          "[binding][contract][unit][velocity]") {
    Fixture fixture;
    auto& unit = osc::test::registered<osc::sim::Unit>(fixture.sim);
    unit.set_position({5.0f, 2.0f, 1.0f});
    unit.sample_tick_velocity();
    unit.set_position({6.5f, 1.0f, 5.0f});
    unit.sample_tick_velocity();
    publish_unit(fixture.lua.raw(), "u", &unit);

    REQUIRE(fixture.lua
                .do_string("setmetatable(u,{__index=moho.unit_methods})\n"
                           "vx,vy,vz=u:GetVelocity()\n")
                .ok());
    lua_State* L = fixture.lua.raw();
    lua_getglobal(L, "vx");
    lua_getglobal(L, "vy");
    lua_getglobal(L, "vz");
    CHECK(lua_tonumber(L, -3) == Catch::Approx(1.5));
    CHECK(lua_tonumber(L, -2) == Catch::Approx(-1.0));
    CHECK(lua_tonumber(L, -1) == Catch::Approx(4.0));
    lua_pop(L, 3);
}

TEST_CASE("Unit tranche 2B preserves recovered state relationships",
          "[binding][contract][unit]") {
    Fixture fixture;
    auto& unit = osc::test::registered<osc::sim::Unit>(fixture.sim);
    auto& peer = osc::test::registered<osc::sim::Unit>(fixture.sim);
    auto& foreign_owner = osc::test::registered<osc::sim::Unit>(fixture.sim);

    unit.economy().production_energy = 19.25f;
    unit.set_stunned_seconds(0.2f);
    unit.add_command_cap("RULEUCC_Move");
    unit.snapshot_command_caps();
    unit.remove_command_cap("RULEUCC_Move");
    unit.add_command_cap("RULEUCC_Attack");
    unit.add_toggle_cap("RULEUTC_ShieldToggle");
    unit.snapshot_toggle_caps();
    unit.remove_toggle_cap("RULEUTC_ShieldToggle");
    unit.add_toggle_cap("RULEUTC_WeaponToggle");

    auto* killed = unit.add_manipulator(
        std::make_unique<osc::sim::RotateManipulator>());
    auto* survivor = unit.add_manipulator(
        std::make_unique<osc::sim::RotateManipulator>());
    auto* foreign = foreign_owner.add_manipulator(
        std::make_unique<osc::sim::RotateManipulator>());

    lua_State* L = fixture.lua.raw();
    publish_unit(L, "u", &unit);
    publish_unit(L, "peer", &peer);
    publish_manipulator(L, "killed", killed);
    publish_manipulator(L, "foreign", foreign);

    REQUIRE(fixture.lua
                .do_string(R"(
        setmetatable(u,{__index=moho.unit_methods})
        setmetatable(peer,{__index=moho.unit_methods})

        assert(u:GetProductionPerSecondEnergy() == 19.25)
        assert(u:IsStunned() == true)
        assert(u:IsValidTarget() == true)
        u:SetIsValidTarget(false)
        assert(u:IsValidTarget() == false)

        assert(u:GetScriptBit('RULEUTC_WeaponToggle') == false)
        u:ToggleScriptBit('RULEUTC_WeaponToggle')
        assert(u:GetScriptBit('RULEUTC_WeaponToggle') == true)
        u:ToggleFireState()
        u:ToggleFireState()
        u:ToggleFireState()

        u:AlterArmor('Experimental', 0.25)
        assert(u:GetArmorMult('Experimental') == 0.25)
        assert(peer:GetArmorMult('Experimental') == 1)

        u:RestoreCommandCaps()
        assert(u:TestCommandCaps('RULEUCC_Move') == true)
        assert(u:TestCommandCaps('RULEUCC_Attack') == false)
        u:RestoreToggleCaps()
        assert(u:TestToggleCaps('RULEUTC_ShieldToggle') == true)
        assert(u:TestToggleCaps('RULEUTC_WeaponToggle') == false)

        assert(u:KillManipulator(killed) == killed)
        assert(u:KillManipulator(foreign) == foreign)
    )")
                .ok());

    CHECK(unit.fire_state() == 0);
    CHECK(killed->is_destroyed());
    CHECK_FALSE(survivor->is_destroyed());
    CHECK_FALSE(foreign->is_destroyed());
}
