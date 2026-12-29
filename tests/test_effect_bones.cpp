// The bone of an effect can be a number or a name, and nearly all blueprints use names. All
// thirteen functions that take one go through one place in retail (exe 0x00699010):
//   a number  -2 up to the number of bones is that bone, and -1 and -2 have a meaning of their own. Beyond that there is a warning, and it is used all the same
//   a name    looked up; one that is not there gives a warning and -1
//   nil       -1

#include <catch2/catch_test_macros.hpp>

#include "any_emitter.hpp"
#include "registered_entity.hpp"

#include <cmath>
#include <string>

#include "lua/lua_state.hpp"
#include "lua/moho_bindings.hpp"
#include "lua/sim_bindings.hpp"
#include "map/decal_geometry.hpp"
#include "sim/bone_data.hpp"
#include "sim/entity.hpp"
#include "sim/ieffect.hpp"
#include "sim/sim_state.hpp"

extern "C" {
#include "lua.h"
#include "lauxlib.h"
}

namespace {

/// A skeleton with names as blueprints use them.
struct EffectBoneFixture {
    osc::lua::LuaState lua;
    osc::sim::SimState sim{lua.raw(), nullptr};
    osc::sim::BoneData bones;
    osc::sim::Entity& entity = osc::test::registered<osc::sim::Entity>(sim);
    osc::sim::Entity& other = osc::test::registered<osc::sim::Entity>(sim);
    osc::sim::BoneData other_bones;

    EffectBoneFixture() {
        osc::lua::register_moho_bindings(lua, sim);
        osc::lua::register_sim_bindings(lua, sim);
        osc::test::any_emitter_exists(lua);

        bones.bones.resize(4);
        bones.bones[0].name = "Root";
        bones.bones[1].name = "Exhaust_Left01";
        bones.bones[2].name = "Exhaust_Right01";
        bones.bones[3].name = "Muzzle01";
        bones.name_to_index = {{"root", 0},
                               {"exhaust_left01", 1},
                               {"exhaust_right01", 2},
                               {"muzzle01", 3}};
        entity.set_bone_data(&bones);

        // And another one, for beams between two.
        other_bones.bones.resize(2);
        other_bones.bones[0].name = "Root";
        other_bones.bones[1].name = "Target_Pad";
        other_bones.name_to_index = {{"root", 0}, {"target_pad", 1}};
        other.set_bone_data(&other_bones);

        bind("__probe_entity", &entity);
        bind("__probe_other", &other);
    }

    void bind(const char* global, osc::sim::Entity* e) {
        lua_State* L = lua.raw();
        lua_pushstring(L, global);
        lua_newtable(L);
        lua_pushstring(L, "_c_object");
        lua_pushlightuserdata(L, e);
        lua_rawset(L, -3);
        lua_rawset(L, LUA_GLOBALSINDEX);
    }

    /// `code` returns an effect; its bone.
    osc::i32 bone_of(const std::string& code) {
        lua_State* L = lua.raw();
        REQUIRE(luaL_loadbuffer(L, code.c_str(), code.size(), "=fx") == 0);
        REQUIRE(lua_pcall(L, 0, 1, 0) == 0);
        const int id = static_cast<int>(lua_tonumber(L, -1));
        lua_pop(L, 1);
        auto* fx = sim.effect_registry().find(static_cast<osc::u32>(id));
        REQUIRE(fx != nullptr);
        return fx->bone_index();
    }

    osc::i32 target_bone_of(const std::string& code) {
        lua_State* L = lua.raw();
        REQUIRE(luaL_loadbuffer(L, code.c_str(), code.size(), "=fx") == 0);
        REQUIRE(lua_pcall(L, 0, 1, 0) == 0);
        const int id = static_cast<int>(lua_tonumber(L, -1));
        lua_pop(L, 1);
        auto* fx = sim.effect_registry().find(static_cast<osc::u32>(id));
        REQUIRE(fx != nullptr);
        return fx->target_bone_index();
    }
};

/// Four functions have the same four arguments.
std::string emit4(const char* fn, const char* bone) {
    return std::string("local fx = ") + fn + "(__probe_entity, " + bone +
           ", 1, '/effects/emitters/test_emit.bp')\nreturn fx and fx._c_id or -1";
}

} // namespace

// -- By name --

TEST_CASE("CreateAttachedEmitter attaches at a NAMED bone, not the origin",
          "[lua][effects][bones]") {
    EffectBoneFixture f;
    // -1 would be the middle of the unit.
    CHECK(f.bone_of(emit4("CreateAttachedEmitter", "'Exhaust_Left01'")) == 1);
    CHECK(f.bone_of(emit4("CreateAttachedEmitter", "'Exhaust_Right01'")) == 2);
    CHECK(f.bone_of(emit4("CreateAttachedEmitter", "'Muzzle01'")) == 3);
    CHECK(f.bone_of(emit4("CreateAttachedEmitter", "'Root'")) == 0);
}

TEST_CASE("every emitter binding that takes a bone resolves a name",
          "[lua][effects][bones]") {
    EffectBoneFixture f;
    // All four of them.
    CHECK(f.bone_of(emit4("CreateEmitterAtBone", "'Muzzle01'")) == 3);
    CHECK(f.bone_of(emit4("CreateAttachedEmitter", "'Muzzle01'")) == 3);
    CHECK(f.bone_of(emit4("CreateTrail", "'Muzzle01'")) == 3);
    CHECK(f.bone_of(emit4("CreateBeamEmitterOnEntity", "'Muzzle01'")) == 3);

    // CreateAttachedBeam(entity, bone, army, length, thickness, bp)
    CHECK(f.bone_of("local fx = CreateAttachedBeam(__probe_entity, "
                    "'Exhaust_Left01', 1, 1.0, 0.1, '/effects/beam.bp')\n"
                    "return fx and fx._c_id or -1") == 1);

    // It returns nothing, so the newest effect is looked at.
    lua_State* L = f.lua.raw();
    const char* code =
        "CreateLightParticle(__probe_entity, 'Muzzle01', 1, 1.0, 1.0, "
        "'glow', 'ramp')";
    REQUIRE(luaL_loadbuffer(L, code, std::string(code).size(), "=lp") == 0);
    REQUIRE(lua_pcall(L, 0, 0, 0) == 0);
    const auto& all = f.sim.effect_registry().all();
    REQUIRE(!all.empty());
    CHECK(all.back()->bone_index() == 3);
    CHECK(std::fabs(all.back()->get_param("LIFETIME") - 0.1) < 1.0e-6);
    CHECK(all.back()->birth_time() == f.sim.game_time());
}

TEST_CASE("case-insensitive name lookup, as find_bone is everywhere else",
          "[lua][effects][bones]") {
    EffectBoneFixture f;
    // In any case, which retail does not do. What it finds we find too.
    CHECK(f.bone_of(emit4("CreateAttachedEmitter", "'exhaust_left01'")) == 1);
    CHECK(f.bone_of(emit4("CreateAttachedEmitter", "'EXHAUST_LEFT01'")) == 1);
}

// -- By number --

// The name of a test must not begin with "-1", or Catch2 takes it for an option.
TEST_CASE("the specials -1 and -2 pass through untouched",
          "[lua][effects][bones]") {
    EffectBoneFixture f;
    // -1 is the most common one, and is no error.
    CHECK(f.bone_of(emit4("CreateAttachedEmitter", "-1")) == -1);
    CHECK(f.bone_of(emit4("CreateEmitterAtBone", "-1")) == -1);
    CHECK(f.bone_of(emit4("CreateTrail", "-1")) == -1);

    // -2, as for the effects of leaving water.
    CHECK(f.bone_of(emit4("CreateEmitterAtBone", "-2")) == -2);
    CHECK(f.bone_of(emit4("CreateAttachedEmitter", "-2")) == -2);

    // An ordinary one.
    CHECK(f.bone_of(emit4("CreateAttachedEmitter", "0")) == 0);
    CHECK(f.bone_of(emit4("CreateAttachedEmitter", "2")) == 2);
}

TEST_CASE("nil is the entity origin, and an out-of-range index is preserved",
          "[lua][effects][bones]") {
    EffectBoneFixture f;
    // As in retail.
    CHECK(f.bone_of(emit4("CreateAttachedEmitter", "nil")) == -1);

    // One that is not there is used all the same.
    CHECK(f.bone_of(emit4("CreateAttachedEmitter", "9")) == 9);
    CHECK(f.bone_of(emit4("CreateAttachedEmitter", "-7")) == -7);
}

TEST_CASE("an unresolvable NAME is the origin, distinct from bone 0",
          "[lua][effects][bones]") {
    EffectBoneFixture f;
    // A name that is not there is not the first bone.
    CHECK(f.bone_of(emit4("CreateAttachedEmitter", "'NoSuchBone'")) == -1);
    CHECK(f.bone_of(emit4("CreateAttachedEmitter", "'Root'")) == 0);
}

// CreateSplatOnBone goes by the same rule.
TEST_CASE("CreateSplatOnBone obeys the one shared resolver, as retail does",
          "[lua][effects][bones]") {
    EffectBoneFixture f;
    auto splat = [&](const char* bone) {
        const std::string code =
            std::string("CreateSplatOnBone(__probe_entity, {0,0,0}, ") + bone +
            ", 'tank_treads_albedo', 0.5, 0.5, 130, 10, 1)";
        REQUIRE(f.lua.do_string(code).ok());
        // It returns nothing, so the newest effect is looked at.
        const auto& fx = f.sim.effect_registry().all().back();
        REQUIRE(fx->type() == osc::sim::EffectType::SPLAT);
        return fx->bone_index();
    };

    // A name that is not there is the origin and not bone 0.
    CHECK(splat("'NoSuchBone'") == -1);
    CHECK(splat("'Root'") == 0);

    // And all the rest.
    CHECK(splat("'Muzzle01'") == 3);   // a name still resolves
    CHECK(splat("'muzzle01'") == 3);   // still case-insensitive (our superset)
    CHECK(splat("2") == 2);            // a plain index is untouched
    CHECK(splat("-1") == -1);          // the origin special
    CHECK(splat("-2") == -2);          // retail's second special
    CHECK(splat("nil") == -1);         // nil is the origin, not the root
    CHECK(splat("9") == 9);            // out of range warns but does not clamp
}

// The place and the heading are the bone's, in retail: the bone turns the offset (exe
// 0x00676007) and the mark (0x00673fdf).
TEST_CASE("CreateSplatOnBone puts the mark where the bone is and turns it",
          "[lua][effects][bones][tread]") {
    EffectBoneFixture f;
    f.bones.model_scale = 1.0f;
    f.bones.bones[3].world_position = {0.0f, 0.0f, 2.0f};
    const auto splat = [&](const char* bone) {
        const std::string code =
            std::string("CreateSplatOnBone(__probe_entity, {1, 0, 0.5}, ") +
            bone + ", 'tank_treads_albedo', 0.5, 0.5, 130, 10, 1)";
        REQUIRE(f.lua.do_string(code).ok());
        return f.sim.effect_registry().all().back().get();
    };
    for (const float heading : {0.0f, 0.7f, 1.5707963f, 3.0f, -2.0f}) {
        INFO("heading " << heading);
        f.entity.set_position({100, 20, 200});
        f.entity.set_orientation(osc::sim::euler_to_quat(heading, 0, 0));
        // Right of the unit and ahead of it, whatever way it faces.
        const float rx = std::cos(heading), rz = -std::sin(heading);
        const float ax = std::sin(heading), az = std::cos(heading);
        const auto* at_root = splat("0");
        CHECK(std::fabs(at_root->offset_x() - (100 + rx + 0.5f * ax)) < 1e-4f);
        CHECK(std::fabs(at_root->offset_z() - (200 + rz + 0.5f * az)) < 1e-4f);
        const auto* at_muzzle = splat("'Muzzle01'");
        CHECK(std::fabs(at_muzzle->offset_x() - at_root->offset_x() - 2 * ax) <
              1e-4f);
        CHECK(std::fabs(at_muzzle->offset_z() - at_root->offset_z() - 2 * az) <
              1e-4f);

        // The picture's own x and z axes lie along the unit's right and front.
        const auto drawn = osc::map::runtime_decal_footprint(
            at_root->offset_x(), at_root->offset_y(), at_root->offset_z(),
            static_cast<float>(at_root->get_param("ROTATION")), 2.0f, 4.0f);
        const float c = std::cos(drawn.rotation_y), s = std::sin(drawn.rotation_y);
        CHECK(std::fabs(c - rx) < 1e-4f);
        CHECK(std::fabs(s - rz) < 1e-4f);
        CHECK(std::fabs(-s - ax) < 1e-4f);
        CHECK(std::fabs(c - az) < 1e-4f);
    }
}

// -- Between two entities --

TEST_CASE("AttachBeamEntityToEntity resolves each end against its own skeleton",
          "[lua][effects][bones]") {
    EffectBoneFixture f;
    // Each name is only in one of the two skeletons.
    const std::string code =
        "local fx = AttachBeamEntityToEntity(__probe_entity, 'Muzzle01', "
        "__probe_other, 'Target_Pad', 1, '/effects/beam.bp')\n"
        "return fx and fx._c_id or -1";
    CHECK(f.bone_of(code) == 3);
    CHECK(f.target_bone_of(code) == 1);

    // The other way round neither is found.
    const std::string swapped =
        "local fx = AttachBeamEntityToEntity(__probe_entity, 'Target_Pad', "
        "__probe_other, 'Muzzle01', 1, '/effects/beam.bp')\n"
        "return fx and fx._c_id or -1";
    CHECK(f.bone_of(swapped) == -1);
    CHECK(f.target_bone_of(swapped) == -1);
}

TEST_CASE("AttachBeamToEntity re-points an existing emitter at a named bone",
          "[lua][effects][bones]") {
    EffectBoneFixture f;
    // The third argument, for the entity of the second.
    CHECK(f.bone_of("local fx = CreateBeamEmitter('/effects/beam.bp', 1)\n"
                    "AttachBeamToEntity(fx, __probe_entity, 'Muzzle01', 1)\n"
                    "return fx and fx._c_id or -1") == 3);
}

// -- Without a skeleton --

TEST_CASE("an entity with no bone data still answers the origin for a name",
          "[lua][effects][bones]") {
    EffectBoneFixture f;
    auto& bare = osc::test::registered<osc::sim::Entity>(f.sim); // no set_bone_data
    f.bind("__probe_bare", &bare);
    // A name is the origin.
    CHECK(f.bone_of("local fx = CreateAttachedEmitter(__probe_bare, 'Muzzle01',"
                    " 1, '/effects/emitters/test_emit.bp')\n"
                    "return fx and fx._c_id or -1") == -1);
    // A number stays as it is.
    CHECK(f.bone_of("local fx = CreateAttachedEmitter(__probe_bare, 5, 1, "
                    "'/effects/emitters/test_emit.bp')\n"
                    "return fx and fx._c_id or -1") == 5);
}
