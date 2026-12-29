#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "mesh_probe.hpp"
#include "renderer/camera.hpp"
#include "renderer/renderer.hpp"
#include "renderer/shader_utils.hpp"

#include <array>
#include <cmath>
#include <string>
#include <string_view>
#include <vector>

namespace {

bool project(const osc::renderer::Camera& camera, osc::f32 x, osc::f32 y,
             osc::f32 z, osc::f32 width, osc::f32 height,
             osc::f32& screen_x, osc::f32& screen_y) {
    const auto matrix = camera.view_proj(width / height);
    const osc::f32 clip_x = matrix[0] * x + matrix[4] * y +
                            matrix[8] * z + matrix[12];
    const osc::f32 clip_y = matrix[1] * x + matrix[5] * y +
                            matrix[9] * z + matrix[13];
    const osc::f32 clip_w = matrix[3] * x + matrix[7] * y +
                            matrix[11] * z + matrix[15];
    if (clip_w <= 0.0f) return false;
    screen_x = (clip_x / clip_w * 0.5f + 0.5f) * width;
    screen_y = (clip_y / clip_w * 0.5f + 0.5f) * height;
    return true;
}

} // namespace

TEST_CASE("terrain normals are a full-resolution RGBA8 screen target",
          "[renderer][terrain-normal]") {
    using osc::renderer::Renderer;
    constexpr auto extent = Renderer::terrain_normal_extent(3200, 1800);
    STATIC_REQUIRE(extent.width == 3200);
    STATIC_REQUIRE(extent.height == 1800);
    STATIC_REQUIRE(Renderer::TERRAIN_NORMAL_FORMAT ==
                   VK_FORMAT_R8G8B8A8_UNORM);

    std::string error;
    REQUIRE(osc::renderer::validate_glsl(
        osc::renderer::shaders::terrain_normal_vert,
        "terrain_normal.vert", true, error));
    INFO(error);
    error.clear();
    REQUIRE(osc::renderer::validate_glsl(
        osc::renderer::shaders::terrain_normal_frag,
        "terrain_normal.frag", false, error));
    INFO(error);
    error.clear();
    REQUIRE(osc::renderer::validate_glsl(
        osc::renderer::shaders::terrain_normal_basis_frag,
        "terrain_normal_basis.frag", false, error));
    INFO(error);

    const std::string_view producer =
        osc::renderer::shaders::terrain_normal_vert;
    const std::string_view source =
        osc::renderer::shaders::terrain_normal_frag;
    const std::string_view transform =
        osc::renderer::shaders::terrain_normal_basis_frag;
    const std::string_view consumer = osc::renderer::shaders::terrain_frag;

    // The normals of the ground are drawn to the screen's own places and read from there.
    REQUIRE(producer.find("scene.viewProj * vec4(at, 1.0)") !=
            std::string_view::npos);
    REQUIRE(source.find("vec4(detail, groundSlope(fragWorldXZ))") !=
            std::string_view::npos);
    REQUIRE(transform.find("sampler2D normalBasisSource") !=
            std::string_view::npos);
    REQUIRE(consumer.find("texture2D terrainNormalTargetImage") !=
            std::string_view::npos);
    REQUIRE(consumer.find("sampler2D(terrainNormalTargetImage, terrainPointSampler)") !=
            std::string_view::npos);
    REQUIRE(consumer.find("ivec2(gl_FragCoord.xy)") != std::string_view::npos);
    REQUIRE(consumer.find("worldNormal = normalize(fragNormal)") ==
            std::string_view::npos);

}

TEST_CASE("screen-target coordinates follow the projected world point",
          "[renderer][terrain-normal]") {
    // When the camera moves the same point of the ground is another pixel.
    osc::renderer::Camera camera;
    camera.init(512.0f, 512.0f);
    camera.set_target(256.0f, 256.0f);
    camera.set_distance(260.0f);
    camera.set_pitch(1.0f);
    camera.set_yaw(0.0f);
    osc::f32 x0 = 0.0f, y0 = 0.0f;
    REQUIRE(project(camera, 340.0f, 20.0f, 290.0f,
                    3200.0f, 1800.0f, x0, y0));
    camera.set_yaw(1.1f);
    osc::f32 x1 = 0.0f, y1 = 0.0f;
    REQUIRE(project(camera, 340.0f, 20.0f, 290.0f,
                    3200.0f, 1800.0f, x1, y1));
    CHECK(std::hypot(x1 - x0, y1 - y0) > 100.0f);
}

TEST_CASE("projected normal decals blend retail A/G normals into source RG",
          "[renderer][terrain-normal][normal-decal]") {
    std::string error;
    bool valid = osc::renderer::validate_glsl(
        osc::renderer::shaders::terrain_normal_decal_vert,
        "terrain_normal_decal.vert", true, error);
    INFO(error);
    REQUIRE(valid);
    error.clear();
    valid = osc::renderer::validate_glsl(
        osc::renderer::shaders::terrain_normal_decal_frag,
        "terrain_normal_decal.frag", false, error);
    INFO(error);
    REQUIRE(valid);

    const std::string_view producer =
        osc::renderer::shaders::terrain_normal_frag;
    REQUIRE(producer.find("normalOverlay") == std::string_view::npos);
}

namespace {

/// One pixel of a program that reads pictures of one texel and nothing else.
osc::test::Rgba screen_pixel(osc::test::GpuProbe& gpu, const char* program,
                             std::vector<osc::test::Rgba> pictures,
                             std::vector<osc::f32> push = {}) {
    osc::test::GpuProbe::Draw draw;
    draw.vertex_glsl = osc::renderer::shaders::bloom_bright_vert;
    draw.fragment_glsl = program;
    draw.state.set_depth_test(false, false)
        .set_cull_mode(VK_CULL_MODE_NONE, VK_FRONT_FACE_COUNTER_CLOCKWISE);
    for (const auto& texel : pictures)
        draw.sets.push_back({{0, osc::test::GpuProbe::Resource::Kind::Texture, {texel}, {}}});
    draw.push = osc::test::bytes_of(push.data(), push.size());
    draw.vertex_count = 3;
    return gpu.pixel(draw);
}

} // namespace

TEST_CASE("the normal of the strata is turned by the slope of the ground",
          "[renderer][terrain-normal][shader][gpu]") {
    auto* gpu = osc::test::GpuProbe::instance();
    if (!gpu) SKIP(osc::test::GpuProbe::reason());
    const auto turned = [&](float x, float z, float slope_x, float slope_z) {
        const auto out = screen_pixel(
            *gpu, osc::renderer::shaders::terrain_normal_basis_frag,
            {{x * 0.5f + 0.5f, z * 0.5f + 0.5f, slope_x * 0.5f + 0.5f, slope_z * 0.5f + 0.5f}});
        return std::array<float, 3>{out.r * 2 - 1, out.g * 2 - 1, out.b * 2 - 1};
    };
    const auto up = [](float x, float z) { return std::sqrt(1 - x * x - z * z); };
    const auto close = [](const std::array<float, 3>& a, float x, float y, float z) {
        CHECK(a[0] == Catch::Approx(x).margin(2e-3));
        CHECK(a[1] == Catch::Approx(y).margin(2e-3));
        CHECK(a[2] == Catch::Approx(z).margin(2e-3));
    };
    // On level ground it stays, and level strata have the ground's normal.
    close(turned(0.3f, -0.4f, 0, 0), 0.3f, up(0.3f, -0.4f), -0.4f);
    close(turned(0, 0, -0.6f, 0.2f), -0.6f, up(-0.6f, 0.2f), 0.2f);
    for (const auto& [x, z, sx, sz] : std::vector<std::array<float, 4>>{
             {0.3f, 0.2f, 0.5f, -0.1f}, {-0.7f, 0.1f, 0.2f, 0.6f}, {0.1f, 0.9f, -0.4f, 0.4f}}) {
        const auto n = turned(x, z, sx, sz);
        // The height is the original's: larger, not smaller, where both lean one way.
        CHECK(n[1] == Catch::Approx(up(x, z) * up(sx, sz) + x * sx + z * sz).margin(2e-3));
        // What is square to the slope is not touched.
        const float square = -sz * x + sx * z;
        CHECK(-sz * n[0] + sx * n[2] == Catch::Approx(square).margin(2e-3));
    }
}

TEST_CASE("a mark's normal turns with the mark, and its red says how much it counts",
          "[renderer][terrain-normal][normal-decal][shader][gpu]") {
    auto* gpu = osc::test::GpuProbe::instance();
    if (!gpu) SKIP(osc::test::GpuProbe::reason());
    const auto mark = [&](osc::test::Rgba texel, float turn) {
        return screen_pixel(*gpu, osc::renderer::shaders::terrain_normal_decal_frag,
                            {texel, {0, 0, 0, 0.5f}}, {std::cos(turn), std::sin(turn), 0.5f, 0});
    };
    // Alpha is the lean along x, green the one along z.
    const osc::test::Rgba leaning{0.8f, 0.6f, 0, 0.8f}; // 0.6 and 0.2
    const auto straight = mark(leaning, 0);
    CHECK(straight.r == Catch::Approx(0.8f).margin(1e-3));
    CHECK(straight.g == Catch::Approx(0.6f).margin(1e-3));
    CHECK(straight.a == Catch::Approx(0.8f * 0.5f * 0.5f).margin(1e-3));
    const auto quarter = mark(leaning, 1.5707963f);
    CHECK(quarter.r == Catch::Approx(0.4f).margin(1e-3));
    CHECK(quarter.g == Catch::Approx(0.8f).margin(1e-3));
    // A lean that is longer than a unit vector is one.
    const auto flat = mark({1, 1, 0, 1}, 0);
    CHECK(flat.r == Catch::Approx(0.5f + 0.5f * std::sqrt(0.5f)).margin(1e-3));
}

TEST_CASE("normal-view vision uses the retail stencil shaders only",
          "[renderer][fow]") {
    struct Shader {
        const char* source;
        const char* name;
        bool vertex;
    };
    const Shader shaders[] = {
        {osc::renderer::shaders::range_tube_vert, "range_tube.vert", true},
        {osc::renderer::shaders::range_screen_vert, "range_screen.vert", true},
        {osc::renderer::shaders::range_color_frag, "range_color.frag", false},
        {osc::renderer::shaders::vision_volume_vert,
         "vision_volume.vert", true},
        {osc::renderer::shaders::vision_null_frag,
         "vision_null.frag", false},
        {osc::renderer::shaders::vision_overlay_vert,
         "vision_overlay.vert", true},
        {osc::renderer::shaders::vision_overlay_frag,
         "vision_overlay.frag", false},
    };
    for (const auto& shader : shaders) {
        std::string error;
        INFO(shader.name);
        REQUIRE(osc::renderer::validate_glsl(
            shader.source, shader.name, shader.vertex, error));
        INFO(error);
    }

    const std::string_view terrain = osc::renderer::shaders::terrain_frag;
    const std::string_view overlay =
        osc::renderer::shaders::vision_overlay_frag;
    CHECK(terrain.find("fogMap") == std::string_view::npos);
    CHECK(overlay.find("vec4(0.0, 0.0, 0.0, 0.33)") !=
          std::string_view::npos);
}
