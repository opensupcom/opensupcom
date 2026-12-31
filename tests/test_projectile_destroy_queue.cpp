// A projectile that is destroyed is there until its script's OnKilled or OnImpact has come to
// its end.
#include <catch2/catch_test_macros.hpp>
#include "lua/lua_state.hpp"
#include "lua/moho_bindings.hpp"
#include "lua/sim_callbacks.hpp"
#include "lua/sim_bindings.hpp"
#include "sim/projectile.hpp"
#include "sim/manipulator.hpp"
#include "sim/platoon.hpp"
#include "sim/sim_callback_queue.hpp"
#include "sim/sim_state.hpp"
#include "sim/unit.hpp"

extern "C" {
#include <lua.h>
#include <lauxlib.h>
}

#include <cmath>
#include <memory>
#include <string>

namespace {
struct DestructionFixture {
    osc::lua::LuaState lua;
    osc::sim::SimState sim{lua.raw(), nullptr};

    DestructionFixture() {
        osc::lua::register_moho_bindings(lua, sim);
        osc::lua::register_sim_bindings(lua, sim);
        script(R"(
            setmetatable(moho.projectile_methods, {__index=moho.entity_methods})
            setmetatable(moho.unit_methods, {__index=moho.entity_methods})
            destroys = 0
            childCreates = 0
            childClass = {}
            childClass.__index = childClass
            setmetatable(childClass, {__index=moho.projectile_methods})
            childClass.OnCreate = function(self)
                childCreates = childCreates + 1
                self.ScriptInitialized = true
            end
            -- The class of the script comes from here, and is attached as in a match.
            import = function(path)
                assert(path == '/lua/sim/Projectile.lua')
                return {Projectile=childClass}
            end
            __blueprints = {
                ['/projectiles/child/child_proj.bp'] = {Physics={
                    InitialSpeed=8, InitialSpeedRange=0, UseGravity=false,
                    CollideEntity=false, CollideSurface=false, Lifetime=40}}
            }
            childPath = '/projectiles/child/child_proj.bp'
        )");
    }

    void script(const std::string& code) {
        auto result = lua.do_string(code);
        INFO(code);
        REQUIRE(result.ok());
    }

    osc::u32 integer(const char* expression) {
        script(std::string("return ") + expression);
        auto* L = lua.raw();
        auto value = static_cast<osc::u32>(lua_tonumber(L, -1));
        lua_pop(L, 1);
        return value;
    }

    void expose(osc::sim::Entity& entity, const char* name,
                const char* methods) {
        auto* L = lua.raw();
        lua_newtable(L);
        lua_pushstring(L, "_c_object");
        lua_pushlightuserdata(L, &entity);
        lua_rawset(L, -3);
        lua_pushstring(L, "_entity_id");
        lua_pushnumber(L, entity.entity_id());
        lua_rawset(L, -3);
        lua_pushvalue(L, -1);
        entity.set_lua_table_ref(luaL_ref(L, LUA_REGISTRYINDEX));
        lua_setglobal(L, name);
        script(std::string("setmetatable(") + name +
               ", {__index=moho." + methods + "})");
    }

    osc::sim::Projectile& projectile(const char* name) {
        auto projectile = std::make_unique<osc::sim::Projectile>();
        projectile->set_position({10, 30, 40});
        projectile->set_army(2);
        projectile->set_health(2);
        projectile->set_max_health(2);
        projectile->velocity = {0, 3, 4};
        projectile->set_orientation(osc::sim::orientation_facing(projectile->velocity));
        projectile->publish_sim_position();
        projectile->set_lifetime(50, 0);
        auto id = sim.entity_registry().register_entity(std::move(projectile));
        auto& result = static_cast<osc::sim::Projectile&>(
            *sim.entity_registry().find(id));
        expose(result, name, "projectile_methods");
        return result;
    }
};
} // namespace

TEST_CASE("incoming damage precedes child creation after Destroy",
          "[projectile][binding]") {
    DestructionFixture f;
    auto& parent = f.projectile("parent");
    const auto parent_id = parent.entity_id();
    parent.launcher_id = 91;
    f.script(R"(
        parent.OnDestroy = function(self) destroys = destroys + 1 end
        parent.OnDamage = function(self, instigator, amount, vector, damageType)
            -- In the order of FAF's scripts.
            self:AdjustHealth(instigator, -amount)
            damageAppliedHealth = self:GetHealth()
            self:Destroy()
            assert(self:BeenDestroyed())
            assert(destroys == 0)
            child = self:CreateChildProjectile(childPath)
            child.Launcher = self.Launcher
            completed = true
        end
        Damage(nil, {10,30,40}, parent, 2, 'Normal')
        assert(damageAppliedHealth == 0)
        assert(completed and child and child.ScriptInitialized)
        assert(childCreates == 1 and destroys == 0)
        retainedPosition = parent:GetPosition()
    )");
    REQUIRE(f.sim.entity_registry().find(parent_id) == &parent);
    CHECK(parent.destroyed());
    CHECK(parent.health() == 0);
    CHECK(parent.lua_table_ref() >= 0);
    CHECK(parent.lua_position_ref() >= 0);

    const auto child_id = f.integer("child._entity_id");
    auto* child_entity = f.sim.entity_registry().find(child_id);
    REQUIRE(child_entity != nullptr);
    REQUIRE(child_entity->is_projectile());
    auto& child = static_cast<osc::sim::Projectile&>(*child_entity);
    CHECK(child.position().x == 10);
    CHECK(child.position().y == 30);
    CHECK(child.position().z == 40);
    CHECK(child.army() == 2);
    CHECK(child.launcher_id == 91);
    CHECK(child.blueprint_id() == "/projectiles/child/child_proj.bp");
    CHECK(std::abs(child.velocity.y - 4.8f) < 0.0001f);
    CHECK(std::abs(child.velocity.z - 6.4f) < 0.0001f);
    CHECK_FALSE(child.collide_entity);
    CHECK(child.last_tick == 400);

    f.sim.tick();
    CHECK(f.sim.entity_registry().find(parent_id) == nullptr);
    CHECK(f.sim.entity_registry().find(child_id) != nullptr);
    f.script(R"(
        assert(destroys == 1 and parent:BeenDestroyed())
        assert(not pcall(parent.GetEntityId, parent))
        assert(parent:CreateChildProjectile(childPath) == nil)
        assert(retainedPosition[1] == 10 and retainedPosition[2] == 30)
    )");
}

TEST_CASE("repeated and reentrant projectile Destroy drains once",
          "[projectile][binding]") {
    DestructionFixture f;
    const auto parent_id = f.projectile("parent").entity_id();
    const auto other_id = f.projectile("other").entity_id();
    f.script(R"(
        other.OnDestroy = function(self)
            destroys = destroys + 1
            self:Destroy()
        end
        parent.OnDestroy = function(self)
            destroys = destroys + 1
            self:Destroy()
            other:Destroy()
            other:Destroy()
            teardownChild = self:CreateChildProjectile(childPath)
            assert(teardownChild.ScriptInitialized)
        end
        parent:Destroy()
        parent:Destroy()
        assert(destroys == 0)
    )");
    f.sim.tick();
    CHECK(f.sim.entity_registry().find(parent_id) == nullptr);
    CHECK(f.sim.entity_registry().find(other_id) == nullptr);
    f.script("assert(destroys == 2 and teardownChild.ScriptInitialized)");
    f.sim.tick();
    f.script("parent:Destroy() other:Destroy() assert(destroys == 2)");
}

TEST_CASE("projectile OnDestroy error does not retain native handle",
          "[projectile][binding]") {
    DestructionFixture f;
    const auto id = f.projectile("parent").entity_id();
    f.script(R"(
        parent.OnDestroy = function(self)
            destroys = destroys + 1
            error('deliberate destructor failure')
        end
        parent:Destroy()
    )");
    f.sim.tick();
    CHECK(f.sim.entity_registry().find(id) == nullptr);
    f.script("assert(destroys == 1 and not pcall(parent.GetEntityId, parent))");
}

TEST_CASE("native impact epilogue preserves queued projectile teardown",
          "[projectile][binding]") {
    DestructionFixture f;
    auto& parent = f.projectile("parent");
    const auto id = parent.entity_id();
    f.script(R"(
        parent.OnDestroy = function(self) destroys = destroys + 1 end
        parent.OnImpact = function(self, kind, target)
            self:Destroy()
            impactChild = self:CreateChildProjectile(childPath)
            assert(impactChild.ScriptInitialized)
        end
    )");
    parent.record_impact(osc::sim::ImpactType::Terrain, 0, parent.position());
    parent.update(0.1, f.sim.entity_registry(), f.lua.raw());
    REQUIRE(f.sim.entity_registry().find(id) == &parent);
    CHECK(parent.destroyed());
    CHECK(parent.lua_table_ref() >= 0);
    f.script("assert(destroys == 0 and impactChild.ScriptInitialized)");
    f.sim.tick();
    CHECK(f.sim.entity_registry().find(id) == nullptr);
    f.script("assert(destroys == 1 and not pcall(parent.GetEntityId, parent))");
}

TEST_CASE("OnDestroy lookup error still retires queued projectile",
          "[projectile][binding]") {
    DestructionFixture f;
    const auto id = f.projectile("parent").entity_id();
    f.script(R"(
        setmetatable(parent, {__index=function(self, key)
            if key == 'OnDestroy' then error('deliberate lookup failure') end
            return moho.projectile_methods[key]
        end})
        parent:Destroy()
    )");
    f.sim.tick();
    CHECK(f.sim.entity_registry().find(id) == nullptr);
    f.script("assert(not pcall(parent.GetEntityId, parent) and parent:BeenDestroyed())");
}

TEST_CASE("late platoon callback cannot carry destruction past tick boundary",
          "[projectile][binding]") {
    DestructionFixture f;
    const auto id = f.projectile("parent").entity_id();
    auto& brain = f.sim.add_army("ARMY_1", "test");
    auto* platoon = brain.create_platoon("finished");
    platoon->add_unit(id);
    platoon->remove_unit(id); // Had units, now empty: immediate reaper case.
    f.script(R"(
        parent.OnDestroy = function(self) destroys = destroys + 1 end
        platoonTable = {OnDestroy=function(self) parent:Destroy() end}
    )");
    lua_getglobal(f.lua.raw(), "platoonTable");
    platoon->set_lua_table_ref(luaL_ref(f.lua.raw(), LUA_REGISTRYINDEX));
    f.sim.tick();
    CHECK(f.sim.entity_registry().find(id) == nullptr);
    f.script("assert(destroys == 1 and not pcall(parent.GetEntityId, parent))");
}

TEST_CASE("queued projectile is inert and excluded from collision",
          "[projectile][binding]") {
    DestructionFixture f;
    auto& parent = f.projectile("parent");
    const auto id = parent.entity_id();
    parent.set_collision_shape({osc::sim::CollisionShapeType::SPHERE,
                                0, 0, 0, 2, 2, 2});
    // The engine asks the target's script, and this one says yes.
    f.script("parent.OnCollisionCheck = function() return true end");
    auto& crossing = f.projectile("crossing");
    crossing.set_position({0, 30, 40});
    crossing.velocity = {200, 0, 0};
    crossing.ballistic_accel = 0;
    crossing.collide_friendly = true;
    crossing.update(0.1, f.sim.entity_registry(), f.lua.raw());
    REQUIRE(crossing.impact_pending); // Live-volume positive control.
    REQUIRE(crossing.pending_target_id == id);
    crossing.impact_pending = false;
    crossing.set_position({0, 30, 40});

    f.script("parent:Destroy()");
    REQUIRE(f.sim.entity_registry().find(id) == &parent);
    const auto last = parent.last_tick;
    parent.update(0.1, f.sim.entity_registry(), f.lua.raw());
    CHECK(parent.position().x == 10);
    CHECK(parent.position().y == 30);
    CHECK(parent.position().z == 40);
    CHECK(parent.last_tick == last);

    crossing.update(0.1, f.sim.entity_registry(), f.lua.raw());
    CHECK(crossing.position().x > 12);
    CHECK_FALSE(crossing.impact_pending);
}

TEST_CASE("a unit's Destroy waits for the end of the tick as a projectile's does",
          "[projectile][binding]") {
    DestructionFixture f;
    auto unit = std::make_unique<osc::sim::Unit>();
    const auto id = f.sim.entity_registry().register_entity(std::move(unit));
    f.expose(*f.sim.entity_registry().find(id), "unit", "unit_methods");
    f.script(R"(
        unit.OnDestroy = function(self) destroys = destroys + 1 end
        unit:Destroy()
        unit:Destroy()
        assert(destroys == 0 and unit:BeenDestroyed() and pcall(unit.GetEntityId, unit))
    )");
    REQUIRE(f.sim.entity_registry().find(id) != nullptr);
    CHECK(f.sim.entity_registry().find(id)->destroyed());
    f.sim.tick();
    f.script("assert(destroys == 1 and not pcall(unit.GetEntityId, unit))");
    CHECK(f.sim.entity_registry().find(id) == nullptr);
}

TEST_CASE("what a player's callback destroys goes without a tick",
          "[unit][destroy]") {
    DestructionFixture f;
    auto* made = new osc::sim::Unit;
    const auto id = f.sim.entity_registry().register_entity(std::unique_ptr<osc::sim::Unit>(made));
    f.expose(*made, "given", "unit_methods");
    f.script(R"(
        given.OnDestroy = function(self) destroys = destroys + 1 end
        import = function(path)
            assert(path == '/lua/SimCallbacks.lua')
            return {DoCallback = function(name, args, units)
                assert(name == 'Give' and units[1] == given)
                units[1]:Destroy()
                there = units[1]:GetEntityId() ~= nil
            end}
        end
    )");
    osc::sim::SimCallbackQueue queue;
    osc::sim::SimCallbackEntry call;
    call.func_name = "Give";
    call.unit_ids = {id};
    queue.push(std::move(call));
    const auto ticks = f.sim.tick_count();
    osc::lua::drain_sim_callbacks(queue, f.sim, f.lua.raw());
    CHECK(f.integer("there and 1 or 0") == 1);
    CHECK(f.integer("destroys") == 1);
    CHECK(f.sim.entity_registry().find(id) == nullptr);
    CHECK(f.sim.tick_count() == ticks);
}

TEST_CASE("a callback that destroys nothing leaves the rest to the tick", "[unit][destroy]") {
    // As at the start of a match: a script has destroyed something, no tick has been, and the
    // interface names the player's commander.
    DestructionFixture f;
    const auto id = f.projectile("gone").entity_id();
    f.script("gone.OnDestroy = function(self) destroys = destroys + 1 end gone:Destroy()");
    osc::sim::SimCallbackQueue queue;
    osc::sim::SimCallbackEntry call;
    call.func_name = "ProcessInfo";
    queue.push(std::move(call));
    osc::lua::drain_sim_callbacks(queue, f.sim, f.lua.raw());
    CHECK(f.integer("destroys") == 0);
    CHECK(f.sim.entity_registry().find(id) != nullptr);
    f.sim.tick();
    CHECK(f.integer("destroys") == 1);
    CHECK(f.sim.entity_registry().find(id) == nullptr);
}

TEST_CASE("pending destruction callback order contributes to sync digest",
          "[projectile][binding]") {
    DestructionFixture first;
    DestructionFixture second;
    first.projectile("a");
    first.projectile("b");
    second.projectile("a");
    second.projectile("b");
    CHECK(first.sim.compute_sync_digest().entities ==
          second.sim.compute_sync_digest().entities);
    first.script("a:Destroy() b:Destroy()");
    second.script("b:Destroy() a:Destroy()");
    CHECK(first.sim.compute_sync_digest().entities !=
          second.sim.compute_sync_digest().entities);
    first.sim.tick();
    second.sim.tick();
    CHECK(first.sim.compute_sync_digest().entities ==
          second.sim.compute_sync_digest().entities);
}

TEST_CASE("session shutdown drains queued handles before native storage dies",
          "[projectile][binding]") {
    osc::lua::LuaState lua;
    {
        osc::sim::SimState sim{lua.raw(), nullptr};
        osc::lua::register_moho_bindings(lua, sim);
        osc::lua::register_sim_bindings(lua, sim);
        auto projectile = std::make_unique<osc::sim::Projectile>();
        const auto id = sim.entity_registry().register_entity(std::move(projectile));
        auto* native = sim.entity_registry().find(id);
        auto* L = lua.raw();
        lua_newtable(L);
        lua_pushstring(L, "_c_object");
        lua_pushlightuserdata(L, native);
        lua_rawset(L, -3);
        lua_pushstring(L, "_entity_id");
        lua_pushnumber(L, id);
        lua_rawset(L, -3);
        lua_pushvalue(L, -1);
        native->set_lua_table_ref(luaL_ref(L, LUA_REGISTRYINDEX));
        lua_setglobal(L, "retainedProjectile");
        REQUIRE(lua.do_string(R"(
            setmetatable(retainedProjectile, {__index=moho.entity_methods})
            shutdownDestroys = 0
            retainedProjectile.OnDestroy = function(self)
                shutdownDestroys = shutdownDestroys + 1
            end
            retainedProjectile:Destroy()
            assert(shutdownDestroys == 0)
        )").ok());
        REQUIRE(sim.entity_registry().find(id) == native);
        // Without another tick: the end of the match clears the list.
    }
    REQUIRE(lua.do_string(R"(
        assert(shutdownDestroys == 1)
        assert(retainedProjectile:BeenDestroyed())
        assert(not pcall(retainedProjectile.GetEntityId, retainedProjectile))
    )").ok());
}
