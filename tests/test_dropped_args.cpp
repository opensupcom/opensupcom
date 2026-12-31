// Values that a script or a map hands over arrive: the scale of an entity, two arguments of
// weapons, and two fields of a map. Each is read back.

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "registered_entity.hpp"

#include "blueprints/blueprint_store.hpp"
#include "lua/lua_state.hpp"
#include "lua/moho_bindings.hpp"
#include "map/scmap_parser.hpp"
#include "map/terrain.hpp"
#include "sim/entity.hpp"
#include "sim/manipulator.hpp" // Weapon holds a unique_ptr<Manipulator> chain
#include "sim/sim_state.hpp"
#include "sim/unit.hpp"
#include "sim/weapon.hpp"

extern "C" {
#include <lauxlib.h>
#include <lua.h>
}

#include <string>
#include <vector>

using namespace osc;

namespace {

/// An object as the scripts hold it: a table with _c_object.
void publish(lua_State* L, const char* global, void* obj) {
    lua_newtable(L);
    lua_pushstring(L, "_c_object");
    lua_pushlightuserdata(L, obj);
    lua_rawset(L, -3);
    lua_setglobal(L, global);
}

/// A weapon also has its unit.
void publish_weapon(lua_State* L, const char* global, sim::Weapon* w,
                    sim::Unit* owner) {
    lua_newtable(L);
    lua_pushstring(L, "_c_object");
    lua_pushlightuserdata(L, w);
    lua_rawset(L, -3);
    lua_pushstring(L, "_c_unit");
    lua_pushlightuserdata(L, owner);
    lua_rawset(L, -3);
    lua_setglobal(L, global);
}

} // namespace

// -- Entity:SetScale --

// With three different numbers, or nobody would see that only the first counts.
TEST_CASE("Entity:SetScale keeps all three axes of a non-uniform scale",
          "[entity][lua][scale]") {
    lua::LuaState lua;
    sim::SimState sim(lua.raw(), nullptr);
    lua::register_moho_bindings(lua, sim);

    auto& unit = osc::test::registered<sim::Unit>(sim);
    publish(lua.raw(), "ent", &unit);

    auto result = lua.do_string("moho.entity_methods.SetScale(ent, 2.5, 0.5, 1.5)");
    REQUIRE(result.ok());

    // All three.
    CHECK(unit.scale_x() == 2.5f);
    CHECK(unit.scale_y() == 0.5f);
    CHECK(unit.scale_z() == 1.5f);
}

// With one number it is the same for all.
TEST_CASE("Entity:SetScale with one argument still scales uniformly",
          "[entity][lua][scale]") {
    lua::LuaState lua;
    sim::SimState sim(lua.raw(), nullptr);
    lua::register_moho_bindings(lua, sim);

    auto& unit = osc::test::registered<sim::Unit>(sim);
    publish(lua.raw(), "ent", &unit);

    // Different ones before, to see that all three are written.
    REQUIRE(lua.do_string("moho.entity_methods.SetScale(ent, 2.5, 0.5, 1.5)").ok());
    REQUIRE(lua.do_string("moho.entity_methods.SetScale(ent, 3.0)").ok());

    CHECK(unit.scale_x() == 3.0f);
    CHECK(unit.scale_y() == 3.0f);
    CHECK(unit.scale_z() == 3.0f);
}

// A script gives the whole scale, in place of the blueprint's and not on top of it. FAF's motes begin at a
// UniformScale of 10.2 and are told 10.1, then 9.1.
TEST_CASE("the scale that a script gives takes the place of the blueprint's", "[entity][lua][scale]") {
    lua::LuaState lua;
    lua_State* L = lua.raw();
    blueprints::BlueprintStore store(L);
    lua.set_blueprint_store(&store);
    sim::SimState sim(L, &store);
    lua::register_moho_bindings(lua, sim);
    REQUIRE(lua.do_string("bp = { BlueprintId = '/mote_proj.bp', Display = { UniformScale = 10.2 } }").ok());
    lua_getglobal(L, "bp");
    store.register_blueprint(L, blueprints::BlueprintType::Projectile, lua_gettop(L));
    lua_pop(L, 1);

    auto& mote = osc::test::registered<sim::Entity>(sim);
    mote.set_blueprint_id("/mote_proj.bp");
    publish(L, "ent", &mote);
    CHECK(mote.scale_x() == 1.0f);
    for (const char* name : {"SetScale", "SetDrawScale"}) {
        INFO(name);
        REQUIRE(lua.do_string(std::string("moho.entity_methods.") + name + "(ent, 5.1)").ok());
        CHECK(mote.scale_x() * 10.2f == Catch::Approx(5.1f));
        CHECK(mote.scale_z() * 10.2f == Catch::Approx(5.1f));
    }
}

// It returns the entity: the scripts call SetScale(...):SetScaleVelocity(...) and so on.
TEST_CASE("Entity:SetScale returns self so shipped Lua can chain off it",
          "[entity][lua][scale]") {
    lua::LuaState lua;
    sim::SimState sim(lua.raw(), nullptr);
    lua::register_moho_bindings(lua, sim);

    auto& unit = osc::test::registered<sim::Unit>(sim);
    publish(lua.raw(), "ent", &unit);

    auto result = lua.do_string(
        "chained = moho.entity_methods.SetScale(ent, 2.5, 0.5, 1.5)\n"
        "not_nil = (chained ~= nil)\n"
        "is_self = (chained == ent)");
    REQUIRE(result.ok());

    lua_State* L = lua.raw();
    // Something was returned,
    lua_getglobal(L, "not_nil");
    CHECK(lua_toboolean(L, -1) != 0);
    lua_pop(L, 1);

    // and it is the same one.
    lua_getglobal(L, "is_self");
    CHECK(lua_toboolean(L, -1) != 0);
    lua_pop(L, 1);
}

// -- Weapons --

// SetFireControl takes a name, as in SetFireControl('Right'). Nothing in the simulation reads
// it yet.
TEST_CASE("weapon:SetFireControl stores the label string, not a flag",
          "[weapon][lua]") {
    lua::LuaState lua;
    sim::SimState sim(lua.raw(), nullptr);
    lua::register_moho_bindings(lua, sim);

    auto& owner = osc::test::registered<sim::Unit>(sim);
    auto& w = osc::test::armed(owner);
    publish_weapon(lua.raw(), "wep", &w, &owner);

    REQUIRE(lua.do_string("moho.weapon_methods.SetFireControl(wep, 'Right')").ok());

    // As a text.
    CHECK(w.fire_control == "Right");

    // And IsFireControl asks for a name.
    REQUIRE(lua.do_string(
        "is_right = moho.weapon_methods.IsFireControl(wep, 'Right')\n"
        "is_left  = moho.weapon_methods.IsFireControl(wep, 'Left')").ok());

    lua_State* L = lua.raw();
    lua_getglobal(L, "is_right");
    CHECK(lua_toboolean(L, -1) != 0);
    lua_pop(L, 1);
    lua_getglobal(L, "is_left");
    CHECK(lua_toboolean(L, -1) == 0);
    lua_pop(L, 1);
}

// SetTargetGround takes a place.
TEST_CASE("weapon:SetTargetGround stores the position, not a flag",
          "[weapon][lua]") {
    lua::LuaState lua;
    sim::SimState sim(lua.raw(), nullptr);
    lua::register_moho_bindings(lua, sim);

    auto& owner = osc::test::registered<sim::Unit>(sim);
    auto& w = osc::test::armed(owner);
    publish_weapon(lua.raw(), "wep", &w, &owner);

    // As the scripts write it, {x, y, z}.
    REQUIRE(lua.do_string(
        "moho.weapon_methods.SetTargetGround(wep, {12.5, 3.25, -40.0})").ok());

    CHECK(w.target_ground);                          // still "has a target"
    CHECK(w.target_ground_position.x == 12.5f);      // ...and now WHERE
    CHECK(w.target_ground_position.y == 3.25f);
    CHECK(w.target_ground_position.z == -40.0f);
}

// -- The second texture of a decal --

// A decal of the map can have one, in about half of the maps.
TEST_CASE("Static .scmap albedo decals keep their second texture",
          "[map][decal]") {
    std::vector<map::ScmapDecal> decals;

    map::ScmapDecal albedo;           // the shipped shape: type 1 + a _spec map
    albedo.decal_type = 1;
    albedo.decal_id = 77;
    albedo.texture1_path = "/env/desert/decals/des_rockground_albedo.dds";
    albedo.texture2_path = "/env/desert/decals/des_rockground3_spec.dds";
    albedo.position_x = 10.0f; albedo.position_y = 1.0f; albedo.position_z = 20.0f;
    albedo.scale_x = 4.0f; albedo.scale_y = 1.0f; albedo.scale_z = 4.0f;
    albedo.cut_off_lod = 250.0f;
    albedo.near_cut_off_lod = 25.0f;
    albedo.remove_tick = 1234;
    decals.push_back(albedo);

    map::ScmapDecal normals;          // type 2 goes to the projected normal pass
    normals.decal_type = 2;
    normals.decal_id = 88;
    normals.texture1_path = "/env/desert/decals/des_crater_normals.dds";
    normals.texture2_path = "/env/desert/decals/des_crater_spec.dds";
    normals.position_x = 5.0f; normals.position_y = 2.5f;
    normals.position_z = 6.0f;
    normals.scale_x = 2.0f; normals.scale_z = 2.0f;
    normals.cut_off_lod = 500.0f;
    normals.near_cut_off_lod = 12.0f;
    normals.remove_tick = 5678;
    decals.push_back(normals);

    map::ScmapDecal untextured;       // no first texture: dropped entirely
    untextured.decal_type = 1;
    decals.push_back(untextured);

    std::vector<map::DecalInfo> albedo_decals;
    std::vector<map::NormalDecalInfo> normal_decals;
    map::split_scmap_decals(decals, albedo_decals, normal_decals);

    REQUIRE(albedo_decals.size() == 1);
    REQUIRE(normal_decals.size() == 1);

    // It is there.
    CHECK(albedo_decals[0].texture2_path ==
          "/env/desert/decals/des_rockground3_spec.dds");

    // And the fields around it are right.
    CHECK(albedo_decals[0].texture_path ==
          "/env/desert/decals/des_rockground_albedo.dds");
    CHECK(albedo_decals[0].decal_id == 77);
    CHECK(albedo_decals[0].decal_type == 1);
    CHECK(albedo_decals[0].position_x == 10.0f);
    CHECK(albedo_decals[0].position_y == 1.0f);
    CHECK(albedo_decals[0].position_z == 20.0f);
    CHECK(albedo_decals[0].scale_x == 4.0f);
    CHECK(albedo_decals[0].scale_z == 4.0f);
    CHECK(albedo_decals[0].cut_off_lod == 250.0f);
    CHECK(albedo_decals[0].near_cut_off_lod == 25.0f);
    CHECK(albedo_decals[0].remove_tick == 1234);

    CHECK(normal_decals[0].texture_path ==
          "/env/desert/decals/des_crater_normals.dds");
    CHECK(normal_decals[0].decal_id == 88);
    CHECK(normal_decals[0].decal_type == 2);
    CHECK(normal_decals[0].texture2_path ==
          "/env/desert/decals/des_crater_spec.dds");
    CHECK(normal_decals[0].position_x == 5.0f);
    CHECK(normal_decals[0].position_y == 2.5f);
    CHECK(normal_decals[0].position_z == 6.0f);
    CHECK(normal_decals[0].cut_off_lod == 500.0f);
    CHECK(normal_decals[0].near_cut_off_lod == 12.0f);
    CHECK(normal_decals[0].remove_tick == 5678);
}

// -- The scale of the ground's normals --

// It is another one than that of the colours in most maps. Checked are the ground's own numbers
// and the size of what the shader gets.
TEST_CASE("Terrain strata carry a normal scale distinct from the albedo scale",
          "[map][terrain]") {
    map::Heightmap hm(16, 16, 1.0f, std::vector<u16>(17 * 17, 0));
    map::Terrain terrain(std::move(hm), 0.0f, false);

    std::vector<map::StratumInfo> strata;
    map::StratumInfo s;
    s.albedo_path = "/env/evergreen/layers/grass01_albedo.dds";
    s.albedo_scale = 4.0f;
    s.normal_path = "/env/evergreen/layers/grass01_normals.dds";
    s.normal_scale = 13.0f;   // the shipped case: NOT the albedo scale
    strata.push_back(s);
    terrain.set_strata(strata, {}, {});

    REQUIRE(terrain.strata().size() == 1);
    CHECK(terrain.strata()[0].albedo_scale == 4.0f);
    CHECK(terrain.strata()[0].normal_scale == 13.0f);
    // They differ.
    CHECK(terrain.strata()[0].normal_scale != terrain.strata()[0].albedo_scale);
}
