#include <catch2/catch_test_macros.hpp>

#include "any_emitter.hpp"
#include "lua/lua_state.hpp"
#include "lua/engine_bindings.hpp"
#include "lua/moho_bindings.hpp"
#include "lua/sim_bindings.hpp"
#include "lua/weak_tables.hpp"
#include "sim/beam_trace.hpp"
#include "sim/manipulator.hpp"
#include "sim/shield.hpp"
#include "sim/sim_state.hpp"
#include "sim/unit.hpp"
extern "C" {
#include <lua.h>
#include <lauxlib.h>
}

TEST_CASE("beam trace names a retired build task without changing effect lifetime", "[sim]") {
    using namespace osc::sim;
    osc::lua::LuaState lua;
    SimState sim(lua.raw(), nullptr);
    osc::lua::register_init_bindings(lua);
    osc::lua::register_moho_bindings(lua, sim);
    osc::lua::register_sim_bindings(lua, sim);
    std::string log;
    sim.beam_trace() = BeamTrace(true, [&](const std::string& s) { log += s + '\n'; });
    auto make = [&](const char* name) {
        auto own = std::make_unique<Unit>();
        auto* unit = own.get();
        sim.entity_registry().register_entity(std::move(own));
        lua_newtable(lua.raw());
        lua_pushstring(lua.raw(), "_c_object");
        lua_pushlightuserdata(lua.raw(), unit);
        lua_rawset(lua.raw(), -3);
        lua_pushstring(lua.raw(), "_c_id");
        lua_pushnumber(lua.raw(), unit->entity_id());
        lua_rawset(lua.raw(), -3);
        lua_pushvalue(lua.raw(), -1);
        lua_setglobal(lua.raw(), name);
        unit->set_lua_table_ref(luaL_ref(lua.raw(), LUA_REGISTRYINDEX));
        return unit;
    };
    auto* builder = make("builder");
    auto* target = make("target");
    UnitCommand command{};
    command.type = CommandType::Guard;
    command.target_id = 19;
    command.command_id = 73;
    builder->push_command(command, true);
    builder->begin_task(Unit::Work::Repair, target->entity_id(), lua.raw(), sim.entity_registry());
    builder->engage(lua.raw(), *target, "Repair");
    REQUIRE(lua.do_string("fx = AttachBeamEntityToEntity(builder, 0, target, 0, 0, '/probe.bp')").ok());
    REQUIRE(sim.effect_registry().count() == 1);
    auto* fx = sim.effect_registry().all().front().get();
    const auto id = fx->id();
    REQUIRE(log.find("create tick=") != std::string::npos);
    REQUIRE(log.find("task=Repair token=1") != std::string::npos);
    REQUIRE(log.find("guard=19 command=73") != std::string::npos);
    sim.beam_trace().poll(sim.effect_registry(), sim.entity_registry(), 1);
    CHECK(log.find("ALIVE_AFTER_TASK_END") == std::string::npos);
    builder->end_task(lua.raw(), sim.entity_registry());
    REQUIRE(log.find("end tick=") != std::string::npos);
    // The old beam does not belong to the second time.
    builder->begin_task(Unit::Work::Repair, target->entity_id(), lua.raw(), sim.entity_registry());
    builder->engage(lua.raw(), *target, "Repair");
    sim.beam_trace().poll(sim.effect_registry(), sim.entity_registry(), 2);
    REQUIRE(log.find("ALIVE_AFTER_TASK_END tick=2") != std::string::npos);
    CHECK(sim.effect_registry().find(id) == fx);
    const auto digest = sim.compute_sync_digest().aggregate();
    sim.beam_trace().poll(sim.effect_registry(), sim.entity_registry(), 3);
    CHECK(sim.compute_sync_digest().aggregate() == digest);
    REQUIRE(lua.do_string("fx:Destroy()").ok());
    CHECK(log.find("Destroy tick=") != std::string::npos);
    CHECK(log.find("probe.bp") != std::string::npos);
    sim.beam_trace().poll(sim.effect_registry(), sim.entity_registry(), 4);
    CHECK(log.find("gone tick=4") != std::string::npos);
    CHECK(sim.effect_registry().find(id) == nullptr);

    // A beam between two helpers has no owner in the engine. By the script that is running it
    // can still be told.
    make("helper");
    log.clear();
    const auto top = lua_gettop(lua.raw());
    REQUIRE(lua.do_string(
        "function emit_for(owner)\n"
        "  fx = AttachBeamEntityToEntity(helper, 0, helper, 0, 0, '/helper.bp')\n"
        "end\n"
        "emit_for(builder)").ok());
    CHECK(lua_gettop(lua.raw()) == top);
    CHECK(log.find("association=lua-stack-candidate") != std::string::npos);
    CHECK(log.find("task=Repair token=2") != std::string::npos);
    CHECK(log.find("UNRESOLVED") == std::string::npos);
    REQUIRE(lua.do_string("fx:Destroy()").ok());
}

TEST_CASE("disabled beam trace is inert and native cleanup is not a survivor", "[sim]") {
    using namespace osc::sim;
    EntityRegistry entities;
    IEffectRegistry effects;
    auto owner = std::make_unique<Unit>();
    auto* builder = owner.get();
    entities.register_entity(std::move(owner));
    builder->set_build_target_id(42);
    auto* fx = effects.create();
    fx->set_type(EffectType::ATTACHED_BEAM);
    fx->set_entity_id(builder->entity_id());
    std::string log;
    for (bool enabled : {false, true}) {
        BeamTrace trace(enabled, [&](const std::string& s) { log += s; });
        trace.begin(*builder, 0);
        trace.created(*fx, entities, 0, nullptr);
        trace.end(*builder, 1);
        if (enabled) fx->mark_destroyed();
        trace.poll(effects, entities, 1);
        if (!enabled) CHECK(log.empty());
    }
    CHECK(log.find("gone tick=1") != std::string::npos);
    CHECK(log.find("ALIVE_AFTER_TASK_END") == std::string::npos);
}

TEST_CASE("live effect handles survive weak bags until native retirement", "[sim]") {
    osc::lua::LuaState lua;
    auto* L = lua.raw();
    osc::sim::SimState sim(L, nullptr);
    osc::lua::register_init_bindings(lua);
    osc::lua::register_moho_bindings(lua, sim);
    osc::lua::register_sim_bindings(lua, sim);
    osc::test::any_emitter_exists(lua);
    // As FAF's TrashBag holds it: weakly and nobody else. A garbage collection must not take
    // the beam's handle away.
    REQUIRE(lua.do_string(
        "bag = setmetatable({}, {__mode='v'})\n"
        "bag[1] = CreateBeamEmitter('/ownership-probe.bp', 0)\n"
        "bag[2] = CreateEmitterAtEntity({}, 0, '/enhancement-probe.bp')\n").ok());
    REQUIRE(sim.effect_registry().count() == 2);
    lua_setgcthreshold(L, 0);
    REQUIRE(lua.do_string("assert(bag[1] and bag[2], 'live effect handle lost from weak bag')").ok());
    REQUIRE(lua.do_string("for _, fx in pairs(bag) do fx:Destroy() end").ok());
    for (const auto& fx : sim.effect_registry().all()) CHECK(fx->destroyed());
    sim.effect_registry().gc();
    CHECK(sim.effect_registry().count() == 0);
    lua_setgcthreshold(L, 0);
    REQUIRE(lua.do_string("assert(next(bag) == nil, 'retired effect handle still anchored')").ok());
}

TEST_CASE("a decal's handle lives as long as the decal, and a splat has none", "[sim]") {
    osc::lua::LuaState lua;
    auto* L = lua.raw();
    osc::sim::SimState sim(L, nullptr);
    osc::lua::register_init_bindings(lua);
    osc::lua::register_moho_bindings(lua, sim);
    osc::lua::register_sim_bindings(lua, sim);
    // As FAF's StructureUnit:HasTarmac() asks: is the bag empty?
    REQUIRE(lua.do_string(
        "bag = setmetatable({}, {__mode='v'})\n"
        "bag[1] = CreateDecal({1,2,3}, 0, 'a', 'b', 'Albedo', 5, 5, 100, 0, 1, 0)\n"
        "bag[2] = CreateDecal({1,2,3}, 0, 'a', 'b', 'Glow', 5, 5, 100, 1, 1, 0)\n"
        "splat = CreateSplat({1,2,3}, 0, 'c', 5, 5, 100, 1, 1, 0)\n"
        "tread = CreateSplatOnBone({}, {0,0,0}, 0, 'c', 5, 5, 100, 1, 1)\n").ok());
    auto& registry = sim.effect_registry();
    REQUIRE(registry.count() == 4);
    CHECK(lua.do_string("assert(splat == nil and tread == nil)").ok());
    lua_setgcthreshold(L, 0);
    CHECK(lua.do_string("assert(bag[1] and bag[2], 'a living decal left the bag')").ok());

    // The decal and both splats come to their end.
    registry.expire_timed(sim.game_time() + 2);
    registry.gc();
    CHECK(registry.count() == 1);
    lua_setgcthreshold(L, 0);
    CHECK(lua.do_string("assert(bag[1] and not bag[2])").ok());

    REQUIRE(lua.do_string("bag[1]:Destroy()").ok());
    registry.gc();
    CHECK(registry.count() == 0);
    lua_setgcthreshold(L, 0);
    CHECK(lua.do_string("assert(next(bag) == nil)").ok());
}

TEST_CASE("the check finds what is alive and not held", "[sim]") {
    osc::lua::LuaState lua;
    auto* L = lua.raw();
    osc::sim::SimState sim(L, nullptr);
    osc::lua::register_init_bindings(lua);
    osc::lua::register_moho_bindings(lua, sim);
    osc::lua::register_sim_bindings(lua, sim);
    REQUIRE(lua.do_string(
        "local decal = function() return CreateDecal({1,2,3}, 0, 'a', 'b', 'Albedo', 5, 5, 100, 0, 1, 0) end\n"
        "Tarmac = { Bag = setmetatable({}, {__mode='v'}) }\n"
        "for i = 1, 3 do Tarmac.Bag[i] = decal() end\n"
        "Tarmac.Bag.mine = {}\n"                      // of no concern to the engine
        "Held = { decal() }\n"                        // not in a weak table
        "setmetatable({ decal() }, {__mode='v'})\n"   // a bag that is garbage itself
        "Tarmac.Bag[3]:Destroy()\n").ok());
    auto& registry = sim.effect_registry();

    auto check = osc::lua::collect_and_check_weak_tables(L);
    CHECK(check.living == std::map<std::string, osc::u32>{{"decals", 3}});
    CHECK(check.dead == 1);
    CHECK(check.lost.empty());
    registry.gc(); // it is over, and the engine lets go of it
    check = osc::lua::collect_and_check_weak_tables(L);
    CHECK(check.living == std::map<std::string, osc::u32>{{"decals", 2}});
    CHECK(check.dead_gone == 1);
    CHECK(check.lost.empty());

    // Without its hold.
    auto& victim = *registry.all()[0];
    luaL_unref(L, LUA_REGISTRYINDEX, victim.lua_table_ref());
    victim.set_lua_table_ref(LUA_NOREF);
    check = osc::lua::collect_and_check_weak_tables(L);
    CHECK(check.living == std::map<std::string, osc::u32>{{"decals", 2}});
    REQUIRE(check.lost.size() == 1);
    CHECK(check.lost[0] == "one of the decals, #" + std::to_string(victim.id()) +
                               " out of Tarmac.Bag[1]");
}

TEST_CASE("native expiry and session shutdown release script effect ownership", "[sim]") {
    osc::lua::LuaState lua;
    auto* L = lua.raw();
    {
        osc::sim::SimState sim(L, nullptr);
        osc::lua::register_init_bindings(lua);
        osc::lua::register_moho_bindings(lua, sim);
        osc::lua::register_sim_bindings(lua, sim);
        REQUIRE(lua.do_string(
            "bag = setmetatable({}, {__mode='v'})\n"
            "for i=1,3 do bag[i]=CreateBeamEmitter('/expiry-probe.bp',0) end").ok());
        auto& registry = sim.effect_registry();
        REQUIRE(registry.count() == 3);
        auto& timed = *registry.all()[0];
        timed.set_birth_time(0);
        timed.set_param("LIFETIME", 1);
        registry.all()[1]->set_entity_id(77);
        lua_setgcthreshold(L, 0);
        REQUIRE(lua.do_string("assert(bag[1] and bag[2] and bag[3])").ok());
        registry.expire_timed(1);
        registry.expire_orphaned([](osc::u32) { return false; });
        registry.gc();
        REQUIRE(registry.count() == 1);
        lua_setgcthreshold(L, 0);
        REQUIRE(lua.do_string("assert(not bag[1] and not bag[2] and bag[3])").ok());
    }
    // The last one is let go when the match ends, while there is still a Lua state.
    lua_setgcthreshold(L, 0);
    REQUIRE(lua.do_string("assert(next(bag)==nil)").ok());
}
