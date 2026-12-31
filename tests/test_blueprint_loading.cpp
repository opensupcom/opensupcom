#include <catch2/catch_test_macros.hpp>
#include "blueprints/blueprint_store.hpp"
#include "lua/blueprint_bindings.hpp"
#include "lua/lua_state.hpp"
#include "lua/moho_bindings.hpp"
#include "lua/sim_bindings.hpp"
#include "renderer/overlay_renderer.hpp"
#include "sim/blueprint_bool.hpp"
#include "sim/projectile.hpp"
#include "sim/sim_state.hpp"
#include "sim/unit.hpp"
#include "sim/weapon.hpp"

#include <cmath>
#include <limits>
#include <string>

extern "C" {
#include <lua.h>
#include <lauxlib.h>
}

// Real blueprints need the game (FA_PATH).

TEST_CASE("Blueprint loading placeholder", "[blueprints]") {
    REQUIRE(true);
}

namespace {

void register_test_bp(osc::blueprints::BlueprintStore& store, lua_State* L,
                      const char* bp_id, const char* marker) {
    lua_newtable(L);
    lua_pushstring(L, "BlueprintId");
    lua_pushstring(L, bp_id);
    lua_rawset(L, -3);
    lua_pushstring(L, "Marker");
    lua_pushstring(L, marker);
    lua_rawset(L, -3);
    store.register_blueprint(L, osc::blueprints::BlueprintType::Unit,
                             lua_gettop(L));
    lua_pop(L, 1);
}

std::string pushed_marker(osc::blueprints::BlueprintStore& store,
                          const osc::blueprints::BlueprintEntry& entry,
                          lua_State* L) {
    store.push_lua_table(entry, L);
    if (!lua_istable(L, -1)) { lua_pop(L, 1); return "<not-a-table>"; }
    lua_pushstring(L, "Marker");
    lua_rawget(L, -2);
    const char* m = lua_tostring(L, -1);
    std::string result = m ? m : "<nil>";
    lua_pop(L, 2);
    return result;
}

} // namespace

// -- What a blueprint says by not saying it --
// From the constructors of MohoEngine.dll. Most of the game's blueprints leave most fields out,
// so a wrong number here would change nearly all units.
TEST_CASE("unit blueprint defaults match the retail constructors",
          "[blueprints]") {
    osc::lua::LuaState lua;
    osc::blueprints::BlueprintStore store(lua.raw());
    lua.set_blueprint_store(&store);
    osc::lua::register_blueprint_store_bindings(lua);

    // One that states almost nothing.
    auto reg = lua.do_string(R"(
        -- The defaults are written into the table that is handed in, so it is kept.
        bp_mobile = {
            BlueprintId = 'test0001',
            SizeX = 1.4, SizeZ = 2.1,
            Physics = { MaxSpeed = 3.0, MotionType = 'RULEUMT_Land' },
            Weapon = { { Label = 'Gun' } },
        }
        RegisterUnitBlueprint(bp_mobile)
        -- A building: without a speed, so -1.0 stays (Moho 0x1010dcc0).
        bp_structure = {
            BlueprintId = 'test0002',
            SizeX = 5.0, SizeZ = 5.0,
            Physics = { SkirtSizeX = 8, SkirtSizeZ = 8 },
        }
        RegisterUnitBlueprint(bp_structure)
    )");
    REQUIRE(reg.ok());

    auto check = lua.do_string(R"(
        local bad = {}
        local function eq(id, path, want, got)
            if got ~= want then
                table.insert(bad, id .. '.' .. path .. ' = ' .. tostring(got) ..
                             ' (want ' .. tostring(want) .. ')')
            end
        end
        local a = bp_mobile

        -- A text is empty, for unitview.lua adds to this one without asking.
        eq('a', 'StrategicIconName', '', a.StrategicIconName)

        -- Whole numbers, 10 at first (Moho 0x1010e350).
        eq('a', 'Intel.VisionRadius', 10, a.Intel.VisionRadius)
        eq('a', 'Intel.WaterVisionRadius', 10, a.Intel.WaterVisionRadius)
        -- and the others 0
        eq('a', 'Intel.RadarRadius', 0, a.Intel.RadarRadius)
        eq('a', 'Intel.SonarRadius', 0, a.Intel.SonarRadius)
        eq('a', 'Intel.OmniRadius', 0, a.Intel.OmniRadius)
        eq('a', 'Intel.CloakFieldRadius', 0, a.Intel.CloakFieldRadius)

        -- The footprint is the size rounded up (Moho 0x10100a70).
        eq('a', 'Footprint.SizeX', 2, a.Footprint.SizeX)
        eq('a', 'Footprint.SizeZ', 3, a.Footprint.SizeZ)
        -- without a skirt it is the footprint (Moho 0x1010deab)
        eq('a', 'Physics.SkirtSizeX', 2, a.Physics.SkirtSizeX)
        eq('a', 'Physics.SkirtSizeZ', 3, a.Physics.SkirtSizeZ)

        -- MaxSpeedReverse: -1.0 at first (Moho 0x1010db83), and then MaxSpeed for what moves
        -- (0x1010dce6).
        eq('a', 'Physics.MaxSpeedReverse', 3.0, a.Physics.MaxSpeedReverse)
        eq('a', 'Physics.MaxAcceleration', 0, a.Physics.MaxAcceleration)
        eq('a', 'Physics.TurnRate', 0, a.Physics.TurnRate)

        -- 1.0 (Moho 0x1010d960).
        eq('a', 'Air.TurnSpeed', 1, a.Air.TurnSpeed)

        -- 1.0, though it has no Defense at all (Moho 0x1010e300).
        eq('a', 'Defense.MaxHealth', 1, a.Defense.MaxHealth)
        eq('a', 'Defense.Health', 1, a.Defense.Health)
        -- ThreatLevel is not a field that scripts see in retail, so it stays away.
        if a.Defense.ThreatLevel ~= nil then
            table.insert(bad, 'a.Defense.ThreatLevel was synthesized to ' ..
                         tostring(a.Defense.ThreatLevel))
        end
        -- Names that only scripts know are nil where the file leaves them out, and nil is less
        -- than any number. XAB3301 is asked for the first two.
        eq('a', 'Intel.RemoteViewingRadius', nil, a.Intel.RemoteViewingRadius)
        eq('a', 'Economy.InitialRemoteViewingEnergyDrain', nil, a.Economy.InitialRemoteViewingEnergyDrain)
        eq('a', 'Economy.MaintenanceConsumptionPerSecondEnergy', nil, a.Economy.MaintenanceConsumptionPerSecondEnergy)
        eq('a', 'MaintenanceConsumptionPerSecondEnergy > 0', false, a.Economy.MaintenanceConsumptionPerSecondEnergy > 0)
        eq('a', 'Defense.RegenRate', 0, a.Defense.RegenRate)
        eq('a', 'Defense.Shield.ShieldSize', 0, a.Defense.Shield.ShieldSize)
        eq('a', 'Defense.Shield.RegenAssistMult', 1,
           a.Defense.Shield.RegenAssistMult)
        eq('a', 'General.CapCost', 1, a.General.CapCost)
        eq('a', 'General.UpgradesTo', '', a.General.UpgradesTo)
        eq('a', 'General.UpgradesFrom', 'none', a.General.UpgradesFrom)
        eq('a', 'General.UpgradesFromBase', 'none', a.General.UpgradesFromBase)
        eq('a', 'CollisionOffsetX', 0, a.CollisionOffsetX)
        eq('a', 'CollisionOffsetY', 0, a.CollisionOffsetY)
        eq('a', 'CollisionOffsetZ', 0, a.CollisionOffsetZ)

        -- Weapons (Moho 0x1010df30).
        local w = a.Weapon[1]
        eq('a', 'Weapon[1].Damage', 0, w.Damage)
        eq('a', 'Weapon[1].DamageRadius', 0, w.DamageRadius)
        eq('a', 'Weapon[1].MinRadius', 0, w.MinRadius)
        eq('a', 'Weapon[1].MaxRadius', 0, w.MaxRadius)
        eq('a', 'Weapon[1].RateOfFire', 1, w.RateOfFire)

        local b = bp_structure
        -- a skirt that is stated stays, and the footprint is the size rounded up
        eq('b', 'Physics.SkirtSizeX', 8, b.Physics.SkirtSizeX)
        eq('b', 'Footprint.SizeX', 5, b.Footprint.SizeX)
        -- without a speed it stays -1.0
        eq('b', 'Physics.MaxSpeed', 0, b.Physics.MaxSpeed)
        eq('b', 'Physics.MaxSpeedReverse', -1, b.Physics.MaxSpeedReverse)

        if table.getn(bad) > 0 then
            error('wrong defaults: ' .. table.concat(bad, '; '))
        end
    )");
    const std::string why = check.ok() ? std::string() : check.error().message;
    INFO(why);
    REQUIRE(check.ok());
}

// -- The skirt --
// Retail changes it after loading (Moho 0x1010dcc0): its offset is never above 0, and it is
// never smaller than the footprint.
TEST_CASE("unit blueprint skirt rewrite matches retail",
          "[blueprints]") {
    osc::lua::LuaState lua;
    osc::blueprints::BlueprintStore store(lua.raw());
    lua.set_blueprint_store(&store);
    osc::lua::register_blueprint_store_bindings(lua);

    auto reg = lua.do_string(R"(
        -- Like UEB5204: a skirt of 0 under a footprint of 1x1 becomes the footprint.
        bp_zero = {
            BlueprintId = 'test0101',
            SizeX = 1.0, SizeZ = 1.0,
            Footprint = { SizeX = 1, SizeZ = 1 },
            Physics = { SkirtSizeX = 0, SkirtSizeZ = 0 },
        }
        RegisterUnitBlueprint(bp_zero)
        -- One side below the footprint and one above.
        bp_partial = {
            BlueprintId = 'test0102',
            SizeX = 4.0, SizeZ = 4.0,
            Physics = { SkirtSizeX = 2, SkirtSizeZ = 9 },
        }
        RegisterUnitBlueprint(bp_partial)
        -- Above 0 becomes 0, and below stays.
        bp_offset = {
            BlueprintId = 'test0103',
            SizeX = 2.0, SizeZ = 2.0,
            Physics = { SkirtOffsetX = 2.5, SkirtOffsetZ = -1.5 },
        }
        RegisterUnitBlueprint(bp_offset)
    )");
    REQUIRE(reg.ok());

    auto check = lua.do_string(R"(
        local bad = {}
        local function eq(id, path, want, got)
            if got ~= want then
                table.insert(bad, id .. '.' .. path .. ' = ' .. tostring(got) ..
                             ' (want ' .. tostring(want) .. ')')
            end
        end
        eq('zero', 'Physics.SkirtSizeX', 1, bp_zero.Physics.SkirtSizeX)
        eq('zero', 'Physics.SkirtSizeZ', 1, bp_zero.Physics.SkirtSizeZ)
        eq('partial', 'Physics.SkirtSizeX', 4, bp_partial.Physics.SkirtSizeX)
        eq('partial', 'Physics.SkirtSizeZ', 9, bp_partial.Physics.SkirtSizeZ)
        eq('offset', 'Physics.SkirtOffsetX', 0, bp_offset.Physics.SkirtOffsetX)
        eq('offset', 'Physics.SkirtOffsetZ', -1.5,
           bp_offset.Physics.SkirtOffsetZ)
        -- 0 and not nil
        eq('zero', 'Physics.SkirtOffsetX', 0, bp_zero.Physics.SkirtOffsetX)
        if table.getn(bad) > 0 then
            error('wrong skirt rewrite: ' .. table.concat(bad, '; '))
        end
    )");
    const std::string why = check.ok() ? std::string() : check.error().message;
    INFO(why);
    REQUIRE(check.ok());
}

// -- The footprint --
// Units that move get the one of footprints.lua that is nearest: the same layers, the smallest
// max(|dX|, |dZ|), the first of equals (Moho 0x10117ea0). Before the skirt, which goes by it.
TEST_CASE("unit blueprint footprint snap matches retail",
          "[blueprints]") {
    osc::lua::LuaState lua;
    osc::blueprints::BlueprintStore store(lua.raw());
    lua.set_blueprint_store(&store);
    osc::lua::register_blueprint_store_bindings(lua);

    auto reg = lua.do_string(R"(
        -- The ones for land, as in vanilla's footprints.lua.
        SpecFootprints {
            { Name = 'Vehicle1x1', SizeX = 1, SizeZ = 1, Caps = 0x01 },
            { Name = 'Vehicle2x2', SizeX = 2, SizeZ = 2, Caps = 0x01 },
            { Name = 'Vehicle5x5', SizeX = 5, SizeZ = 5, Caps = 0x01 },
        }
        -- Like UEL0202, 1 by 2: 1x1 and 2x2 are both off by 1, and the first one counts.
        bp_snap_tie = {
            BlueprintId = 'test0201',
            SizeX = 1.0, SizeZ = 2.0,
            Footprint = { SizeX = 1, SizeZ = 2 },
            Physics = { MaxSpeed = 3.0, MotionType = 'RULEUMT_Land' },
        }
        RegisterUnitBlueprint(bp_snap_tie)
        -- 3 by 3 gets 2x2, which is nearer than 5x5.
        bp_snap_down = {
            BlueprintId = 'test0202',
            SizeX = 3.0, SizeZ = 3.0,
            Physics = { MaxSpeed = 2.0, MotionType = 'RULEUMT_Land',
                        SkirtSizeX = 0, SkirtSizeZ = 0 },
        }
        RegisterUnitBlueprint(bp_snap_down)
        -- A building keeps its own, because it has no speed.
        bp_structure_ns = {
            BlueprintId = 'test0203',
            SizeX = 3.0, SizeZ = 3.0,
            Footprint = { SizeX = 3, SizeZ = 3 },
            Physics = {},
        }
        RegisterUnitBlueprint(bp_structure_ns)
        -- And so does an aircraft.
        bp_air_ns = {
            BlueprintId = 'test0204',
            SizeX = 1.0, SizeZ = 2.0,
            Footprint = { SizeX = 1, SizeZ = 2 },
            Physics = { MaxSpeed = 10.0, MotionType = 'RULEUMT_Air' },
        }
        RegisterUnitBlueprint(bp_air_ns)
        -- Empty again, because the list is one for all tests.
        SpecFootprints {}
    )");
    REQUIRE(reg.ok());

    auto check = lua.do_string(R"(
        local bad = {}
        local function eq(id, path, want, got)
            if got ~= want then
                table.insert(bad, id .. '.' .. path .. ' = ' .. tostring(got) ..
                             ' (want ' .. tostring(want) .. ')')
            end
        end
        eq('tie', 'Footprint.SizeX', 1, bp_snap_tie.Footprint.SizeX)
        eq('tie', 'Footprint.SizeZ', 1, bp_snap_tie.Footprint.SizeZ)
        eq('down', 'Footprint.SizeX', 2, bp_snap_down.Footprint.SizeX)
        eq('down', 'Footprint.SizeZ', 2, bp_snap_down.Footprint.SizeZ)
        -- the skirt goes by the new footprint: 2 and not 3
        eq('down', 'Physics.SkirtSizeX', 2, bp_snap_down.Physics.SkirtSizeX)
        eq('struct', 'Footprint.SizeX', 3, bp_structure_ns.Footprint.SizeX)
        eq('air', 'Footprint.SizeZ', 2, bp_air_ns.Footprint.SizeZ)
        if table.getn(bad) > 0 then
            error('wrong footprint snap: ' .. table.concat(bad, '; '))
        end
    )");
    const std::string why = check.ok() ? std::string() : check.error().message;
    INFO(why);
    REQUIRE(check.ok());
}

TEST_CASE("prop blueprint defaults match the retail constructors",
          "[blueprints]") {
    osc::lua::LuaState lua;
    osc::blueprints::BlueprintStore store(lua.raw());
    lua.set_blueprint_store(&store);
    osc::lua::register_blueprint_store_bindings(lua);

    // A prop that states nothing. The numbers are written into the table that was handed in, so
    // it is kept.
    auto reg = lua.do_string(R"(
        bp_prop_none = { BlueprintId = 'testprop0001' }
        RegisterPropBlueprint(bp_prop_none)
        -- A prop with both numbers keeps them.
        bp_prop_authored = {
            BlueprintId = 'testprop0002',
            Economy = { ReclaimMassMax = 42, ReclaimEnergyMax = 17 },
        }
        RegisterPropBlueprint(bp_prop_authored)
    )");
    REQUIRE(reg.ok());

    auto check = lua.do_string(R"(
        local bad = {}
        local function eq(id, path, want, got)
            if got ~= want then
                table.insert(bad, id .. '.' .. path .. ' = ' .. tostring(got) ..
                             ' (want ' .. tostring(want) .. ')')
            end
        end
        local p = bp_prop_none
        -- Without any it has the table all the same, with 0 for both.
        eq('p', 'Economy.ReclaimMassMax', 0, p.Economy.ReclaimMassMax)
        eq('p', 'Economy.ReclaimEnergyMax', 0, p.Economy.ReclaimEnergyMax)
        local q = bp_prop_authored
        eq('q', 'Economy.ReclaimMassMax', 42, q.Economy.ReclaimMassMax)
        eq('q', 'Economy.ReclaimEnergyMax', 17, q.Economy.ReclaimEnergyMax)

        if table.getn(bad) > 0 then
            error('wrong defaults: ' .. table.concat(bad, '; '))
        end
    )");
    const std::string why = check.ok() ? std::string() : check.error().message;
    INFO(why);
    REQUIRE(check.ok());
}

TEST_CASE("BlueprintStore keeps per-state refs (sim + UI states)",
          "[blueprints]") {
    osc::lua::LuaState sim_lua;
    osc::lua::LuaState ui_lua;
    osc::blueprints::BlueprintStore store(sim_lua.raw());

    register_test_bp(store, sim_lua.raw(), "test0001",
                     "sim-copy");
    register_test_bp(store, ui_lua.raw(), "test0001",
                     "ui-copy");

    auto* entry = store.find("test0001");
    REQUIRE(entry != nullptr);

    // Each Lua state has a table of its own.
    REQUIRE(pushed_marker(store, *entry, sim_lua.raw()) == "sim-copy");
    REQUIRE(pushed_marker(store, *entry, ui_lua.raw()) == "ui-copy");
}

TEST_CASE("BlueprintStore rebind clears primary refs, keeps UI refs",
          "[blueprints]") {
    osc::lua::LuaState sim_lua;
    osc::lua::LuaState ui_lua;
    osc::blueprints::BlueprintStore store(sim_lua.raw());

    register_test_bp(store, sim_lua.raw(), "test0001",
                     "sim-copy");
    register_test_bp(store, ui_lua.raw(), "test0001",
                     "ui-copy");

    // As between two matches: the simulation's state is made anew, and the interface's stays.
    osc::lua::LuaState new_sim_lua;
    store.rebind(new_sim_lua.raw());

    auto* entry = store.find("test0001");
    REQUIRE(entry != nullptr);
    REQUIRE(pushed_marker(store, *entry, ui_lua.raw()) == "ui-copy");
    REQUIRE(pushed_marker(store, *entry, new_sim_lua.raw()) ==
            "<not-a-table>");

    // The new state fills it again.
    register_test_bp(store, new_sim_lua.raw(),
                     "test0001", "new-sim-copy");
    REQUIRE(pushed_marker(store, *entry, new_sim_lua.raw()) ==
            "new-sim-copy");
    REQUIRE(pushed_marker(store, *entry, ui_lua.raw()) == "ui-copy");

    // Before the state is gone, as in the program.
    store.rebind(nullptr);
}

TEST_CASE("A blueprint's true/false field takes retail's six words", "[blueprint]") {
    lua_State* L = lua_open();
    const auto reads = [&](const char* value, bool fallback) {
        const std::string chunk = std::string("return ") + value;
        REQUIRE(luaL_loadbuffer(L, chunk.data(), chunk.size(), "value") == 0);
        REQUIRE(lua_pcall(L, 0, 1, 0) == 0);
        const bool v = osc::sim::blueprint_bool(L, -1, fallback);
        lua_pop(L, 1);
        return v;
    };
    for (const char* yes : {"true", "1", "'true'", "'Yes'", "'1'"}) CHECK(reads(yes, false));
    for (const char* no : {"false", "0", "'FALSE'", "'no'", "'0'"}) CHECK_FALSE(reads(no, true));
    // Anything else leaves the field as it was.
    for (const char* other : {"nil", "2", "0.5", "'on'", "''", "{}"}) {
        CHECK(reads(other, true));
        CHECK_FALSE(reads(other, false));
    }
    lua_close(L);
}

// What the original's constructors leave in a blueprint that states nothing, read by running
// them (exe 0x00524f80 for units, 0x00525fc0 for weapons, 0x00522240 for projectiles; the same
// in FAF), and then what it does after loading (0x00525540, 0x00525d60).
TEST_CASE("an empty blueprint gives the original's defaults", "[blueprints]") {
    osc::lua::LuaState lua;
    osc::blueprints::BlueprintStore store(lua.raw());
    lua.set_blueprint_store(&store);
    osc::sim::SimState sim(lua.raw(), &store);
    osc::lua::register_moho_bindings(lua, sim);
    osc::lua::register_sim_bindings(lua, sim);
    osc::lua::register_blueprint_store_bindings(lua);
    sim.add_army("ARMY_1", "ARMY_1");

    const auto r = lua.do_string(R"(
        rawset(_G, '__blueprints', {})
        local empty = { BlueprintId = 'empty01', Weapon = { {} } }
        __blueprints.empty01 = empty
        RegisterUnitBlueprint(empty)
        local long = { BlueprintId = 'long01', SizeX = 2, SizeY = 3, SizeZ = 4,
            Physics = { MaxSpeed = 3, MotionType = 'RULEUMT_Land', BackUpDistance = 0 },
            AI = { GuardScanRadius = 7 } }
        RegisterUnitBlueprint(long)
        local want = {
            Physics = { MaxSpeed = 0, MaxSpeedReverse = -1, MaxAcceleration = 0, TurnRate = 0, TurnRadius = 5,
                RotateOnSpotThreshold = 0.5, LayerChangeOffsetHeight = -0.1, Elevation = 0,
                BackUpDistance = 3, SkirtSizeX = 1, SkirtSizeZ = 1, SkirtOffsetX = 0, SkirtOffsetZ = 0 },
            AI = { GuardScanRadius = 25, GuardReturnRadius = 50, StagingPlatformScanRadius = 300,
                RefuelingMultiplier = 1, RefuelingRepairAmount = 20, RepairConsumeEnergy = 2, RepairConsumeMass = 0.5 },
            Air = { CanFly = false, Winged = false, FlyInWater = false, AutoLandTime = 0, MaxAirspeed = 0, MinAirspeed = 0,
                TurnSpeed = 1, CombatTurnSpeed = 1, StartTurnDistance = 3, TightTurnMultiplier = 1, SustainedTurnThreshold = 10,
                LiftFactor = 5, BankFactor = 0.5, BankForward = false, EngageDistance = 0, BreakOffTrigger = 0,
                BreakOffDistance = 0, BreakOffIfNearNewTarget = false, KMove = 1, KMoveDamping = 1, KLift = 1, KLiftDamping = 1,
                KTurn = 3, KTurnDamping = 3, KRoll = 3, KRollDamping = 3, CirclingTurnMult = 3, CirclingRadiusChangeMinRatio = 0.6,
                CirclingRadiusChangeMaxRatio = 0.9, CirclingRadiusVsAirMult = 1, CirclingElevationChangeRatio = 0.25,
                CirclingFlightChangeFrequency = 2, CirclingDirChange = true, HoverOverAttack = false,
                RandomBreakOffDistanceMult = 1.5, RandomMinChangeCombatStateTime = 3, RandomMaxChangeCombatStateTime = 6,
                TransportHoverHeight = 0, PredictAheadForBombDrop = 0 },
            Intel = { VisionRadius = 10, WaterVisionRadius = 10, RadarRadius = 0, SonarRadius = 0, OmniRadius = 0,
                RadarStealthFieldRadius = 0, SonarStealthFieldRadius = 0, CloakFieldRadius = 0 },
            Transport = { TransportClass = 1, ClassGenericUpTo = 0, Class2AttachSize = 2, Class3AttachSize = 6,
                Class4AttachSize = 1, ClassSAttachSize = 0, AirClass = false, StorageSlots = 0, DockingSlots = 0, RepairRate = 0 },
            Defense = { MaxHealth = 1, Health = 1, RegenRate = 0 },
            Economy = { BuildCostEnergy = 0, BuildCostMass = 0, BuildRate = 1, BuildTime = 0, StorageEnergy = 0, StorageMass = 0,
                NaturalProducer = false, InitialRallyX = 0, InitialRallyZ = 5, NeedToFaceTargetToBuild = false,
                SacrificeMassMult = 0, SacrificeEnergyMult = 0, MaxBuildDistance = 5 },
            General = { UpgradesTo = '', UpgradesFrom = 'none', UpgradesFromBase = 'none', CapCost = 1 },
        }
        local bad = ''
        local function compare(name, has, wants)
            for field, value in wants do
                local got = has[field]
                local same = got == value or type(got) == 'number' and type(value) == 'number' and math.abs(got - value) < 1e-6
                if not same then bad = bad .. ' ' .. name .. '.' .. field .. '=' .. tostring(got) .. ' not ' .. tostring(value) end
            end
        end
        for block, wants in want do compare(block, empty[block] or {}, wants) end
        compare('Shield', empty.Defense.Shield, { ShieldSize = 0, RegenAssistMult = 1 })
        compare('Weapon', empty.Weapon[1], { Damage = 0, DamageRadius = 0, MinRadius = 0, MaxRadius = 0, RateOfFire = 1,
            Label = '', DisplayName = '' })
        -- What is stated stays, 0 as well, and the rest is by its own size.
        compare('long', long.Physics, { BackUpDistance = 0, MaxSpeedReverse = 3, SkirtSizeX = 2, SkirtSizeZ = 4 })
        compare('long', long.AI, { GuardScanRadius = 7, GuardReturnRadius = 50 })
        compare('long', long.Air, { StartTurnDistance = 12 })
        answer = bad
        unit = CreateUnit('empty01', 1, 50, 0, 50)
    )");
    if (!r) INFO(r.error().message);
    REQUIRE(r.ok());
    lua_getglobal(lua.raw(), "answer");
    CHECK(std::string(lua_tostring(lua.raw(), -1)) == "");
    lua_pop(lua.raw(), 1);

    // And what our own classes make of it: a body of 1 by 1 by 1, and a weapon that is not led,
    // has no missiles and no arc.
    const osc::sim::Unit* unit = nullptr;
    sim.entity_registry().for_each([&](osc::sim::Entity& e) {
        if (e.is_unit()) unit = static_cast<const osc::sim::Unit*>(&e);
    });
    REQUIRE(unit);
    CHECK(unit->turn_radius() == 5);
    CHECK(unit->rotate_on_spot_threshold() == 0.5f);
    CHECK(unit->layer_change_offset_height() == -0.1f);
    CHECK(unit->backup_distance() == 3);
    CHECK(unit->guard_scan_radius() == 25);
    CHECK(unit->staging_scan_radius() == 300);
    CHECK(unit->blueprint_size().x == 1);
    CHECK(unit->blueprint_size().y == 1);
    CHECK(unit->blueprint_size().z == 1);
    CHECK(unit->collision_mass() == 0.49f);
    const auto& body = unit->collision_shape();
    CHECK(body.type == osc::sim::CollisionShapeType::BOX);
    CHECK((body.sx == 0.5f && body.sy == 0.5f && body.sz == 0.5f));
    CHECK((body.cx == 0 && body.cy == 0.5f && body.cz == 0));

    REQUIRE(unit->weapon_count() == 1);
    const osc::sim::Weapon& w = *unit->weapons().front();
    CHECK(w.muzzle_velocity == 0);
    CHECK(w.muzzle_velocity_random == 0);
    CHECK(w.muzzle_velocity_reduce_distance == 0);
    CHECK(w.projectile_lifetime == 0);
    CHECK(w.maximum_beam_length == 0);
    CHECK(w.max_range == 0);
    CHECK(w.min_range == 0);
    CHECK(w.rate_of_fire == 1);
    CHECK(w.max_height_diff == std::numeric_limits<osc::f32>::infinity());
    CHECK(w.tracking_radius == 1);
    CHECK(w.target_check_interval == 3);
    CHECK(w.always_recheck_target);
    CHECK(w.slaved_to_body_arc == 1);
    CHECK(w.heading_arc_center == 0);
    CHECK(w.heading_arc_range == 180);
    CHECK(w.firing_tolerance == 0.01f);
    CHECK(w.firing_randomness == 0);
    CHECK(w.lead_target);
    CHECK(w.attack_ground_tries == 3);
    CHECK(w.max_projectile_storage == 0);
    CHECK(w.bomb_drop_threshold == 1.5f);
    for (const bool off : {w.auto_initiate_attack, w.prefers_primary_target, w.stop_on_primary_busy, w.need_prep,
                           w.slaved_to_body, w.manual_fire, w.turreted, w.yaw_only_on_target, w.above_water_fire_only,
                           w.below_water_fire_only, w.above_water_targets_only, w.below_water_targets_only,
                           w.counted_projectile, w.nuke_weapon, w.overcharge_weapon, w.ignore_if_disabled,
                           w.cannot_attack_ground, w.need_compute_bomb_drop, w.use_firing_solution})
        CHECK_FALSE(off);

    // A bar and the brackets of a unit that states neither.
    const osc::renderer::LifeBarStyle bar;
    CHECK((bar.render && bar.offset == 0 && bar.size == 1 && bar.height == 0.1f));
}

TEST_CASE("a projectile has a body when its blueprint names a shape, not for its size",
          "[blueprints]") {
    // A projectile has no body unless it asks for one (exe 0x005222e5); units and props begin
    // with a box.
    osc::lua::LuaState lua;
    osc::sim::SimState sim{lua.raw(), nullptr};
    REQUIRE(lua.do_string(R"(
        __blueprints = {
            empty = {},
            sized = { SizeX = 0.5, SizeY = 0.5, SizeZ = 0.5, Physics = {} },
            boxed = { SizeX = 2, SizeY = 4, SizeZ = 6, CollisionShape = 'Box', Physics = {} },
            round = { CollisionShape = 'Sphere', Physics = {} },
        })").ok());
    const auto made = [&](const char* id) {
        osc::sim::Projectile shot;
        osc::sim::apply_projectile_blueprint_physics(lua.raw(), shot, id, sim.entity_registry());
        return shot.collision_shape();
    };
    using Type = osc::sim::CollisionShapeType;
    CHECK(made("empty").type == Type::NONE);
    CHECK(made("sized").type == Type::NONE);
    const auto box = made("boxed");
    CHECK(box.type == Type::BOX);
    CHECK((box.sx == 1 && box.sy == 2 && box.sz == 3 && box.cy == 2));
    const auto round = made("round");
    CHECK(round.type == Type::SPHERE);
    CHECK((round.sx == 0.5f && round.cy == 0.5f));
}
