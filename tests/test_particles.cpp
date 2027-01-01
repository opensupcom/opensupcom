// Emitters without a GPU: the fields of the blueprint as the game spells them, and which
// particles are drawn together, by texture and blend mode. What a blend mode does to a pixel is
// in test_particle_blend.cpp.

#include <catch2/catch_test_macros.hpp>
#include <catch2/catch_approx.hpp>
#include <catch2/generators/catch_generators.hpp>

#include "drawn_match.hpp"
#include "renderer/render_transform.hpp"
#include "sim/bone_data.hpp"
#include "renderer/emitter_blueprint.hpp"
#include "renderer/camera.hpp"
#include "renderer/effect_visibility.hpp"
#include "renderer/frustum.hpp"
#include "renderer/particle_system.hpp"
#include "renderer/shader_utils.hpp"
#include "sim/ieffect.hpp"
#include "sim/entity_registry.hpp"
#include "sim/entity.hpp"
#include "sim/sim_state.hpp"
#include "map/terrain.hpp"
#include "map/visibility_grid.hpp"
#include "lua/lua_state.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <map>
#include <random>
#include <set>
#include <string>
#include <vector>

extern "C" {
#include <lua.h>
#include <lauxlib.h>
}

namespace {

// A file in the system's folder for such.
std::string temp_bp_path(const char* name) {
    return (std::filesystem::temp_directory_path() / name).string();
}

// Written, and read by the cache.
const osc::renderer::EmitterBlueprintData* parse_temp_bp(
    osc::renderer::EmitterBlueprintCache& cache, lua_State* L,
    const std::string& path, const std::string& body) {
    FILE* f = std::fopen(path.c_str(), "w");
    REQUIRE(f != nullptr);
    std::fputs(body.c_str(), f);
    std::fclose(f);
    return cache.get(path, L);
}

} // namespace

TEST_CASE("particle position curves follow the attachment bone not world axes",
          "[particles][attachment]") {
    using namespace osc;
    using namespace osc::renderer;
    using Catch::Approx;
    lua::LuaState lua(lua::StandardLibraries::OsIo);
    sim::SimState state(lua.raw(), nullptr);
    sim::BoneData bones;
    bones.model_scale = 0.5f; // scale the bone position, NOT curve distances
    bones.bones.resize(1);
    bones.bones[0].world_position = {0, 4, 0};
    const f32 s = std::sqrt(0.5f);
    // As UEB4202 has it: the bone's z is up.
    bones.bones[0].world_rotation = {-s, 0, 0, s};
    auto owner = std::make_unique<sim::Entity>();
    owner->set_position({20, 10, 30});
    const bool turned = GENERATE(false, true);
    if (turned) owner->set_orientation({0, s, 0, s});
    owner->set_bone_data(&bones);
    const auto id = state.entity_registry().register_entity(std::move(owner));
    EmitterBlueprintCache cache;
    const auto path = temp_bp_path("osc_691_attachment.bp");
    REQUIRE(parse_temp_bp(cache, lua.raw(), path,
        "EmitterBlueprint { Lifetime=-1, Texture='glow.dds', "
        "LocalVelocity=false, LocalAcceleration=false, AlignToBone=false, "
        "EmitRateCurve={Keys={{x=0,y=1}}}, LifetimeCurve={Keys={{x=0,y=100}}}, "
        "XPosCurve={Keys={{x=0,y=0}}}, YPosCurve={Keys={{x=0,y=0}}}, "
        "ZPosCurve={Keys={{x=0,y=3.25}}}, SizeCurve={Keys={{x=0,y=0}}}, "
        "VelocityCurve={Keys={{x=0,y=0}}} }"));
    auto* fx = state.effect_registry().create();
    fx->set_type(sim::EffectType::ATTACHED_EMITTER);
    fx->set_entity_id(id);
    fx->set_bone_index(0);
    fx->set_blueprint_path(path);
    fx->set_offset(0, 0, 1);

    RenderTransformInterpolator transforms;
    const bool interpolated = GENERATE(false, true);
    osc::test::DrawnEffects particles;
    particles.sync_effects(state, cache, lua.raw(),
                           interpolated ? &transforms : nullptr);
    particles.update(0.1f);
    auto instances = particles.build_instances(20, 20, 30);
    REQUIRE(instances.size() == 1);
    CHECK(instances[0].pos_x == Approx(20));
    CHECK(instances[0].pos_y == Approx(16.25)); // 10 + 4*.5 + 1 + 3.25
    CHECK(instances[0].pos_z == Approx(30));

    // What has been thrown stays as it was when the bone turns.
    bones.bones[0].world_rotation = {0, 0, 0, 1};
    particles.sync_effects(state, cache, lua.raw(),
                           interpolated ? &transforms : nullptr);
    // The second tick begins where the last frame left the bone; the third is thrown from the
    // new one.
    particles.update(0.1f);
    particles.update(0.1f);
    instances = particles.build_instances(20, 20, 30);
    REQUIRE(instances.size() == 3);
    CHECK(instances[0].pos_y == Approx(16.25));
    CHECK(instances[0].pos_z == Approx(30));
    CHECK(instances[2].pos_y == Approx(12));
    CHECK(instances[2].pos_x == Approx(turned ? 24.25f : 20.0f));
    CHECK(instances[2].pos_z == Approx(turned ? 30.0f : 34.25f));
    // Drawing changes nothing in the simulation.
    CHECK(state.entity_registry().find(id)->position().y == Approx(10));
}

TEST_CASE("SizeCurve scatter remains world horizontal after bone rotation",
          "[particles][attachment]") {
    using namespace osc;
    using namespace osc::renderer;
    lua::LuaState lua(lua::StandardLibraries::OsIo);
    sim::SimState state(lua.raw(), nullptr);
    sim::BoneData bones;
    bones.bones.resize(1);
    const f32 s = std::sqrt(0.5f);
    bones.bones[0].world_rotation = {-s, 0, 0, s};
    auto owner = std::make_unique<sim::Entity>();
    owner->set_bone_data(&bones);
    owner->set_position({20, 10, 30});
    const auto id = state.entity_registry().register_entity(std::move(owner));
    EmitterBlueprintCache cache;
    const auto path = temp_bp_path("osc_691_radial.bp");
    REQUIRE(parse_temp_bp(cache, lua.raw(), path,
        "EmitterBlueprint { Lifetime=-1, Texture='glow.dds', EmitRateCurve={Keys={{x=0,y=32}}}, "
        "LifetimeCurve={Keys={{x=0,y=100}}}, ZPosCurve={Keys={{x=0,y=3.25}}}, "
        "SizeCurve={Keys={{x=0,y=2}}}, VelocityCurve={Keys={{x=0,y=0}}} }"));
    auto* fx = state.effect_registry().create();
    fx->set_type(sim::EffectType::ATTACHED_EMITTER);
    fx->set_entity_id(id);
    fx->set_bone_index(0);
    fx->set_blueprint_path(path);
    osc::test::DrawnEffects particles;
    particles.sync_effects(state, cache, lua.raw());
    particles.update(0.1f);
    const auto& instances = particles.build_instances(20, 20, 30);
    REQUIRE(instances.size() == 32);
    bool scattered = false;
    for (const auto& p : instances) {
        CHECK(p.pos_y == Catch::Approx(13.25));
        const auto dx = p.pos_x - 20, dz = p.pos_z - 30;
        CHECK(dx * dx + dz * dz <= 1.00001f);
        scattered |= dx * dx + dz * dz > 1e-6f;
    }
    CHECK(scattered);
}

TEST_CASE("LocalVelocity and LocalAcceleration follow the bone, gravity "
          "does not",
          "[particles][motion][attachment]") {
    using namespace osc;
    using namespace osc::renderer;
    using Catch::Approx;
    const bool local_velocity = GENERATE(false, true);
    const bool local_acceleration = GENERATE(false, true);
    INFO("LocalVelocity " << local_velocity << " LocalAcceleration "
                          << local_acceleration);
    lua::LuaState lua(lua::StandardLibraries::OsIo);
    sim::SimState state(lua.raw(), nullptr);
    sim::BoneData bones;
    bones.bones.resize(1);
    const f32 s = std::sqrt(0.5f);
    // A muzzle that points straight up: bone Z is world +Y.
    bones.bones[0].world_rotation = {-s, 0, 0, s};
    auto owner = std::make_unique<sim::Entity>();
    owner->set_bone_data(&bones);
    const auto id = state.entity_registry().register_entity(std::move(owner));
    const auto motion = [&](bool gravity, const char* file) {
        EmitterBlueprintCache cache;
        const auto path = temp_bp_path(file);
        REQUIRE(parse_temp_bp(cache, lua.raw(), path,
            std::string("EmitterBlueprint { Lifetime=1, Texture='a', "
                        "EmitRateCurve={Keys={{x=0,y=1}}}, "
                        "LifetimeCurve={Keys={{x=0,y=100}}}, "
                        "VelocityCurve={Keys={{x=0,y=2}}}, "
                        "ZDirectionCurve={Keys={{x=0,y=0.5}}}, "
                        "ZAccelCurve={Keys={{x=0,y=0.25}}}, LocalVelocity=") +
            (local_velocity ? "true" : "false") + ", LocalAcceleration=" +
            (local_acceleration ? "true" : "false") + ", Gravity=" +
            (gravity ? "true" : "false") + " }"));
        auto* fx = state.effect_registry().create();
        fx->set_type(sim::EffectType::ATTACHED_EMITTER);
        fx->set_entity_id(id);
        fx->set_bone_index(0);
        fx->set_blueprint_path(path);
        osc::test::DrawnEffects particles;
        particles.sync_effects(state, cache, lua.raw());
        for (int tick = 0; tick < 4; ++tick) particles.update(0.1f);
        fx->mark_destroyed();
        const auto& instances = particles.build_instances(0, 0, 0);
        REQUIRE(instances.size() == 1);
        return instances[0];
    };
    const auto p = motion(false, "osc_part_local.bp");
    // Four ticks at 2 * 0.5 per tick, plus half of 0.25 per tick^2, each
    // along whichever Z its own flag selects.
    const f32 from_velocity = 4.0f, from_acceleration = 0.5f * 0.25f * 16.0f;
    CHECK(p.pos_x == Approx(0).margin(1e-4));
    CHECK(p.pos_y == Approx((local_velocity ? from_velocity : 0.0f) +
                            (local_acceleration ? from_acceleration : 0.0f))
                         .margin(1e-4));
    CHECK(p.pos_z == Approx((local_velocity ? 0.0f : from_velocity) +
                            (local_acceleration ? 0.0f : from_acceleration))
                         .margin(1e-4));
    const auto fell = motion(true, "osc_part_local_g.bp");
    CHECK(fell.pos_x == Approx(p.pos_x).margin(1e-4));
    CHECK(fell.pos_y < p.pos_y - 0.1f);
    CHECK(fell.pos_z == Approx(p.pos_z).margin(1e-4));
}

// -- The fields --

TEST_CASE("EmitterBlueprint parses Texture field (not TextureFileName)",
          "[particles][blueprint]") {
    using namespace osc::renderer;
    osc::lua::LuaState lua(osc::lua::StandardLibraries::OsIo);
    EmitterBlueprintCache cache;

    const auto* bp = parse_temp_bp(cache, lua.raw(), temp_bp_path("osc_part_tex.bp"),
        "EmitterBlueprint {\n"
        "  BlueprintId = 'test_tex',\n"
        "  Texture = [[/textures/particles/glow_01.dds]],\n"
        "  Blendmode = 3.00,\n"
        "}\n");
    REQUIRE(bp != nullptr);
    REQUIRE(bp->texture_path == "/textures/particles/glow_01.dds");
    // It is "Texture" in the game's files.
    REQUIRE(bp->blendmode == ParticleBlend_Add);
}

TEST_CASE("EmitterBlueprint falls back to TextureName for beam-style bps",
          "[particles][blueprint]") {
    using namespace osc::renderer;
    osc::lua::LuaState lua(osc::lua::StandardLibraries::OsIo);
    EmitterBlueprintCache cache;

    // "TextureName" in some, and with a single bracket.
    const auto* bp = parse_temp_bp(cache, lua.raw(), temp_bp_path("osc_part_tn.bp"),
        "EmitterBlueprint {\n"
        "  TextureName = '/textures/particles/UEF_beam_01.dds',\n"
        "}\n");
    REQUIRE(bp != nullptr);
    REQUIRE(bp->texture_path == "/textures/particles/UEF_beam_01.dds");
}

TEST_CASE("EmitterBlueprint parses TextureFramecount with lowercase 'c'",
          "[particles][blueprint]") {
    using namespace osc::renderer;
    osc::lua::LuaState lua(osc::lua::StandardLibraries::OsIo);
    EmitterBlueprintCache cache;

    // With a small c: TextureFramecount, TextureStripcount.
    const auto* bp = parse_temp_bp(cache, lua.raw(), temp_bp_path("osc_part_frames.bp"),
        "EmitterBlueprint {\n"
        "  TextureFramecount = 8.00,\n"
        "  TextureStripcount = 2.00,\n"
        "}\n");
    REQUIRE(bp != nullptr);
    REQUIRE(bp->texture_frame_count == 8);
    REQUIRE(bp->texture_strip_count == 2);
}

TEST_CASE("EmitterBlueprint parses Repeattime (not RepeatTime)",
          "[particles][blueprint]") {
    using namespace osc::renderer;
    osc::lua::LuaState lua(osc::lua::StandardLibraries::OsIo);
    EmitterBlueprintCache cache;

    // With a small t: Repeattime.
    const auto* bp = parse_temp_bp(cache, lua.raw(), temp_bp_path("osc_part_repeat.bp"),
        "EmitterBlueprint {\n"
        "  Lifetime = 2.00,\n"
        "  Repeattime = 2.00,\n"
        "}\n");
    REQUIRE(bp != nullptr);
    REQUIRE(bp->lifetime == 2.0f);
    REQUIRE(bp->repeattime == 2.0f);
}

TEST_CASE("EmitterBlueprint parses RampTexture", "[particles][blueprint]") {
    using namespace osc::renderer;
    osc::lua::LuaState lua(osc::lua::StandardLibraries::OsIo);
    EmitterBlueprintCache cache;

    const auto* bp = parse_temp_bp(cache, lua.raw(), temp_bp_path("osc_part_ramp.bp"),
        "EmitterBlueprint {\n"
        "  Texture = [[/textures/particles/disk_white_03.dds]],\n"
        "  RampTexture = [[/textures/particles/ramp_white_01.dds]],\n"
        "  Blendmode = 0.00,\n"
        "}\n");
    REQUIRE(bp != nullptr);
    REQUIRE(bp->ramp_texture_path == "/textures/particles/ramp_white_01.dds");
    REQUIRE(bp->blendmode == ParticleBlend_AlphaBlend);
}

// -- Which are drawn together --

TEST_CASE("ParticleSystem draws alpha before what is added, whichever was made first",
          "[particles][system]") {
    using namespace osc::renderer;

    ParticleSystem psys;

    EmitterBlueprintData bp_alpha;
    bp_alpha.texture_path = "/textures/particles/smoke.dds";
    bp_alpha.ramp_texture_path = "/textures/particles/ramp_white_02.dds";
    bp_alpha.blendmode = ParticleBlend_AlphaBlend; // 0 -> alpha pipeline

    EmitterBlueprintData bp_add;
    bp_add.texture_path = "/textures/particles/glow_01.dds";
    bp_add.blendmode = ParticleBlend_Add;          // 3 -> additive pipeline

    psys.seed_emitter_for_test(&bp_add, 10.0f, 0.0f, 0.0f);
    psys.seed_emitter_for_test(&bp_alpha, 0.0f, 0.0f, 0.0f);

    const auto& instances = psys.build_instances(0, 0, 0, nullptr);
    const auto& groups = psys.instance_groups();

    REQUIRE(instances.size() == 2);
    REQUIRE(groups.size() == 2);

    REQUIRE(groups[0].texture_path == "/textures/particles/smoke.dds");
    REQUIRE(groups[0].ramp_texture_path ==
            "/textures/particles/ramp_white_02.dds");
    REQUIRE(groups[0].blendmode == ParticleBlend_AlphaBlend);
    REQUIRE(groups[0].instance_offset == 0);
    REQUIRE(groups[0].instance_count == 1);
    REQUIRE(instances[0].pos_x == 0.0f);

    REQUIRE(groups[1].texture_path == "/textures/particles/glow_01.dds");
    REQUIRE(groups[1].blendmode == ParticleBlend_Add);
    REQUIRE(groups[1].instance_offset == 1);
    REQUIRE(groups[1].instance_count == 1);
}

TEST_CASE("ParticleSystem build_instances with no emitters yields no groups",
          "[particles][system]") {
    using namespace osc::renderer;
    ParticleSystem psys;
    const auto& instances = psys.build_instances(0, 0, 0, nullptr);
    REQUIRE(instances.empty());
    REQUIRE(psys.instance_groups().empty());
}

TEST_CASE("transient effect families share the current-vision boundary",
          "[particles][fow]") {
    using namespace osc;
    using namespace osc::renderer;

    sim::SimState sim(nullptr, nullptr);
    sim.add_army("ARMY_1", "ARMY_1");
    sim.add_army("ARMY_2", "ARMY_2");
    sim.add_army("ARMY_3", "ARMY_3");
    sim.set_alliance(0, 2, sim::Alliance::Ally);
    map::Heightmap hm(256, 256, 0.1f,
                      std::vector<u16>(257 * 257, 0));
    sim.set_terrain(
        std::make_unique<map::Terrain>(std::move(hm), 0.0f, false));
    sim.build_visibility_grid();
    auto* vis = sim.visibility_grid();
    REQUIRE(vis);

    constexpr f32 visible_x = 64.0f;
    constexpr f32 hidden_x = 180.0f;
    vis->paint_circle(0, visible_x, visible_x, 12.0f,
                      map::VisFlag::Vision);

    auto add_entity = [&](i32 army, f32 x) {
        auto entity = std::make_unique<sim::Entity>();
        entity->set_army(army);
        entity->set_position({x, 0.0f, x});
        return sim.entity_registry().register_entity(std::move(entity));
    };
    const u32 enemy_visible = add_entity(1, visible_x);
    const u32 enemy_hidden = add_entity(1, hidden_x);
    const u32 own_hidden = add_entity(0, hidden_x + 8.0f);
    const u32 ally_hidden = add_entity(2, hidden_x + 16.0f);

    // Of an enemy only what is in sight; of one's own and an ally's all.
    {
        const auto picture = picture::picture_of(sim, 0);
        const auto seen = [&](u32 id) {
            return effect_entity_visible(*picture, picture->sight.get(), picture->find(id));
        };
        CHECK(seen(enemy_visible));
        CHECK_FALSE(seen(enemy_hidden));
        CHECK(seen(own_hidden));
        CHECK(seen(ally_hidden));
    }

    lua::LuaState lua(lua::StandardLibraries::OsIo);
    EmitterBlueprintCache cache;
    const std::string billboard_path = temp_bp_path("osc_389_billboard.bp");
    const std::string trail_path = temp_bp_path("osc_389_trail.bp");
    REQUIRE(parse_temp_bp(
        cache, lua.raw(), billboard_path,
        "EmitterBlueprint { Lifetime=-1, Texture='billboard.dds' }\n"));
    REQUIRE(parse_temp_bp(
        cache, lua.raw(), trail_path,
        "TrailEmitterBlueprint { Lifetime=-1, TrailLength=10, Size=1, "
        "RepeatTexture='trail.dds' }\n"));

    auto add_attached = [&](sim::EffectType type, u32 entity_id,
                            const std::string& path) {
        auto* fx = sim.effect_registry().create();
        fx->set_type(type);
        fx->set_entity_id(entity_id);
        fx->set_blueprint_path(path);
        // Counted from 1 here.
        fx->set_army(sim.entity_registry().find(entity_id)->army() + 1);
        return fx;
    };
    for (u32 id : {enemy_visible, enemy_hidden, own_hidden})
        add_attached(sim::EffectType::ATTACHED_EMITTER, id, billboard_path);
    for (u32 id : {enemy_visible, enemy_hidden, own_hidden})
        add_attached(sim::EffectType::TRAIL_EMITTER, id, trail_path);
    for (u32 id : {enemy_visible, enemy_hidden, own_hidden}) {
        auto* fx = add_attached(sim::EffectType::LIGHT_PARTICLE, id, "");
        fx->set_light_size(2.0f);
        fx->set_light_duration(100.0f);
    }

    // Without an owner the place decides.
    for (f32 x : {visible_x, hidden_x}) {
        auto* fx = sim.effect_registry().create();
        fx->set_type(sim::EffectType::LIGHT_PARTICLE);
        fx->set_army(-1);
        fx->set_offset(x, 0.0f, x);
        fx->set_light_size(2.0f);
        fx->set_light_duration(100.0f);
    }

    osc::test::DrawnEffects particles;
    particles.sync_effects(sim, cache, lua.raw(), nullptr, 1.0f, vis, 0);
    const auto& census = particles.effect_submission_census();
    CHECK(census.billboard.matched == 3);
    CHECK(census.billboard.submitted == 2);
    CHECK(census.billboard.hidden == 1);
    CHECK(census.trail.matched == 3);
    CHECK(census.trail.submitted == 2);
    CHECK(census.trail.hidden == 1);
    CHECK(census.light.matched == 5);
    CHECK(census.light.submitted == 3);
    CHECK(census.light.hidden == 2);
    CHECK(particles.visible_emitter_count() == 4);
    CHECK(particles.visible_trail_count() == 2);
    CHECK(particles.visible_light_particle_count() == 3);

    // A beam needs both its ends in sight.
    const auto picture = picture::picture_of(sim, 0);
    const auto sight = osc::test::sight_in(vis, 0);
    picture::Effect beam;
    beam.on = beam.to = enemy_visible;
    CHECK(effect_visible(*picture, sight.get(), beam, visible_x, visible_x));
    beam.to = enemy_hidden;
    CHECK_FALSE(effect_visible(*picture, sight.get(), beam, visible_x, visible_x));
    beam.on = enemy_hidden;
    beam.to = enemy_visible;
    CHECK_FALSE(effect_visible(*picture, sight.get(), beam, hidden_x, hidden_x));
    beam.on = own_hidden;
    beam.to = 0;
    CHECK(effect_visible(*picture, sight.get(), beam, hidden_x, hidden_x));
    beam.on = 0;
    beam.army = -1;
    CHECK(effect_visible(*picture, sight.get(), beam, visible_x, visible_x));
    CHECK_FALSE(effect_visible(*picture, sight.get(), beam, hidden_x, hidden_x));
}

// -- How long --

TEST_CASE("Finite-lifetime emitter self-terminates (Lifetime>=0)",
          "[particles][system][lifetime]") {
    using namespace osc::renderer;

    // Repeattime is the length of the curves and does not mean for ever: this one ends after
    // two ticks.
    ParticleSystem psys;
    EmitterBlueprintData bp;
    bp.lifetime = 2.0f;
    bp.repeattime = 2.0f;
    psys.seed_emitter_for_test(&bp, 0.0f, 0.0f, 0.0f);
    REQUIRE(psys.emitter_count() == 1);

    // And is gone when its last particle is.
    for (int i = 0; i < 200; ++i) psys.update(0.05f); // 10 s
    REQUIRE(psys.emitter_count() == 0);
}

TEST_CASE("Infinite-lifetime emitter never self-terminates (Lifetime<0)",
          "[particles][system][lifetime]") {
    using namespace osc::renderer;

    // With a Lifetime of -1 it goes on.
    ParticleSystem psys;
    EmitterBlueprintData bp;
    bp.lifetime = -1.0f;
    bp.repeattime = 60.0f;
    psys.seed_emitter_for_test(&bp, 0.0f, 0.0f, 0.0f);
    REQUIRE(psys.emitter_count() == 1);

    for (int i = 0; i < 200; ++i) psys.update(0.05f); // 10 s
    REQUIRE(psys.emitter_count() == 1);
}

// -- Without a renderer --
// The simulation takes them away itself, or there would be more and more.

TEST_CASE("An emitter attached to a dead entity is reaped without a renderer",
          "[particles][lifetime][headless]") {
    osc::sim::IEffectRegistry reg;

    auto* attached = reg.create();
    attached->set_entity_id(42);
    auto* orphan = reg.create();
    orphan->set_entity_id(99);
    auto* loose = reg.create(); // entity 0: world effect, never orphaned
    const auto attached_id = attached->id(), orphan_id = orphan->id(),
               loose_id = loose->id();

    // 99 has died and 42 lives.
    reg.expire_orphaned([](osc::u32 eid) { return eid == 42; });
    reg.gc();

    REQUIRE(reg.find(orphan_id) == nullptr);
    REQUIRE(reg.find(attached_id) != nullptr);
    REQUIRE(reg.find(loose_id) != nullptr);
    REQUIRE(reg.count() == 2);
}

TEST_CASE("each match counts the changes of its own effects", "[particles][headless]") {
    constexpr auto PIECE = osc::sim::EffectChanges::PIECE;
    osc::sim::IEffectRegistry one, other;
    for (osc::u32 i = 0; i < PIECE; ++i) one.create();
    auto* effect = one.create();
    other.create();
    const auto before = one.changes().clock(), beside = other.changes().clock();
    effect->set_offset(1, 2, 3);
    effect->set_scale(2);
    effect->mark_destroyed();
    CHECK(one.changes().clock() == before + 3);
    CHECK(other.changes().clock() == beside);
    // And which of them: the pieces that were not touched have an older clock.
    CHECK(one.changes().last(effect->id() / PIECE) == before + 3);
    CHECK(one.changes().last(0) < before);
    CHECK(one.changes().last(effect->id() / PIECE + 1) == 0);
}

TEST_CASE("A stamped blueprint lifetime expires in the sim",
          "[particles][lifetime][headless]") {
    osc::sim::IEffectRegistry reg;

    // One on a unit that lives: by its time, as stamp_emitter_lifetime() writes it.
    auto* flash = reg.create();
    flash->set_entity_id(7);
    flash->set_param("LIFETIME", 0.1);
    flash->set_birth_time(100.0);

    // One without an end has no such time.
    auto* persistent = reg.create();
    persistent->set_entity_id(7);
    const auto flash_id = flash->id(), persistent_id = persistent->id();

    reg.expire_timed(100.05); // not yet
    REQUIRE(reg.find(flash_id) != nullptr);

    reg.expire_timed(100.20);
    reg.gc();
    REQUIRE(reg.find(flash_id) == nullptr);
    REQUIRE(reg.find(persistent_id) != nullptr);
}

/// Nobody looks at every effect on every tick. Those that go, and the order in which their handles
/// are let go of, are the ones that looking at all of them finds.
TEST_CASE("effects end when looking at each of them would end them", "[particles][lifetime][headless]") {
    using osc::sim::EmitterParam;
    std::mt19937 random(91);
    const auto below = [&](osc::u32 n) { return static_cast<osc::u32>(random() % n); };
    osc::sim::IEffectRegistry reg;
    std::vector<osc::u32> let_go;
    reg.set_on_remove([&](osc::sim::IEffect& fx) { let_go.push_back(fx.id()); });
    std::set<osc::u32> living;
    osc::u32 next_entity = 1;
    for (; next_entity <= 40; ++next_entity) living.insert(next_entity);
    const auto alive = [&](osc::u32 id) { return living.contains(id); };

    size_t ended = 0, most = 0;
    for (int tick = 1; tick <= 1500; ++tick) {
        const osc::f64 now = tick * 0.1;
        for (osc::u32 n = below(12); n > 0; --n) {
            auto* fx = reg.create();
            if (below(3) != 0) fx->set_entity_id(1 + below(next_entity)); // also one that has gone, or is yet to come
            if (below(2) == 0) fx->set_param("LIFETIME", below(40) * 0.1);
            if (below(3) == 0) fx->set_emitter_param(EmitterParam::Lifetime, static_cast<osc::f32>(below(50)) - 2);
            if (below(4) != 0) fx->set_birth_time(now);
        }
        for (osc::u32 n = below(4); n > 0 && reg.count() > 0; --n) { // a script changes its mind
            auto& fx = *reg.all()[below(static_cast<osc::u32>(reg.count()))];
            switch (below(5)) {
            case 0: fx.mark_destroyed(); break;
            case 1: fx.set_entity_id(below(next_entity)); break;
            case 2: fx.set_emitter_param(EmitterParam::Lifetime, static_cast<osc::f32>(below(90)) - 5); break;
            case 3: fx.set_param("LIFETIME", below(90) * 0.1); break;
            default: fx.set_birth_time(now); break;
            }
        }
        std::vector<osc::u32> gone;
        for (osc::u32 n = below(3); n > 0; --n) {
            living.insert(next_entity++);
            const auto id = *std::next(living.begin(), below(static_cast<osc::u32>(living.size())));
            living.erase(id);
            gone.push_back(id);
        }

        std::vector<osc::u32> over, stay;
        for (const auto& fx : reg.all()) {
            const osc::f64 age = now - fx->birth_time();
            const auto ticks = fx->emitter_param(EmitterParam::Lifetime);
            const bool timed = fx->birth_time() >= 0 &&
                               (ticks ? *ticks >= 0.0f && age >= (*ticks - 0.5) * 0.1
                                      : fx->lifetime() > 0 && age >= fx->lifetime());
            const bool orphan = fx->entity_id() != 0 && !alive(fx->entity_id());
            (fx->destroyed() || timed || orphan ? over : stay).push_back(fx->id());
        }
        let_go.clear();
        reg.expire_timed(now);
        reg.expire_orphaned(alive, gone);
        reg.gc();
        REQUIRE(let_go == over);
        std::vector<osc::u32> left;
        for (const auto& fx : reg.all()) {
            left.push_back(fx->id());
            REQUIRE(reg.find(fx->id()) == fx.get());
        }
        REQUIRE(left == stay);
        ended += over.size();
        most = std::max(most, left.size());
    }
    CHECK(ended > 1000);
    CHECK(most > 100);
}

TEST_CASE("Emitter lifetime reads the same on both sides",
          "[particles][lifetime]") {
    using namespace osc::renderer;
    // One rule for both, or an effect would be there and not be seen.
    EmitterBlueprintData finite;
    finite.lifetime = 2.0f;
    REQUIRE(std::fabs(emitter_lifetime_seconds(finite) - 0.2f) < 1e-6f);

    EmitterBlueprintData forever;
    forever.lifetime = -1.0f;
    REQUIRE(emitter_lifetime_seconds(forever) < 0.0f);
}

TEST_CASE("ACU gate-in emitters and particles return to baseline",
          "[particles][system][lifetime]") {
    using namespace osc::renderer;

    // The mist of a commander that arrives, one for each bone. Its blueprint says 80 ticks, and
    // 27.778 +/- 5 for a particle.
    EmitterBlueprintData mist;
    mist.lifetime = 80.0f;
    mist.repeattime = 80.0f;
    mist.emit_rate = {80.0f, {{0.0f, 1.0f, 0.0f},
                              {80.0f, 1.0f, 0.0f}}};
    mist.lifetime_curve = {80.0f, {{0.0f, 27.778f, 10.0f},
                                   {80.0f, 27.778f, 10.0f}}};
    mist.start_size = {80.0f, {{0.0f, 1.0f, 0.0f}}};
    mist.end_size = {80.0f, {{0.0f, 1.0f, 0.0f}}};

    ParticleSystem psys;
    constexpr int kUefBones = 28;
    for (int i = 0; i < kUefBones; ++i)
        psys.seed_emitter_for_test(&mist, 0.0f, 0.0f, 0.0f);
    REQUIRE(psys.emitter_count() == kUefBones);
    REQUIRE(psys.active_emitter_count() == kUefBones);

    for (int tick = 0; tick < 81; ++tick) psys.update(0.1f);
    REQUIRE(psys.active_emitter_count() == 0);
    REQUIRE(psys.emitter_count() > 0); // last smoke particles finish naturally

    for (int tick = 81; tick < 121; ++tick) psys.update(0.1f);
    REQUIRE(psys.particle_count() == 0);
    REQUIRE(psys.emitter_count() == 0);
}

TEST_CASE("curve variation is a full range centered on its key",
          "[particles][curve]") {
    using namespace osc::renderer;
    EmitterCurve curve{1.0f, {{0.0f, 1.5f, 3.0f}}};
    for (int i = 0; i < 512; ++i) {
        const osc::f32 sample = curve.sample_random(0.0f);
        CHECK(sample >= 0.0f);
        CHECK(sample <= 3.0f);
    }
}

TEST_CASE("a curve keeps its first value before its first point, and its last after the last", "[particles][curve]") {
    // The smoke round a nuclear explosion of the UEF has the first point of its rate at tick 147. With the
    // line drawn on to the left it would throw less than nothing for five seconds.
    using namespace osc::renderer;
    const EmitterCurve curve{180.0f, {{147.0f, 3.0f, 0.0f}, {163.0f, 5.0f, 0.0f}}};
    for (const osc::f32 early : {0.0f, 20.0f, 146.0f, 147.0f}) CHECK(curve.sample_random(early) == 3.0f);
    CHECK(curve.sample_random(155.0f) == 4.0f);
    for (const osc::f32 late : {163.0f, 180.0f}) CHECK(curve.sample_random(late) == 5.0f);
}

TEST_CASE("billboard instance carries retail TRamp inputs",
          "[particles][ramp][shader]") {
    using namespace osc::renderer;

    EmitterBlueprintData bp;
    bp.lifetime = 100.0f;
    bp.repeattime = 100.0f;
    bp.texture_path = "/textures/particles/swirl04.dds";
    bp.ramp_texture_path = "/textures/particles/ramp_blue_06.dds";
    bp.texture_strip_count = 4;
    bp.flat = true;
    bp.emit_rate = {100.0f, {{0.0f, 1.0f, 0.0f}}};
    bp.lifetime_curve = {100.0f, {{0.0f, 10.0f, 0.0f}}};
    bp.start_size = {100.0f, {{0.0f, 1.0f, 0.0f}}};
    bp.end_size = {100.0f, {{0.0f, 1.0f, 0.0f}}};
    bp.initial_rotation = {100.0f, {{0.0f, 180.0f, 0.0f}}};
    bp.texture_selection = {100.0f, {{0.0f, 2.0f, 0.0f}}};
    bp.ramp_selection = {100.0f, {{0.0f, 0.75f, 0.0f}}};

    ParticleSystem psys;
    psys.seed_emitter_for_test(&bp, 0.0f, 0.0f, 0.0f);
    psys.update(0.1f);
    const auto& instances = psys.build_instances(0, 0, 0, nullptr);
    const auto& groups = psys.instance_groups();
    REQUIRE(instances.size() >= 2); // seeded probe + one emitted particle
    REQUIRE(groups.size() == 1);
    const auto& emitted = instances.back();
    CHECK(std::fabs(emitted.life_fraction - 0.1f) < 1.0e-5f);
    CHECK(std::fabs(emitted.ramp_selection - 0.75f) < 1.0e-5f);
    CHECK(emitted.facing == osc::f32(ParticleFacing_Flat));
    CHECK(std::fabs(emitted.uv_y - 0.5f) < 1.0e-5f);
    CHECK(std::fabs(emitted.uv_h - 0.25f) < 1.0e-5f);
    CHECK(std::fabs(emitted.rotation - 3.14159265f) < 1.0e-5f);
    CHECK(groups.front().ramp_texture_path == bp.ramp_texture_path);
}

TEST_CASE("direction curves are velocity multipliers, not a unit vector",
          "[particles][curve]") {
    using namespace osc::renderer;
    EmitterBlueprintData bp;
    bp.lifetime = 100.0f;
    bp.repeattime = 100.0f;
    bp.emit_rate = {100.0f, {{0.0f, 1.0f, 0.0f}}};
    bp.lifetime_curve = {100.0f, {{0.0f, 10.0f, 0.0f}}};
    bp.start_size = {100.0f, {{0.0f, 1.0f, 0.0f}}};
    bp.end_size = {100.0f, {{0.0f, 1.0f, 0.0f}}};
    bp.x_direction = {100.0f, {{0.0f, 0.001f, 0.0f}}};
    bp.y_direction = {100.0f, {{0.0f, 0.002f, 0.0f}}};
    bp.z_direction = {100.0f, {{0.0f, 0.003f, 0.0f}}};
    bp.velocity = {100.0f, {{0.0f, 10.0f, 0.0f}}};

    ParticleSystem psys;
    psys.seed_emitter_for_test(&bp, 0.0f, 0.0f, 0.0f);
    psys.update(0.1f);
    const auto& emitted = psys.build_instances(0, 0, 0, nullptr).back();
    // One tick later: VelocityCurve is in ogrids a tick.
    CHECK(std::fabs(emitted.pos_x - 0.001f * 10.0f) < 1.0e-6f);
    CHECK(std::fabs(emitted.pos_y - 0.002f * 10.0f) < 1.0e-6f);
    CHECK(std::fabs(emitted.pos_z - 0.003f * 10.0f) < 1.0e-6f);
}

namespace {

// What the .bp of the motion tests authors.
struct AuthoredMotion {
    osc::f32 velocity[3] = {0.4f, 0.2f, -0.1f}; // direction * VelocityCurve
    osc::f32 accel[3] = {0.01f, -0.03f, 0.005f};
    osc::f32 rotation_rate = 9.0f; // degrees
    osc::f32 frame_rate = 0.5f;
    osc::f32 lifetime = 16.0f;
    int frames = 32;
    bool gravity = false;
    bool resistance = false;
    osc::f32 drag = 0.25f;
};

// One particle, and then it ends.
std::string motion_blueprint(const AuthoredMotion& m) {
    std::string body = "EmitterBlueprint {\n  Lifetime = 1,\n"
                       "  Repeattime = 100,\n  Texture = 'a',\n"
                       "  RampTexture = 'b',\n  TextureFramecount = " +
                       std::to_string(m.frames) + ",\n  Gravity = " +
                       (m.gravity ? "true" : "false") +
                       ",\n  ParticleResistance = " +
                       (m.resistance ? "true" : "false") + ",\n";
    const auto curve = [&](const char* name, osc::f32 value) {
        body += std::string("  ") + name + " = { XRange = 100, Keys = { { x=0, y=" +
                std::to_string(value) + ", z=0 } } },\n";
    };
    curve("EmitRateCurve", 1);
    curve("LifetimeCurve", m.lifetime);
    curve("VelocityCurve", 1);
    curve("XDirectionCurve", m.velocity[0]);
    curve("YDirectionCurve", m.velocity[1]);
    curve("ZDirectionCurve", m.velocity[2]);
    curve("XAccelCurve", m.accel[0]);
    curve("YAccelCurve", m.accel[1]);
    curve("ZAccelCurve", m.accel[2]);
    curve("ResistanceCurve", m.drag);
    curve("StartSizeCurve", 1);
    curve("EndSizeCurve", 1);
    curve("RotationRateCurve", m.rotation_rate);
    curve("FrameRateCurve", m.frame_rate);
    return body + "}\n";
}

} // namespace

TEST_CASE("a particle moves, spins, animates and dies on one tick clock",
          "[particles][motion]") {
    using namespace osc::renderer;
    osc::lua::LuaState lua(osc::lua::StandardLibraries::OsIo);
    EmitterBlueprintCache cache;
    const AuthoredMotion m;
    const auto* bp = parse_temp_bp(cache, lua.raw(),
                                   temp_bp_path("osc_part_motion.bp"),
                                   motion_blueprint(m));
    REQUIRE(bp != nullptr);

    // The same motion must come out at one, three and seven frames per tick.
    for (const int frames_per_tick : {1, 3, 7}) {
        INFO("frames per tick " << frames_per_tick);
        ParticleSystem psys;
        psys.seed_emitter_for_test(bp, 0.0f, 0.0f, 0.0f);
        psys.update(0.1f); // the particle is born and lives its first tick
        const int last = static_cast<int>(m.lifetime) - 1;
        for (int tick = 1; tick <= last; ++tick) {
            INFO("tick " << tick);
            const auto& p = psys.build_instances(0, 0, 0, nullptr).back();
            // particle.fx WorldVS, with t in the blueprint's own unit.
            const osc::f32 t = static_cast<osc::f32>(tick);
            const osc::f32 position[3] = {p.pos_x, p.pos_y, p.pos_z};
            for (int axis = 0; axis < 3; ++axis)
                CHECK(std::fabs(position[axis] -
                                (m.velocity[axis] * t +
                                 0.5f * m.accel[axis] * t * t)) < 1.0e-3f);
            CHECK(std::fabs(p.rotation - m.rotation_rate * t * 0.0174532925f) <
                  1.0e-3f);
            CHECK(std::fabs(p.life_fraction - t / m.lifetime) < 1.0e-3f);
            // Halfway between two frame changes, so rounding cannot decide.
            if (tick % 2 == 1)
                CHECK(std::lround(p.uv_x / p.uv_w) ==
                      static_cast<long>(std::floor(m.frame_rate * t)));
            for (int i = 0; i < frames_per_tick; ++i)
                psys.update(0.1f / static_cast<osc::f32>(frames_per_tick));
        }
        psys.update(0.01f);
        // Only the fixture's own probe particle (20 ticks) is left.
        CHECK(psys.particle_count() == 1);
    }
}

TEST_CASE("Gravity adds one constant pull, in ogrids per tick squared",
          "[particles][motion]") {
    using namespace osc::renderer;
    osc::lua::LuaState lua(osc::lua::StandardLibraries::OsIo);
    EmitterBlueprintCache cache;
    AuthoredMotion m;
    const auto* free = parse_temp_bp(cache, lua.raw(),
                                     temp_bp_path("osc_part_free.bp"),
                                     motion_blueprint(m));
    m.gravity = true;
    const auto* falling = parse_temp_bp(cache, lua.raw(),
                                        temp_bp_path("osc_part_fall.bp"),
                                        motion_blueprint(m));
    REQUIRE(free != nullptr);
    REQUIRE(falling != nullptr);
    ParticleSystem without, with;
    without.seed_emitter_for_test(free, 0.0f, 0.0f, 0.0f);
    with.seed_emitter_for_test(falling, 0.0f, 0.0f, 0.0f);
    for (int tick = 1; tick < 12; ++tick) {
        without.update(0.1f);
        with.update(0.1f);
        const auto& a = without.build_instances(0, 0, 0, nullptr).back();
        const auto& b = with.build_instances(0, 0, 0, nullptr).back();
        const osc::f32 t = static_cast<osc::f32>(tick);
        // 0.02 (Moho 0x1076c768, exe 0x00ea2c7c).
        CHECK(std::fabs((a.pos_y - b.pos_y) - 0.5f * 0.02f * t * t) < 1.0e-3f);
        CHECK(a.pos_x == b.pos_x);
        CHECK(a.pos_z == b.pos_z);
    }
}

TEST_CASE("ParticleResistance takes WorldVS's drag arm of the motion",
          "[particles][motion]") {
    using namespace osc::renderer;
    osc::lua::LuaState lua(osc::lua::StandardLibraries::OsIo);
    EmitterBlueprintCache cache;
    AuthoredMotion m;
    m.resistance = true;
    const auto* bp = parse_temp_bp(cache, lua.raw(),
                                   temp_bp_path("osc_part_drag.bp"),
                                   motion_blueprint(m));
    REQUIRE(bp != nullptr);
    for (const int frames_per_tick : {1, 3, 7}) {
        INFO("frames per tick " << frames_per_tick);
        ParticleSystem psys;
        psys.seed_emitter_for_test(bp, 0.0f, 0.0f, 0.0f);
        psys.update(0.1f);
        for (int tick = 1; tick < static_cast<int>(m.lifetime); ++tick) {
            INFO("tick " << tick);
            const auto& p = psys.build_instances(0, 0, 0, nullptr).back();
            const osc::f32 t = static_cast<osc::f32>(tick);
            const osc::f32 k = m.drag;
            const osc::f32 position[3] = {p.pos_x, p.pos_y, p.pos_z};
            for (int axis = 0; axis < 3; ++axis) {
                // Term for term particle.fx, DragEnabled == 1.
                const osc::f32 v = m.velocity[axis], a = m.accel[axis];
                CHECK(std::fabs(position[axis] -
                                ((a / (k * k) - v / k) * (std::exp(-k * t) - 1) +
                                 a / k * t)) < 1.0e-3f);
            }
            for (int i = 0; i < frames_per_tick; ++i)
                psys.update(0.1f / static_cast<osc::f32>(frames_per_tick));
        }
    }
}

TEST_CASE("particles thrown into view are drawn when their emitter is not",
          "[particles][motion][cull]") {
    using namespace osc::renderer;
    EmitterBlueprintData bp;
    bp.lifetime = 100.0f;
    bp.repeattime = 100.0f;
    bp.texture_path = "a";
    bp.ramp_texture_path = "b";
    bp.emit_rate = {100.0f, {{0.0f, 1.0f, 0.0f}}};
    bp.lifetime_curve = {100.0f, {{0.0f, 90.0f, 0.0f}}};
    bp.velocity = {100.0f, {{0.0f, 1.0f, 0.0f}}};
    bp.x_direction = {100.0f, {{0.0f, 5.0f, 0.0f}}};
    bp.start_size = {100.0f, {{0.0f, 1.0f, 0.0f}}};
    bp.end_size = {100.0f, {{0.0f, 1.0f, 0.0f}}};
    ParticleSystem psys;
    psys.seed_emitter_for_test(&bp, 0.0f, 0.0f, 0.0f);

    // A 40-ogrid box around x = 200, far from the emitter at x = 0.
    const auto view = math::look_at(200, 100, 0, 200, 0, 0, 0, 0, -1);
    const auto proj = math::ortho(-20, 20, -20, 20, 1, 300);
    const Frustum frustum(math::mat4_mul(proj, view));

    psys.update(0.1f);
    CHECK(psys.build_instances(0, 0, 0, &frustum).empty());
    for (int tick = 0; tick < 41; ++tick) psys.update(0.1f);
    // 5 ogrids per tick for 40 ticks: the first particles are in the box.
    CHECK_FALSE(psys.build_instances(0, 0, 0, &frustum).empty());
}

TEST_CASE("SizeCurve is spawn radius, not size-over-life",
          "[particles][curve]") {
    using namespace osc::renderer;
    EmitterBlueprintData bp;
    bp.lifetime = 100.0f;
    bp.repeattime = 100.0f;
    bp.emit_rate = {100.0f, {{0.0f, 1.0f, 0.0f}}};
    bp.lifetime_curve = {100.0f, {{0.0f, 10.0f, 0.0f}}};
    bp.start_size = {100.0f, {{0.0f, 1.0f, 0.0f}}};
    bp.end_size = {100.0f, {{0.0f, 1.0f, 0.0f}}};
    bp.size_curve = {100.0f, {{0.0f, 4.0f, 0.0f}}};

    ParticleSystem psys;
    psys.seed_emitter_for_test(&bp, 0.0f, 0.0f, 0.0f);
    psys.update(0.1f);
    const auto& emitted = psys.build_instances(0, 0, 0, nullptr).back();
    const osc::f32 radius = std::sqrt(emitted.pos_x * emitted.pos_x +
                                      emitted.pos_z * emitted.pos_z);
    CHECK(radius > 0.0f);
    CHECK(radius <= 2.0f);
    CHECK(std::fabs(emitted.size - 1.0f) < 1.0e-6f);
}

TEST_CASE("billboard shaders implement retail particle texture times ramp",
          "[particles][ramp][shader]") {
    using namespace osc::renderer;
    const std::string vert = shaders::particle_vert;
    const std::string frag = shaders::particle_frag;
    CHECK(vert.find("inFlat") != std::string::npos);
    CHECK(frag.find("rampSampler") != std::string::npos);
    CHECK(frag.find("texColor * rampColor") != std::string::npos);

    std::string error;
    REQUIRE(validate_glsl(shaders::particle_vert, "particle_vert", true,
                          error));
    INFO(error);
    error.clear();
    REQUIRE(validate_glsl(shaders::particle_frag, "particle_frag", false,
                          error));
    INFO(error);
    CHECK(validate_glsl(shaders::particle_bend_vert, "particle_bend_vert", true, error));
    CHECK(validate_glsl(shaders::particle_bend_frag, "particle_bend_frag", false, error));
}

TEST_CASE("TLight uses named textures, tick lifetime, and no depth test",
          "[particles][light]") {
    using namespace osc::renderer;
    ParticleSystem psys;
    psys.seed_light_for_test(1.0f, 2.0f, 3.0f, 35.0f, 10.0f,
                             "flare_lens_add_02", "ramp_blue_13");
    REQUIRE(psys.light_particle_count() == 1);
    REQUIRE(psys.particle_count() == 1);

    psys.update(0.4f);
    const auto& instances = psys.build_instances(0, 0, 0, nullptr);
    const auto& groups = psys.instance_groups();
    REQUIRE(instances.size() == 1);
    REQUIRE(groups.size() == 1);
    CHECK(instances[0].size == 35.0f);
    CHECK(instances[0].facing == osc::f32(ParticleFacing_Flat)); // particle.fx WorldVS(false, true)
    CHECK(std::fabs(instances[0].life_fraction - 0.4f) < 1.0e-6f);
    CHECK(groups[0].texture_path ==
          "/textures/particles/flare_lens_add_02.dds");
    CHECK(groups[0].ramp_texture_path ==
          "/textures/particles/ramp_blue_13.dds");
    CHECK(groups[0].blendmode == ParticleBlend_Add);
    CHECK(groups[0].depth_test == false);

    psys.update(0.61f);
    CHECK(psys.light_particle_count() == 0);
    CHECK(psys.particle_count() == 0);
}

// -- The list of ids --
// It is kept in order, also when some go and others come.

TEST_CASE("ordered_ids is ascending across create and destroy",
          "[registry][order]") {
    osc::sim::EntityRegistry reg;
    std::vector<osc::u32> made;
    for (int i = 0; i < 12; ++i)
        made.push_back(reg.register_entity(std::make_unique<osc::sim::Entity>()));

    auto ids = reg.ordered_ids();
    REQUIRE(ids.size() == 12);
    REQUIRE(std::is_sorted(ids.begin(), ids.end()));

    // From the middle and from both ends.
    reg.unregister_entity(made[5]);
    reg.unregister_entity(made[0]);
    reg.unregister_entity(made[11]);
    reg.flush_destroyed();

    ids = reg.ordered_ids();
    REQUIRE(ids.size() == 9);
    REQUIRE(std::is_sorted(ids.begin(), ids.end()));
    for (auto gone : {made[5], made[0], made[11]})
        REQUIRE(std::find(ids.begin(), ids.end(), gone) == ids.end());

    // The same as sorting it anew.
    std::vector<osc::u32> expect;
    reg.for_each([&](osc::sim::Entity& e) { expect.push_back(e.entity_id()); });
    std::sort(expect.begin(), expect.end());
    REQUIRE(ids == expect);

    // And one that comes later.
    const auto late = reg.register_entity(std::make_unique<osc::sim::Entity>());
    ids = reg.ordered_ids();
    REQUIRE(std::is_sorted(ids.begin(), ids.end()));
    REQUIRE(ids.back() == late);
}

// -- What kind of blueprint it is --

TEST_CASE("EmitterBlueprint class is detected as Billboard",
          "[particles][blueprint][class]") {
    using namespace osc::renderer;
    osc::lua::LuaState lua(osc::lua::StandardLibraries::OsIo);
    EmitterBlueprintCache cache;

    const auto* bp = parse_temp_bp(cache, lua.raw(), temp_bp_path("osc_part_class_bb.bp"),
        "EmitterBlueprint {\n"
        "  BlueprintId = 'test_bb',\n"
        "  Texture = [[/textures/particles/glow_01.dds]],\n"
        "  Blendmode = 3.00,\n"
        "}\n");
    REQUIRE(bp != nullptr);
    REQUIRE(bp->bp_class == EmitterClass::Billboard);
}

TEST_CASE("TrailEmitterBlueprint class is detected as Trail",
          "[particles][blueprint][class]") {
    using namespace osc::renderer;
    osc::lua::LuaState lua(osc::lua::StandardLibraries::OsIo);
    EmitterBlueprintCache cache;

    // As default_polytrail_03_emit.bp has it. TrailEmitterBlueprint is a ribbon, with fields of
    // its own.
    const auto* bp = parse_temp_bp(cache, lua.raw(), temp_bp_path("osc_part_class_tr.bp"),
        "TrailEmitterBlueprint {\n"
        "  BlueprintId = 'test_tr',\n"
        "  Lifetime = -1.00,\n"
        "  TrailLength = 4,\n"
        "  Size = 0.015,\n"
        "  BlendMode = 3,\n"
        "  TextureRepeatRate = 1,\n"
        "  RepeatTexture = [[/textures/particles/railgun_trail_01.dds]],\n"
        "  RampTexture = [[/textures/particles/ramp_white_04.dds]],\n"
        "}\n");
    REQUIRE(bp != nullptr);
    REQUIRE(bp->bp_class == EmitterClass::Trail);
    CHECK(bp->trail_length == 4.0f);
    CHECK(bp->trail_size == 0.015f);
    CHECK(bp->blendmode == ParticleBlend_Add);
    CHECK(bp->texture_repeat_rate == 1.0f);
    CHECK(bp->repeat_texture_path ==
          "/textures/particles/railgun_trail_01.dds");
    CHECK(bp->ramp_texture_path ==
          "/textures/particles/ramp_white_04.dds");
}

TEST_CASE("TPolyTrail builds one connected, interpolated ribbon strip",
          "[particles][trail]") {
    using namespace osc::renderer;
    ParticleSystem psys;
    EmitterBlueprintData bp;
    bp.bp_class = EmitterClass::Trail;
    bp.trail_length = 4.0f;
    bp.trail_size = 0.015f;
    bp.texture_repeat_rate = 2.0f;
    bp.repeat_texture_path = "/textures/particles/repeat.dds";
    bp.ramp_texture_path = "/textures/particles/ramp.dds";
    bp.blendmode = ParticleBlend_Add;

    constexpr osc::u32 effect = 77;
    psys.seed_emitter_for_test(&bp, 0.0f, 2.0f, 0.0f, effect);
    psys.sample_trail_for_test(effect, 1.0f, 2.0f, 0.0f, 0.5f);
    psys.sample_trail_for_test(effect, 2.0f, 2.0f, 0.0f, 1.0f);
    psys.build_instances(0, 0, 0, nullptr);

    REQUIRE(psys.particle_count() == 0); // never billboard dots
    REQUIRE(psys.trail_groups().size() == 1);
    REQUIRE(psys.trail_vertices().size() == 6); // two sides * three samples
    const auto& group = psys.trail_groups().front();
    CHECK(group.vertex_offset == 0);
    CHECK(group.vertex_count == 6);
    CHECK(group.repeat_texture_path == bp.repeat_texture_path);
    CHECK(group.ramp_texture_path == bp.ramp_texture_path);
    CHECK(group.blendmode == ParticleBlend_Add);

    const auto& vertices = psys.trail_vertices();
    CHECK(vertices[0].side == 0.0f);
    CHECK(vertices[1].side == 1.0f);
    CHECK(vertices[0].pos_x == vertices[1].pos_x);
    CHECK(vertices[2].repeat_v == 2.0f);
    CHECK(vertices[4].repeat_v == 4.0f);
    CHECK(vertices[0].age_fraction == 0.25f);
    CHECK(vertices[4].age_fraction == 0.0f);
}

TEST_CASE("ribbons that draw alike are one strip, with nothing between them",
          "[particles][trail]") {
    using namespace osc::renderer;
    ParticleSystem psys;
    EmitterBlueprintData bp;
    bp.bp_class = EmitterClass::Trail;
    bp.trail_length = 4.0f;
    bp.trail_size = 0.5f;
    bp.repeat_texture_path = "/textures/particles/repeat.dds";
    auto other = bp;
    other.blendmode = ParticleBlend_Add;
    // Three alike, of two, three and two samples; between them one that adds, and one of a
    // single sample, which is no ribbon yet.
    const int samples[] = {2, 2, 3, 1, 2};
    const auto place = [](osc::u32 id) { return 10.0f * static_cast<float>(id); };
    for (osc::u32 id = 1; id <= 5; ++id)
        psys.seed_emitter_for_test(id == 2 ? &other : &bp, 0.0f, 0.0f, place(id), id);
    for (int i = 1; i < 3; ++i)
        for (osc::u32 id = 1; id <= 5; ++id)
            if (i < samples[id - 1])
                psys.sample_trail_for_test(id, static_cast<float>(i), 0.0f, place(id),
                                           0.5f * static_cast<float>(i));
    psys.build_instances(0, 0, 0, nullptr);

    REQUIRE(psys.trail_groups().size() == 2);
    const auto& group = psys.trail_groups()[0];
    CHECK(psys.trail_groups()[1].vertex_count == 4);
    REQUIRE(group.vertex_count == 4 + 2 + 6 + 2 + 4);
    // Of all triangles of the strip, those with three different corners belong to one
    // ribbon each, and none is missing.
    const auto same = [](const TrailVertex& a, const TrailVertex& b) {
        return a.pos_x == b.pos_x && a.pos_z == b.pos_z && a.side == b.side;
    };
    std::map<float, int> triangles;
    for (osc::u32 i = group.vertex_offset; i + 2 < group.vertex_offset + group.vertex_count; ++i) {
        const auto* v = &psys.trail_vertices()[i];
        if (same(v[0], v[1]) || same(v[1], v[2]) || same(v[0], v[2])) continue;
        CHECK(v[0].pos_z == v[1].pos_z);
        CHECK(v[1].pos_z == v[2].pos_z);
        ++triangles[v[0].pos_z];
    }
    CHECK(triangles == std::map<float, int>{{10.0f, 2}, {30.0f, 4}, {50.0f, 2}});
}

TEST_CASE("TPolyTrail shaders compile headlessly",
          "[particles][trail][shader]") {
    using namespace osc::renderer;
    std::string error;
    REQUIRE(validate_glsl(shaders::particle_trail_vert,
                          "particle_trail_vert", true, error));
    INFO(error);
    error.clear();
    REQUIRE(validate_glsl(shaders::particle_trail_frag,
                          "particle_trail_frag", false, error));
    INFO(error);
}

TEST_CASE("BeamBlueprint class is detected as Beam",
          "[particles][blueprint][class]") {
    using namespace osc::renderer;
    osc::lua::LuaState lua(osc::lua::StandardLibraries::OsIo);
    EmitterBlueprintCache cache;

    const auto* bp = parse_temp_bp(cache, lua.raw(), temp_bp_path("osc_part_class_bm.bp"),
        "BeamBlueprint {\n"
        "  BlueprintId = 'test_bm',\n"
        "  TextureName = '/textures/particles/UEF_beam_01.dds',\n"
        "  Blendmode = 3.00,\n"
        "}\n");
    REQUIRE(bp != nullptr);
    REQUIRE(bp->bp_class == EmitterClass::Beam);
    REQUIRE(bp->beam_blend == ParticleBlend_Add);
}
