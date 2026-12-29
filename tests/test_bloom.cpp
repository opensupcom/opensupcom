// The glow of frame.fx on real pixels, in its targets of 8 bits. What the map says of it is in
// test_map.cpp, and which materials glow in test_technique.cpp.
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "particle_stage.hpp"

#include "lua/lua_state.hpp"
#include "renderer/bloom.hpp"
#include "renderer/emitter_blueprint.hpp"
#include "renderer/pipeline_builder.hpp"
#include "renderer/shader_utils.hpp"

#include <cstdio>
#include <cstring>
#include <filesystem>
#include <string>
#include <vector>

using namespace osc;
using namespace osc::renderer;
using Catch::Approx;
using osc::test::GpuProbe;
using osc::test::ParticleStage;
using osc::test::Rgba;

TEST_CASE("one blur pass is frame.fx's seven taps times BlurScale",
          "[renderer][bloom][gpu]") {
    GpuProbe* gpu = GpuProbe::instance();
    if (!gpu) SKIP(GpuProbe::reason());
    // frame.fx: BlurKernel { -3 .. 3 }, BlurWeight.
    const f32 weight[7] = {0.102734f, 0.120985f, 0.176033f, 0.199471f,
                           0.176033f, 0.120985f, 0.102734f};
    constexpr int kWidth = 15;
    // A single lit texel, moved past the pixel: what comes out is the tap it
    // meets, and nothing outside the seven.
    const auto seen = [&](int lit, f32 scale) {
        GpuProbe::Draw draw;
        draw.vertex_glsl = shaders::bloom_bright_vert;
        draw.fragment_glsl = shaders::bloom_blur_frag;
        draw.state.set_depth_test(false, false)
            .set_cull_mode(VK_CULL_MODE_NONE, VK_FRONT_FACE_COUNTER_CLOCKWISE);
        GpuProbe::Resource input;
        input.texels.resize(kWidth);
        input.texels[static_cast<size_t>(lit)] = {1.0f, 0.5f, 0.0f, 1.0f};
        draw.sets = {{input}};
        const f32 push[3] = {1.0f / kWidth, 0.0f, scale};
        draw.push.resize(sizeof(push));
        std::memcpy(draw.push.data(), push, sizeof(push));
        draw.vertex_count = 3;
        return gpu->pixel(draw);
    };
    const f32 scale = bloom_settings({}).blur_scale;
    CHECK(scale == 1.5f);
    for (int lit = 0; lit < kWidth; ++lit) {
        const int tap = lit - kWidth / 2 + 3;
        const f32 expected = tap >= 0 && tap < 7 ? weight[tap] : 0.0f;
        INFO("tap " << tap);
        CHECK(seen(lit, 1.0f).r == Approx(expected).margin(1e-3));
        CHECK(seen(lit, scale).r == Approx(expected * scale).margin(1e-3));
        CHECK(seen(lit, scale).g == Approx(expected * scale / 2).margin(1e-3));
    }
    CHECK(bloom_settings({}).blur_count == 2);
}

TEST_CASE("light in the scene saturates, so what covers it can cover it",
          "[renderer][bloom][gpu]") {
    GpuProbe* gpu = GpuProbe::instance();
    if (!gpu) SKIP(GpuProbe::reason());
    ParticleStage stage(*gpu, 255); // texel (128, 64, 192), opaque

    lua::LuaState lua(lua::StandardLibraries::OsIo);
    EmitterBlueprintCache cache;
    const auto sprite = [&](u32 mode) {
        const auto path =
            (std::filesystem::temp_directory_path() /
             ("osc_788_" + std::to_string(mode) + ".bp")).string();
        FILE* file = std::fopen(path.c_str(), "w");
        REQUIRE(file != nullptr);
        std::fprintf(file,
                     "EmitterBlueprint { Lifetime = 1, Texture = '/t.dds', "
                     "RampTexture = '/ramp.dds', Blendmode = %u, "
                     "SortOrder = %u, EmitRateCurve = { Keys = { { x=0, y=1 } } "
                     "}, LifetimeCurve = { Keys = { { x=0, y=100 } } }, "
                     "StartSizeCurve = { Keys = { { x=0, y=9 } } }, "
                     "EndSizeCurve = { Keys = { { x=0, y=9 } } } }",
                     mode, mode == 1 ? 9u : 0u);
        std::fclose(file);
        const auto* blueprint = cache.get(path, lua.raw());
        REQUIRE(blueprint != nullptr);
        return blueprint;
    };
    const f32 light = 128 / 255.0f;
    const Rgba scene{0.8f, 0.0f, 0.0f, 0.0f};
    const auto after = [&](std::vector<u32> modes) {
        ParticleSystem system;
        for (const u32 mode : modes)
            system.seed_emitter_for_test(sprite(mode), 0, 0, 0);
        for (int tick = 0; tick < 25; ++tick) system.update(0.1f);
        REQUIRE(system.particle_count() == modes.size());
        return stage.over(system, scene).r;
    };
    CHECK(after({3}) == Approx(1.0f)); // _ADD: 0.8 + 0.5
    // Smoke, which is drawn last, takes its share of one, however much light was there.
    CHECK(after({3, 1}) == Approx(1.0f - light).margin(0.01));
    CHECK(after({3, 3, 3, 1}) == Approx(1.0f - light).margin(0.01));
}

TEST_CASE("a shader's negative colour takes no light from the scene",
          "[renderer][bloom][gpu]") {
    GpuProbe* gpu = GpuProbe::instance();
    if (!gpu) SKIP(GpuProbe::reason());
    // The shields give values above one, which such a target cuts off.
    VkShaderModule vert = compile_glsl(
        gpu->device(), shaders::bloom_bright_vert, "probe.vert", true);
    VkShaderModule frag = compile_glsl(gpu->device(), R"glsl(
#version 450
layout(location = 0) out vec4 outColor;
void main() { outColor = vec4(-0.6, 2.0, 0.4, 0.5); }
)glsl", "probe.frag", false);
    REQUIRE(vert);
    REQUIRE(frag);
    VkPipelineLayout layout = VK_NULL_HANDLE;
    const VkPipeline pipeline =
        PipelineBuilder()
            .set_shaders(vert, frag)
            .set_depth_test(false, false)
            .set_cull_mode(VK_CULL_MODE_NONE, VK_FRONT_FACE_COUNTER_CLOCKWISE)
            .set_blend(true)
            .build(gpu->device(), gpu->render_pass(), &layout);
    REQUIRE(pipeline);
    const auto out = gpu->pass({0.8f, 0.8f, 0.8f, 1}, [&](VkCommandBuffer c) {
        vkCmdBindPipeline(c, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
        vkCmdDraw(c, 3, 1, 0, 0);
    });
    CHECK(out.r == Approx(0.4f).margin(0.01)); // half of 0 over half of 0.8
    CHECK(out.g == Approx(0.9f).margin(0.01)); // half of 1
    CHECK(out.b == Approx(0.6f).margin(0.01));
    vkDestroyPipeline(gpu->device(), pipeline, nullptr);
    vkDestroyPipelineLayout(gpu->device(), layout, nullptr);
    vkDestroyShaderModule(gpu->device(), vert, nullptr);
    vkDestroyShaderModule(gpu->device(), frag, nullptr);
}
