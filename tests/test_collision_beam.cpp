// A beam does not travel: every BeamCollisionDelay * 10 + 1 ticks it is cast anew from the
// muzzle, along the bone, as far as MaximumBeamLength or MaxRadius, and its script hears what
// is first in the way (OnImpact). Each time is one damage, so what it finds and how often it is
// cast both count.

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "sim/bone_data.hpp"
#include "sim/collision_beam.hpp"
#include "sim/entity_registry.hpp"
#include "sim/projectile.hpp"
#include "sim/sim_state.hpp"
#include "sim/unit.hpp"
#include "sim/weapon.hpp"
#include "sim/manipulator.hpp"
#include "sim/ieffect.hpp"
#include "lua/lua_state.hpp"
#include "lua/moho_bindings.hpp"
#include "lua/sim_bindings.hpp"
#include "map/heightmap.hpp"
#include "map/terrain.hpp"
#include "map/visibility_grid.hpp"
#include "renderer/beam_renderer.hpp"
#include "renderer/camera.hpp"
#include "renderer/render_transform.hpp"

extern "C" {
#include <lua.h>
#include <lauxlib.h>
}

#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <memory>
#include <random>
#include <string>
#include <vector>

using osc::sim::Entity;
using osc::sim::EntityRegistry;
using osc::sim::Unit;
using osc::sim::Weapon;
using osc::f32;
using osc::i32;
using osc::sim::tick_collision_beam;

namespace {

/// The table of something a beam may strike, as the shipped classes say it.
void push_victim_table(lua_State* L, bool accepts = true) {
    lua_newtable(L);
    lua_pushstring(L, "OnCollisionCheckWeapon");
    const char* answer = accepts ? "return true" : "return false";
    REQUIRE(luaL_loadbuffer(L, answer, std::strlen(answer), "=victim") == 0);
    lua_rawset(L, -3);
}

struct BeamFixture {
    lua_State* L = lua_open();
    EntityRegistry reg;

    ~BeamFixture() { lua_close(L); }

    /// Its script, which writes down every OnImpact.
    int make_beam_table() {
        lua_newtable(L);
        const char* src =
            "return function(self, impactType, target)\n"
            "  __n = (__n or 0) + 1\n"
            "  __last = impactType\n"
            "  __hadTarget = target ~= nil\n"
            "end\n";
        REQUIRE(luaL_loadbuffer(L, src, std::strlen(src), "=b") == 0);
        REQUIRE(lua_pcall(L, 0, 1, 0) == 0);
        lua_pushstring(L, "OnImpact");
        lua_pushvalue(L, -2);
        lua_rawset(L, -4);
        lua_pop(L, 1);              // the function
        return luaL_ref(L, LUA_REGISTRYINDEX);
    }

    int impacts() {
        lua_getglobal(L, "__n");
        const int n = static_cast<int>(lua_tonumber(L, -1));
        lua_pop(L, 1);
        return n;
    }
    std::string last_type() {
        lua_getglobal(L, "__last");
        std::string s = lua_isstring(L, -1) ? lua_tostring(L, -1) : "";
        lua_pop(L, 1);
        return s;
    }
    bool had_target() {
        lua_getglobal(L, "__hadTarget");
        const bool b = lua_toboolean(L, -1) != 0;
        lua_pop(L, 1);
        return b;
    }

    /// A shooter carrying one weapon, plus the beam entity bound to it.
    osc::u32 shooter_id = 0;
    Entity* beam = nullptr;

    void build_shooter(f32 delay, f32 length) {
        auto u = std::make_unique<Unit>();
        u->set_army(0);
        u->set_position({0, 0, 0});
        u->set_orientation(osc::sim::orientation_facing({1, 0, 0}));
        auto w = std::make_unique<Weapon>();
        w->weapon_index = 0;
        w->max_range = 100.0f;
        w->beam_collision_delay = delay;
        w->maximum_beam_length = length;
        lua_newtable(L); // what OnCollisionCheckWeapon is asked about
        w->lua_table_ref = luaL_ref(L, LUA_REGISTRYINDEX);
        u->add_weapon(std::move(w));
        shooter_id = reg.register_entity(std::move(u));

        auto b = std::make_unique<Entity>();
        b->set_collision_beam(true);
        b->set_beam_launcher_id(shooter_id);
        b->set_beam_weapon_index(0);
        b->set_beam_enabled(true);
        const osc::u32 bid = reg.register_entity(std::move(b));
        beam = reg.find(bid);
        beam->set_lua_table_ref(make_beam_table());
    }

    Unit* shooter() { return static_cast<Unit*>(reg.find(shooter_id)); }

    osc::u32 spawn_victim(f32 x) {
        auto v = std::make_unique<Unit>();
        v->set_army(1);
        v->set_position({x, 0, 0});
        v->set_footprint_size(2, 2);
        v->set_collision_shape({osc::sim::CollisionShapeType::BOX, 0,.5f,0,1,.5f,1});
        const osc::u32 id = reg.register_entity(std::move(v));
        // With a table, because that is what the script is handed.
        push_victim_table(L);
        reg.find(id)->set_lua_table_ref(luaL_ref(L, LUA_REGISTRYINDEX));
        return id;
    }
};

} // namespace

TEST_CASE("a beam reports the unit it strikes", "[beam][collision]") {
    BeamFixture f;
    f.build_shooter(/*delay=*/0.0f, /*length=*/100.0f);
    const osc::u32 victim = f.spawn_victim(20.0f);
    f.shooter()->get_weapon(0)->target_entity_id = victim;

    tick_collision_beam(*f.beam, f.reg, f.L, nullptr);

    REQUIRE(f.impacts() == 1);
    REQUIRE(f.last_type() == "Unit");
    REQUIRE(f.had_target());          // the Lua needs it to aim DoDamage
}

TEST_CASE("the nearest body wins, not the aimed-at one", "[beam][collision]") {
    // What stands in front of the target gets it.
    BeamFixture f;
    f.build_shooter(0.0f, 100.0f);
    const osc::u32 far_target = f.spawn_victim(40.0f);
    f.spawn_victim(10.0f);                       // the blocker
    f.shooter()->get_weapon(0)->target_entity_id = far_target;

    tick_collision_beam(*f.beam, f.reg, f.L, nullptr);

    REQUIRE(f.impacts() == 1);
    // The endpoint is where the beam stopped: at the blocker, not beyond it.
    REQUIRE(f.beam->beam_endpoint().x < 20.0f);
}

TEST_CASE("a beam goes where the barrel points, not where the target is",
          "[beam][collision]") {
    BeamFixture f;
    f.build_shooter(0.0f, 100.0f);
    const osc::u32 target = f.spawn_victim(40.0f);
    f.shooter()->get_weapon(0)->target_entity_id = target;
    f.shooter()->set_orientation(osc::sim::orientation_facing({0, 0, 1}));
    tick_collision_beam(*f.beam, f.reg, f.L, nullptr);
    REQUIRE(f.impacts() == 1);
    REQUIRE(f.last_type() == "Air");
    CHECK(f.beam->beam_endpoint().z > 90.0f);
    f.shooter()->set_orientation(osc::sim::orientation_facing({1, 0, 0}));
    tick_collision_beam(*f.beam, f.reg, f.L, nullptr);
    REQUIRE(f.last_type() == "Unit");
}

TEST_CASE("a beam that points up reaches as far over the ground",
          "[beam][collision]") {
    BeamFixture f;
    f.build_shooter(0.0f, 50.0f);
    f.shooter()->set_orientation(osc::sim::orientation_facing({1, 1, 0}));
    // Forty-five along the ground and as high, sixty-four through the air.
    const osc::u32 id = f.spawn_victim(45.0f);
    f.reg.find(id)->set_position({45.0f, 44.5f, 0});
    tick_collision_beam(*f.beam, f.reg, f.L, nullptr);
    REQUIRE(f.last_type() == "Unit");
}

TEST_CASE("a beam passes what its script will not have struck",
          "[beam][collision]") {
    BeamFixture f;
    f.build_shooter(0.0f, 100.0f);
    const osc::u32 target = f.spawn_victim(40.0f);
    const osc::u32 friendly = f.spawn_victim(10.0f);
    const osc::u32 mute = f.spawn_victim(20.0f);
    push_victim_table(f.L, false);
    f.reg.find(friendly)->set_lua_table_ref(luaL_ref(f.L, LUA_REGISTRYINDEX));
    lua_newtable(f.L); // no OnCollisionCheckWeapon at all
    f.reg.find(mute)->set_lua_table_ref(luaL_ref(f.L, LUA_REGISTRYINDEX));
    f.shooter()->get_weapon(0)->target_entity_id = target;

    tick_collision_beam(*f.beam, f.reg, f.L, nullptr);

    REQUIRE(f.impacts() == 1);
    REQUIRE(f.last_type() == "Unit");
    REQUIRE(f.beam->beam_endpoint().x > 30.0f);
}

TEST_CASE("BeamCollisionDelay is the damage rate, not a smoothness knob",
          "[beam][collision]") {
    // 0.5 s: one every six ticks, so two in twelve.
    BeamFixture f;
    f.build_shooter(/*delay=*/0.5f, /*length=*/100.0f);
    const osc::u32 victim = f.spawn_victim(20.0f);
    f.shooter()->get_weapon(0)->target_entity_id = victim;

    for (int t = 0; t < 12; ++t)
        tick_collision_beam(*f.beam, f.reg, f.L, nullptr);

    REQUIRE(f.impacts() == 2);
}

TEST_CASE("delay 0 means every tick", "[beam][collision]") {
    // Without a delay in every tick, as the strongest beams have it.
    BeamFixture f;
    f.build_shooter(0.0f, 100.0f);
    const osc::u32 victim = f.spawn_victim(20.0f);
    f.shooter()->get_weapon(0)->target_entity_id = victim;

    for (int t = 0; t < 10; ++t)
        tick_collision_beam(*f.beam, f.reg, f.L, nullptr);

    REQUIRE(f.impacts() == 10);
}

TEST_CASE("a disabled beam casts nothing and banks no ticks",
          "[beam][collision]") {
    BeamFixture f;
    f.build_shooter(0.5f, 100.0f);
    const osc::u32 victim = f.spawn_victim(20.0f);
    f.shooter()->get_weapon(0)->target_entity_id = victim;

    f.beam->set_beam_enabled(false);
    for (int t = 0; t < 20; ++t)
        tick_collision_beam(*f.beam, f.reg, f.L, nullptr);
    REQUIRE(f.impacts() == 0);

    // Switched on again it begins at once.
    f.beam->set_beam_enabled(true);
    f.beam->set_beam_check_countdown(0);
    tick_collision_beam(*f.beam, f.reg, f.L, nullptr);
    REQUIRE(f.impacts() == 1);
}

TEST_CASE("a beam out of reach strikes nothing but still reports",
          "[beam][collision]") {
    // Nothing in the way is reported as well, as 'Air', because the script puts the end of the
    // beam there.
    BeamFixture f;
    f.build_shooter(/*delay=*/0.0f, /*length=*/5.0f);
    const osc::u32 victim = f.spawn_victim(40.0f);
    f.shooter()->get_weapon(0)->target_entity_id = victim;

    tick_collision_beam(*f.beam, f.reg, f.L, nullptr);

    REQUIRE(f.impacts() == 1);
    REQUIRE(f.last_type() == "Air");
    REQUIRE_FALSE(f.had_target());
}

// -- A beam is drawn --
// From the muzzle to where it ends. First each test makes sure that there was one.

namespace {

/// In a real SimState, because the renderer takes one.
struct BeamRenderFixture {
    osc::lua::LuaState lua{osc::lua::StandardLibraries::OsIo};
    lua_State* L = lua.raw();
    osc::sim::SimState sim{L, nullptr};
    osc::u32 shooter_id = 0;
    Entity* beam = nullptr;

    BeamRenderFixture() {
        osc::lua::register_moho_bindings(lua, sim);
        osc::lua::register_sim_bindings(lua, sim);
    }

    /// Shooter at the origin, beam bound to weapon 0, victim `at` ogrids away.
    void build(f32 victim_x) {
        auto u = std::make_unique<Unit>();
        u->set_army(0);
        u->set_position({0, 0, 0});
        u->set_orientation(osc::sim::orientation_facing({1, 0, 0}));
        auto w = std::make_unique<Weapon>();
        w->weapon_index = 0;
        w->max_range = 100.0f;
        w->beam_collision_delay = 0.0f;
        w->maximum_beam_length = 100.0f;
        lua_newtable(L);
        w->lua_table_ref = luaL_ref(L, LUA_REGISTRYINDEX);
        u->add_weapon(std::move(w));
        shooter_id = sim.entity_registry().register_entity(std::move(u));

        auto v = std::make_unique<Unit>();
        v->set_army(1);
        v->set_position({victim_x, 0, 0});
        v->set_footprint_size(2, 2);
        v->set_collision_shape({osc::sim::CollisionShapeType::BOX, 0,.5f,0,1,.5f,1});
        push_victim_table(L);
        v->set_lua_table_ref(luaL_ref(L, LUA_REGISTRYINDEX));
        const osc::u32 vid = sim.entity_registry().register_entity(std::move(v));
        static_cast<Unit*>(sim.entity_registry().find(shooter_id))
            ->get_weapon(0)->target_entity_id = vid;

        auto b = std::make_unique<Entity>();
        b->set_collision_beam(true);
        b->set_beam_launcher_id(shooter_id);
        b->set_beam_weapon_index(0);
        b->set_beam_enabled(true);
        const osc::u32 bid = sim.entity_registry().register_entity(std::move(b));
        beam = sim.entity_registry().find(bid);
    }

    void cast() {
        tick_collision_beam(*beam, sim.entity_registry(), L, nullptr);
    }
};

} // namespace

TEST_CASE("a cast beam has a drawable segment from muzzle to strike",
          "[beam][render]") {
    BeamRenderFixture f;
    f.build(/*victim_x=*/20.0f);
    f.cast();

    // It was cast, and has hit.
    REQUIRE(f.beam->beam_enabled());
    REQUIRE(f.beam->beam_endpoint().x > 0.0f);
    REQUIRE(f.beam->beam_endpoint().x <= 20.0f);

    // The entity is its own bone 0, on the muzzle; bone 1 is the strike point.
    CHECK(f.beam->position().x == f.beam->beam_origin().x);
    CHECK(osc::sim::entity_bone_world_position(*f.beam, 0).x ==
          Catch::Approx(f.beam->beam_origin().x));
    CHECK(osc::sim::entity_bone_world_position(*f.beam, 1).x ==
          Catch::Approx(f.beam->beam_endpoint().x));

    osc::sim::Vector3 muzzle{}, strike{};
    REQUIRE(osc::sim::beam_render_segment(*f.beam, muzzle, strike));
    CHECK(muzzle.x == f.beam->beam_origin().x);
    CHECK(strike.x == f.beam->beam_endpoint().x);
    const f32 len = std::sqrt((strike.x - muzzle.x) * (strike.x - muzzle.x) +
                              (strike.y - muzzle.y) * (strike.y - muzzle.y) +
                              (strike.z - muzzle.z) * (strike.z - muzzle.z));
    CHECK(len > 15.0f);   // the victim's box is at ~19, the muzzle at 0
}

namespace {

/// As CreateBeamEffects of CollisionBeam.lua does it, with a blueprint on the disk.
struct AuthoredBeam {
    BeamRenderFixture& f;
    std::string path;
    osc::renderer::EmitterBlueprintCache cache;

    explicit AuthoredBeam(BeamRenderFixture& fixture,
                          const std::string& size = "Length = 2000, "
                                                    "Thickness = 0.35")
        : f(fixture) {
        path = (std::filesystem::temp_directory_path() /
                ("osc_787_" + std::to_string(std::random_device{}()) + ".bp"))
                   .generic_string();
        std::ofstream(path)
            << "BeamBlueprint { TextureName = 'laser.dds', LODCutoff = 120, "
               "Blendmode = 3, StartColor = { x=1, y=0, z=0, w=0.5 }, "
            << size << " }";
        run("beam_fx = CreateBeamEmitter('" + path + "', 1) "
            "AttachBeamToEntity(beam_fx, beam_entity, 0, 1)");
    }
    ~AuthoredBeam() { std::remove(path.c_str()); }

    void run(const std::string& code) {
        lua_State* L = f.L;
        lua_newtable(L);
        lua_pushstring(L, "_c_object");
        lua_pushlightuserdata(L, f.beam);
        lua_rawset(L, -3);
        lua_setglobal(L, "beam_entity");
        const bool ok =
            luaL_loadbuffer(L, code.c_str(), code.size(), "=beam") == 0 &&
            lua_pcall(L, 0, 0, 0) == 0;
        INFO((ok ? "" : lua_tostring(L, -1)));
        REQUIRE(ok);
    }
    std::vector<osc::renderer::BeamDraw>
    drawn(osc::renderer::BeamStats& stats,
          const osc::renderer::EmitterView* view = nullptr,
          const osc::map::VisibilityGrid* fog = nullptr, i32 army = -1) {
        return osc::renderer::collect_beams(f.sim, cache, f.L, nullptr, fog,
                                            army, stats, view);
    }
};

} // namespace

TEST_CASE("a beam weapon draws its authored beam from muzzle to strike",
          "[beam][render]") {
    BeamRenderFixture f;
    f.build(20.0f);
    AuthoredBeam authored(f);
    osc::renderer::BeamStats stats;

    // Enabled, not cast yet: no length, nothing to draw.
    CHECK(authored.drawn(stats).empty());
    CHECK(stats.matched == 1);
    CHECK(stats.unimplemented == 0);

    f.cast();
    REQUIRE(f.beam->beam_endpoint().x > 0.0f); // denominator: it cast
    const auto beams = authored.drawn(stats);
    REQUIRE(beams.size() == 1);
    CHECK(stats.weapon == 1);
    // With its own picture, width and colour, between its two ends and not as long as the
    // blueprint says.
    CHECK(beams[0].texture == "laser.dds");
    CHECK(beams[0].mode == 3);
    const auto& from = beams[0].vertices[0];
    const auto& to = beams[0].vertices[1];
    CHECK(from.half_width == 0.35f);
    CHECK(from.color == std::array<f32, 4>{1, 0, 0, 0.5f});
    CHECK(from.position.x == f.beam->beam_origin().x);
    CHECK(from.position.y == f.beam->beam_origin().y);
    CHECK(from.position.z == f.beam->beam_origin().z);
    CHECK(to.position.x == f.beam->beam_endpoint().x);
    CHECK(to.position.z == f.beam->beam_endpoint().z);

    // The muzzle flash sits on bone 0 and the impact on bone 1.
    osc::renderer::RenderTransformInterpolator transforms;
    CHECK(transforms.bone_position(*f.beam, 0).x ==
          Catch::Approx(f.beam->beam_origin().x));
    CHECK(transforms.bone_position(*f.beam, 1).x ==
          Catch::Approx(f.beam->beam_endpoint().x));
    CHECK(transforms.bone_axis(*f.beam, 0, 2).x > 0.9f); // forward = the beam

    f.beam->set_beam_enabled(false);
    CHECK(authored.drawn(stats).empty());
}

TEST_CASE("a missile's exhaust beam is drawn at its authored length",
          "[beam][render]") {
    // The flame of a cruise missile is made in the same way, on the missile itself and with a
    // Length below zero.
    BeamRenderFixture f;
    f.build(20.0f);
    f.beam = f.sim.entity_registry().find(f.shooter_id); // an ordinary entity
    AuthoredBeam authored(f, "Length = -1.5, Thickness = 0.2");
    osc::renderer::BeamStats stats;
    const auto beams = authored.drawn(stats);
    REQUIRE(beams.size() == 1);
    CHECK(stats.weapon == 0);
    const auto& from = beams[0].vertices[0].position;
    const auto& to = beams[0].vertices[1].position;
    CHECK(to.x - from.x == Catch::Approx(-1.5f)); // the entity faces +X
    CHECK(to.z - from.z == Catch::Approx(0.0f).margin(1e-5));
}

TEST_CASE("a beam obeys its LODCutoff and the screen",
          "[beam][render]") {
    BeamRenderFixture f;
    f.build(20.0f);
    AuthoredBeam authored(f);
    f.cast();
    const auto visible_from = [&](f32 distance, f32 x) {
        osc::renderer::Camera camera;
        camera.init(2048, 2048);
        camera.set_target(x, 0.0f);
        camera.set_fov(0.785398f);
        camera.set_distance(distance);
        const osc::renderer::EmitterView view{
            osc::renderer::Frustum(camera.view_proj(16.0f / 9.0f)),
            camera.lod_plane(16.0f / 9.0f)};
        osc::renderer::BeamStats stats;
        const auto count = authored.drawn(stats, &view).size();
        CHECK(stats.culled == 1 - count);
        return count == 1;
    };
    CHECK(visible_from(60, 10));        // 88 ogrids wide
    CHECK_FALSE(visible_from(110, 10)); // 162
    CHECK_FALSE(visible_from(60, 400)); // elsewhere
}

TEST_CASE("a beam out of the fog is seen by whom it hits",
          "[beam][render][fow]") {
    BeamRenderFixture f;
    f.build(20.0f);
    AuthoredBeam authored(f);
    f.cast();
    f.sim.set_terrain(std::make_unique<osc::map::Terrain>(
        osc::map::Heightmap(256, 256, 0.1f,
                            std::vector<osc::u16>(257 * 257, 0)),
        0.0f, false));
    f.sim.build_visibility_grid();
    auto* fog = f.sim.visibility_grid();
    REQUIRE(fog);
    osc::renderer::BeamStats stats;
    const i32 firing =
        f.sim.entity_registry().find(f.beam->beam_launcher_id())->army();
    const i32 other = firing == 0 ? 1 : 0;
    CHECK(authored.drawn(stats, nullptr, fog, firing).size() == 1);
    CHECK(authored.drawn(stats, nullptr, fog, other).empty());
    CHECK(stats.hidden == 1);
    fog->paint_circle(static_cast<osc::u32>(other), f.beam->beam_endpoint().x,
                      f.beam->beam_endpoint().z, 6.0f,
                      osc::map::VisFlag::Vision);
    CHECK(authored.drawn(stats, nullptr, fog, other).size() == 1);
}

TEST_CASE("a beam that has not cast draws nothing at all",
          "[beam][render]") {
    // One that has not been cast yet has no end, and is not drawn.
    BeamRenderFixture f;
    f.build(20.0f);
    REQUIRE(f.beam->beam_enabled());             // denominator: it IS enabled
    REQUIRE(f.beam->beam_endpoint().x == 0.0f);  // and has never cast

    osc::sim::Vector3 a{}, b{};
    CHECK_FALSE(osc::sim::beam_render_segment(*f.beam, a, b));

    AuthoredBeam authored(f);
    osc::renderer::BeamStats stats;
    CHECK(authored.drawn(stats).empty());
    CHECK(stats.invalid == 1);
}
