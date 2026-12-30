// The functions of retail's CAiBrain, 66 of them. Seven that we do not have are missing on
// purpose, so that a script that calls one is told. Checked in small worlds made here, without
// the games' files.

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "lua/bindings/moho_internal.hpp"
#include "lua/category_utils.hpp"
#include "lua/engine_bindings.hpp"
#include "lua/lua_state.hpp"
#include "lua/moho_bindings.hpp"
#include "lua/sim_bindings.hpp"
#include "map/heightmap.hpp"
#include "map/terrain.hpp"
#include "sim/army_brain.hpp"
#include "sim/manipulator.hpp"
#include "sim/sim_state.hpp"
#include "sim/unit.hpp"

extern "C" {
#include <lauxlib.h>
#include <lua.h>
}

#include <algorithm>
#include <memory>
#include <set>
#include <sstream>
#include <string>
#include <vector>

namespace {

using osc::lua::MethodEntry;

std::set<std::string> names_from(const char* text) {
    std::istringstream stream(text);
    std::set<std::string> result;
    for (std::string name; stream >> name;)
        result.insert(std::move(name));
    return result;
}

const MethodEntry* find_method(const char* name) {
    for (const MethodEntry* method = osc::lua::aibrain_methods; method->name;
         ++method) {
        if (std::string(method->name) == name) return method;
    }
    return nullptr;
}

void push_method(lua_State* L, const char* name) {
    lua_getglobal(L, "moho");
    lua_pushstring(L, "aibrain_methods");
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
        osc::lua::push_category_name(L, "TEST");
        lua_setglobal(L, "testcat");

        REQUIRE(run("setmetatable(brain,{__index=moho.aibrain_methods})"));
    }

    bool run(const char* source) {
        auto result = lua.do_string(source);
        if (!result) UNSCOPED_INFO(result.error().message);
        return result.ok();
    }

    void flat_terrain(osc::u32 width, osc::u32 height, osc::u16 raw,
                      osc::f32 water = 0.0f, bool has_water = false) {
        osc::map::Heightmap hm(
            width, height, 1.0f,
            std::vector<osc::u16>((width + 1) * (height + 1), raw));
        sim.set_terrain(std::make_unique<osc::map::Terrain>(
            std::move(hm), water, has_water));
    }

    osc::sim::Unit* unit(const char* global, const char* blueprint,
                         osc::f32 x, osc::f32 z,
                         std::initializer_list<const char*> categories,
                         int army = 0) {
        auto created = std::make_unique<osc::sim::Unit>();
        created->set_army(army);
        created->set_blueprint_id(blueprint);
        created->set_position({x, 0.0f, z});
        for (const char* category : categories) created->add_category(category);
        const osc::u32 id = sim.entity_registry().register_entity(
            std::move(created));
        auto* raw = static_cast<osc::sim::Unit*>(sim.entity_registry().find(id));

        lua_State* L = lua.raw();
        lua_newtable(L);
        lua_pushstring(L, "_c_object");
        lua_pushlightuserdata(L, raw);
        lua_rawset(L, -3);
        lua_pushstring(L, "EntityId");
        lua_pushnumber(L, id);
        lua_rawset(L, -3);
        lua_pushvalue(L, -1);
        raw->set_lua_table_ref(luaL_ref(L, LUA_REGISTRYINDEX));
        lua_setglobal(L, global);
        return raw;
    }

    osc::sim::Unit* global_unit(const char* global) {
        lua_State* L = lua.raw();
        lua_getglobal(L, global);
        if (!lua_istable(L, -1)) {
            lua_pop(L, 1);
            return nullptr;
        }
        lua_pushstring(L, "_c_object");
        lua_rawget(L, -2);
        auto* result = static_cast<osc::sim::Unit*>(lua_touserdata(L, -1));
        lua_pop(L, 2);
        return result;
    }

    double global_number(const char* global) {
        lua_State* L = lua.raw();
        lua_getglobal(L, global);
        const double value = lua_tonumber(L, -1);
        lua_pop(L, 1);
        return value;
    }

    bool global_bool(const char* global) {
        lua_State* L = lua.raw();
        lua_getglobal(L, global);
        const bool value = lua_toboolean(L, -1) != 0;
        lua_pop(L, 1);
        return value;
    }
};

} // namespace

TEST_CASE("tranche 4 names exactly 59 executable CAiBrain contracts",
          "[binding][contract][aibrain]") {
    const auto expected = names_from(R"(
AssignThreatAtPosition AssignUnitsToPlatoon BuildPlatoon BuildStructure BuildUnit CanBuildPlatoon
CanBuildStructureAt CheckBlockingTerrain CreateResourceBuildingNearest
CreateUnitNearSpot DecideWhatToBuild DisbandPlatoon FindPlaceToBuild FindUnit
FindUpgradeBP GetArmyIndex GetArmyStartPos GetArmyStat GetAttackVectors GetAvailableFactories
GetBlueprintStat GetCurrentEnemy GetCurrentUnits GetEconomyIncome
GetEconomyRequested GetEconomyStored GetEconomyStoredRatio GetEconomyTrend
GetEconomyUsage GetFactionIndex GetListOfUnits GetMapWaterRatio GetNoRushTicks GetPersonality
GetHighestThreatPosition
GetNumUnitsAroundPoint GetPlatoonUniquelyNamed GetPlatoonsList GetUnitBlueprint
GetThreatAtPosition GetThreatBetweenPositions GetThreatsAroundPosition
GetUnitsAroundPoint GiveResource GiveStorage IsAnyEngineerBuilding
IsOpponentAIRunning MakePlatoon NumCurrentlyBuilding PickBestAttackVector PlatoonExists
RemoveArmyStatsTrigger SetArmyStat SetArmyStatsTrigger SetCurrentEnemy
SetCurrentPlan SetResourceSharing SetUpAttackVectorsToArmy TakeResource
)");
    const auto class_c = names_from(R"(
AddArmyStat DisbandPlatoonUniquelyNamed
FindClosestArmyWithBase FindUnitToUpgrade
GetNumPlatoonsTemplateNamed GetNumPlatoonsWithAI
SetGreaterOf
)");

    std::set<std::string> actual;
    std::size_t count = 0;
    for (const MethodEntry* method = osc::lua::aibrain_methods; method->name;
         ++method) {
        INFO(method->name);
        REQUIRE(method->retail_contract != nullptr); // none of our own
        ++count;
        CHECK(method->retail_arity_mask != 0);
        CHECK(std::string(method->retail_contract).size() >= 12);
        CHECK(actual.insert(method->name).second);
    }
    CHECK(count == 59);
    CHECK(expected.size() == 59);
    CHECK(class_c.size() == 7);
    CHECK(actual == expected);
    for (const auto& name : class_c) CHECK(find_method(name.c_str()) == nullptr);
}

TEST_CASE("audited CAiBrain methods enforce recovered stack counts",
          "[binding][contract][aibrain][arity]") {
    Fixture fixture;
    lua_State* L = fixture.lua.raw();
    for (const MethodEntry* method = osc::lua::aibrain_methods; method->name;
         ++method) {
        if (!method->retail_contract) continue;

        push_method(L, method->name);
        REQUIRE(lua_pcall(L, 0, LUA_MULTRET, 0) != 0);
        REQUIRE(lua_tostring(L, -1) != nullptr);
        CHECK(std::string(lua_tostring(L, -1)).find("takes this many arguments") !=
              std::string::npos);
        lua_settop(L, 0);

        for (int count = 1; count < 64; ++count) {
            if ((method->retail_arity_mask & (osc::u64{1} << count)) == 0)
                continue;
            push_method(L, method->name);
            lua_newtable(L); // receiver-shaped dead handle
            for (int argument = 1; argument < count; ++argument)
                lua_pushnumber(L, 0);
            const int status = lua_pcall(L, count, LUA_MULTRET, 0);
            if (status != 0) {
                REQUIRE(lua_tostring(L, -1) != nullptr);
                CHECK(std::string(lua_tostring(L, -1))
                          .find("takes this many arguments") ==
                      std::string::npos);
            }
            lua_settop(L, 0);
        }
    }
}

TEST_CASE("idle and built filters answer different CAiBrain questions",
          "[binding][contract][aibrain][relation][idle]") {
    Fixture fixture;
    auto* first = fixture.unit("first", "engineer", 1.0f, 1.0f,
                               {"TEST", "ENGINEER"});
    auto* busy = fixture.unit("busy", "factory_busy", 10.0f, 10.0f,
                              {"TEST", "FACTORY"});
    fixture.unit("idle_factory", "factory_idle", 100.0f, 100.0f,
                 {"TEST", "FACTORY"});
    auto* unfinished = fixture.unit("unfinished", "factory_unfinished", 12.0f,
                                    10.0f, {"TEST", "FACTORY"});
    busy->set_build_target_id(999);
    unfinished->set_is_being_built(true);

    REQUIRE(fixture.run(R"(
built = brain:GetListOfUnits(testcat, false, true)
idle = brain:GetListOfUnits(testcat, true, false)
found = brain:FindUnit(testcat, true)
factories = brain:GetAvailableFactories()
near = brain:GetAvailableFactories({10,0,10}, 5)
assert(table.getn(built) == 3)
assert(table.getn(idle) == 2)
assert(found == first)
assert(table.getn(factories) == 2)
assert(table.getn(near) == 1 and near[1] == busy)
)"));
    CHECK(first != nullptr);
}

TEST_CASE("resource transfer conserves and clamps the stored quantity",
          "[binding][contract][aibrain][relation][resource]") {
    Fixture fixture;
    fixture.brain->set_stored_resources(10.0, 20.0);
    REQUIRE(fixture.run(R"(
before = brain:GetEconomyStored('MASS')
taken1 = brain:TakeResource('Mass', 4)
middle = brain:GetEconomyStored('MASS')
taken2 = brain:TakeResource('Mass', 20)
after = brain:GetEconomyStored('MASS')
)"));
    const double before = fixture.global_number("before");
    const double taken1 = fixture.global_number("taken1");
    const double middle = fixture.global_number("middle");
    const double taken2 = fixture.global_number("taken2");
    const double after = fixture.global_number("after");
    CHECK(before == Catch::Approx(middle + taken1));
    CHECK(middle == Catch::Approx(after + taken2));
    CHECK(taken2 <= middle);
    CHECK(after == Catch::Approx(0.0));
}

TEST_CASE("category-scoped stats triggers fold matching blueprint rows",
          "[binding][contract][aibrain][relation][stats-trigger]") {
    Fixture fixture;
    osc::sim::Unit matching;
    matching.set_blueprint_id("matching");
    matching.add_category("TEST");
    osc::sim::Unit other;
    other.set_blueprint_id("other");
    other.add_category("OTHER");
    fixture.brain->add_blueprint_stat(matching, "Units_Active", 2.0, false);
    fixture.brain->add_blueprint_stat(other, "Units_Active", 20.0, false);

    REQUIRE(fixture.run(
        "brain:SetArmyStatsTrigger('Units_Active','test-only',"
        "'GreaterThanOrEqual',3,testcat)"));
    CHECK(fixture.brain->take_fired_stats_triggers(fixture.lua.raw()).empty());

    fixture.brain->add_blueprint_stat(matching, "Units_Active", 1.0, false);
    auto fired = fixture.brain->take_fired_stats_triggers(fixture.lua.raw());
    REQUIRE(fired.size() == 1);
    CHECK(fired.front().trigger_name == "test-only");
}

TEST_CASE("map and arc queries respond to their terrain input",
          "[binding][contract][aibrain][relation][terrain]") {
    Fixture fixture;
    fixture.flat_terrain(32, 32, 10, 5.0f, true);
    REQUIRE(fixture.run("dry=brain:GetMapWaterRatio()"));
    const double dry = fixture.global_number("dry");
    fixture.flat_terrain(32, 32, 0, 5.0f, true);
    REQUIRE(fixture.run("wet=brain:GetMapWaterRatio()"));
    const double wet = fixture.global_number("wet");
    CHECK(wet > dry);
    CHECK(dry >= 0.0);
    CHECK(wet <= 1.0);

    // A ridge at x = 2 is in the way of a flat shot and not of a high one. The target's place
    // is a quarter higher, as in retail.
    std::vector<osc::u16> ridge(5 * 3, 0);
    for (int z = 0; z < 3; ++z) ridge[z * 5 + 2] = 3;
    osc::map::Heightmap hm(4, 2, 1.0f, std::move(ridge));
    fixture.sim.set_terrain(std::make_unique<osc::map::Terrain>(
        std::move(hm), 0.0f, false));
    REQUIRE(fixture.run(R"(
straight=brain:CheckBlockingTerrain({0,1,1},{4,1,1},'none')
low=brain:CheckBlockingTerrain({0,1,1},{4,1,1},'low')
high=brain:CheckBlockingTerrain({0,1,1},{4,1,1},'high')
)"));
    CHECK(fixture.global_bool("straight"));
    CHECK(fixture.global_bool("low"));
    CHECK_FALSE(fixture.global_bool("high"));
}

TEST_CASE("prebuilt helpers use authoritative deterministic spawn paths",
          "[binding][contract][aibrain][relation][spawn]") {
    Fixture fixture;
    fixture.flat_terrain(64, 64, 0);
    fixture.sim.add_resource_deposit(
        osc::sim::ResourceDeposit{5.0f, 0.0f, 5.0f, 1.0f,
                                  osc::sim::ResourceDeposit::Mass});
    fixture.sim.add_resource_deposit(
        osc::sim::ResourceDeposit{20.0f, 0.0f, 20.0f, 1.0f,
                                  osc::sim::ResourceDeposit::Mass});
    REQUIRE(fixture.run(R"(
rawset(_G, '__blueprints', { mex = { Physics = { BuildRestriction = 'RULEUBR_OnMassDeposit' } }, starter = {} })
mex=brain:CreateResourceBuildingNearest('mex',18,18)
near=brain:CreateUnitNearSpot('starter',40,40)
)"));
    auto* mex = fixture.global_unit("mex");
    auto* near = fixture.global_unit("near");
    REQUIRE(mex != nullptr);
    REQUIRE(near != nullptr);
    CHECK(mex->army() == 0);
    CHECK(mex->position().x == Catch::Approx(20.0f));
    CHECK(mex->position().z == Catch::Approx(20.0f));
    CHECK(near->army() == 0);
    CHECK(near->position().x == Catch::Approx(40.0f));
    CHECK(near->position().z == Catch::Approx(40.0f));
}

TEST_CASE("AverageJoe personality uses the recovered midpoint contract",
          "[binding][contract][aibrain][relation][personality]") {
    Fixture fixture;
    REQUIRE(fixture.run(R"(
local decoy = {'Rush'}
local average = {'AverageJoe'}
average[4] = {2, 6}
average[19] = {10, 14}
average[20] = {20, 26}
average[21] = {30, 38}
average[22] = {40, 50}
AIPersonalityTemplate = {decoy, average}

personality1 = brain:GetPersonality()
personality2 = brain:GetPersonality()
same_personality = personality1 == personality2
platoon_size = personality1:GetPlatoonSize()
air = personality1:GetAirUnitsEmphasis()
tank = personality1:GetTankUnitsEmphasis()
bot = personality1:GetBotUnitsEmphasis()
sea = personality1:GetSeaUnitsEmphasis()
adjusted = personality1:AdjustDelay(10, 2)
)"));

    CHECK(fixture.global_bool("same_personality"));
    CHECK(fixture.global_number("platoon_size") == Catch::Approx(4.0));
    CHECK(fixture.global_number("air") == Catch::Approx(12.0));
    CHECK(fixture.global_number("tank") == Catch::Approx(23.0));
    CHECK(fixture.global_number("bot") == Catch::Approx(34.0));
    CHECK(fixture.global_number("sea") == Catch::Approx(45.0));
    CHECK(fixture.global_number("adjusted") == Catch::Approx(20.0));
}

TEST_CASE("assigned threat is typed, spatial and decays in one brain",
          "[binding][contract][aibrain][relation][threat]") {
    Fixture fixture;
    // Threat is kept by squares of the map, so there has to be one.
    fixture.flat_terrain(256, 256, 10);
    REQUIRE(fixture.run(R"(
brain:AssignThreatAtPosition({64, 0, 64}, 20, .25, 'AntiSurface')
typed_before = brain:GetThreatAtPosition({64, 0, 64}, 1, false, 'AntiSurface')
wrong_type = brain:GetThreatAtPosition({64, 0, 64}, 1, false, 'Air')
distant = brain:GetThreatAtPosition({160, 0, 160}, 1, false, 'AntiSurface')
around = brain:GetThreatsAroundPosition({64, 0, 64}, 1, false, 'AntiSurface')
highest_pos, highest = brain:GetHighestThreatPosition(0, false, 'AntiSurface')
between = brain:GetThreatBetweenPositions({0, 0, 0}, {128, 0, 128}, false,
                                          'AntiSurface')
)"));

    CHECK(fixture.global_number("typed_before") == Catch::Approx(20.0));
    CHECK(fixture.global_number("wrong_type") == Catch::Approx(0.0));
    CHECK(fixture.global_number("distant") == Catch::Approx(0.0));
    CHECK(fixture.global_number("highest") ==
          Catch::Approx(fixture.global_number("typed_before")));
    CHECK(fixture.global_number("between") > 0.0);

    REQUIRE(fixture.run(R"(
assert(table.getn(around) == 1)
assert(around[1][3] == typed_before)
assert(highest_pos[1] == 80 and highest_pos[3] == 80) -- the middle of its square
)"));

    fixture.brain->influence().update(fixture.sim, 0);
    REQUIRE(fixture.run(R"(
typed_after = brain:GetThreatAtPosition({64, 0, 64}, 1, false, 'AntiSurface')
overall_after = brain:GetThreatAtPosition({64, 0, 64}, 1, false, 'Overall')
)"));
    // A quarter of what was assigned goes with every update, and the sum of all
    // kinds is made then.
    CHECK(fixture.global_number("typed_after") == Catch::Approx(15.0));
    CHECK(fixture.global_number("overall_after") == Catch::Approx(15.0));
}

TEST_CASE("attack vectors ring the current enemy's occupied cells",
          "[binding][contract][aibrain][relation][attack-vector]") {
    Fixture fixture;
    // Cells of 32 ogrids, as in retail; the enemy is in (0,0), whose middle is (16,16).
    fixture.flat_terrain(96, 96, 10);
    fixture.sim.add_army("ARMY_2", "ARMY_2");
    fixture.unit("eunit", "enemy_structure", 10.0f, 10.0f,
                 {"TEST", "STRUCTURE"}, 1);
    fixture.brain->set_current_enemy_index(1);

    lua_State* L = fixture.lua.raw();
    osc::lua::push_category_name(L, "OTHER");
    lua_setglobal(L, "othercat");

    REQUIRE(fixture.run(R"(
brain:SetUpAttackVectorsToArmy(testcat)
vecs = brain:GetAttackVectors()
assert(vecs ~= nil)
assert(table.getn(vecs) == 3)   -- the three empty cells bordering cell (0,0)
for _, v in vecs do
    assert(v.py == 0 and v.vy == 0)
    assert((v.px == 16 or v.px == 48) and (v.pz == 16 or v.pz == 48))  -- p is a cell centre
    assert(v.vx == 0 or v.vx == 32 or v.vx == -32)
    assert(v.vz == 0 or v.vz == 32 or v.vz == -32)
    -- to the middle of the enemy's cell, (16,16)
    assert(v.px + v.vx == 16 and v.pz + v.vz == 16)
end
)"));

    // Without an enemy nothing happens, and what was there stays.
    fixture.brain->set_current_enemy_index(-1);
    REQUIRE(fixture.run(R"(
brain:SetUpAttackVectorsToArmy(testcat)
still = brain:GetAttackVectors()
assert(still ~= nil and table.getn(still) == table.getn(vecs))
)"));

    // A category that nothing has: nil.
    fixture.brain->set_current_enemy_index(1);
    REQUIRE(fixture.run(R"(
brain:SetUpAttackVectorsToArmy(othercat)
empty = brain:GetAttackVectors()
assert(empty == nil)
)"));

    // All have the same target here, so the first is taken.
    auto* own = fixture.unit("ounit", "raider", 90.0f, 90.0f,
                             {"TEST", "MOBILE"}, 0);
    auto* platoon = fixture.brain->create_platoon("P1");
    fixture.brain->move_unit_to_platoon(platoon, own->entity_id());
    platoon->set_unit_squad(own->entity_id(), "Attack");
    lua_newtable(L);
    lua_pushstring(L, "_c_object");
    lua_pushlightuserdata(L, platoon);
    lua_rawset(L, -3);
    osc::lua::set_instance_metatable(L, lua_gettop(L), "platoon_methods",
                                     "__platoon_class");
    lua_setglobal(L, "plt");

    REQUIRE(fixture.run(R"(
brain:SetUpAttackVectorsToArmy(testcat)
vecs = brain:GetAttackVectors()
best = brain:PickBestAttackVector(plt, 'Attack', 'Enemy', 'Closest', testcat)
-- The original reads such words without regard to case (exe 0x00947f70).
small = brain:PickBestAttackVector(plt, 'Attack', 'enemy', 'COMPARE_closest', testcat)
assert(small and small.px == best.px and small.pz == best.pz)
assert(best ~= nil)
assert(best.px == vecs[1].px and best.pz == vecs[1].pz)
assert(best.vx == vecs[1].vx and best.vz == vecs[1].vz)
-- an unknown word is an error
ok1 = pcall(brain.PickBestAttackVector, brain, plt, 'Attack', 'Enemy', 'Bogus', testcat)
assert(not ok1)
-- seven values are refused, as in retail
ok2 = pcall(brain.PickBestAttackVector, brain, plt, 'Attack', 'Enemy', 'Closest', testcat, 'x')
assert(not ok2)
)"));

    // Without an enemy it is nil.
    fixture.brain->set_current_enemy_index(-1);
    REQUIRE(fixture.run(R"(
none = brain:PickBestAttackVector(plt, 'Attack', 'Enemy', 'Closest', testcat)
assert(none == nil)
)"));
}

TEST_CASE("foreign radius query obeys authored recon admission",
          "[aibrain][binding]") {
    Fixture f;
    f.sim.add_army("ARMY_2", "ARMY_2");
    f.sim.set_alliance(0, 1, osc::sim::Alliance::Enemy);
    f.unit("ownHelper", "own-helper", 20, 20, {"TEST"});
    f.unit("foreignHelper", "foreign-helper", 20, 20, {"TEST"}, 1);
    auto* visible = f.unit("ordinary", "ordinary", 20, 20,
                           {"TEST", "VISIBLETORECON"}, 1);
    // Neither DoNotTarget nor a field in the script's table decides; both of them have no such
    // field.
    visible->set_do_not_target(true);
    f.unit("distant", "distant", 200, 200,
           {"TEST", "VISIBLETORECON"}, 1);
    f.unit("wrongCategory", "wrong-category", 20, 20,
           {"VISIBLETORECON"}, 1);
    auto* dead = f.unit("dead", "dead", 20, 20,
                        {"TEST", "VISIBLETORECON"}, 1);
    dead->mark_destroyed();

    REQUIRE(f.run(R"(
        assert(foreignHelper.Blueprint == nil and ordinary.Blueprint == nil)
        -- A table of the script's own does not count.
        foreignHelper.CategoriesHash = {VISIBLETORECON=true}
        local enemies = brain:GetUnitsAroundPoint(testcat, {20,0,20}, 30, 'Enemy')
        assert(table.getn(enemies) == 1, 'foreign non-recon helper leaked into query')
        assert(enemies[1] == ordinary)
        assert(foreignHelper.Blueprint == nil, 'query must not invent Blueprint')
    )"));
}

// The first mission's file names its UEF and its civilians in neither's list of relations.
TEST_CASE("an army that nobody has spoken of is no enemy", "[aibrain][binding][alliance]") {
    Fixture f;
    f.sim.add_army("ARMY_2", "ARMY_2");
    f.unit("other", "other", 20, 20, {"TEST", "VISIBLETORECON"}, 1);
    REQUIRE(f.run(R"(
        local function around(word)
            return brain:GetNumUnitsAroundPoint(testcat, {20,0,20}, 30, word)
        end
        assert(IsAlly(1, 1) and not IsEnemy(1, 1) and not IsNeutral(1, 1), 'an army is its own ally')
        assert(not IsAlly(1, 2) and not IsEnemy(1, 2) and not IsNeutral(1, 2), 'nothing has been said')
        -- The queries have three words for it, and take the first.
        assert(around('Neutral') == 1 and around('Enemy') == 0 and around('Ally') == 0)
        SetAllianceOneWay(1, 2, 'Enemy')
        assert(IsEnemy(1, 2) and not IsEnemy(2, 1), 'only one of the two has said something')
        assert(around('Neutral') == 0 and around('Enemy') == 1)
        SetAlliance(1, 2, 'Neutral')
        assert(IsNeutral(1, 2) and IsNeutral(2, 1) and not IsEnemy(1, 2))
    )"));
}

TEST_CASE("own helpers bypass recon but allied foreign helpers do not",
          "[aibrain][binding]") {
    Fixture f;
    f.sim.add_army("ARMY_2", "ARMY_2");
    f.sim.set_alliance(0, 1, osc::sim::Alliance::Ally);
    f.unit("ownHelper", "own-helper", 20, 20, {"TEST"});
    f.unit("alliedHelper", "allied-helper", 20, 20, {"TEST"}, 1);
    f.unit("alliedOrdinary", "allied-ordinary", 20, 20,
           {"TEST", "VISIBLETORECON"}, 1);
    REQUIRE(f.run(R"(
        -- Without the word they are everybody's, own and foreign (exe 0x00581e67).
        local all = brain:GetUnitsAroundPoint(testcat, {20,0,20}, 30)
        assert(table.getn(all) == 2, 'without a word everybody that is known')
        assert(brain:GetNumUnitsAroundPoint(testcat, {20,0,20}, 30) == 2)
        local allies = brain:GetUnitsAroundPoint(testcat, {20,0,20}, 30, 'Ally')
        assert(table.getn(allies) == 2, 'allied foreign helper bypassed recon')
        local seenOwn, seenAlly = false, false
        for _, unit in allies do
            assert(unit ~= alliedHelper)
            if unit == ownHelper then seenOwn = true end
            if unit == alliedOrdinary then seenAlly = true end
        end
        assert(seenOwn and seenAlly)
    )"));
}

TEST_CASE("BuildPlatoon builds the maximum of each squad, one factory for each in turn",
          "[binding][aibrain][platoon][template]") {
    Fixture fixture;
    auto* first = fixture.unit("first", "factory_1", 1.0f, 1.0f, {"FACTORY"});
    auto* second = fixture.unit("second", "factory_2", 20.0f, 1.0f, {"FACTORY"});
    REQUIRE(fixture.run(R"(
        -- The campaign's templates have -1 for a minimum.
        brain:BuildPlatoon({'template', 'plan',
                            {'uel0201', -1, 3, 'Attack', 'None'},
                            {'uel0106', 4, 1, 'Attack', 'None'}}, {first, second}, 2)
    )"));
    const auto ordered = [](const osc::sim::Unit& factory, const char* what) {
        return std::count_if(factory.command_queue().begin(), factory.command_queue().end(),
                             [&](const osc::sim::UnitCommand& c) {
                                 return c.type == osc::sim::CommandType::BuildFactory &&
                                        c.blueprint_id == what;
                             });
    };
    CHECK(first->command_queue().size() == 3 * 2);
    CHECK(ordered(*first, "uel0201") == 3 * 2);
    CHECK(second->command_queue().size() == 1 * 2);
    CHECK(ordered(*second, "uel0106") == 1 * 2);
}

TEST_CASE("a factory is available that stands, is finished and has nothing to build",
          "[binding][aibrain][platoon]") {
    using osc::sim::CommandType;
    Fixture fixture;
    fixture.unit("idle", "factory", 10.0f, 10.0f, {"FACTORY"});
    fixture.unit("helper", "factory", 20.0f, 10.0f, {"FACTORY"});
    fixture.unit("builder", "factory", 30.0f, 10.0f, {"FACTORY"});
    fixture.unit("upgrading", "factory", 40.0f, 10.0f, {"FACTORY"});
    fixture.unit("carrier", "carrier", 50.0f, 10.0f, {"FACTORY", "MOBILE"});
    fixture.unit("unfinished", "factory", 60.0f, 10.0f, {"FACTORY"})->set_is_being_built(true);
    const auto order = [&](const char* who, CommandType type) {
        osc::sim::UnitCommand command;
        command.type = type;
        command.blueprint_id = "uel0201";
        fixture.global_unit(who)->push_command(command, false);
    };
    order("helper", CommandType::Guard);
    order("builder", CommandType::BuildFactory);
    order("upgrading", CommandType::Upgrade);
    CHECK(fixture.run(R"(
        local function names(factories)
            local s = ''
            for _, f in factories do
                s = s .. (f == idle and 'idle ' or f == helper and 'helper ' or 'another ')
            end
            return s
        end
        assert(names(brain:GetAvailableFactories()) == 'idle helper ')
        assert(names(brain:GetAvailableFactories({10, 0, 10}, 5)) == 'idle ')
        assert(names(brain:GetAvailableFactories({500, 0, 500}, 0)) == 'idle helper ', 'no radius')
    )"));
}
