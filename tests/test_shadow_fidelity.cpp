#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "mesh_probe.hpp"
#include "renderer/shader_utils.hpp"

#include <array>
#include <string>
#include <string_view>
#include <vector>

using Catch::Approx;
using osc::test::GpuProbe;
using osc::test::MeshShot;
using osc::test::Rgba;

TEST_CASE("shadow shaders preserve retail depth and mask contracts",
          "[renderer][shadow]") {
    using namespace osc::renderer;
    std::string error;
    REQUIRE(validate_glsl(shaders::shadow_frag, "shadow.frag", false, error));
    INFO(error);
    error.clear();
    REQUIRE(validate_glsl(shaders::shadow_occluder_frag,
                          "shadow_occluder.frag", false, error));
    INFO(error);
    error.clear();
    REQUIRE(validate_glsl(shaders::shadow_blur_vert,
                          "shadow_blur.vert", true, error));
    INFO(error);
    error.clear();
    REQUIRE(validate_glsl(shaders::shadow_blur_frag,
                          "shadow_blur.frag", false, error));
    INFO(error);

    const std::string_view terrain = shaders::terrain_frag;
    const std::string_view terrain_depth = shaders::shadow_frag;
    const std::string_view occluder_depth = shaders::shadow_occluder_frag;

    REQUIRE(terrain_depth.find("outMask = 1.0") != std::string_view::npos);
    REQUIRE(occluder_depth.find("outMask = 0.0") != std::string_view::npos);
    REQUIRE(terrain.find("sampler2D shadowMaskBlurred") !=
            std::string_view::npos);
    REQUIRE(terrain.find("textureLod(shadowMaskBlurred, uv, 0.0).r") !=
            std::string_view::npos);
}

TEST_CASE("The mask of the shadows is blurred by sixteenths",
          "[renderer][shader][gpu][shadow]") {
    GpuProbe* gpu = GpuProbe::instance();
    if (!gpu) SKIP(GpuProbe::reason());
    // One lit texel in the dark: how much of it arrives in the middle?
    const auto weight = [&](bool down, osc::u32 across_the_picture, osc::u32 where) {
        GpuProbe::Draw draw;
        draw.vertex_glsl = osc::renderer::shaders::shadow_blur_vert;
        draw.fragment_glsl = osc::renderer::shaders::shadow_blur_frag;
        draw.state.set_depth_test(false, false)
            .set_cull_mode(VK_CULL_MODE_NONE, VK_FRONT_FACE_COUNTER_CLOCKWISE);
        std::vector<Rgba> texels(across_the_picture);
        texels[where] = {1, 1, 1, 1};
        draw.sets = {{{0, GpuProbe::Resource::Kind::Texture, texels, {},
                       down ? across_the_picture : 1u}}};
        const osc::u32 push = down;
        draw.push = {reinterpret_cast<const osc::u8*>(&push),
                     reinterpret_cast<const osc::u8*>(&push + 1)};
        draw.vertex_count = 3;
        return gpu->pixel(draw).r * 16.0f;
    };
    // Across, five whole texels. Down, from the edge between two, where the renderer's sampler
    // gives the mean of both.
    const std::array<float, 5> across{1, 4, 6, 4, 1};
    const std::array<float, 4> down{2, 6, 6, 2};
    for (osc::u32 i = 0; i < across.size(); ++i) CHECK(weight(false, 5, i) == Approx(across[i]).margin(0.01));
    for (osc::u32 i = 0; i < down.size(); ++i) CHECK(weight(true, 4, i) == Approx(down[i]).margin(0.01));
}

TEST_CASE("A mesh is shaded by the depths the light saw round its place",
          "[renderer][shader][gpu][shadow]") {
    GpuProbe* gpu = GpuProbe::instance();
    if (!gpu) SKIP(GpuProbe::reason());
    MeshShot shot;
    shot.material = osc::blueprints::MeshMaterial::Unit;
    shot.ambience = {0, 0, 0, 0};
    const float bright = mesh_pixel(*gpu, shot).r;
    REQUIRE(bright > 0.1f);
    const auto open = [&] { return mesh_pixel(*gpu, shot).r / bright; };
    const auto map = [](float depth) { return std::vector<Rgba>(25, Rgba{depth, 0, 0, 0}); };

    // Five readings: here, half a step left and half a step up lie in the texel of the
    // surface, the other three in its neighbours to the left, to the right and below.
    const auto without = [&](int column, int row) {
        shot.shadow_map = map(1.0f);
        shot.shadow_map[row * 5 + column].r = 0.0f;
        return open();
    };
    shot.shadow_map = map(1.0f);
    CHECK(open() == Approx(1.0).margin(0.002));
    shot.shadow_map = map(0.0f);
    CHECK(open() == Approx(0.0).margin(0.002));
    CHECK(without(2, 2) == Approx(0.6).margin(0.002));
    CHECK(without(1, 2) == Approx(0.8).margin(0.002));
    CHECK(without(3, 2) == Approx(0.8).margin(0.002));
    CHECK(without(2, 3) == Approx(0.8).margin(0.002));
    CHECK(without(2, 1) == Approx(1.0).margin(0.002));
    CHECK(without(0, 2) == Approx(1.0).margin(0.002));

    // How far under the depth of the light a surface may lie and still be lit: by the bias,
    // and with the soft edge by a thousandth more.
    shot.shadow_bias = 0.005f;
    const auto under = [&](float distance, bool soft) {
        shot.soft_shadow = soft;
        shot.shadow_map = map(shot.shadow_depth - distance);
        return open();
    };
    CHECK(under(0.0045f, false) == Approx(1.0).margin(0.002));
    CHECK(under(0.0055f, false) == Approx(0.0).margin(0.002));
    CHECK(under(0.0055f, true) == Approx(1.0).margin(0.002));
    CHECK(under(0.0065f, true) == Approx(0.0).margin(0.002));

    // A draw can be told to read it once, as most techniques do below High.
    shot.soft_shadow = shot.hard_shadows = true;
    CHECK(without(1, 2) == Approx(1.0).margin(0.002));
    CHECK(without(2, 2) == Approx(0.0).margin(0.002));
}
