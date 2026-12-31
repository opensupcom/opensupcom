#include <catch2/catch_test_macros.hpp>
#include <utility>
#include "one_tick.hpp"

#include "lua/lua_state.hpp"
#include "sim/manipulator.hpp"
#include "sim/shield.hpp"
#include "sim/sim_state.hpp"
#include "sim/unit.hpp"
extern "C" {
#include <lua.h>
#include <lauxlib.h>
}

using namespace osc::sim;

TEST_CASE("interrupted repair owes one stop even when its target remains alive",
          "[sim]") {
    for (auto owner_type : {CommandType::Repair, CommandType::Guard}) {
      DYNAMIC_SECTION("owning command " << static_cast<int>(owner_type)) {
        osc::lua::LuaState lua;
        SimState sim(lua.raw(), nullptr);
        auto make = [&](const char* name) {
            auto u = std::make_unique<Unit>();
            auto* p = u.get();
            p->set_unit_id(name);
            p->set_army(0);
            p->set_max_health(1000);
            p->set_health(1);
            p->set_build_rate(1);
            sim.entity_registry().register_entity(std::move(u));
            return p;
        };
        auto* builder = make("builder");
        auto* target = make("target");
        REQUIRE(lua.do_string(R"(
            __blueprints = {target = {Economy = {BuildTime = 10000}}}
            target = {}
            builder = {
                OnStartBuild = function(self, unit, order)
                    assert(unit == target and order == 'Repair')
                    self.starts = (self.starts or 0) + 1
                end,
                OnStopBuild = function(self, unit)
                    assert(unit == target)
                    self.stops = (self.stops or 0) + 1
                end,
            }
        )").ok());
        auto bind = [&](Unit* u, const char* name) {
            lua_getglobal(lua.raw(), name);
            u->set_lua_table_ref(luaL_ref(lua.raw(), LUA_REGISTRYINDEX));
        };
        bind(builder, "builder"); bind(target, "target");
        UnitCommand owner{};
        owner.type = owner_type;
        owner.command_id = 41;
        owner.target_id = target->entity_id();
        builder->push_command(owner, true);
        REQUIRE(builder->start_repair(owner, sim.entity_registry(), lua.raw()));
        REQUIRE(builder->is_repairing());
        // A pause does not end the task.
        builder->add_command_cap("RULEUCC_Pause");
        builder->snapshot_command_caps();
        builder->set_paused(true);
        REQUIRE(builder->is_paused());
        SimContext ctx{sim.entity_registry(), lua.raw(), nullptr, nullptr,
                       nullptr, nullptr, &sim};
        one_tick(*builder, 0.1, ctx);
        CHECK(builder->is_repairing());
        REQUIRE(lua.do_string("assert(builder.starts==1 and not builder.stops)").ok());

        SECTION("queue clear") {
            builder->clear_commands("704-test");
        }
        SECTION("replacement movement") {
            UnitCommand move{};
            move.type = CommandType::Move;
            move.command_id = 42;
            move.target_pos = {100, 0, 100};
            builder->push_command(move, true);
        }
        SECTION("same target different command") {
            owner.command_id = 42;
            builder->push_command(owner, true);
        }
        SECTION("same id different owning task") {
            owner.type = owner_type == CommandType::Repair
                ? CommandType::Guard : CommandType::Repair;
            builder->push_command(owner, true);
        }
        if (owner_type == CommandType::Guard) {
            // It is a task of its own and runs to its own end, whatever the guarded unit does
            // meanwhile (exe 0x0061ac70).
            bool own_end = false;
            SECTION("guarded unit begins to build") {
                target->set_build_target_id(make("construction")->entity_id());
                own_end = true;
            }
            SECTION("guarded unit begins to reclaim") {
                target->set_reclaim_target_id(make("reclaim")->entity_id());
                own_end = true;
            }
            if (own_end) {
                one_tick(*builder, 0.1, ctx);
                CHECK(builder->is_repairing());
                REQUIRE(lua.do_string("assert(builder.starts==1 and not builder.stops)").ok());
                builder->clear_commands("804-test");
            }
        }
        one_tick(*builder, 0.1, ctx);
        CHECK_FALSE(builder->is_repairing());
        REQUIRE(lua.do_string("assert(builder.starts==1 and builder.stops==1)").ok());
        one_tick(*builder, 0.1, ctx);
        REQUIRE(lua.do_string("assert(builder.stops==1, 'stop must be idempotent')").ok());
        CHECK_FALSE(target->destroyed());
        CHECK(target->health() == 1);
      }
    }
}

TEST_CASE("Repair resumes partial construction and materializes once",
          "[sim][repair]") {
    osc::lua::LuaState lua;
    SimState sim(lua.raw(), nullptr);
    auto make = [&](const char* name) {
        auto owned = std::make_unique<Unit>();
        auto* u = owned.get();
        u->set_unit_id(name);
        u->set_army(0);
        u->set_max_health(1000);
        u->set_health(500);
        u->set_build_rate(10);
        sim.entity_registry().register_entity(std::move(owned));
        return u;
    };
    auto* builder = make("builder");
    // As the scripts do when a job begins: a unit that asks for nothing gets nothing to work
    // with (exe 0x006b15c8).
    builder->economy().consumption_active = true;
    builder->economy().share = 1.0f;
    auto* target = make("target");
    target->set_is_being_built(true);
    target->set_fraction_complete(.5f);
    REQUIRE(lua.do_string(R"(
        __blueprints = {target = {Economy = {BuildTime = 100}}}
        target = {OnStopBeingBuilt = function(self, builder, layer)
            self.materialized = (self.materialized or 0) + 1
        end}
        builder = {
            OnStartBuild = function(self, unit, order)
                assert(unit == target and order == 'Repair')
                self.starts = (self.starts or 0) + 1
            end,
            OnStopBuild = function(self, unit)
                assert(unit == target)
                self.stops = (self.stops or 0) + 1
            end,
            OnFailedToBuild = function() error('repair interruption is not build failure') end,
        }
    )").ok());
    for (auto entry : {std::pair{builder, "builder"}, std::pair{target, "target"}}) {
        lua_getglobal(lua.raw(), entry.second);
        entry.first->set_lua_table_ref(luaL_ref(lua.raw(), LUA_REGISTRYINDEX));
    }
    UnitCommand cmd{};
    cmd.type = CommandType::Repair;
    cmd.command_id = 750;
    cmd.target_id = target->entity_id();
    builder->push_command(cmd, true);
    SimContext ctx{sim.entity_registry(), lua.raw(), nullptr, nullptr,
                   nullptr, nullptr, &sim};
    SECTION("partial work, starvation, cancellation, and resumed completion") {
        one_tick(*builder, 1, ctx);
        REQUIRE(builder->is_repairing());
        CHECK(target->fraction_complete() > .5f);
        CHECK(target->fraction_complete() < 1);
        CHECK(target->health() > 500);
        const auto fraction = target->fraction_complete();
        const auto health = target->health();
        REQUIRE(builder->progress_repair(1, sim.entity_registry(), lua.raw(), 0));
        CHECK(target->fraction_complete() == fraction);
        CHECK(target->health() == health);
        builder->clear_commands("750-test");
        one_tick(*builder, .1, ctx);
        CHECK_FALSE(builder->is_repairing());
        CHECK(target->is_being_built());
        CHECK(target->fraction_complete() == fraction);
        REQUIRE(lua.do_string("assert(builder.starts==1 and builder.stops==1 and not target.materialized)").ok());
        builder->push_command(cmd, true);
        one_tick(*builder, 10, ctx);
        CHECK_FALSE(target->is_being_built());
        CHECK(target->fraction_complete() == 1);
        CHECK(target->health() == 1000);
        CHECK_FALSE(builder->is_repairing());
        REQUIRE(lua.do_string("assert(builder.starts==2 and builder.stops==2 and target.materialized==1)").ok());
        one_tick(*builder, 1, ctx);
        REQUIRE(lua.do_string("assert(builder.stops==2 and target.materialized==1)").ok());
    }
    SECTION("materializing a damaged target does not grant free healing") {
        target->set_fraction_complete(.999f);
        target->set_health(100);
        one_tick(*builder, .1, ctx);
        CHECK_FALSE(target->is_being_built());
        CHECK(target->fraction_complete() == 1);
        CHECK(target->health() == 110);
        REQUIRE(builder->is_repairing());
        REQUIRE(lua.do_string("assert(target.materialized==1 and not builder.stops)").ok());
        one_tick(*builder, 10, ctx);
        CHECK(target->health() == 1000);
        CHECK_FALSE(builder->is_repairing());
        REQUIRE(lua.do_string("assert(target.materialized==1 and builder.stops==1)").ok());
    }
    SECTION("native progress floors against health before this tick's healing") {
        target->set_health(900);
        REQUIRE(builder->start_repair(cmd, sim.entity_registry(), lua.raw()));
        REQUIRE(builder->progress_repair(1, sim.entity_registry(), lua.raw(), 0));
        CHECK(target->fraction_complete() == .5f);
        CHECK(target->health() == 900);
        one_tick(*builder, .1, ctx);
        CHECK(target->is_being_built());
        CHECK(target->fraction_complete() == .9f);
        CHECK(target->health() == 910);
        CHECK(builder->is_repairing());
        REQUIRE(lua.do_string("assert(builder.starts==1 and not builder.stops and not target.materialized)").ok());
    }
    SECTION("full health does not discard unfinished construction") {
        target->set_health(1000);
        one_tick(*builder, .1, ctx);
        CHECK_FALSE(target->is_being_built());
        CHECK(target->fraction_complete() == 1);
        REQUIRE(lua.do_string("assert(builder.starts==1 and builder.stops==1 and target.materialized==1)").ok());
    }
}
