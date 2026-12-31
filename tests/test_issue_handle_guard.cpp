// A script may hand anything to the Issue* functions, and FAF's AI does hand them platoons and
// brains. Those have a _c_object too, but no unit behind it, so the engine must not use the
// pointer before it knows it.
//   control     real units are ordered
//   unnamed     without an id the pointer itself is looked for among the entities: a real one is ordered, and a platoon is not
//   mismatched  a pointer to another unit than the table names: nobody is ordered
// Retail raises an error for the wrong ones; ours only leaves them out.

#include <catch2/catch_test_macros.hpp>

#include "lua/engine_bindings.hpp"
#include "lua/lua_state.hpp"
#include "lua/moho_bindings.hpp"
#include "lua/sim_bindings.hpp"
#include "lua/retail_unit_set.hpp"
#include "sim/entity_registry.hpp"
#include "sim/manipulator.hpp"
#include "sim/shield.hpp"
#include "sim/sim_state.hpp"
#include "sim/unit.hpp"
#include "sim/unit_command.hpp"

extern "C" {
#include <lauxlib.h>
#include <lua.h>
}

#include <memory>
#include <string>

namespace {

using osc::sim::CommandType;
using osc::sim::SimState;
using osc::sim::Unit;
using osc::sim::UnitCommand;

/// With the table that the engine makes for it, as a global.
osc::u32 bind_unit(osc::lua::LuaState& lua, SimState& sim, const char* global) {
    if (sim.army_count() == 0) sim.add_army("ARMY_1", "ARMY_1");
    auto u = std::make_unique<Unit>();
    u->set_army(0);
    u->set_motion_type("RULEUMT_Land");
    u->add_command_cap("RULEUCC_Move");
    u->add_command_cap("RULEUCC_Guard");
    const auto id = sim.entity_registry().register_entity(std::move(u));
    auto* e = sim.entity_registry().find(id);

    lua_State* L = lua.raw();
    lua_newtable(L);
    lua_pushstring(L, "_c_object"); lua_pushlightuserdata(L, e); lua_rawset(L, -3);
    lua_pushstring(L, "EntityId"); lua_pushnumber(L, id); lua_rawset(L, -3);
    lua_pushstring(L, "_entity_id"); lua_pushnumber(L, id); lua_rawset(L, -3);
    lua_pushstring(L, "_c_sim_gen");
    lua_pushnumber(L, SimState::sim_generation());
    lua_rawset(L, -3);
    lua_pushvalue(L, -1);
    e->set_lua_table_ref(luaL_ref(L, LUA_REGISTRYINDEX));
    lua_setglobal(L, global);
    return id;
}

/// A table with a pointer to something that is no entity, and without an id.
void bind_foreign_handle(osc::lua::LuaState& lua, void* payload,
                         const char* global) {
    lua_State* L = lua.raw();
    lua_newtable(L);
    lua_pushstring(L, "_c_object"); lua_pushlightuserdata(L, payload); lua_rawset(L, -3);
    lua_pushstring(L, "PlanName"); lua_pushstring(L, "AttackForceAI"); lua_rawset(L, -3);
    lua_pushstring(L, "PlatoonData"); lua_newtable(L); lua_rawset(L, -3);
    lua_setglobal(L, global);
}

void queue_move(SimState& sim, osc::u32 id) {
    UnitCommand c;
    c.type = CommandType::Move;
    c.target_pos = {100.0f, 0.0f, 100.0f};
    sim.route_command({id}, c, true);
}

bool holds_move(SimState& sim, osc::u32 id) {
    auto* u = static_cast<Unit*>(sim.entity_registry().find(id));
    if (!u) return false;
    for (const auto& c : u->command_queue())
        if (c.type == CommandType::Move) return true;
    return false;
}

struct Fixture {
    osc::lua::LuaState lua;
    SimState sim{lua.raw(), nullptr};
    Fixture() {
        osc::lua::register_init_bindings(lua);
        osc::lua::register_moho_bindings(lua, sim);
        osc::lua::register_sim_bindings(lua, sim);
        osc::lua::reset_unit_handle_census();
    }
};

} // namespace

TEST_CASE("bare scout cannot redirect orders to its originalBuilder factory",
          "[lua][issue]") {
    Fixture f;
    const auto factory = bind_unit(f.lua, f.sim, "factory");
    const auto scout = bind_unit(f.lua, f.sim, "scout");
    const auto target = bind_unit(f.lua, f.sim, "target");
    UnitCommand production;
    production.type = CommandType::BuildFactory;
    production.blueprint_id = "uel0105";
    auto* fac = static_cast<Unit*>(f.sim.entity_registry().find(factory));
    fac->push_command(production, false);
    queue_move(f.sim, scout);
    REQUIRE(f.lua.do_string("scout.originalBuilder = factory").ok());

    // As FAF's platoon-adaptive-attack.lua does it: the unit itself and not a list. Retail
    // reads numbered entries, so that is nobody.
    REQUIRE(f.lua.do_string("IssueClearCommands(scout); IssueGuard(scout, target)").ok());
    REQUIRE(fac->command_queue().size() == 1);
    CHECK(fac->command_queue().front().type == CommandType::BuildFactory);
    CHECK(fac->command_queue().front().blueprint_id == "uel0105");
    CHECK(holds_move(f.sim, scout));
    CHECK(osc::lua::unit_handle_census().entries == 0);

    // In a list it is ordered.
    REQUIRE(f.lua.do_string("IssueClearCommands({scout})").ok());
    CHECK_FALSE(holds_move(f.sim, scout));
    REQUIRE(fac->command_queue().size() == 1);
    CHECK(fac->command_queue().front().type == CommandType::BuildFactory);
    CHECK(osc::lua::unit_handle_census().accepted == 1);
    (void)target;
}

TEST_CASE("numbered command receivers ignore hash metadata",
          "[lua][issue]") {
    Fixture f;
    const auto a = bind_unit(f.lua, f.sim, "ua");
    const auto b = bind_unit(f.lua, f.sim, "ub");
    queue_move(f.sim, a); queue_move(f.sim, b);
    REQUIRE(f.lua.do_string("IssueClearCommands({ua, originalBuilder=ub, [0]=ub, [-1]=ub, ['2']=ub})").ok());
    CHECK_FALSE(holds_move(f.sim, a));
    CHECK(holds_move(f.sim, b));
    CHECK(osc::lua::unit_handle_census().entries == 1);
}

TEST_CASE("command receiver count obeys raw numeric n",
          "[lua][issue]") {
    struct Case { const char* source; bool clear_a; bool clear_b; };
    const Case cases[] = {
        {"{ua, ub, n=1}", true, false},
        {"{ua, ub, n=1.9}", true, false},
        {"{ua, ub, n=0}", false, false},
        {"{ua, ub, n=-2}", false, false},
        {"{ua, ub, n='1'}", true, true},
        {"setmetatable({ua, ub}, {__index={n=0}})", true, true},
        {"{ua, [1.9]=ub}", true, false},
    };
    for (const auto& c : cases) {
        DYNAMIC_SECTION(c.source) {
            Fixture f;
            const auto a=bind_unit(f.lua,f.sim,"ua"), b=bind_unit(f.lua,f.sim,"ub");
            queue_move(f.sim,a); queue_move(f.sim,b);
            REQUIRE(f.lua.do_string(std::string("IssueClearCommands(") + c.source + ")").ok());
            CHECK(holds_move(f.sim,a) == !c.clear_a);
            CHECK(holds_move(f.sim,b) == !c.clear_b);
        }
    }
}

TEST_CASE("receiver extent counts past holes without calling metamethods",
          "[lua][issue]") {
    struct Case { const char* list; int count; };
    const Case cases[] = {
        {"{[1]=true, [3]=true}",3},
        {"{[1]=true, [2.8]=true}",2},
        {"{true,true,n=4}",4},
        {"{true,true,n=-2.8}",-2},
        {"{[0]=true,[-3]=true,['5']=true}",0},
        {"setmetatable({[1]=true,[3]=true}, {__index=function() error('must not run') end})",3},
    };
    for (const auto& c : cases) {
        DYNAMIC_SECTION(c.list) {
            Fixture f;
            REQUIRE(f.lua.do_string(std::string("return ") + c.list).ok());
            auto* L=f.lua.raw();
            const int top=lua_gettop(L);
            CHECK(osc::lua::retail_unit_set_extent(L,-1) == c.count);
            CHECK(lua_gettop(L) == top);
            lua_pop(L,1);
        }
    }
}

TEST_CASE("command receivers are sorted and deduplicated by entity id",
          "[lua][issue]") {
    Fixture f;
    const auto a=bind_unit(f.lua,f.sim,"ua"), b=bind_unit(f.lua,f.sim,"ub");
    REQUIRE(a < b);
    std::vector<osc::u32> routed;
    int calls=0;
    // From a player's callback in a network match an order goes to everybody.
    f.sim.set_network_sink([&](const osc::sim::SimInput& input) {
        routed=input.unit_ids; ++calls;
    });
    REQUIRE(f.lua.do_string("import = function() return {DoCallback = function() "
                            "IssueMove({ub, ua, ub}, {10,0,20}) end} end").ok());
    f.sim.send_input({.what = osc::sim::SimInput::Callback{"Go", {}}});
    CHECK(calls == 1);
    CHECK(routed == std::vector<osc::u32>{a,b});
}

TEST_CASE("a missing numbered receiver refuses the whole command set",
          "[lua][issue]") {
    // Retail raises an error here, and ours orders nobody. A huge `n` must not take for ever.
    const char* lists[] = {
        "{[1]=ua, [3]=ub}", "{ua, n=2147483520}",
        "{[2147483520]=ub}", "{ua, n=2}",
    };
    for (const auto* list : lists) {
        DYNAMIC_SECTION(list) {
            Fixture f;
            const auto a = bind_unit(f.lua, f.sim, "ua");
            const auto b = bind_unit(f.lua, f.sim, "ub");
            queue_move(f.sim, a);
            queue_move(f.sim, b);
            // With an error or without.
            f.lua.do_string(std::string("IssueClearCommands(") + list + ")");
            CHECK(holds_move(f.sim, a));
            CHECK(holds_move(f.sim, b));
        }
    }
}

TEST_CASE("destroyed unit receiver is skipped without following its fields",
          "[lua][issue]") {
    Fixture f;
    const auto a=bind_unit(f.lua,f.sim,"ua"), b=bind_unit(f.lua,f.sim,"ub");
    queue_move(f.sim,b);
    f.sim.entity_registry().unregister_entity(a);
    REQUIRE(f.lua.do_string("ua.originalBuilder=ub; ua._c_object=nil; IssueClearCommands({ua})").ok());
    CHECK(holds_move(f.sim,b));
    REQUIRE(f.lua.do_string("IssueClearCommands({ua,ub})").ok());
    CHECK_FALSE(holds_move(f.sim,b));
}

TEST_CASE("killed but retained command receivers are skipped",
          "[lua][issue]") {
    Fixture f;
    const auto a=bind_unit(f.lua,f.sim,"ua"), b=bind_unit(f.lua,f.sim,"ub");
    queue_move(f.sim,a); queue_move(f.sim,b);
    auto* dying=f.sim.entity_registry().find(a);
    REQUIRE(dying->mark_killed());
    REQUIRE_FALSE(dying->destroyed());
    REQUIRE(f.sim.entity_registry().find(a) == dying);
    REQUIRE(f.lua.do_string("IssueClearCommands({ua, ub})").ok());
    CHECK(holds_move(f.sim,a));
    CHECK_FALSE(holds_move(f.sim,b));
    CHECK(osc::lua::unit_handle_census().accepted == 1);
}

TEST_CASE("Issue* routes the handles that name a live unit", "[lua][issue]") {
    Fixture f;
    const auto a = bind_unit(f.lua, f.sim, "ua");
    const auto b = bind_unit(f.lua, f.sim, "ub");
    queue_move(f.sim, a);
    queue_move(f.sim, b);
    REQUIRE(holds_move(f.sim, a));
    REQUIRE(holds_move(f.sim, b));

    REQUIRE(f.lua.do_string("IssueClearCommands({ua, ub})").ok());

    // First: it does something at all.
    const auto c = osc::lua::unit_handle_census();
    CHECK(c.entries == 2);
    CHECK(c.handles == 2);
    CHECK(c.accepted == 2);
    CHECK(c.unnamed == 0);
    CHECK(c.mismatched == 0);
    CHECK_FALSE(holds_move(f.sim, a));
    CHECK_FALSE(holds_move(f.sim, b));
}

TEST_CASE("a _c_object with no entity id is refused, not dereferenced",
          "[lua][issue]") {
    Fixture f;
    const auto a = bind_unit(f.lua, f.sim, "ua");
    queue_move(f.sim, a);

    // It is no entity, and nobody may touch it.
    std::string not_an_entity = "platoon";
    bind_foreign_handle(f.lua, &not_an_entity, "plat");

    REQUIRE(f.lua.do_string("IssueClearCommands({ua, plat})").ok());

    const auto c = osc::lua::unit_handle_census();
    CHECK(c.entries == 2);
    CHECK(c.handles == 2);
    CHECK(c.unnamed == 1);      // the platoon: no id to check against
    CHECK(c.foreign == 1);      // ...and the registry does not own the pointer
    CHECK(c.by_scan == 0);
    CHECK(c.accepted == 1);     // the real unit, still ordered
    CHECK(c.mismatched == 0);
    // It was not.
    CHECK(not_an_entity == "platoon");
    CHECK_FALSE(holds_move(f.sim, a));
}

// Without an id, but the pointer is one of ours: ordered.
TEST_CASE("an id-less handle the registry owns is still ordered",
          "[lua][issue]") {
    Fixture f;
    const auto a = bind_unit(f.lua, f.sim, "ua");
    queue_move(f.sim, a);

    // The same unit in another table.
    lua_State* L = f.lua.raw();
    lua_newtable(L);
    lua_pushstring(L, "_c_object");
    lua_pushlightuserdata(L, f.sim.entity_registry().find(a));
    lua_rawset(L, -3);
    lua_setglobal(L, "bare");

    REQUIRE(f.lua.do_string("IssueClearCommands({bare})").ok());

    const auto c = osc::lua::unit_handle_census();
    CHECK(c.entries == 1);
    CHECK(c.handles == 1);
    CHECK(c.unnamed == 1);
    CHECK(c.by_scan == 1);   // resolved by pointer identity
    CHECK(c.foreign == 0);
    CHECK(c.accepted == 1);
    CHECK_FALSE(holds_move(f.sim, a));
}

TEST_CASE("a _c_object that disagrees with its table's id is refused",
          "[lua][issue]") {
    Fixture f;
    const auto a = bind_unit(f.lua, f.sim, "ua");
    const auto b = bind_unit(f.lua, f.sim, "ub");
    queue_move(f.sim, a);
    queue_move(f.sim, b);

    // It says A and points at B.
    lua_State* L = f.lua.raw();
    lua_newtable(L);
    lua_pushstring(L, "_c_object");
    lua_pushlightuserdata(L, f.sim.entity_registry().find(b));
    lua_rawset(L, -3);
    lua_pushstring(L, "EntityId"); lua_pushnumber(L, a); lua_rawset(L, -3);
    lua_setglobal(L, "liar");

    REQUIRE(f.lua.do_string("IssueClearCommands({liar})").ok());

    const auto c = osc::lua::unit_handle_census();
    CHECK(c.entries == 1);
    CHECK(c.handles == 1);
    CHECK(c.mismatched == 1);
    CHECK(c.accepted == 0);
    CHECK(c.unnamed == 0);
    // Neither of them.
    CHECK(holds_move(f.sim, a));
    CHECK(holds_move(f.sim, b));
}
