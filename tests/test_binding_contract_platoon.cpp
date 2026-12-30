// The 49 functions of retail's CPlatoon.

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "lua/bindings/moho_internal.hpp"
#include "lua/category_utils.hpp"
#include "lua/engine_bindings.hpp"
#include "lua/lua_state.hpp"
#include "lua/moho_bindings.hpp"
#include "lua/sim_bindings.hpp"
#include "sim/army_brain.hpp"
#include "sim/formation_instance.hpp"
#include "sim/manipulator.hpp"
#include "sim/platoon.hpp"
#include "sim/sim_state.hpp"
#include "sim/unit.hpp"
#include "sim/weapon.hpp"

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

std::set<std::string> names_from(const char* text) {
    std::istringstream stream(text);
    std::set<std::string> result;
    for (std::string name; stream >> name;) result.insert(std::move(name));
    return result;
}

const MethodEntry* find_method(const char* name) {
    for (const MethodEntry* method = osc::lua::platoon_methods; method->name;
         ++method) {
        if (std::string(method->name) == name) return method;
    }
    return nullptr;
}

void push_method(lua_State* L, const char* name) {
    lua_getglobal(L, "moho");
    lua_pushstring(L, "platoon_methods");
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
    osc::sim::Platoon* platoon = nullptr;

    Fixture() {
        osc::lua::register_init_bindings(lua);
        osc::lua::register_moho_bindings(lua, sim);
        osc::lua::register_sim_bindings(lua, sim);
        brain = &sim.add_army("ARMY_1", "ARMY_1");
        sim.add_army("ARMY_2", "ARMY_2");
        platoon = brain->create_platoon("contract-test");

        lua_State* L = lua.raw();
        lua_newtable(L);
        lua_pushstring(L, "_c_object");
        lua_pushlightuserdata(L, brain);
        lua_rawset(L, -3);
        lua_pushvalue(L, -1);
        brain->set_lua_table_ref(luaL_ref(L, LUA_REGISTRYINDEX));
        lua_setglobal(L, "brain");

        lua_newtable(L);
        lua_pushstring(L, "_c_object");
        lua_pushlightuserdata(L, platoon);
        lua_rawset(L, -3);
        osc::lua::set_instance_metatable(L, lua_gettop(L), "platoon_methods",
                                         "__platoon_class");
        lua_pushvalue(L, -1);
        platoon->set_lua_table_ref(luaL_ref(L, LUA_REGISTRYINDEX));
        lua_setglobal(L, "platoon");

        osc::lua::push_category_name(L, "HIGH");
        lua_setglobal(L, "highcat");
        osc::lua::push_category_name(L, "LOW");
        lua_setglobal(L, "lowcat");
    }

    bool run(const char* source) {
        auto result = lua.do_string(source);
        if (!result) UNSCOPED_INFO(result.error().message);
        return result.ok();
    }

    osc::sim::Unit* unit(const char* global, osc::i32 army, osc::f32 x,
                         osc::f32 z, const char* squad,
                         std::initializer_list<const char*> categories) {
        auto created = std::make_unique<osc::sim::Unit>();
        created->set_army(army);
        created->set_position({x, 0.0f, z});
        created->set_layer("Land");
        created->set_motion_type("RULEUMT_Land");
        created->add_command_cap("RULEUCC_Guard");
        for (const char* category : categories) created->add_category(category);
        created->add_category("VISIBLETORECON");
        const osc::u32 id = sim.entity_registry().register_entity(
            std::move(created));
        auto* raw = static_cast<osc::sim::Unit*>(sim.entity_registry().find(id));

        lua_State* L = lua.raw();
        lua_newtable(L);
        lua_pushstring(L, "_c_object");
        lua_pushlightuserdata(L, raw);
        lua_rawset(L, -3);
        lua_pushvalue(L, -1);
        raw->set_lua_table_ref(luaL_ref(L, LUA_REGISTRYINDEX));
        lua_setglobal(L, global);
        if (army == 0 && squad) {
            platoon->add_unit(id);
            platoon->set_unit_squad(id, squad);
        }
        return raw;
    }
};

} // namespace

TEST_CASE("tranche 5 names exactly 30 executable CPlatoon contracts",
          "[binding][contract][platoon]") {
    const auto expected = names_from(R"(
AggressiveMoveToLocation AttackTarget CalculatePlatoonThreat
CalculatePlatoonThreatAroundPosition
CanAttackTarget CanFormPlatoon FindClosestUnit FindPrioritizedUnit FormPlatoon
GetBrain GetFactionIndex GetPersonality GetPlatoonPosition GetPlatoonUnits
GetSquadPosition GetSquadUnits GuardTarget IsCommandsActive IsMoving
IsOpponentAIRunning MoveToLocation Patrol PlatoonCategoryCount
PlatoonCategoryCountAroundPosition SetPlatoonFormationOverride
SetPrioritizedTargetList Stop UniquelyNamePlatoon UnloadAllAtLocation UseFerryBeacon
)");
    const auto class_c = names_from(R"(
CanConsiderFormingPlatoon Destroy DisbandOnIdle
FerryToLocation FindClosestUnitToBase FindFurthestUnit FindHighestValueUnit
GetAIPlan GetFerryBeacons GetPlatoonLifetimeStats GetPlatoonUniqueName
IsAttacking IsFerrying IsPatrolling LoadUnits MoveToTarget
SwitchAIPlan UnloadUnitsAtLocation UseTeleporter
)");

    std::set<std::string> actual;
    std::size_t count = 0;
    for (const MethodEntry* method = osc::lua::platoon_methods; method->name;
         ++method) {
        INFO(method->name);
        REQUIRE(method->retail_contract != nullptr); // none of our own
        ++count;
        CHECK(method->retail_arity_mask != 0);
        CHECK(std::string(method->retail_contract).size() >= 12);
        CHECK(actual.insert(method->name).second);
    }
    CHECK(count == 30);
    CHECK(expected.size() == 30);
    CHECK(class_c.size() == 19);
    CHECK(actual == expected);
    for (const auto& name : class_c) CHECK(find_method(name.c_str()) == nullptr);
}

TEST_CASE("platoons stay in id order when some are disbanded, so an id finds one",
          "[platoon][handles]") {
    Fixture fixture; // its own platoon is the first
    constexpr int kMade = 60;
    REQUIRE(fixture.run(R"(
        made = {}
        for i = 1, 60 do made[i] = moho.aibrain_methods.MakePlatoon(brain, 'p' .. i, '') end
        -- a run in the middle, then every seventh
        for i = 1, 60 do
            if (i > 20 and i < 31) or math.mod(i, 7) == 0 then
                moho.aibrain_methods.DisbandPlatoon(brain, made[i])
            end
        end
    )"));
    auto& brain = *fixture.brain;
    REQUIRE(brain.platoon_count() == kMade + 1);

    const auto in_order = [&] {
        for (size_t i = 0; i < brain.platoon_count(); ++i) {
            const auto* p = brain.platoon_at(i);
            if (i && brain.platoon_at(i - 1)->platoon_id() >= p->platoon_id())
                return false;
            if (brain.find_platoon(p->platoon_id()) != p) return false;
        }
        return true;
    };
    CHECK(in_order()); // disbanded, not freed yet
    const osc::u32 last_id = brain.next_platoon_id() - 1;
    brain.compact_platoons();
    CHECK(brain.platoon_count() == kMade + 1 - 16);
    CHECK(in_order());
    brain.create_platoon("after"); // appended behind the gaps
    CHECK(in_order());

    size_t found = 0;
    for (osc::u32 id = 0; id <= last_id; ++id) found += brain.find_platoon(id) != nullptr;
    CHECK(found == kMade + 1 - 16);
    CHECK(brain.find_platoon(last_id + 2) == nullptr);

    // What the scripts see: the ones left answer, the others are gone, and so is
    // a table that does not say which platoon it is.
    CHECK(fixture.run(R"(
        local exists = moho.aibrain_methods.PlatoonExists
        for i = 1, 60 do
            local gone = (i > 20 and i < 31) or math.mod(i, 7) == 0
            assert(exists(brain, made[i]) == not gone, i)
        end
        assert(not exists(brain, {_c_object = platoon._c_object}))
        local other = {_c_object = platoon._c_object, _c_army = 0,
                       _c_platoon_id = made[1]._c_platoon_id}
        assert(not exists(brain, other), 'right id, wrong object')
    )"));
}

TEST_CASE("audited CPlatoon methods enforce recovered stack counts",
          "[binding][contract][platoon][arity]") {
    Fixture fixture;
    lua_State* L = fixture.lua.raw();
    for (const MethodEntry* method = osc::lua::platoon_methods; method->name;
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
            lua_newtable(L);
            for (int argument = 1; argument < count; ++argument)
                lua_pushnumber(L, 0);
            const int status = lua_pcall(L, count, LUA_MULTRET, 0);
            if (status != 0) {
                REQUIRE(lua_tostring(L, -1) != nullptr);
                CHECK(std::string(lua_tostring(L, -1))
                          .find("takes this many arguments") == std::string::npos);
            }
            lua_settop(L, 0);
        }
    }
}

TEST_CASE("platoon commands and centroids honor the requested squad",
          "[binding][contract][platoon][relation][squad]") {
    Fixture fixture;
    auto* attack = fixture.unit("attack", 0, 2.0f, 4.0f, "Attack", {"LOW"});
    auto* support = fixture.unit("support", 0, 20.0f, 40.0f, "Support", {"LOW"});
    fixture.unit("target", 1, 50.0f, 50.0f, nullptr, {"LOW"});
    REQUIRE(fixture.run(R"(
pos=platoon:GetSquadPosition('attack')
cmd=platoon:AttackTarget(target, 'Attack')
assert(platoon:IsCommandsActive(cmd))
platoon:MoveToLocation({7,0,9}, false, 'Support')
)"));
    REQUIRE(attack->command_queue().size() == 1);
    REQUIRE(support->command_queue().size() == 1);
    CHECK(attack->command_queue().front().type == osc::sim::CommandType::Attack);
    CHECK(support->command_queue().front().type == osc::sim::CommandType::Move);

    lua_State* L = fixture.lua.raw();
    lua_getglobal(L, "pos");
    lua_rawgeti(L, -1, 1);
    CHECK(lua_tonumber(L, -1) == Catch::Approx(2.0));
    lua_pop(L, 2);

    REQUIRE(fixture.run("platoon:Stop('Attack')"));
    CHECK(attack->command_queue().empty());
    CHECK(support->command_queue().size() == 1);

    REQUIRE(fixture.run(R"(
platoon:AggressiveMoveToLocation({11,0,13}, 'Support')
platoon:SetPlatoonFormationOverride('AttackFormation')
)"));
    // Behind the move it has already (exe 0x0072dbdd).
    REQUIRE(support->command_queue().size() == 2);
    CHECK(support->command_queue().front().type == osc::sim::CommandType::Move);
    CHECK(support->command_queue().back().type ==
          osc::sim::CommandType::AggressiveMove);
    CHECK(static_cast<int>(support->command_queue().back().type) == 35);
    CHECK(static_cast<int>(osc::sim::CommandType::Upgrade) == 27);
    CHECK(fixture.platoon->formation_override() == "AttackFormation");
}

TEST_CASE("platoon destinations share formations within squads not across them",
          "[binding][platoon][formation]") {
    Fixture fixture;
    fixture.platoon->ensure_squad("Attack", "attackformation");
    fixture.platoon->ensure_squad("Support", "SupportFormation");
    auto* a = fixture.unit("a", 0, 10, 10, "Attack", {"LOW"});
    auto* b = fixture.unit("b", 0, 20, 10, "Attack", {"LOW"});
    auto* c = fixture.unit("c", 0, 30, 10, "Support", {"LOW"});
    auto* d = fixture.unit("d", 0, 40, 10, "Support", {"LOW"});
    auto* pool = fixture.unit("pool", 0, 50, 10, "Unassigned", {"LOW"});
    REQUIRE(fixture.run(R"(
local module = {
    SurfaceFormations = {'AttackFormation', 'SupportFormation'},
    AirFormations = {'AirFormation'}, ComboFormations = {'ComboFormation'},
}
function import(path) assert(path == '/lua/formations.lua'); return module end
orders = platoon:MoveToLocation({80,0,80})
assert(type(orders) == 'table' and table.getn(orders) == 2)
assert(platoon:IsCommandsActive(orders))
)"));
    const auto& ac = a->command_queue().front();
    const auto& bc = b->command_queue().front();
    const auto& cc = c->command_queue().front();
    const auto& dc = d->command_queue().front();
    REQUIRE(ac.formation);
    REQUIRE(cc.formation);
    CHECK(ac.formation == bc.formation);
    CHECK(cc.formation == dc.formation);
    CHECK(ac.formation != cc.formation);
    CHECK(ac.command_id != cc.command_id);
    CHECK(ac.formation->members() == std::vector<osc::u32>{a->entity_id(), b->entity_id()});
    CHECK(ac.formation_name == "AttackFormation");
    CHECK(cc.formation_name == "SupportFormation");
    CHECK(pool->command_queue().empty());
    fixture.platoon->ensure_squad("ATTACK", "different");
    CHECK(fixture.platoon->squad_formation("attack") == "attackformation");

    REQUIRE(fixture.run(R"(
platoon:Stop()
assert(not platoon:IsCommandsActive(orders))
platoon:SetPlatoonFormationOverride('AttackFormation')
orders = platoon:AggressiveMoveToLocation({40,0,80}, 'Support')
assert(table.getn(orders) == 1 and platoon:IsCommandsActive(orders))
)"));
    REQUIRE(a->command_queue().front().formation);
    CHECK(a->command_queue().front().formation->members().size() == 5);
    CHECK(a->command_queue().front().formation == pool->command_queue().front().formation);
    CHECK(a->command_queue().front().formation == c->command_queue().front().formation);
    CHECK(a->command_queue().front().type == osc::sim::CommandType::AggressiveMove);

    REQUIRE(fixture.run(R"(
platoon:SetPlatoonFormationOverride('None')
orders = platoon:MoveToLocation({10,0,80})
assert(table.getn(orders) == 1)
)"));
    CHECK_FALSE(a->command_queue().back().formation);
    CHECK_FALSE(pool->command_queue().back().formation);
}

TEST_CASE("target choice consumes priority and weapon eligibility",
          "[binding][contract][platoon][relation][targeting]") {
    Fixture fixture;
    fixture.sim.set_alliance(0, 1, osc::sim::Alliance::Enemy);
    auto* shooter = fixture.unit("shooter", 0, 0.0f, 0.0f, "Attack", {"LOW"});
    auto weapon = std::make_unique<osc::sim::Weapon>();
    weapon->fire_target_layer_caps = osc::sim::parse_layer_caps("Land");
    shooter->add_weapon(std::move(weapon));
    fixture.unit("near_low", 1, 2.0f, 0.0f, nullptr, {"LOW"});
    fixture.unit("far_high", 1, 10.0f, 0.0f, nullptr, {"HIGH"});
    auto* air = fixture.unit("air", 1, 1.0f, 0.0f, nullptr, {"HIGH"});
    air->set_layer("Air");

    REQUIRE(fixture.run(R"(
platoon:SetPrioritizedTargetList('Attack', {highcat, lowcat})
chosen=platoon:FindPrioritizedUnit('Attack','Enemy',true,{0,0,0},100)
land_ok=platoon:CanAttackTarget('Attack', far_high)
air_ok=platoon:CanAttackTarget('Attack', air)
assert(chosen == far_high)
assert(land_ok and not air_ok)
)"));
}

TEST_CASE("platoon personality, enemy and unload relations share owners",
          "[binding][contract][platoon][relation][owners]") {
    Fixture fixture;
    fixture.sim.set_alliance(0, 1, osc::sim::Alliance::Enemy);
    auto* transport = fixture.unit("transport", 0, 0.0f, 0.0f, "Support",
                                   {"LOW", "TRANSPORTATION"});
    transport->add_cargo(999);
    transport->add_command_cap("RULEUCC_Transport");
    transport->snapshot_command_caps();
    REQUIRE(fixture.run(R"(
brain.__osc_personality={marker=42}
p=platoon:GetPersonality()
assert(p == brain.__osc_personality and p.marker == 42)
enemy_running=platoon:IsOpponentAIRunning()
unload=platoon:UnloadAllAtLocation({5,0,7})
)"));
    REQUIRE(transport->command_queue().size() == 1);
    CHECK(transport->command_queue().front().type ==
          osc::sim::CommandType::TransportUnload);
    CHECK(transport->command_queue().front().target_pos.x == Catch::Approx(5.0));

    fixture.sim.set_alliance(0, 1, osc::sim::Alliance::Ally);
    REQUIRE(fixture.run("allied_running=platoon:IsOpponentAIRunning()"));
    lua_State* L = fixture.lua.raw();
    lua_getglobal(L, "enemy_running");
    CHECK(lua_toboolean(L, -1) != 0);
    lua_pop(L, 1);
    lua_getglobal(L, "allied_running");
    CHECK(lua_toboolean(L, -1) == 0);
    lua_pop(L, 1);
}

TEST_CASE("a squad of a template may be one kind of unit, by its name", "[platoon][template]") {
    Fixture fixture;
    fixture.unit("tank", 0, 10, 10, "Unassigned", {"LOW"})->set_blueprint_id("uel0201");
    fixture.unit("bot", 0, 20, 10, "Unassigned", {"LOW"})->set_blueprint_id("uel0106");
    CHECK(fixture.run(R"(
        local function wants(name, min, max)
            return {'template', 'plan', {name, min, max, 'Attack', 'None'}}
        end
        assert(platoon:CanFormPlatoon(wants('UEL0201', 1, 1), 1))
        assert(platoon:CanFormPlatoon(wants('uel0201', 1, 1), 1, {10, 0, 10}, 5))
        assert(not platoon:CanFormPlatoon(wants('uel0201', 1, 1), 1, {100, 0, 100}, 5), 'too far away')
        assert(not platoon:CanFormPlatoon(wants('uel0201', 2, 2), 1), 'there is only one')
        assert(not platoon:CanFormPlatoon(wants('url0107', 1, 1), 1), 'there is none')

        -- The upgrades of the shields ask for at least none of each kind.
        local either = wants('uel0106', 0, 1)
        table.insert(either, {'url0107', 0, 1, 'Attack', 'None'})
        assert(platoon:CanFormPlatoon(either, 1))
        assert(not platoon:CanFormPlatoon(wants('url0107', 0, 1), 1), 'a platoon of nobody')
        assert(not platoon:CanFormPlatoon(wants(highcat, 0, 1), 1), 'a platoon of nobody')
        assert(platoon:CanFormPlatoon(wants(lowcat, 0, 1), 1))

        local formed = platoon:FormPlatoon(wants('UEL0201', 1, 5), 1)
        local units = formed:GetPlatoonUnits()
        assert(table.getn(units) == 1 and units[1] == tank)
        units = platoon:GetPlatoonUnits()
        assert(table.getn(units) == 1 and units[1] == bot)
    )"));
}
