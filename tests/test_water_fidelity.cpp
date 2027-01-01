#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "gpu_probe.hpp"
#include "mesh_probe.hpp"

#include "blueprints/technique_table.hpp"
#include "map/heightmap.hpp"
#include "renderer/shader_utils.hpp"
#include "renderer/pipeline_builder.hpp"
#include "renderer/unit_renderer.hpp"
#include "renderer/water_renderer.hpp"

#include <string>
#include <string_view>
#include <array>
#include <cmath>
#include <vector>

using Catch::Approx;
using osc::blueprints::STAGE_REFLECTION;
using osc::blueprints::find_technique;
using osc::renderer::MeshDrawGroup;
using osc::renderer::reflection_pass_admits;

TEST_CASE("retail water utility channels and Fresnel lookup are preserved",
          "[water][fidelity]") {
    const std::vector<osc::u8> foam{11};
    const std::vector<osc::u8> flatness{21};
    const std::vector<osc::u16> submerged(9, 5);
    const osc::map::Heightmap submerged_heightmap(2, 2, 1.0f, submerged);
    const auto utility = osc::renderer::WaterRenderer::build_utility_texture(
        foam, flatness, submerged_heightmap, 10.0f, 0.0f);

    // The water's table has, in the order of the bytes, flatness, depth, mask and foam. The
    // first and the last come from the map, and the other two are worked out: (10-5)/(10-0)*255
    // is 127.
    REQUIRE(utility == std::vector<osc::u8>{21, 127, 0, 11});

    auto shore = submerged;
    shore[2] = 12; // one of the four 2-ogrid corner probes is above water
    const osc::map::Heightmap shore_heightmap(2, 2, 1.0f, std::move(shore));
    REQUIRE(osc::renderer::WaterRenderer::build_utility_texture(
                foam, flatness, shore_heightmap, 10.0f, 0.0f) ==
            std::vector<osc::u8>{21, 127, 255, 11});

    REQUIRE(osc::renderer::WaterRenderer::build_utility_texture(
                std::vector<osc::u8>{}, flatness, submerged_heightmap,
                10.0f, 0.0f)
                .empty());

    constexpr osc::f32 kBias = 0.1f;
    constexpr osc::f32 kPower = 1.5f;
    constexpr osc::f32 kShininess = 50.0f;
    constexpr osc::f32 kSunReflection = 5.0f;
    const auto lut = osc::renderer::WaterRenderer::build_fresnel_lut(
        kBias, kPower, kShininess, kSunReflection);
    REQUIRE(lut.size() == 128u * 128u * 2u);

    const auto texel = [&lut](size_t x, size_t y, size_t channel) {
        return lut[(y * 128u + x) * 2u + channel];
    };
    // By depth across and by the angle to the light down. The first number is how much is
    // mirrored, and the second the sun's glint.
    REQUIRE(texel(0, 0, 0) == Approx(1.0f));
    REQUIRE(texel(0, 0, 1) == Approx(0.0f));
    REQUIRE(texel(127, 127, 0) == Approx(kBias));
    REQUIRE(texel(127, 127, 1) ==
            Approx(kBias * kSunReflection));

    // Two corners that differ if the axes have changed places.
    REQUIRE(texel(127, 0, 0) == Approx(1.0f));
    REQUIRE(texel(0, 127, 0) == Approx(0.0f));
}

TEST_CASE("water animation uses retail tick plus presentation fraction",
          "[water][animation]") {
    using osc::renderer::WaterRenderer;

    CHECK(WaterRenderer::animation_time(0, 0.0f) == 0.0f);
    CHECK(WaterRenderer::animation_time(29, 0.5f) == 29.5f);
    CHECK(WaterRenderer::animation_time(29, -0.25f) == 29.0f);
    CHECK(WaterRenderer::animation_time(29, 1.25f) == 30.0f);
}

TEST_CASE("retail shoreline covers every non-ambiguous mixed cell",
          "[water][shoreline]") {
    using osc::renderer::WaterRenderer;
    constexpr std::array<osc::u32, 16> expected_triangles{
        0, 3, 3, 2, 3, 2, 0, 1, 3, 0, 2, 1, 2, 1, 1, 0};
    osc::u32 mixed = 0;
    osc::u32 ambiguous = 0;
    osc::u32 triangles = 0;
    for (osc::u32 code = 0; code < 16; ++code) {
        std::vector<osc::u16> heights(9, 0);
        heights[0] = (code & 1) ? 20 : 0; // A (0,0)
        heights[2] = (code & 2) ? 20 : 0; // B (2,0)
        heights[6] = (code & 4) ? 20 : 0; // C (0,2)
        heights[8] = (code & 8) ? 20 : 0; // D (2,2)
        const osc::map::Heightmap hm(2, 2, 1.0f, std::move(heights));
        WaterRenderer::ShorelineCensus census{};
        const auto vertices =
            WaterRenderer::build_shoreline_geometry(hm, 10.0f, &census);
        INFO("marching-square case=" << code);
        REQUIRE(census.cells == 1);
        REQUIRE(census.triangles == expected_triangles[code]);
        REQUIRE(vertices.size() == expected_triangles[code] * 3);
        for (const auto& vertex : vertices) {
            CHECK(vertex.y == Approx(10.0f));
            CHECK(vertex.depth == Approx(0.0f));
            CHECK(vertex.x >= -0.1001f);
            CHECK(vertex.x <= 2.1001f);
            CHECK(vertex.z >= -0.1001f);
            CHECK(vertex.z <= 2.1001f);
        }
        mixed += census.mixed;
        ambiguous += census.ambiguous_diagonal;
        triangles += census.triangles;
    }
    // All sixteen ways in which the shore can cross a cell. Two have no shore on purpose, and
    // twelve give two triangles each.
    CHECK(mixed == 14);
    CHECK(ambiguous == 2);
    CHECK(triangles == 24);
}

TEST_CASE("high-fidelity water shaders bind the recovered retail inputs",
          "[water][fidelity][shader]") {
    std::string error;
    REQUIRE(osc::renderer::validate_glsl(
        osc::renderer::shaders::water_vert, "water_vert", true, error));
    INFO(error);
    error.clear();
    REQUIRE(osc::renderer::validate_glsl(
        osc::renderer::shaders::water_frag, "water_frag", false, error));
    INFO(error);
    error.clear();
    REQUIRE(osc::renderer::validate_glsl(
        osc::renderer::shaders::water_mask_frag,
        "water_mask_frag", false, error));
    INFO(error);
    error.clear();
    REQUIRE(osc::renderer::validate_glsl(
        osc::renderer::shaders::shoreline_mask_frag,
        "shoreline_mask_frag", false, error));
    INFO(error);

    const std::string_view fragment = osc::renderer::shaders::water_frag;
    // All four textures are really used.
    REQUIRE(fragment.find("sampler2D fresnelLookup") !=
            std::string_view::npos);
    REQUIRE(fragment.find("sampler2D refractionMap") !=
            std::string_view::npos);
    REQUIRE(fragment.find("sampler2D reflectionTexture") !=
            std::string_view::npos);
    REQUIRE(fragment.find("samplerCube skyMap") != std::string_view::npos);
    REQUIRE(fragment.find("shallowRefract") == std::string_view::npos);
    REQUIRE(fragment.find("caustic1") == std::string_view::npos);
    REQUIRE(fragment.find("sparkle") == std::string_view::npos);

    const std::string_view shoreline =
        osc::renderer::shaders::shoreline_mask_frag;
    REQUIRE(shoreline.find("outColor = vec4(0.0)") !=
            std::string_view::npos);

    error.clear();
    REQUIRE(osc::renderer::validate_glsl(
        osc::renderer::shaders::terrain_frag,
        "terrain_frag", false, error));
    INFO(error);
    const std::string_view terrain = osc::renderer::shaders::terrain_frag;
    // The colour of the ground under water goes by the table's depth, and not by the height of
    // the mesh.
    REQUIRE(terrain.find("texture2D terrainWaterUtilityImage") !=
            std::string_view::npos);
    REQUIRE(terrain.find("sampler2D(terrainWaterUtilityImage, terrainClampSampler)") !=
            std::string_view::npos);
    REQUIRE(terrain.find("terrainClampSampler), onMap).g") !=
            std::string_view::npos);
}

TEST_CASE("the water reflection pass admits a unit mesh group",
          "[water][fidelity][reflection]") {
    // Only units are drawn for the reflection, and only those whose technique says so
    // (STAGE_REFLECTION).

    // As the table has it for a unit.
    const auto* unit_technique = find_technique("Unit");
    REQUIRE(unit_technique != nullptr);
    REQUIRE((unit_technique->render_stage & STAGE_REFLECTION));

    // The pointer is not used, only compared.
    const auto sentinel_mesh = reinterpret_cast<const osc::renderer::GPUMesh*>(0x1);

    MeshDrawGroup unit_on_water{};
    unit_on_water.mesh = sentinel_mesh;
    unit_on_water.instance_count = 1;
    unit_on_water.render_stage = unit_technique->render_stage;
    CHECK(reflection_pass_admits(unit_on_water));

    // Without the bit it is not drawn.
    MeshDrawGroup non_reflecting = unit_on_water;
    non_reflecting.render_stage =
        static_cast<osc::u8>(unit_technique->render_stage & ~STAGE_REFLECTION);
    CHECK_FALSE(reflection_pass_admits(non_reflecting));

    // Nor without a mesh, or without a unit.
    MeshDrawGroup no_mesh = unit_on_water;
    no_mesh.mesh = nullptr;
    CHECK_FALSE(reflection_pass_admits(no_mesh));

    MeshDrawGroup no_instances = unit_on_water;
    no_instances.instance_count = 0;
    CHECK_FALSE(reflection_pass_admits(no_instances));

    // Nor when none is left in the picture.
    MeshDrawGroup empty_but_reflective = unit_on_water;
    empty_but_reflective.instance_count = 0;
    CHECK_FALSE(reflection_pass_admits(empty_but_reflective));
}

TEST_CASE("the water weighs the mirrored unit by the alpha it was drawn with",
          "[water][fidelity][reflection]") {
    const std::string_view water = osc::renderer::shaders::water_frag;
    REQUIRE(water.find("pc.waterParams.w * units.a") !=
            std::string_view::npos);
}

// The colours of the shield are cut off by the target, see test_bloom.cpp.

TEST_CASE("UEF surface blends the authored glow channel, not replaces it",
          "[renderer][shield]") {
    const auto* technique = find_technique("ShieldUEF");
    REQUIRE(technique != nullptr);
    const auto state = osc::renderer::mesh_pass_pipeline(technique->passes[0])
                           .color_blend_attachment();
    REQUIRE(state.blendEnable == VK_TRUE);
    CHECK(state.colorWriteMask == 0xFu);
    CHECK(state.colorBlendOp == VK_BLEND_OP_ADD);
    CHECK(state.alphaBlendOp == VK_BLEND_OP_ADD);
    REQUIRE(state.srcColorBlendFactor == VK_BLEND_FACTOR_SRC_ALPHA);
    REQUIRE(state.dstColorBlendFactor == VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA);
    REQUIRE(state.srcAlphaBlendFactor == state.srcColorBlendFactor);
    REQUIRE(state.dstAlphaBlendFactor == state.dstColorBlendFactor);

    // The alpha is mixed as well: Asrc^2 + Adst*(1-Asrc). So what glows behind a shield still
    // glows.
    const auto alpha = [](float source, float background) {
        return source * source + background * (1.0f - source);
    };
    CHECK(alpha(0.2f, 0.01f) == Approx(0.048f));
    CHECK(alpha(0.2f, 0.8f) == Approx(0.68f));
    CHECK(alpha(0.0f, 0.8f) == Approx(0.8f));
    CHECK(alpha(1.0f, 0.01f) == Approx(1.0f));

    // The others stay as they are.
    const auto ordinary = osc::renderer::PipelineBuilder().set_blend(true)
                              .color_blend_attachment();
    CHECK(ordinary.srcAlphaBlendFactor == VK_BLEND_FACTOR_ONE);
    CHECK(ordinary.dstAlphaBlendFactor == VK_BLEND_FACTOR_ZERO);
    const auto additive = osc::renderer::PipelineBuilder().set_blend_additive(true)
                              .color_blend_attachment();
    CHECK(additive.srcAlphaBlendFactor == VK_BLEND_FACTOR_ONE);
    CHECK(additive.dstAlphaBlendFactor == VK_BLEND_FACTOR_ONE);
}

TEST_CASE("The water below High is a tint by its depth, and the crests of the waves on it",
          "[renderer][shader][gpu][water]") {
    using osc::test::GpuProbe;
    using osc::test::Rgba;
    using Kind = GpuProbe::Resource::Kind;
    GpuProbe* gpu = GpuProbe::instance();
    if (!gpu) SKIP(GpuProbe::reason());

    const auto pixel = [&](float depth, float wave, bool vanilla, Rgba ground) {
        std::array<float, 64> scene{};
        scene[0] = scene[9] = scene[15] = 1.0f; // x and z of the world are those of the target
        scene[59] = vanilla ? 1.0f : 0.0f;
        const std::array<float, 32> constants{};
        const std::array<float, 12> triangle{-3, 0, -3, 0, 3, 0, -3, 0, 0, 0, 5, 0};
        const Rgba crest{0, 0, 0, wave};
        GpuProbe::Draw draw;
        draw.vertex_glsl = osc::renderer::shaders::water_vert;
        draw.fragment_glsl = osc::renderer::shaders::plain_water_frag;
        draw.state.set_depth_test(false, false)
            .set_blend_factors(VK_BLEND_FACTOR_ONE, VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA)
            .set_cull_mode(VK_CULL_MODE_NONE, VK_FRONT_FACE_COUNTER_CLOCKWISE);
        draw.bindings = {{0, 16, VK_VERTEX_INPUT_RATE_VERTEX}};
        draw.attributes = {{0, 0, VK_FORMAT_R32G32B32_SFLOAT, 0}};
        draw.vertex_buffers = {osc::test::bytes_of(triangle.data(), triangle.size())};
        GpuProbe::Set pictures;
        for (osc::u32 i = 0; i < 4; ++i) pictures.push_back({i, Kind::Texture, {crest}, {}});
        pictures.push_back({4, Kind::Texture, {{0, depth, 0, 0}}, {}});
        draw.sets = {{{0, Kind::Uniform, {}, osc::test::bytes_of(scene.data(), scene.size())}}, pictures};
        draw.push = osc::test::bytes_of(constants.data(), constants.size());
        draw.vertex_count = 3;
        draw.destination = ground;
        return gpu->pixel(draw);
    };
    const Rgba black{0, 0, 0, 1};
    for (const bool vanilla : {true, false}) {
        INFO((vanilla ? "the original's" : "FAF's"));
        // Four waves that are a quarter each lie at the threshold: no crest.
        const float shallow = pixel(0.05f, 0.25f, vanilla, black).b;
        const float deeper = pixel(0.25f, 0.25f, vanilla, black).b;
        const float deep = pixel(1.0f, 0.25f, vanilla, black).b;
        CHECK(shallow < deeper);
        CHECK(deeper < deep);
        // The ground is always seen through the original's, and nothing through FAF's deep water.
        const float through = pixel(1.0f, 0.25f, vanilla, {1, 1, 1, 1}).r - pixel(1.0f, 0.25f, vanilla, black).r;
        CHECK(through == Approx(vanilla ? 0.7f : 0.0f).margin(0.01));
        // Half a wave above it, half white; a whole one, white.
        const float half = pixel(1.0f, 0.375f, vanilla, black).r;
        CHECK(half == Approx(0.5f + 0.5f * pixel(1.0f, 0.25f, vanilla, black).r).margin(0.01));
        CHECK(pixel(0.0f, 0.5f, vanilla, black).g == Approx(1.0f).margin(0.01));
    }
}
