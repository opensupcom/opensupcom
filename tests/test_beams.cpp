#include <catch2/catch_test_macros.hpp>
#include <catch2/catch_approx.hpp>
#include "renderer/beam_renderer.hpp"
#include "renderer/render_transform.hpp"
#include "renderer/shader_utils.hpp"
#include "sim/sim_state.hpp"
#include "map/terrain.hpp"
#include "map/visibility_grid.hpp"
#include "lua/lua_state.hpp"
#include <filesystem>
#include <fstream>

using namespace osc;
using namespace osc::renderer;
using Catch::Approx;

namespace {
struct BlueprintFile {
    std::string path;
    BlueprintFile(const char* name, const char* body)
        : path((std::filesystem::temp_directory_path() / name).string()) {
        std::ofstream stream(path);
        stream << body;
        REQUIRE(stream.good());
    }
    ~BlueprintFile() { std::filesystem::remove(path); }
};
}

TEST_CASE("TBeam parses native defaults and its distinct field schema", "[beam]") {
    lua::LuaState lua(lua::StandardLibraries::OsIo);
    EmitterBlueprintCache cache;
    BlueprintFile defaults("osc_732_defaults.bp", "BeamBlueprint {} ");
    const auto* bp = cache.get(defaults.path, lua.raw());
    REQUIRE(bp);
    CHECK(bp->bp_class == EmitterClass::Beam);
    // 10 is the length (exe 0x00515a0d, 0x00516694) and 1 the width (0x00515a1f).
    CHECK(bp->beam_length == 10);
    CHECK(bp->beam_thickness == 1);
    CHECK(bp->beam_repeat_rate == 0);
    CHECK(bp->beam_blend == 3);
    CHECK(bp->lod_cutoff == 200);
    CHECK(bp->beam_start_color == std::array<f32,4>{1,1,1,0});
    CHECK(bp->beam_end_color == bp->beam_start_color);
    BlueprintFile authored("osc_732_authored.bp",
        "BeamBlueprint { TextureName='/textures/beam.dds', Thickness=0.35, "
        "Length=8, RepeatRate=0.25, TextureRepeatRate=7, UShift=2, VShift=-3, "
        "Blendmode=2, LODCutoff=180, StartColor={x=1,y=0.5,z=0.25,w=0}, "
        "EndColor={x=0.1,y=0.2,z=0.3,w=0.4} }");
    bp = cache.get(authored.path, lua.raw());
    REQUIRE(bp);
    CHECK(bp->texture_path == "/textures/beam.dds");
    CHECK(bp->beam_thickness == Approx(.35));
    CHECK(bp->beam_length == 8);
    CHECK(bp->beam_repeat_rate == .25f);
    CHECK(bp->beam_u_shift == 2);
    CHECK(bp->beam_v_shift == -3);
    CHECK(bp->beam_blend == 2);
    CHECK(bp->beam_start_color == std::array<f32,4>{1,.5,.25,0});
    CHECK(bp->beam_end_color == std::array<f32,4>{.1,.2,.3,.4});
}

TEST_CASE("TBeam emits world half-width endpoint colors and length-based UVs", "[beam]") {
    EmitterBlueprintData bp;
    bp.beam_repeat_rate = .25f;
    bp.beam_u_shift = 2;
    bp.beam_v_shift = -3;
    bp.beam_start_color = {1,0,0,0};
    bp.beam_end_color = {0,1,0,.5};
    const auto vertices = beam_vertices({2,3,4}, {2,3,12}, bp, .35f);
    REQUIRE(vertices.size() == 6);
    CHECK(vertices[0].position.z == 4);
    CHECK(vertices[1].position.z == 12);
    CHECK(vertices[0].direction.z == -1);
    CHECK(vertices[2].direction.z == 1);
    for (const auto& v : vertices) CHECK(v.half_width == Approx(.35));
    CHECK(vertices[0].color == bp.beam_start_color);
    CHECK(vertices[1].color == bp.beam_end_color);
    // U is 1 at the far end and 0 at the near one (Moho 0x1008b32a, 0x1008b4e0).
    CHECK(vertices[0].uv_scroll == std::array<f32,4>{1,0,2,-3});
    CHECK(vertices[1].uv_scroll == std::array<f32,4>{1,2,2,-3});
    CHECK(vertices[2].uv_scroll == std::array<f32,4>{0,0,2,-3});
    bp.beam_repeat_rate = 0;
    CHECK(beam_vertices({2,3,4}, {2,3,12}, bp, 1)[1].uv_scroll[1] == 1);
}

TEST_CASE("TBeam has five native RGBA blend modes including alpha-zero additive", "[beam]") {
    const VkBlendFactor src[] = {VK_BLEND_FACTOR_SRC_ALPHA, VK_BLEND_FACTOR_ZERO,
        VK_BLEND_FACTOR_ONE_MINUS_DST_COLOR, VK_BLEND_FACTOR_ONE, VK_BLEND_FACTOR_ONE};
    const VkBlendFactor dst[] = {VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA,
        VK_BLEND_FACTOR_ONE_MINUS_SRC_COLOR, VK_BLEND_FACTOR_ONE_MINUS_SRC_COLOR,
        VK_BLEND_FACTOR_ONE, VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA};
    for (u32 mode = 0; mode < 5; ++mode) {
        INFO("native mode " << mode);
        const auto state = beam_pipeline(mode).color_blend_attachment();
        CHECK(state.blendEnable);
        CHECK(state.srcColorBlendFactor == src[mode]);
        CHECK(state.dstColorBlendFactor == dst[mode]);
        CHECK(state.srcAlphaBlendFactor == src[mode]);
        CHECK(state.dstAlphaBlendFactor == dst[mode]);
        CHECK(state.colorBlendOp == VK_BLEND_OP_ADD);
    }
    CHECK_THROWS_AS(beam_pipeline(5), std::invalid_argument);
    // With an alpha of 0 it still shines, because it is added.
    CHECK(std::string(shaders::beam_frag).find("discard") == std::string::npos);
}

TEST_CASE("beam collector preserves endpoint FOW destruction and sim digest", "[beam][fow]") {
    lua::LuaState lua(lua::StandardLibraries::OsIo);
    sim::SimState state(lua.raw(), nullptr);
    state.set_terrain(std::make_unique<map::Terrain>(
        map::Heightmap(256,256,.1f,std::vector<u16>(257*257,0)),0,false));
    state.build_visibility_grid();
    auto* vis = state.visibility_grid();
    REQUIRE(vis);
    vis->paint_circle(0,64,64,12,map::VisFlag::Vision);
    auto entity = [&](i32 army, f32 x) {
        auto e = std::make_unique<sim::Entity>();
        e->set_army(army);
        e->set_position({x,4,x});
        return state.entity_registry().register_entity(std::move(e));
    };
    const auto source = entity(0,64), visible = entity(1,68), hidden = entity(1,180);
    BlueprintFile file("osc_732_collect.bp", "BeamBlueprint { TextureName='beam.dds', Thickness=.5 }");
    EmitterBlueprintCache cache;
    auto beam = [&](u32 target) {
        auto* fx = state.effect_registry().create();
        fx->set_type(sim::EffectType::BEAM_ENTITY_TO_ENTITY);
        fx->set_entity_id(source);
        fx->set_target_entity_id(target);
        fx->set_bone_index(-2);
        fx->set_target_bone_index(-2);
        fx->set_blueprint_path(file.path);
        return fx;
    };
    auto* admitted = beam(visible);
    beam(hidden);
    auto* dead = beam(visible);
    dead->mark_destroyed();
    beam(900000); // destroyed/absent endpoint is not a world-origin beam
    const auto before = state.compute_sync_digest().aggregate();
    BeamStats stats;
    RenderTransformInterpolator transforms;
    auto draws = collect_beams(state,cache,lua.raw(),&transforms,vis,0,stats);
    REQUIRE(stats.matched == 3);
    CHECK(stats.hidden == 1);
    CHECK(stats.orphaned == 1);
    REQUIRE(draws.size() == 1);
    CHECK(draws[0].vertices[0].half_width == .5f);
    CHECK(state.compute_sync_digest().aggregate() == before);
    admitted->set_param("THICKNESS",0); // presence matters; zero is not default .5
    CHECK(collect_beams(state,cache,lua.raw(),nullptr,vis,0,stats).empty());
    CHECK(stats.invalid == 1);
    admitted->mark_destroyed();
    CHECK(collect_beams(state,cache,lua.raw(),nullptr,vis,0,stats).empty());
    CHECK(stats.matched == 2);
}
