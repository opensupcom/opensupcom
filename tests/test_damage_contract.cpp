// The engine finds out that a shot has hit, and its script does the damage: OnImpact(type,
// target) reads self.DamageData and calls Damage, DamageArea or DamageRing. The engine has no
// damage of its own. So the projectile here has none, and what arrives comes from the script.

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "lua/lua_state.hpp"
#include "lua/moho_bindings.hpp"
#include "lua/sim_bindings.hpp"
#include "map/heightmap.hpp"
#include "map/terrain.hpp"
#include "sim/manipulator.hpp"
#include "sim/projectile.hpp"
#include "sim/shield.hpp"
#include "sim/sim_state.hpp"
#include "sim/unit.hpp"

#include <spdlog/logger.h>
#include <spdlog/sinks/ostream_sink.h>
#include <spdlog/spdlog.h>

#include <memory>
#include <sstream>
#include <string>
#include <vector>

extern "C" {
#include <lauxlib.h>
#include <lua.h>
}

namespace {

/// So that no height matters.
void give_flat_terrain(osc::sim::SimState& sim) {
    osc::map::Heightmap hm(128, 128, 0.1f,
                           std::vector<osc::u16>(129 * 129, 0));
    sim.set_terrain(
        std::make_unique<osc::map::Terrain>(std::move(hm), 0.0f, false));
}

/// With a table, as the functions expect one.
osc::sim::Unit* make_target(osc::sim::SimState& sim, osc::lua::LuaState& lua,
                            const char* global, float hp) {
    auto u = std::make_unique<osc::sim::Unit>();
    u->set_army(1);
    u->set_position({50.0f, 0.0f, 50.0f});
    // And a body, because nothing here has a blueprint.
    u->set_collision_shape({osc::sim::CollisionShapeType::BOX, 0,.5f,0,.5f,.5f,.5f});
    u->set_max_health(hp);
    u->set_health(hp);
    auto id = sim.entity_registry().register_entity(std::move(u));
    auto* raw = static_cast<osc::sim::Unit*>(sim.entity_registry().find(id));

    lua_State* L = lua.raw();
    lua_newtable(L);
    lua_pushstring(L, "_c_object");
    lua_pushlightuserdata(L, raw);
    lua_rawset(L, -3);
    lua_pushvalue(L, -1);
    raw->set_lua_table_ref(luaL_ref(L, LUA_REGISTRYINDEX));
    lua_setglobal(L, global);
    // OnDamage writes down what it was called with. Its health would not change, because that
    // is up to the game's Unit.lua.
    auto r = lua.do_string(std::string("setmetatable(") + global +
                           ", {__index = moho.unit_methods})\n" + global +
                           ".OnCollisionCheck = function() return true end\n"
                           "__osc_damage = 0\n"
                           "__osc_dtype = nil\n" + global +
                           ".OnDamage = function(self, inst, amount, vec, dtype)\n"
                           "  __osc_damage = __osc_damage + amount\n"
                           "  __osc_dtype = dtype\n"
                           "end\n"
                           "return true");
    REQUIRE(r.ok());
    return raw;
}

/// A projectile on its way to `target`, whose script has the damage.
osc::sim::Projectile* make_projectile(osc::sim::SimState& sim,
                                      osc::lua::LuaState& lua,
                                      osc::sim::Unit* target,
                                      float damage_amount) {
    auto p = std::make_unique<osc::sim::Projectile>();
    p->set_army(0);
    // One ogrid off, so it hits at once.
    p->set_position({49.0f, 0.0f, 50.0f});
    p->velocity = {10.0f, 0.0f, 0.0f};
    p->set_lifetime(10.0f, 0);
    p->target_entity_id = target->entity_id();
    p->target_position = target->position();
    // It has no damage of its own.
    auto id = sim.entity_registry().register_entity(std::move(p));
    auto* raw = static_cast<osc::sim::Projectile*>(
        sim.entity_registry().find(id));

    lua_State* L = lua.raw();
    lua_newtable(L);
    lua_pushstring(L, "_c_object");
    lua_pushlightuserdata(L, raw);
    lua_rawset(L, -3);
    lua_pushvalue(L, -1);
    raw->set_lua_table_ref(luaL_ref(L, LUA_REGISTRYINDEX));
    lua_setglobal(L, "proj");

    // As FAF's Projectile:OnImpact does it, written here.
    auto r = lua.do_string(
        "setmetatable(proj, {__index = moho.projectile_methods})\n"
        "proj.DamageData = { DamageAmount = " + std::to_string(damage_amount) +
        ", DamageRadius = 0, DamageType = 'Normal' }\n"
        "__osc_impacts = 0\n"
        "proj.OnImpact = function(self, impactType, target)\n"
        "  __osc_impacts = __osc_impacts + 1\n"
        "  local d = self.DamageData\n"
        "  if target then\n"
        "    Damage(nil, {0, 0, 0}, target, d.DamageAmount, d.DamageType)\n"
        "  end\n"
        "  if not self.Stays then moho.entity_methods.Destroy(self) end\n" // the engine does not
        "end\n"
        "return true");
    REQUIRE(r.ok());
    return raw;
}

float damage_taken(osc::lua::LuaState& lua) {
    auto r = lua.do_string("return __osc_damage");
    REQUIRE(r.ok());
    lua_State* L = lua.raw();
    float v = static_cast<float>(lua_tonumber(L, -1));
    lua_pop(L, 1);
    return v;
}

int impacts(osc::lua::LuaState& lua) {
    auto r = lua.do_string("return __osc_impacts");
    REQUIRE(r.ok());
    lua_State* L = lua.raw();
    int n = static_cast<int>(lua_tonumber(L, -1));
    lua_pop(L, 1);
    return n;
}

} // namespace

TEST_CASE("zeroed C++ damage fields — Lua DamageData still lands",
          "[projectile][damage][contract]") {
    osc::lua::LuaState lua;
    osc::sim::SimState sim(lua.raw(), nullptr);
    give_flat_terrain(sim);
    osc::lua::register_moho_bindings(lua, sim);
    // These functions are global and have to be registered as well.
    osc::lua::register_sim_bindings(lua, sim);

    auto* target = make_target(sim, lua, "victim", 1000.0f);
    make_projectile(sim, lua, target, 250.0f);

    for (int i = 0; i < 5; i++) sim.tick();

    // It has hit once.
    CHECK(impacts(lua) == 1);
    // And 250 has arrived.
    CHECK(damage_taken(lua) == 250.0f);
}

TEST_CASE("OnImpact is dispatched exactly once per projectile",
          "[projectile][damage][contract]") {
    osc::lua::LuaState lua;
    osc::sim::SimState sim(lua.raw(), nullptr);
    give_flat_terrain(sim);
    osc::lua::register_moho_bindings(lua, sim);
    // Global, too.
    osc::lua::register_sim_bindings(lua, sim);

    auto* target = make_target(sim, lua, "victim", 1000.0f);
    make_projectile(sim, lua, target, 100.0f);

    // Only once.
    for (int i = 0; i < 30; i++) sim.tick();

    CHECK(impacts(lua) == 1);
    CHECK(damage_taken(lua) == 100.0f);
}

TEST_CASE("A projectile that its script keeps flies on after an impact",
          "[projectile][contract]") {
    osc::lua::LuaState lua;
    osc::sim::SimState sim(lua.raw(), nullptr);
    give_flat_terrain(sim);
    osc::lua::register_moho_bindings(lua, sim);
    osc::lua::register_sim_bindings(lua, sim);
    auto* target = make_target(sim, lua, "victim", 1000.0f);
    // In the way once, as an anti-missile shot is that is spent on the missile.
    REQUIRE(lua.do_string("asked = 0 victim.OnCollisionCheck = function() "
                          "asked = asked + 1 return asked == 1 end").ok());
    const auto id = make_projectile(sim, lua, target, 100.0f)->entity_id();
    REQUIRE(lua.do_string("proj.Stays = true").ok());

    for (int i = 0; i < 10; i++) sim.tick();
    CHECK(impacts(lua) == 1);
    CHECK(damage_taken(lua) == 100.0f);
    auto* flying = sim.entity_registry().find(id);
    REQUIRE(flying);
    CHECK(flying->position().x > 52.0f); // past the target it met at 50

    REQUIRE(lua.do_string("moho.entity_methods.Destroy(proj)").ok());
    sim.tick();
    CHECK_FALSE(sim.entity_registry().find(id));
}

// Without a script there is no damage, as in retail.
TEST_CASE("a projectile with no Lua deals no damage",
          "[projectile][damage][contract]") {
    osc::lua::LuaState lua;
    osc::sim::SimState sim(lua.raw(), nullptr);
    give_flat_terrain(sim);
    osc::lua::register_moho_bindings(lua, sim);
    // Global, too.
    osc::lua::register_sim_bindings(lua, sim);

    auto* target = make_target(sim, lua, "victim", 1000.0f);

    // It hits and is gone, and does no damage.
    auto p = std::make_unique<osc::sim::Projectile>();
    p->set_army(0);
    p->set_position({49.0f, 0.0f, 50.0f});
    p->velocity = {10.0f, 0.0f, 0.0f};
    p->set_lifetime(10.0f, 0);
    p->target_entity_id = target->entity_id();
    p->target_position = target->position();
    const auto proj_id = sim.entity_registry().register_entity(std::move(p));

    for (int i = 0; i < 5; i++) sim.tick();

    CHECK(damage_taken(lua) == 0.0f);
    // It has really hit.
    auto* still_there = sim.entity_registry().find(proj_id);
    CHECK((still_there == nullptr || still_there->destroyed()));
}

// Damage(instigator, location, target, amount, type): the place comes second, as in every
// script of the games, whatever the old documentation says.
TEST_CASE("Damage() takes location second, target third",
          "[projectile][damage][contract]") {
    osc::lua::LuaState lua;
    osc::sim::SimState sim(lua.raw(), nullptr);
    give_flat_terrain(sim);
    osc::lua::register_moho_bindings(lua, sim);
    osc::lua::register_sim_bindings(lua, sim);

    auto* target = make_target(sim, lua, "victim", 1000.0f);
    REQUIRE(target != nullptr);

    // In this order it works.
    auto r = lua.do_string(
        "Damage(nil, {1, 0, 1}, victim, 125, 'Normal')\n"
        "return true");
    REQUIRE(r.ok());
    CHECK(damage_taken(lua) == 125.0f);

    // And in the other it does not.
    auto r2 = lua.do_string(
        "Damage(nil, victim, 500, {1, 0, 1}, 'Normal')\n"
        "return true");
    REQUIRE(r2.ok());
    CHECK(damage_taken(lua) == 125.0f);
}

// In retail there is always one. When ours makes none it says which weapon it was, and why.
TEST_CASE("a weapon that makes no projectile says so in the log", "[projectile][contract]") {
    osc::lua::LuaState lua;
    osc::sim::SimState sim(lua.raw(), nullptr);
    osc::lua::register_moho_bindings(lua, sim);
    osc::lua::register_sim_bindings(lua, sim);

    std::ostringstream said;
    const auto before = spdlog::default_logger();
    spdlog::set_default_logger(std::make_shared<spdlog::logger>(
        "listen", std::make_shared<spdlog::sinks::ostream_sink_mt>(said)));
    // What a unit's teardown leaves of its weapon's table.
    const auto r = lua.do_string("assert(moho.weapon_methods.CreateProjectile({}, 1) == nil)");
    spdlog::set_default_logger(before);
    if (!r.ok()) INFO(r.error().message);
    REQUIRE(r.ok());
    INFO(said.str());
    CHECK(said.str().find("[error] CreateProjectile gives no projectile: its table names no unit") !=
          std::string::npos);
}

// A weapon without a ProjectileId hits at once (Moho 0x102b2353). Ours still makes a
// projectile, because the script gives it its damage, but it does not fly. Here it stands
// still, 40 ogrids away.
TEST_CASE("a no-blueprint weapon INSTAHITS its target",
          "[projectile][damage][contract][instahit]") {
    osc::lua::LuaState lua;
    osc::sim::SimState sim(lua.raw(), nullptr);
    give_flat_terrain(sim);
    osc::lua::register_moho_bindings(lua, sim);
    osc::lua::register_sim_bindings(lua, sim);

    auto* target = make_target(sim, lua, "victim", 1000.0f);
    REQUIRE(target != nullptr);

    auto p = std::make_unique<osc::sim::Projectile>();
    p->set_army(0);
    p->set_position({10.0f, 0.0f, 50.0f}); // 40 ogrids away
    p->velocity = {0.0f, 0.0f, 0.0f};      // and going nowhere
    p->set_lifetime(10.0f, 0);
    p->target_entity_id = target->entity_id();
    p->target_position = target->position();
    p->instant_impact = true;
    auto id = sim.entity_registry().register_entity(std::move(p));
    auto* raw = static_cast<osc::sim::Projectile*>(
        sim.entity_registry().find(id));

    lua_State* L = lua.raw();
    lua_newtable(L);
    lua_pushstring(L, "_c_object");
    lua_pushlightuserdata(L, raw);
    lua_rawset(L, -3);
    lua_pushvalue(L, -1);
    raw->set_lua_table_ref(luaL_ref(L, LUA_REGISTRYINDEX));
    lua_setglobal(L, "insta");

    // The damage is the script's here as well.
    auto r = lua.do_string(
        "setmetatable(insta, {__index = moho.projectile_methods})\n"
        "insta.DamageData = { DamageAmount = 175, DamageRadius = 0,"
        " DamageType = 'Normal' }\n"
        "__osc_itype = false\n"
        "insta.OnImpact = function(self, impactType, target)\n"
        "  __osc_itype = impactType\n"
        "  local d = self.DamageData\n"
        "  if target then\n"
        "    Damage(nil, {0, 0, 0}, target, d.DamageAmount, d.DamageType)\n"
        "  end\n"
        "end\n"
        "return true");
    REQUIRE(r.ok());

    // One tick to notice it and one to tell the script, as always.
    sim.tick();
    CHECK(damage_taken(lua) == 0.0f); // still only recorded
    sim.tick();
    CHECK(damage_taken(lua) == 175.0f);

    // As a unit, by which the script goes.
    lua_getglobal(lua.raw(), "__osc_itype");
    REQUIRE(lua_isstring(lua.raw(), -1));
    CHECK(std::string(lua_tostring(lua.raw(), -1)) == "Unit");
    lua_pop(lua.raw(), 1);
}

// Without a living target it hits the ground where it was aimed.
TEST_CASE("an instahit with no live target lands at the aim point",
          "[projectile][damage][contract][instahit]") {
    osc::lua::LuaState lua;
    osc::sim::SimState sim(lua.raw(), nullptr);
    give_flat_terrain(sim);
    osc::lua::register_moho_bindings(lua, sim);
    osc::lua::register_sim_bindings(lua, sim);

    auto p = std::make_unique<osc::sim::Projectile>();
    p->set_army(0);
    p->set_position({10.0f, 0.0f, 50.0f});
    p->velocity = {0.0f, 0.0f, 0.0f};
    p->set_lifetime(10.0f, 0);
    p->target_entity_id = 0; // no target entity at all
    p->target_position = {70.0f, 0.0f, 50.0f};
    p->instant_impact = true;
    auto id = sim.entity_registry().register_entity(std::move(p));
    auto* raw = static_cast<osc::sim::Projectile*>(
        sim.entity_registry().find(id));

    lua_State* L = lua.raw();
    lua_newtable(L);
    lua_pushstring(L, "_c_object");
    lua_pushlightuserdata(L, raw);
    lua_rawset(L, -3);
    lua_pushvalue(L, -1);
    raw->set_lua_table_ref(luaL_ref(L, LUA_REGISTRYINDEX));
    lua_setglobal(L, "insta");

    auto r = lua.do_string(
        "setmetatable(insta, {__index = moho.projectile_methods})\n"
        "__osc_itype = false\n"
        "insta.OnImpact = function(self, impactType, target)\n"
        "  __osc_itype = impactType\n"
        "end\n"
        "return true");
    REQUIRE(r.ok());

    // After the first tick it is there, and after the second it is gone.
    sim.tick();
    CHECK(raw->position().x == Catch::Approx(70.0f));
    CHECK(raw->position().z == Catch::Approx(50.0f));

    sim.tick();
    lua_getglobal(lua.raw(), "__osc_itype");
    REQUIRE(lua_isstring(lua.raw(), -1));
    CHECK(std::string(lua_tostring(lua.raw(), -1)) == "Terrain");
    lua_pop(lua.raw(), 1);
}
