// The functions of retail's projectiles and weapons: how many arguments each takes, and what it
// does.

#include <catch2/catch_test_macros.hpp>

#include "any_emitter.hpp"

#include "registered_entity.hpp"

#include "lua/bindings/moho_internal.hpp"
#include "lua/lua_profiler.hpp"
#include "lua/lua_state.hpp"
#include "lua/moho_bindings.hpp"
#include "lua/sim_bindings.hpp"
#include "sim/projectile.hpp"
#include "sim/sim_random.hpp"
#include "sim/sim_state.hpp"
#include "sim/manipulator.hpp"
#include "sim/army_brain.hpp"
#include "sim/platoon.hpp"
#include "sim/ieffect.hpp"
#include "sim/unit.hpp"
#include "sim/weapon.hpp"

extern "C" {
#include <lauxlib.h>
#include <lua.h>
}

#include <cmath>
#include <memory>
#include <set>
#include <string>

namespace {

using osc::lua::MethodEntry;

struct Fixture {
    osc::lua::LuaState lua;
    osc::sim::SimState sim{lua.raw(), nullptr};
    Fixture() { osc::lua::register_moho_bindings(lua, sim); }
};

void publish_projectile(lua_State* L, const char* name,
                        osc::sim::Projectile* projectile) {
    lua_newtable(L);
    lua_pushstring(L, "_c_object");
    lua_pushlightuserdata(L, projectile);
    lua_rawset(L, -3);
    lua_setglobal(L, name);
}

void publish_weapon(lua_State* L, const char* name, osc::sim::Weapon* weapon,
                    osc::sim::Unit* owner) {
    lua_newtable(L);
    lua_pushstring(L, "_c_object");
    lua_pushlightuserdata(L, weapon);
    lua_rawset(L, -3);
    lua_pushstring(L, "_c_unit");
    lua_pushlightuserdata(L, owner);
    lua_rawset(L, -3);
    lua_setglobal(L, name);
}

std::set<std::string> contract_names(const MethodEntry* methods,
                                     std::size_t& total) {
    std::set<std::string> result;
    total = 0;
    for (const MethodEntry* m = methods; m->name; ++m) {
        if (!m->retail_contract) continue;
        ++total;
        CHECK(m->retail_arity_mask != 0);
        CHECK(std::string(m->retail_contract).size() >= 12);
        CHECK(result.insert(m->name).second);
    }
    return result;
}

/// For every number of arguments whether it is taken. Without an object: the number is checked
/// first, and a wrong object does nothing.
void check_registered_arities(lua_State* L, const char* class_name,
                              const MethodEntry* methods) {
    for (const MethodEntry* m = methods; m->name; ++m) {
        if (!m->retail_contract) continue;

        // Without the object it is always an error, and that of the check.
        lua_getglobal(L, "moho");
        lua_pushstring(L, class_name);
        lua_rawget(L, -2);
        lua_pushstring(L, m->name);
        lua_rawget(L, -2);
        lua_remove(L, -2); // class
        lua_remove(L, -2); // moho
        REQUIRE(lua_pcall(L, 0, LUA_MULTRET, 0) != 0);
        const char* error = lua_tostring(L, -1);
        REQUIRE(error != nullptr);
        CHECK(std::string(error).find("takes this many arguments") !=
              std::string::npos);
        lua_settop(L, 0);

        // Any numbers will do, because without an object nothing looks at them.
        for (int count = 1; count < 64; ++count) {
            if ((m->retail_arity_mask & (osc::u64{1} << count)) == 0) continue;
            lua_getglobal(L, "moho");
            lua_pushstring(L, class_name);
            lua_rawget(L, -2);
            lua_pushstring(L, m->name);
            lua_rawget(L, -2);
            lua_remove(L, -2);
            lua_remove(L, -2);
            lua_newtable(L); // invalid self, but a real receiver-shaped value
            for (int arg = 1; arg < count; ++arg) lua_pushnumber(L, 0);
            CHECK(lua_pcall(L, count, LUA_MULTRET, 0) == 0);
            lua_settop(L, 0);
        }
    }
}

} // namespace

TEST_CASE("IsDestroyed resolves unit-owned handles without an Entity cast",
          "[binding][weapon][lifetime]") {
    Fixture f;
    osc::lua::register_sim_bindings(f.lua, f.sim);
    auto owned = std::make_unique<osc::sim::Unit>();
    auto weapon = std::make_unique<osc::sim::Weapon>();
    weapon->label = "Missile";
    auto* w = weapon.get();
    owned->add_weapon(std::move(weapon));
    auto* owner = owned.get();
    const auto id = f.sim.entity_registry().register_entity(std::move(owned));
    w->owner_entity_id = id;
    auto* L = f.lua.raw();
    lua_newtable(L);
    lua_pushstring(L, "_c_object");
    lua_pushlightuserdata(L, owner);
    lua_rawset(L, -3);
    lua_pushstring(L, "EntityId");
    lua_pushnumber(L, id);
    lua_rawset(L, -3);
    lua_pushvalue(L, -1);
    owner->set_lua_table_ref(luaL_ref(L, LUA_REGISTRYINDEX));
    lua_setglobal(L, "u");
    REQUIRE(f.lua.do_string(
        "setmetatable(u,{__index=moho.unit_methods})\n"
        "w=u:GetWeapon(1); nav=u:GetNavigator(); slider=CreateSlider(u,0)\n").ok());
    auto result = [&](const char* code) {
        auto r = f.lua.do_string(code);
        REQUIRE(r.ok());
        REQUIRE(lua_isboolean(L, -1));
        const bool value = lua_toboolean(L, -1);
        lua_settop(L, 0);
        return value;
    };
    CHECK_FALSE(result("return IsDestroyed(w)"));
    CHECK_FALSE(result("return IsDestroyed(nav)"));
    CHECK_FALSE(result("return IsDestroyed(slider)"));
    REQUIRE(owner->manipulators().size() == 1);
    owner->manipulators()[0]->mark_destroyed();
    CHECK(result("return IsDestroyed(slider)"));
    owner->destroy_all_manipulators();
    CHECK(result("return IsDestroyed(slider)")); // raw pointer can outlive child
    // FAF's own function reaches the engine.
    REQUIRE(f.lua.do_string(
        "if not IsDestroyed(w) then moho.weapon_methods.SetEnabled(w,false) end").ok());
    CHECK_FALSE(w->enabled);
    REQUIRE(f.lua.do_string(
        "if not IsDestroyed(w) then moho.weapon_methods.SetEnabled(w,true) end").ok());
    CHECK(w->enabled);
    CHECK(result("local g=w._c_sim_gen; w._c_sim_gen=g-1; "
                 "local d=IsDestroyed(w); w._c_sim_gen=g; return d"));
    CHECK(result("local id=w._c_owner_id; w._c_owner_id=id+100; "
                 "local d=IsDestroyed(w); w._c_owner_id=id; return d"));
    CHECK(result("local p=w._c_object; w._c_object=u._c_object; "
                 "local d=IsDestroyed(w); w._c_object=p; return d"));
    CHECK(result("local p=w._c_object; w._c_object=nil; "
                 "local d=IsDestroyed(w); w._c_object=p; return d"));
    CHECK_FALSE(result("return IsDestroyed(w)"));
    owner->mark_destroyed();  // it asks for the object, not for the mark
    CHECK_FALSE(result("return IsDestroyed(w)"));
    CHECK_FALSE(result("return IsDestroyed(nav)"));
    f.sim.entity_registry().unregister_entity(id);
    CHECK(result("return IsDestroyed(w)"));
    CHECK(result("return IsDestroyed(nav)"));
    CHECK(result("return IsDestroyed(nil)"));
    CHECK(result("return IsDestroyed({})"));
}

TEST_CASE("Each manipulator has the methods of its own class", "[binding][manipulator]") {
    Fixture f;
    osc::lua::register_sim_bindings(f.lua, f.sim);
    auto owned = std::make_unique<osc::sim::Unit>();
    auto* owner = owned.get();
    f.sim.entity_registry().register_entity(std::move(owned));
    auto* L = f.lua.raw();
    lua_newtable(L);
    lua_pushstring(L, "_c_object");
    lua_pushlightuserdata(L, owner);
    lua_rawset(L, -3);
    lua_setglobal(L, "u");
    const auto made = f.lua.do_string(R"(
        setmetatable(u, {__index = moho.unit_methods})
        base, aim = moho.manipulator_methods, moho.AimManipulator
        assert(not base.BeenDestroyed and not base.IsEnabled and not base.SetEnabled)
        arm = CreateBuilderArmController(u, 0, 0, 0)
        assert(arm.SetAimingArc and arm.GetHeadingPitch and not arm.SetFiringArc)
        assert(aim.SetFiringArc and aim.SetEnabled and not aim.SetAimingArc)
        slider = CreateSlider(u, 0)
        assert(slider:SetAcceleration(2) == slider and not slider.SetAccel)
        assert(slider:BeenDestroyed() == false)
        base.Destroy(slider)
        assert(slider:BeenDestroyed() == true)
    )");
    INFO((made.ok() ? std::string() : made.error().message));
    CHECK(made.ok());
}

TEST_CASE("IsDestroyed resolves platoon and effect handles without an Entity cast",
          "[binding][lifetime]") {
    Fixture f;
    osc::lua::register_sim_bindings(f.lua, f.sim);
    osc::test::any_emitter_exists(f.lua);
    auto& brain = f.sim.add_army("ARMY_1", "one");
    auto* L = f.lua.raw();
    osc::lua::push_instance(L, "aibrain_methods", nullptr, &brain,
                           osc::sim::SimState::sim_generation());
    lua_setglobal(L, "brain");
    REQUIRE(f.lua.do_string(
        "p=brain:MakePlatoon('','')\n"
        "fx=CreateEmitterAtEntity({},0,'')\n").ok());
    auto result = [&](const char* code) {
        REQUIRE(f.lua.do_string(code).ok());
        REQUIRE(lua_isboolean(L, -1));
        const bool value = lua_toboolean(L, -1);
        lua_settop(L, 0);
        return value;
    };
    CHECK_FALSE(result("return IsDestroyed(p)"));
    CHECK_FALSE(result("return IsDestroyed(fx)"));
    CHECK(result("local g=p._c_sim_gen; p._c_sim_gen=g-1; "
                 "local d=IsDestroyed(p); p._c_sim_gen=g; return d"));
    CHECK(result("local g=fx._c_sim_gen; fx._c_sim_gen=g-1; "
                 "local d=IsDestroyed(fx); fx._c_sim_gen=g; return d"));
    CHECK(result("local id=p._c_platoon_id; p._c_platoon_id=id+1; "
                 "local d=IsDestroyed(p); p._c_platoon_id=id; return d"));
    CHECK(result("local id=fx._c_id; fx._c_id=id+1; "
                 "local d=IsDestroyed(fx); fx._c_id=id; return d"));
    REQUIRE(brain.platoon_count() == 1);
    brain.platoon_at(0)->mark_destroyed();
    CHECK(result("return IsDestroyed(p)"));
    REQUIRE(f.lua.do_string("fx:Destroy()").ok());
    CHECK(result("return IsDestroyed(fx)"));
    f.sim.effect_registry().gc();
    CHECK(result("return IsDestroyed(fx)"));
}

TEST_CASE("tranche 1 covers all 30 Projectile and 32 UnitWeapon retail rows",
          "[binding][contract][projectile][weapon]") {
    std::size_t projectile_count = 0;
    const auto projectile = contract_names(osc::lua::projectile_methods,
                                           projectile_count);
    std::size_t weapon_count = 0;
    const auto weapon = contract_names(osc::lua::weapon_methods, weapon_count);

    CHECK(projectile_count == 30);
    CHECK(weapon_count == 32);
    CHECK(projectile.count("SetDamage") == 1);
    CHECK(projectile.count("SetVelocityRandomUpVector") == 1);
    CHECK(weapon.count("GetProjectileBlueprint") == 1);
    CHECK(weapon.count("FireWeapon") == 1);
}

TEST_CASE("audited Projectile and UnitWeapon methods enforce exact arity",
          "[binding][contract][arity]") {
    Fixture f;
    check_registered_arities(f.lua.raw(), "projectile_methods",
                             osc::lua::projectile_methods);
    check_registered_arities(f.lua.raw(), "weapon_methods",
                             osc::lua::weapon_methods);
}

TEST_CASE("Projectile:SetDamage preserves retail's same-field overwrite",
          "[binding][contract][projectile]") {
    Fixture f;
    auto& projectile = osc::test::registered<osc::sim::Projectile>(f.sim);
    projectile.legacy_damage_amount = 7.0f;
    projectile.legacy_damage_radius = 99.0f;
    publish_projectile(f.lua.raw(), "p", &projectile);

    REQUIRE(f.lua.do_string(
        "setmetatable(p, {__index=moho.projectile_methods})\n"
        "p:SetDamage(25)\n").ok());
    CHECK(projectile.legacy_damage_amount == 25.0f);
    CHECK(projectile.legacy_damage_radius == 99.0f);

    REQUIRE(f.lua.do_string("p:SetDamage(nil, 4.5)\n").ok());
    CHECK(projectile.legacy_damage_amount == 4.5f);
    CHECK(projectile.legacy_damage_radius == 99.0f);

    // Both write to the same place, and the last one counts.
    REQUIRE(f.lua.do_string("p:SetDamage(12, 3)\n").ok());
    CHECK(projectile.legacy_damage_amount == 3.0f);
    CHECK(projectile.legacy_damage_radius == 99.0f);
}

TEST_CASE("SetVelocityRandomUpVector uses three sim draws and MaxSpeed",
          "[binding][contract][projectile][rng]") {
    Fixture f;
    constexpr osc::u64 seed = 0x54a11d17;
    f.sim.set_seed(seed);
    osc::sim::SimRandom expected(seed);

    constexpr double kU32Unit = 1.0 / 4294967296.0;
    const float x = static_cast<float>(expected.next_u32() * kU32Unit);
    const float y = static_cast<float>(
        0.05 + expected.next_u32() * (0.95 * kU32Unit));
    const float z = static_cast<float>(expected.next_u32() * kU32Unit);
    const float len = std::sqrt(x * x + y * y + z * z);

    auto& projectile = osc::test::registered<osc::sim::Projectile>(f.sim);
    projectile.max_speed = 27.0f;
    publish_projectile(f.lua.raw(), "p", &projectile);
    REQUIRE(f.lua.do_string(
        "setmetatable(p, {__index=moho.projectile_methods})\n"
        "__nret = table.getn({p:SetVelocityRandomUpVector()})\n").ok());

    CHECK(std::abs(projectile.velocity.x - 27.0f * x / len) < 1e-5f);
    CHECK(std::abs(projectile.velocity.y - 27.0f * y / len) < 1e-5f);
    CHECK(std::abs(projectile.velocity.z - 27.0f * z / len) < 1e-5f);
    CHECK(projectile.velocity.y > 0.0f);
    CHECK(f.sim.sim_rand() == expected.next_u32());

    auto result = f.lua.do_string("return __nret");
    REQUIRE(result.ok());
    CHECK(lua_tonumber(f.lua.raw(), -1) == 0);
    lua_pop(f.lua.raw(), 1);
}

TEST_CASE("Projectile velocity boundary preserves retail's asymmetric units",
          "[binding][contract][projectile][velocity]") {
    Fixture f;
    auto& projectile = osc::test::registered<osc::sim::Projectile>(f.sim);
    projectile.velocity = {30.0f, 40.0f, 0.0f}; // internal ogrids/second
    publish_projectile(f.lua.raw(), "p", &projectile);
    REQUIRE(f.lua.do_string(
        "setmetatable(p, {__index=moho.projectile_methods})\n"
        "__vx,__vy,__vz=p:GetVelocity()\n"
        "__speed=p:GetCurrentSpeed()\n"
        "__same=(p:SetVelocity(6,8,0)==p)\n"
        "__after=(p:SetVelocity(25)==p)\n").ok());

    // The scripts read a speed per tick, and write one per second.
    REQUIRE(f.lua.do_string(
        "return __vx,__vy,__vz,__speed,__same,__after").ok());
    CHECK(lua_tonumber(f.lua.raw(), -6) == 3);
    CHECK(lua_tonumber(f.lua.raw(), -5) == 4);
    CHECK(lua_tonumber(f.lua.raw(), -4) == 0);
    CHECK(lua_tonumber(f.lua.raw(), -3) == 5);
    CHECK(lua_toboolean(f.lua.raw(), -2) != 0);
    CHECK(lua_toboolean(f.lua.raw(), -1) != 0);
    lua_pop(f.lua.raw(), 6);
    CHECK(std::abs(projectile.velocity.x - 15.0f) < 1e-5f);
    CHECK(std::abs(projectile.velocity.y - 20.0f) < 1e-5f);
    CHECK(std::abs(projectile.velocity.z) < 1e-5f);

    projectile.velocity = {0.0f, 0.0f, 0.0f};
    REQUIRE(f.lua.do_string("p:SetVelocity(99)").ok());
    CHECK(projectile.velocity.x == 0.0f);
    CHECK(projectile.velocity.y == 0.0f);
    CHECK(projectile.velocity.z == 0.0f);
}

TEST_CASE("GetProjectileBlueprint returns the blueprint table, not its id",
          "[binding][contract][weapon]") {
    Fixture f;
    auto& owner = osc::test::registered<osc::sim::Unit>(f.sim);
    auto& weapon = osc::test::armed(owner);
    weapon.projectile_bp_id = "/projectiles/test/test_proj.bp";
    publish_weapon(f.lua.raw(), "w", &weapon, &owner);

    REQUIRE(f.lua.do_string(
        "setmetatable(w, {__index=moho.weapon_methods})\n"
        "__blueprints = {\n"
        " ['/projectiles/test/test_proj.bp'] = {\n"
        "   Economy = {BuildCostMass=321}, marker='table'\n"
        " }\n"
        "}\n"
        "bp = w:GetProjectileBlueprint()\n"
        "__bp_ok = type(bp)=='table' and bp.marker=='table' and "
        "bp.Economy.BuildCostMass==321\n").ok());
    lua_getglobal(f.lua.raw(), "__bp_ok");
    CHECK(lua_toboolean(f.lua.raw(), -1) != 0);
    lua_pop(f.lua.raw(), 1);
}

TEST_CASE("UnitWeapon:FireWeapon dispatches OnFire and returns no values",
          "[binding][contract][weapon]") {
    Fixture f;
    auto unit = std::make_unique<osc::sim::Unit>();
    const osc::u32 owner_id = f.sim.entity_registry().register_entity(
        std::move(unit));
    auto* owner = static_cast<osc::sim::Unit*>(
        f.sim.entity_registry().find(owner_id));
    REQUIRE(owner != nullptr);

    auto owned_weapon = std::make_unique<osc::sim::Weapon>();
    owned_weapon->owner_entity_id = owner_id;
    auto* weapon = owned_weapon.get();
    owner->add_weapon(std::move(owned_weapon));
    publish_weapon(f.lua.raw(), "w", weapon, owner);
    REQUIRE(f.lua.do_string(
        "setmetatable(w, {__index=moho.weapon_methods})\n"
        "__fires=0\n"
        "w.OnFire=function(self) __fires=__fires+1 end\n").ok());

    lua_getglobal(f.lua.raw(), "w");
    lua_pushvalue(f.lua.raw(), -1);
    weapon->lua_table_ref = luaL_ref(f.lua.raw(), LUA_REGISTRYINDEX);
    lua_pop(f.lua.raw(), 1);

    REQUIRE(f.lua.do_string(
        "__fire_returns=table.getn({w:FireWeapon()})\n").ok());
    lua_getglobal(f.lua.raw(), "__fires");
    CHECK(lua_tonumber(f.lua.raw(), -1) == 1);
    lua_pop(f.lua.raw(), 1);
    lua_getglobal(f.lua.raw(), "__fire_returns");
    CHECK(lua_tonumber(f.lua.raw(), -1) == 0);
    lua_pop(f.lua.raw(), 1);

    // It asks the script to fire and makes no shot itself.
    CHECK(weapon->shots_fired == 0);
}

TEST_CASE("UnitWeapon target operations share one entity-or-ground record",
          "[binding][contract][weapon][target]") {
    Fixture f;
    auto& owner = osc::test::registered<osc::sim::Unit>(f.sim);
    auto& weapon = osc::test::armed(owner);
    auto& source = osc::test::armed(owner);
    publish_weapon(f.lua.raw(), "w", &weapon, &owner);
    publish_weapon(f.lua.raw(), "source", &source, &owner);

    REQUIRE(f.lua.do_string(
        "setmetatable(w, {__index=moho.weapon_methods})\n"
        "setmetatable(source, {__index=moho.weapon_methods})\n"
        "w:SetTargetGround({11,22,33})\n"
        "__ground_has=w:WeaponHasTarget()\n"
        "__ground_pos=w:GetCurrentTargetPos()\n"
        "__ground_entity=w:GetCurrentTarget()\n"
        "w:TransferTarget(source)\n"
        "__copy_pos=source:GetCurrentTargetPos()\n"
        "w:ResetTarget()\n"
        "__reset_has=w:WeaponHasTarget()\n"
        "__reset_pos=w:GetCurrentTargetPos()\n").ok());

    lua_getglobal(f.lua.raw(), "__ground_has");
    CHECK(lua_toboolean(f.lua.raw(), -1) != 0);
    lua_pop(f.lua.raw(), 1);
    lua_getglobal(f.lua.raw(), "__ground_entity");
    CHECK(lua_isnil(f.lua.raw(), -1));
    lua_pop(f.lua.raw(), 1);
    REQUIRE(f.lua.do_string(
        "return __ground_pos[1],__ground_pos[2],__ground_pos[3],"
        "__copy_pos[1],__copy_pos[2],__copy_pos[3]").ok());
    CHECK(lua_tonumber(f.lua.raw(), -6) == 11);
    CHECK(lua_tonumber(f.lua.raw(), -5) == 22);
    CHECK(lua_tonumber(f.lua.raw(), -4) == 33);
    CHECK(lua_tonumber(f.lua.raw(), -3) == 11);
    CHECK(lua_tonumber(f.lua.raw(), -2) == 22);
    CHECK(lua_tonumber(f.lua.raw(), -1) == 33);
    lua_pop(f.lua.raw(), 6);
    lua_getglobal(f.lua.raw(), "__reset_has");
    CHECK(lua_toboolean(f.lua.raw(), -1) == 0);
    lua_pop(f.lua.raw(), 1);
    lua_getglobal(f.lua.raw(), "__reset_pos");
    CHECK(lua_isnil(f.lua.raw(), -1));
    lua_pop(f.lua.raw(), 1);

    CHECK(source.target_ground);
    CHECK(source.target_entity_id == 0);
}

TEST_CASE("audited method closures retain distinct profiler names",
          "[binding][contract][profiler]") {
    Fixture f;
    auto& owner = osc::test::registered<osc::sim::Unit>(f.sim);
    auto& weapon = osc::test::armed(owner);
    publish_weapon(f.lua.raw(), "w", &weapon, &owner);
    REQUIRE(f.lua.do_string(
        "setmetatable(w, {__index=moho.weapon_methods})\n").ok());

    osc::lua::hook_profiler_start(f.lua.raw());
    REQUIRE(f.lua.do_string(
        "for i=1,3 do w:GetFireClockPct() end\n").ok());
    const auto entries = osc::lua::hook_profiler_stop(f.lua.raw());

    bool found = false;
    for (const auto& entry : entries) {
        if (entry.name == "C:weapon_methods:GetFireClockPct") {
            CHECK(entry.calls == 3);
            found = true;
        }
    }
    CHECK(found);
}
