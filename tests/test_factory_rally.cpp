// What a factory has built first leaves it, and then goes to the rally point. The first is the
// script's work, in the factory's OnStopBuild, and the second the engine's, afterwards. The two
// games differ: vanilla's script adds an order, and FAF's clears the list before. So the engine
// has to come after both. With the games' own scripts: check_factory_rally_gate.cmake.

#include <catch2/catch_test_macros.hpp>

#include "blueprints/blueprint_store.hpp"
#include "lua/lua_state.hpp"
#include "lua/moho_bindings.hpp"
#include "lua/sim_bindings.hpp"
#include "sim/command_codec.hpp"
#include "sim/manipulator.hpp"
#include "sim/shield.hpp"
#include "sim/sim_state.hpp"
#include "sim/unit.hpp"
#include "sim/unit_command.hpp"
#include "ui/ui_dispatch.hpp"

extern "C" {
#include <lauxlib.h>
#include <lua.h>
}

using osc::sim::CommandType;
using osc::sim::SimState;
using osc::sim::Unit;
using osc::sim::UnitCommand;

namespace {

struct LuaGuard {
    lua_State* L = lua_open();
    ~LuaGuard() { lua_close(L); }
};

constexpr osc::f32 kRollOffX = 5.0f;    // "just off the pad"
constexpr osc::f32 kRallyX = 100.0f;    // "across the map"

/// As the scripts do it: adds a move (vanilla) or replaces the list (FAF).
int rolloff_callback(lua_State* L) {
    auto* built = static_cast<Unit*>(
        lua_touserdata(L, lua_upvalueindex(1)));
    UnitCommand rolloff{};
    rolloff.type = CommandType::Move;
    rolloff.target_pos = {kRollOffX, 0.0f, 0.0f};
    built->push_command(rolloff,
                        lua_toboolean(L, lua_upvalueindex(2)) != 0);
    return 0;
}

/// The factory's OnStopBuild, and a table for the unit.
void give_rolloff_script(lua_State* L, Unit* factory, Unit* built,
                         bool clears) {
    lua_newtable(L);
    lua_pushstring(L, "OnStopBuild");
    lua_pushlightuserdata(L, built);
    lua_pushboolean(L, clears);
    lua_pushcclosure(L, rolloff_callback, 2);
    lua_settable(L, -3);
    factory->set_lua_table_ref(luaL_ref(L, LUA_REGISTRYINDEX));
    lua_newtable(L);
    built->set_lua_table_ref(luaL_ref(L, LUA_REGISTRYINDEX));
}

/// Tell a factory to send what it builds to (x, z).
void rally(Unit* factory, osc::f32 x, osc::f32 z,
           CommandType type = CommandType::Move) {
    UnitCommand order{};
    order.type = type;
    order.target_pos = {x, 0.0f, z};
    factory->add_factory_order(order);
}

Unit* spawn(SimState& sim, const char* motion_type) {
    auto u = std::make_unique<Unit>();
    u->set_army(0);
    u->set_motion_type(motion_type);
    auto id = sim.entity_registry().register_entity(std::move(u));
    return static_cast<Unit*>(sim.entity_registry().find(id));
}

} // namespace

TEST_CASE("factory finishing task retains queue until Busy clears",
          "[factory]") {
    LuaGuard g;
    SimState sim(g.L, nullptr);
    auto* factory = spawn(sim, "RULEUMT_None");
    UnitCommand completed{};
    completed.type = CommandType::BuildFactory;
    completed.factory_finish_pending = true;
    factory->push_command(completed, false);
    UnitCommand next{};
    next.type = CommandType::Move;
    next.target_pos = {100,0,100};
    factory->push_command(next, false);
    factory->set_busy(true);
    for (int i=0; i<5; ++i) sim.tick();
    REQUIRE(factory->command_queue().size() == 2);
    CHECK(factory->command_queue().front().factory_finish_pending);
    CHECK(factory->build_target_id() == 0);
    factory->set_busy(false);
    sim.tick();
    // Done. What cannot move has dropped the move as well.
    CHECK(factory->command_queue().empty());
}

TEST_CASE("factory runtime finishing phase participates in sync digest",
          "[factory][determinism]") {
    LuaGuard a, b;
    SimState active(a.L, nullptr), finishing(b.L, nullptr);
    auto* fa = spawn(active, "RULEUMT_None");
    auto* fb = spawn(finishing, "RULEUMT_None");
    UnitCommand command{};
    command.type = CommandType::BuildFactory;
    fa->push_command(command, false);
    fb->push_command(command, false);
    CHECK(active.compute_sync_digest().aggregate() == finishing.compute_sync_digest().aggregate());
    fa->clear_commands();
    fb->clear_commands();
    fa->push_command(command, false);
    command.factory_finish_pending = true;
    fb->push_command(command, false);
    CHECK(active.compute_sync_digest().aggregate() != finishing.compute_sync_digest().aggregate());
}

TEST_CASE("the rally move queues AFTER the Lua roll-off, not before",
          "[rally]") {
    LuaGuard g;
    SimState sim(g.L, nullptr);

    bool clears = false;
    SECTION("vanilla: the roll-off appends") {}
    SECTION("FAF: the roll-off clears the queue first") { clears = true; }

    Unit* factory = spawn(sim, "RULEUMT_None");
    Unit* built = spawn(sim, "RULEUMT_Land");
    give_rolloff_script(g.L, factory, built, clears);

    rally(factory, kRallyX, kRallyX);
    factory->set_build_target_id(built->entity_id());
    factory->finish_build(sim.entity_registry(), g.L, true, nullptr);

    const auto& q = built->command_queue();
    REQUIRE(q.size() == 2);

    // First out, and then to the point.
    CHECK(q[0].type == CommandType::Move);
    CHECK(q[0].target_pos.x == kRollOffX);
    CHECK(q[1].type == CommandType::Move);
    CHECK(q[1].target_pos.x == kRallyX);
}

TEST_CASE("no rally point set leaves the Lua roll-off untouched",
          "[rally]") {
    LuaGuard g;
    SimState sim(g.L, nullptr);

    Unit* factory = spawn(sim, "RULEUMT_None");
    Unit* built = spawn(sim, "RULEUMT_Land");
    give_rolloff_script(g.L, factory, built, /*clears=*/false);

    REQUIRE(factory->factory_orders().empty());
    factory->set_build_target_id(built->entity_id());
    factory->finish_build(sim.entity_registry(), g.L, true, nullptr);

    // Out, and nothing more.
    const auto& q = built->command_queue();
    REQUIRE(q.size() == 1);
    CHECK(q[0].target_pos.x == kRollOffX);
}

TEST_CASE("an aircraft gets the rally move with no roll-off before it",
          "[rally][air]") {
    // Aircraft do not have to leave first.
    LuaGuard g;
    SimState sim(g.L, nullptr);

    Unit* factory = spawn(sim, "RULEUMT_None");
    Unit* built = spawn(sim, "RULEUMT_Air");

    rally(factory, kRallyX, kRallyX);
    factory->set_build_target_id(built->entity_id());
    factory->finish_build(sim.entity_registry(), g.L, true, nullptr);

    const auto& q = built->command_queue();
    REQUIRE(q.size() == 1);
    CHECK(q[0].target_pos.x == kRallyX);
}

TEST_CASE("a cancelled build hands nothing to the rally point",
          "[rally][factory]") {
    LuaGuard g;
    SimState sim(g.L, nullptr);

    Unit* factory = spawn(sim, "RULEUMT_None");
    Unit* partial = spawn(sim, "RULEUMT_Land");

    rally(factory, kRallyX, kRallyX);
    factory->set_build_target_id(partial->entity_id());
    factory->finish_build(sim.entity_registry(), g.L, false, nullptr);

    CHECK(partial->command_queue().empty());
}

TEST_CASE("an immobile product gets no rally move", "[rally]") {
    LuaGuard g;
    SimState sim(g.L, nullptr);

    // An upgrade cannot move, so it gets no order.
    Unit* factory = spawn(sim, "RULEUMT_None");
    Unit* built = spawn(sim, "RULEUMT_None");

    rally(factory, kRallyX, kRallyX);
    factory->set_build_target_id(built->entity_id());
    factory->finish_build(sim.entity_registry(), g.L, true, nullptr);

    CHECK(built->command_queue().empty());
}

TEST_CASE("a factory that can move hands no rally point over", "[rally]") {
    LuaGuard g;
    SimState sim(g.L, nullptr);
    Unit* factory = spawn(sim, "RULEUMT_Amphibious");
    Unit* built = spawn(sim, "RULEUMT_Land");
    factory->set_max_speed(2.0f);
    rally(factory, kRallyX, kRallyX);
    factory->set_build_target_id(built->entity_id());
    factory->finish_build(sim.entity_registry(), g.L, true, nullptr);
    CHECK(built->command_queue().empty());
}

TEST_CASE("a cancelled air build reports failure before stop teardown",
          "[rally][factory][air]") {
    LuaGuard g;
    SimState sim(g.L, nullptr);

    Unit* factory = spawn(sim, "RULEUMT_None");
    Unit* partial_aircraft = spawn(sim, "RULEUMT_Air");

    // OnFailedToBuild comes before OnStopBuild: FAF's script asks there whether it has failed,
    // and would wait for a unit that never leaves.
    REQUIRE(lua_dostring(g.L, R"(
        __factory_cancel_probe = {
            FactoryBuildFailed = false,
            traceCount = 0,
            StartedAirRolloff = false,
        }
        function __factory_cancel_probe:OnFailedToBuild()
            self.traceCount = self.traceCount + 1
            self[self.traceCount] = 'failed'
            self.FactoryBuildFailed = true
        end
        function __factory_cancel_probe:OnStopBuild(target)
            self.traceCount = self.traceCount + 1
            self[self.traceCount] = 'stopped'
            if not self.FactoryBuildFailed then
                self.StartedAirRolloff = true
            end
        end
    )") == 0);
    lua_getglobal(g.L, "__factory_cancel_probe");
    factory->set_lua_table_ref(luaL_ref(g.L, LUA_REGISTRYINDEX));
    lua_newtable(g.L);
    partial_aircraft->set_lua_table_ref(luaL_ref(g.L, LUA_REGISTRYINDEX));

    factory->set_build_target_id(partial_aircraft->entity_id());
    factory->finish_build(sim.entity_registry(), g.L, false, nullptr);

    lua_getglobal(g.L, "__factory_cancel_probe");
    REQUIRE(lua_istable(g.L, -1));
    lua_pushnumber(g.L, 1);
    lua_rawget(g.L, -2);
    REQUIRE(std::string(lua_tostring(g.L, -1)) == "failed");
    lua_pop(g.L, 1);
    lua_pushnumber(g.L, 2);
    lua_rawget(g.L, -2);
    REQUIRE(std::string(lua_tostring(g.L, -1)) == "stopped");
    lua_pop(g.L, 1);
    lua_pushstring(g.L, "StartedAirRolloff");
    lua_rawget(g.L, -2);
    CHECK_FALSE(lua_toboolean(g.L, -1));
    lua_pop(g.L, 2);
}

TEST_CASE("a product gets every order of its factory, in their order",
          "[rally]") {
    LuaGuard g;
    SimState sim(g.L, nullptr);
    Unit* factory = spawn(sim, "RULEUMT_None");
    Unit* built = spawn(sim, "RULEUMT_Land");
    built->add_category("NAVAL");
    give_rolloff_script(g.L, factory, built, /*clears=*/true);
    rally(factory, 40.0f, 0.0f);
    rally(factory, 50.0f, 0.0f, CommandType::TransportLoad); // not for a ship
    rally(factory, 60.0f, 0.0f, CommandType::AggressiveMove);
    rally(factory, 70.0f, 0.0f, CommandType::Patrol);
    factory->set_build_target_id(built->entity_id());
    factory->finish_build(sim.entity_registry(), g.L, true, nullptr);

    const auto& q = built->command_queue();
    REQUIRE(q.size() == 4);
    CHECK(q[1].type == CommandType::Move);
    CHECK(q[2].type == CommandType::AggressiveMove);
    CHECK(q[2].target_pos.x == 60.0f);
    CHECK(q[3].type == CommandType::Patrol);
    CHECK(q[3].from_factory);
    CHECK(factory->factory_orders().size() == 4); // it keeps them for the next
}

// Who takes an order for its products, and which orders are such. The rest of it is in the sim
// script upgrade_hands_over; no script can turn the switch.
TEST_CASE("the repeat switch goes over to what a factory becomes", "[rally]") {
    LuaGuard g;
    SimState sim(g.L, nullptr);
    sim.add_army("ARMY_1", "ARMY_1");
    Unit* from = spawn(sim, "RULEUMT_None");
    Unit* to = spawn(sim, "RULEUMT_None");
    from->switch_repeat_build_queue(true, g.L);
    from->hand_over_to(*to, sim, g.L);
    CHECK(to->repeat_build_queue());
    from->switch_repeat_build_queue(false, g.L);
    from->hand_over_to(*to, sim, g.L);
    CHECK_FALSE(to->repeat_build_queue());
}

TEST_CASE("an order to go somewhere is for what a factory builds",
          "[rally][ui]") {
    LuaGuard g;
    SimState sim(g.L, nullptr);
    Unit* factory = spawn(sim, "RULEUMT_None");
    factory->add_category("FACTORY");
    factory->add_category("RALLYPOINT");
    Unit* tank = spawn(sim, "RULEUMT_Land");
    const std::vector<osc::u32> both{factory->entity_id(), tank->entity_id()};

    for (auto type : {CommandType::Move, CommandType::AggressiveMove,
                      CommandType::Patrol, CommandType::TransportLoad}) {
        auto ids = both;
        const auto factories = osc::ui::take_rally_factories(sim, type, ids);
        CHECK(factories == std::vector<osc::u32>{factory->entity_id()});
        CHECK(ids == std::vector<osc::u32>{tank->entity_id()});
    }
    for (auto type : {CommandType::Attack, CommandType::Guard, CommandType::Stop,
                      CommandType::BuildFactory}) {
        auto ids = both;
        CHECK(osc::ui::take_rally_factories(sim, type, ids).empty());
        CHECK(ids == both);
    }
}

TEST_CASE("an order for the products is one on the wire too", "[rally][net]") {
    for (bool clear : {false, true}) {
        osc::sim::ScheduledCommand sent;
        sent.command.type = CommandType::Patrol;
        sent.command.for_products = true;
        sent.command.in_formation = clear;
        sent.clear_existing = clear;
        std::vector<osc::u8> bytes;
        osc::sim::write_command(bytes, sent);
        osc::ByteReader reader(bytes);
        osc::sim::ScheduledCommand got;
        REQUIRE(osc::sim::read_command(reader, got));
        CHECK(got.command.for_products);
        CHECK(got.command.in_formation == clear);
        CHECK(got.clear_existing == clear);
    }
}

TEST_CASE("an order for the products leaves production alone",
          "[rally][factory]") {
    LuaGuard g;
    SimState sim(g.L, nullptr);
    Unit* factory = spawn(sim, "RULEUMT_None");
    factory->add_category("FACTORY");
    UnitCommand build{};
    build.type = CommandType::BuildFactory;
    factory->push_command(build, false);

    UnitCommand move{};
    move.type = CommandType::Move;
    move.for_products = true;
    move.target_pos = {10.0f, 0.0f, 0.0f};
    sim.route_command({factory->entity_id()}, move, /*clear_existing=*/true);
    move.target_pos.x = 20.0f;
    sim.route_command({factory->entity_id()}, move, false);
    REQUIRE(factory->factory_orders().size() == 2);
    CHECK(factory->command_queue().size() == 1);

    // Meant for the factory itself a Move is refused, and clears nothing.
    move.for_products = false;
    sim.route_command({factory->entity_id()}, move, true);
    CHECK(factory->command_queue().size() == 1);
    CHECK(factory->command_queue().front().type == CommandType::BuildFactory);
}

// IssueClearFactoryCommands clears the orders for the products, and not what the factory has to
// build (exe 0x006f9000).

TEST_CASE("IssueClearFactoryCommands leaves the command queue intact",
          "[rally][factory]") {
    osc::lua::LuaState lua;
    SimState sim(lua.raw(), nullptr);
    osc::lua::register_moho_bindings(lua, sim);
    osc::lua::register_sim_bindings(lua, sim);

    Unit* factory = spawn(sim, "RULEUMT_None");
    factory->add_category("FACTORY");
    factory->add_category("STRUCTURE");
    factory->add_command_cap("RULEUCC_Move");

    // Four units to build.
    for (int i = 0; i < 4; ++i) {
        UnitCommand build{};
        build.type = CommandType::BuildFactory;
        build.target_pos = {static_cast<osc::f32>(i), 0.0f, 0.0f};
        factory->push_command(build, /*clear_existing=*/false);
    }
    REQUIRE(factory->command_queue().size() == 4);

    // As the scripts hand it over.
    lua_State* L = lua.raw();
    lua_newtable(L);                                   // {}
    lua_pushnumber(L, 1);
    lua_newtable(L);                                   // the unit table
    lua_pushstring(L, "_c_object");
    lua_pushlightuserdata(L, static_cast<osc::sim::Entity*>(factory));
    lua_settable(L, -3);
    lua_settable(L, -3);
    lua_setglobal(L, "__osc_facs");

    auto r = lua.do_string("IssueClearFactoryCommands(__osc_facs) return true");
    REQUIRE(r.ok());

    // First: the function does reach this factory.
    REQUIRE(factory->factory_orders().empty());
    r = lua.do_string(
        "IssueFactoryRallyPoint(__osc_facs, {17, 0, 23}) return true");
    REQUIRE(r.ok());
    REQUIRE(factory->factory_orders().size() == 1);
    CHECK(factory->factory_orders().front().target_pos.x == 17.0f);

    // All four are still there.
    const auto& q = factory->command_queue();
    REQUIRE(q.size() == 4);
    for (int i = 0; i < 4; ++i) {
        CHECK(q[static_cast<size_t>(i)].type == CommandType::BuildFactory);
        CHECK(q[static_cast<size_t>(i)].target_pos.x
              == static_cast<osc::f32>(i));
    }
}

TEST_CASE("IssueClearFactoryCommands clears the retained rally command only",
          "[rally][factory]") {
    osc::lua::LuaState lua;
    SimState sim(lua.raw(), nullptr);
    osc::lua::register_moho_bindings(lua, sim);
    osc::lua::register_sim_bindings(lua, sim);

    Unit* factory = spawn(sim, "RULEUMT_None");
    factory->add_category("FACTORY");
    rally(factory, 71.0f, 83.0f);
    for (int i = 0; i < 3; ++i) {
        UnitCommand build{};
        build.type = CommandType::BuildFactory;
        build.blueprint_id = "uel0106";
        factory->push_command(build, /*clear_existing=*/false);
    }

    lua_State* L = lua.raw();
    lua_newtable(L);
    lua_pushnumber(L, 1);
    lua_newtable(L);
    lua_pushstring(L, "_c_object");
    lua_pushlightuserdata(L, static_cast<osc::sim::Entity*>(factory));
    lua_rawset(L, -3);
    lua_rawset(L, -3);
    lua_setglobal(L, "__osc_facs_204");

    REQUIRE(factory->factory_orders().size() == 1);
    auto r = lua.do_string(
        "IssueClearFactoryCommands(__osc_facs_204) return true");
    REQUIRE(r.ok());

    CHECK(factory->factory_orders().empty());
    REQUIRE(factory->command_queue().size() == 3);
    for (const auto& cmd : factory->command_queue())
        CHECK(cmd.type == CommandType::BuildFactory);
}

TEST_CASE("GetNumBuildOrders applies its blueprint category argument",
          "[factory][category]") {
    osc::lua::LuaState lua;
    osc::blueprints::BlueprintStore store(lua.raw());
    lua.set_blueprint_store(&store);
    SimState sim(lua.raw(), &store);
    osc::lua::register_moho_bindings(lua, sim);
    osc::lua::register_sim_bindings(lua, sim);

    auto register_bp = [&](const char* id,
                           std::initializer_list<const char*> cats) {
        lua_State* L = lua.raw();
        lua_newtable(L);
        const int bp = lua_gettop(L);
        lua_pushstring(L, "BlueprintId");
        lua_pushstring(L, id);
        lua_rawset(L, bp);
        lua_pushstring(L, "CategoriesHash");
        lua_newtable(L);
        for (const char* cat : cats) {
            lua_pushstring(L, cat);
            lua_pushboolean(L, 1);
            lua_rawset(L, -3);
        }
        lua_rawset(L, bp);
        store.register_blueprint(
            L, osc::blueprints::BlueprintType::Unit, bp);
        lua_pop(L, 1);
    };
    register_bp("uel0106", {"MOBILE", "LAND", "TECH1"});
    register_bp("uea0203", {"MOBILE", "AIR", "TECH2"});

    Unit* factory = spawn(sim, "RULEUMT_None");
    factory->add_category("FACTORY");
    UnitCommand move{};
    move.type = CommandType::Move;
    factory->push_command(move, false); // denominator: not a build order

    lua_State* L = lua.raw();
    lua_newtable(L);
    lua_pushstring(L, "_c_object");
    lua_pushlightuserdata(L, static_cast<osc::sim::Entity*>(factory));
    lua_rawset(L, -3);
    // With EntityId, by which the engine checks the pointer.
    lua_pushstring(L, "EntityId");
    lua_pushnumber(L, static_cast<double>(factory->entity_id()));
    lua_rawset(L, -3);
    lua_setglobal(L, "__osc_fac_205");
    auto r = lua.do_string(R"(
        setmetatable(__osc_fac_205, {__index = moho.unit_methods})
        local factories = { __osc_fac_205 }
        -- Two of one order are two entries here. By the function that scripts call.
        IssueBuildFactory(factories, 'uel0106', 2)
        IssueBuildFactory(factories, 'uea0203', 1)
        return __osc_fac_205:GetNumBuildOrders(categories.TECH1),
               __osc_fac_205:GetNumBuildOrders(categories.TECH2),
               __osc_fac_205:GetNumBuildOrders(categories.MOBILE * categories.TECH1),
               __osc_fac_205:GetNumBuildOrders(categories.ALLUNITS)
    )");
    REQUIRE(r.ok());
    REQUIRE(lua_gettop(L) >= 4);
    CHECK(lua_tonumber(L, -4) == 2);
    CHECK(lua_tonumber(L, -3) == 1);
    CHECK(lua_tonumber(L, -2) == 2);
    CHECK(lua_tonumber(L, -1) == 3);
    lua_pop(L, 4);
}
