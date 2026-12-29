#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "mesh_probe.hpp"
#include "renderer/shader_utils.hpp"

#include <array>
#include <algorithm>
#include <cmath>
#include <string>
#include <string_view>
#include <vector>

using Catch::Approx;
using osc::f32;
using osc::u32;
using osc::test::GpuProbe;
using osc::test::Rgba;

TEST_CASE("recovered static decal shaders compile",
          "[renderer][decal]") {
    using osc::renderer::shaders::decal_frag;
    using osc::renderer::shaders::decal_glow_frag;
    using osc::renderer::shaders::decal_glow_mask_frag;
    using osc::renderer::shaders::decal_vert;
    using osc::renderer::shaders::decal_water_albedo_frag;

    struct Shader {
        const char* source;
        const char* name;
        bool vertex;
    };
    const std::array shaders{
        Shader{decal_vert, "decal.vert", true},
        Shader{decal_frag, "decal.frag", false},
        Shader{decal_water_albedo_frag, "decal_water_albedo.frag", false},
        Shader{decal_glow_frag, "decal_glow.frag", false},
        Shader{decal_glow_mask_frag, "decal_glow_mask.frag", false},
    };
    for (const auto& shader : shaders) {
        std::string error;
        const bool valid = osc::renderer::validate_glsl(
            shader.source, shader.name, shader.vertex, error);
        INFO(shader.name);
        INFO(error);
        REQUIRE(valid);
    }
}

namespace {

/// One pixel of a mark on level ground, seen from straight above with the sun
/// overhead, so that the ground mirrors the sun into the eye.
struct Mark {
    const char* program = osc::renderer::shaders::decal_frag;
    Rgba paint{0.4f, 0.4f, 0.4f, 1}, mask{1, 1, 1, 1}, second{0, 0, 0, 0};
    Rgba ramp{0, 0, 0, 0};       ///< the colour of the water over it
    f32 shadow = 1;              ///< 0 where something stands in the light
    f32 fade = 1;                ///< the mark's own alpha
    f32 multiplier = 1;
    bool water = false;
};
constexpr f32 UNTOUCHED = -7;    // what a discarded pixel leaves

Rgba mark_pixel(GpuProbe& gpu, const Mark& mark) {
    using Kind = GpuProbe::Resource::Kind;
    using Resource = GpuProbe::Resource;
    static const char* const vertex = R"(#version 450
layout(location = 0) out vec2 uv;
layout(location = 1) out vec3 at;
void main() {
    uv = vec2(0.5);
    at = vec3(8.0, 0.0, 8.0);
    gl_Position = vec4(vec2((gl_VertexIndex << 1) & 2, gl_VertexIndex & 2) * 2.0 - 1.0, 0.0, 1.0);
})";
    std::array<f32, 64> scene{};
    const auto vec4 = [&](size_t at, f32 x, f32 y, f32 z, f32 w) {
        scene[at] = x; scene[at + 1] = y; scene[at + 2] = z; scene[at + 3] = w;
    };
    vec4(16, 8, 50, 8, 0);
    vec4(20, 0, 1, 0, mark.multiplier);
    vec4(24, 0.6f, 0.6f, 0.6f, 0);
    vec4(28, 0.2f, 0.2f, 0.2f, 0);
    vec4(40, 0, 0, mark.water ? 1.0f : 0.0f, 0);
    vec4(52, 0.5f, 0.25f, 0.25f, 0.8f);
    std::array<f32, 20> light{};
    light[15] = 1; // the middle of the mask, whatever the place
    const auto picture = [](u32 binding, Rgba texel, Kind kind = Kind::Texture) {
        return Resource{binding, kind, {texel}, {}};
    };
    GpuProbe::Draw draw;
    draw.vertex_glsl = vertex;
    draw.fragment_glsl = mark.program;
    draw.state.set_depth_test(false, false)
        .set_cull_mode(VK_CULL_MODE_NONE, VK_FRONT_FACE_COUNTER_CLOCKWISE);
    draw.sets = {
        {picture(0, mark.paint)}, {picture(0, mark.mask)}, {picture(0, mark.second)},
        {picture(23, mark.ramp, Kind::Image), picture(24, {0, 0.5f, 0, 0}, Kind::Image),
         picture(25, {0.5f, 1, 0.5f, 0}, Kind::Image), {26, Kind::Sampler, {}, {}},
         {27, Kind::Sampler, {}, {}}, {28, Kind::Sampler, {}, {}}},
        {picture(0, {}), {1, Kind::Uniform, {}, osc::test::bytes_of(light.data(), 20)},
         picture(2, {mark.shadow, 0, 0, 0}), picture(3, {})},
        {{0, Kind::Uniform, {}, osc::test::bytes_of(scene.data(), scene.size())}}};
    const struct { u32 type; f32 fade, width, height; } push{1, mark.fade, 16, 16};
    draw.push = osc::test::bytes_of(&push, 1);
    draw.vertex_count = 3;
    draw.destination = {UNTOUCHED, UNTOUCHED, UNTOUCHED, UNTOUCHED};
    return gpu.pixel(draw);
}

} // namespace

TEST_CASE("a mark is lit like the ground, and shines by its second picture's alpha",
          "[renderer][decal][shader][gpu]") {
    GpuProbe* gpu = GpuProbe::instance();
    if (!gpu) SKIP(GpuProbe::reason());
    const Mark plain;
    const Rgba lit = mark_pixel(*gpu, plain);
    CHECK(lit.r == Approx(0.4f * 0.8f).margin(1e-3));
    CHECK(lit.a == Approx(1.0f));

    Mark shaded = plain;
    shaded.shadow = 0;
    CHECK(mark_pixel(*gpu, shaded).r == Approx(0.4f * 0.2f).margin(1e-3));

    Mark shining = plain;
    shining.second = {1, 1, 1, 0}; // a map of normals by its name: no matter
    CHECK(mark_pixel(*gpu, shining).r == Approx(lit.r).margin(1e-3));
    shining.second = {0, 0, 0, 1};
    const Rgba bright = mark_pixel(*gpu, shining);
    CHECK(bright.r > lit.r + 0.1f);
    CHECK(bright.r > bright.g + 0.05f); // in the map's colour for it

    Mark drowned = plain;
    drowned.ramp = {0.1f, 0.2f, 0.9f, 1};
    CHECK(mark_pixel(*gpu, drowned).b == Approx(lit.b).margin(1e-3));
    drowned.water = true;
    CHECK(mark_pixel(*gpu, drowned).b == Approx(0.9f).margin(1e-3));
}

TEST_CASE("a mark is as clear as its picture, its mask and its own alpha say",
          "[renderer][decal][shader][gpu]") {
    GpuProbe* gpu = GpuProbe::instance();
    if (!gpu) SKIP(GpuProbe::reason());
    Mark mark;
    mark.paint.a = 0.5f;
    mark.mask = {0, 0, 0, 0.8f}; // the alpha of the mask counts
    mark.fade = 0.5f;
    CHECK(mark_pixel(*gpu, mark).a == Approx(0.2f).margin(1e-3));
    mark.fade = 0.02f;
    CHECK(mark_pixel(*gpu, mark).a == UNTOUCHED);
}

TEST_CASE("the marks on water, those that glow and those that cover glow",
          "[renderer][decal][shader][gpu]") {
    GpuProbe* gpu = GpuProbe::instance();
    if (!gpu) SKIP(GpuProbe::reason());
    namespace shaders = osc::renderer::shaders;
    Mark mark;
    mark.multiplier = 1.5f;
    mark.mask = {0.96f, 0, 0, 0}; // the red of the mask counts for all three

    // On water: the map's multiplier and nothing else, also in the shadow.
    mark.program = shaders::decal_water_albedo_frag;
    CHECK(mark_pixel(*gpu, mark).r == Approx(0.4f * 1.5f).margin(1e-3));
    mark.shadow = 0;
    CHECK(mark_pixel(*gpu, mark).r == Approx(0.4f * 1.5f).margin(1e-3));
    CHECK(mark_pixel(*gpu, mark).a == Approx(0.96f).margin(1e-3));

    // What glows adds a quarter of its alpha to the picture's.
    mark.program = shaders::decal_glow_frag;
    CHECK(mark_pixel(*gpu, mark).a == Approx(0.24f).margin(1e-3));

    // What covers it is as bright in the shadow, has the alpha of ground that
    // does not glow, and has no soft edge.
    mark.program = shaders::decal_glow_mask_frag;
    const Rgba dark = mark_pixel(*gpu, mark);
    CHECK(dark.a == Approx(0.01f).margin(1e-4));
    mark.shadow = 1;
    CHECK(mark_pixel(*gpu, mark).r == Approx(dark.r));
    mark.mask.r = 0.85f;
    CHECK(mark_pixel(*gpu, mark).a == UNTOUCHED);
}

TEST_CASE("CopyGlowingStuff uses destination alpha, not bright RGB",
          "[renderer][bloom]") {
    const std::string_view source =
        osc::renderer::shaders::bloom_bright_frag;
    CHECK(source.find("scene.a - 0.02") != std::string_view::npos);
    CHECK(source.find("pc.glowCopyScale") != std::string_view::npos);
    CHECK(source.find("pc.glowCopyAdd") != std::string_view::npos);
    CHECK(source.find("outColor = scene * glow") != std::string_view::npos);
    CHECK(source.find("color - vec3") == std::string_view::npos);

    std::string error;
    CHECK(osc::renderer::validate_glsl(
        source.data(), "bloom_bright.frag", false, error));
    INFO(error);
}

TEST_CASE("alpha glow spreads while equal bright RGB cannot substitute",
          "[renderer][bloom]") {
    constexpr int side = 17;
    // frame.fx's half kernel; test_bloom.cpp holds the shader to it.
    constexpr float weights[4] = {0.199471f, 0.176033f, 0.120985f, 0.102734f};
    auto at = [](int x, int y) { return y * side + x; };
    std::vector<float> extracted(side * side, 0.0f);

    // Both as bright, but only the left one writes an alpha, by which it glows.
    const float rgb = 0.8f;
    const float alpha_glow = std::clamp((0.50f - 0.02f) * 2.0f + 0.08f,
                                        0.0f, 1.0f);
    const float rgb_only = std::clamp((0.00f - 0.02f) * 2.0f + 0.08f,
                                      0.0f, 1.0f);
    extracted[at(4, 8)] = rgb * alpha_glow;
    extracted[at(12, 8)] = rgb * rgb_only;

    auto blur = [&](const std::vector<float>& input, bool horizontal) {
        std::vector<float> output(side * side, 0.0f);
        for (int y = 0; y < side; ++y) {
            for (int x = 0; x < side; ++x) {
                float value = input[at(x, y)] * weights[0];
                for (int i = 1; i < 4; ++i) {
                    const int x0 = std::clamp(x - (horizontal ? i : 0),
                                              0, side - 1);
                    const int x1 = std::clamp(x + (horizontal ? i : 0),
                                              0, side - 1);
                    const int y0 = std::clamp(y - (horizontal ? 0 : i),
                                              0, side - 1);
                    const int y1 = std::clamp(y + (horizontal ? 0 : i),
                                              0, side - 1);
                    value += (input[at(x0, y0)] + input[at(x1, y1)])
                           * weights[i];
                }
                output[at(x, y)] = value;
            }
        }
        return output;
    };
    const auto spread = blur(blur(extracted, true), false);
    const float alpha_halo = spread[at(4, 10)];
    const float rgb_halo = spread[at(12, 10)];

    CHECK(alpha_halo > 0.0f); // contribution exists away from source pixel
    CHECK(alpha_halo > rgb_halo * 20.0f);
    CHECK(alpha_glow == 1.0f);
    CHECK(std::abs(rgb_only - 0.04f) < 1.0e-6f);
}
