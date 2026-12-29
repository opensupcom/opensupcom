#include <catch2/catch_test_macros.hpp>
#include <catch2/catch_message.hpp>

#include <string>
#include <catch2/catch_approx.hpp>

#include "map/heightmap.hpp"
#include "map/terrain.hpp"
#include "renderer/camera.hpp"
#include "renderer/full_screen.hpp"

#include <cmath>
#include <utility>
#include <vector>

using Catch::Approx;
using namespace osc::renderer;
using osc::f32;

TEST_CASE("reflected camera inherits the live lens, shake and depth range",
          "[camera][reflection]") {
    const auto clip = [](const std::array<f32, 16>& matrix,
                         f32 x, f32 y, f32 z) {
        std::array<f32, 4> out{};
        for (int row = 0; row < 4; ++row)
            out[row] = matrix[row]*x + matrix[4+row]*y
                     + matrix[8+row]*z + matrix[12+row];
        return out;
    };
    // By the camera's own method. 0 is the field of view that goes by the zoom.
    for (const f32 lens : {0.0f, 0.785f, 1.2f}) {
        for (const f32 zoom : {65.0f, 300.0f, 6000.0f}) {
            for (const f32 aspect : {1.3f, 16.0f/9.0f}) {
                for (const f32 shake : {0.0f, 1.5f}) {
                    for (const f32 pan : {0.0f, 10.0f}) {
                        Camera camera;
                        camera.init(8192, 8192);
                        camera.set_target(300+pan, 300);
                        camera.set_distance(zoom);
                        camera.set_yaw(.4f);
                        camera.apply_shake(shake);
                        if (lens != 0) camera.set_fov(lens);
                        const auto ordinary = camera.view_proj(aspect);
                        for (const f32 water_y : {0.0f, 17.5f, 100.0f}) {
                            CAPTURE(lens, zoom, aspect, shake, pan, water_y);
                            const auto reflected =
                                camera.reflected_view_proj(aspect, water_y);
                            for (const f32 above : {0.0f, 20.0f}) {
                                // A point on the water stays where it is, and one above comes
                                // to where its mirror image below would be, with its depth.
                                const auto actual = clip(reflected, 340,
                                                         water_y+above, 280);
                                const auto expected = clip(ordinary, 340,
                                                           water_y-above, 280);
                                for (int component = 0; component < 4; ++component)
                                    CHECK(actual[component] ==
                                          Approx(expected[component]).margin(.002f));
                                if (zoom == 6000)
                                    CHECK(actual[2] < actual[3]);
                            }
                        }
                    }
                }
            }
        }
    }
}

TEST_CASE("a billboard faces the screen it is drawn on, at any ground "
          "height",
          "[camera][particles]") {
    // The directions in which the shaders spread a square: a step to the `right` goes across
    // the picture only, a step `up` goes up only, neither in depth, and both as far.
    const auto step = [](const std::array<f32, 16>& m,
                         const std::array<f32, 3>& d) {
        std::array<f32, 4> out{};
        for (int row = 0; row < 4; ++row)
            out[row] = m[row] * d[0] + m[4 + row] * d[1] + m[8 + row] * d[2];
        return out;
    };
    const f32 aspect = 16.0f / 9.0f;
    for (const f32 ground : {0.0f, 20.0f, 90.0f}) {
        // A flat plateau; one stored height unit is 1/128 ogrid.
        osc::map::Terrain terrain(
            osc::map::Heightmap(64, 64, 1.0f / 128.0f,
                                std::vector<osc::u16>(
                                    65 * 65,
                                    static_cast<osc::u16>(ground * 128.0f))),
            0.0f, false);
        for (const f32 distance : {6.0f, 30.0f, 60.0f}) {
            for (const f32 yaw : {0.0f, 0.7f}) {
                for (const f32 shake : {0.0f, 1.5f}) {
                    CAPTURE(ground, distance, yaw, shake);
                    Camera camera;
                    camera.init(64, 64);
                    camera.set_terrain(&terrain);
                    camera.set_target(32, 32);
                    camera.set_distance(distance);
                    camera.set_yaw(yaw);
                    camera.apply_shake(shake);
                    REQUIRE(camera.target_y() == Approx(ground).margin(.01f));
                    for (const bool mirrored : {false, true}) {
                        CAPTURE(mirrored);
                        const auto seen =
                            mirrored ? camera.reflected_view_constants(aspect, 5)
                                     : camera.view_constants(aspect);
                        const auto across = step(seen.view_proj, seen.right);
                        const auto along = step(seen.view_proj, seen.up);
                        CHECK(across[1] == Approx(0).margin(1e-4));
                        CHECK(across[3] == Approx(0).margin(1e-4));
                        CHECK(along[0] == Approx(0).margin(1e-4));
                        CHECK(along[3] == Approx(0).margin(1e-4));
                        CHECK(std::fabs(along[1]) ==
                              Approx(std::fabs(across[0]) * aspect));
                    }
                }
            }
        }
    }
}

namespace {

/// As WorldView::project does it.
bool project_pt(Camera& cam, f32 wx, f32 wy, f32 wz, f32 vpw, f32 vph,
                f32& sx, f32& sy) {
    auto vp = cam.view_proj(vpw / vph);
    f32 cx = vp[0] * wx + vp[4] * wy + vp[8] * wz + vp[12];
    f32 cy = vp[1] * wx + vp[5] * wy + vp[9] * wz + vp[13];
    f32 cw = vp[3] * wx + vp[7] * wy + vp[11] * wz + vp[15];
    if (cw <= 0.0f) return false;
    sx = (cx / cw * 0.5f + 0.5f) * vpw;
    sy = (cy / cw * 0.5f + 0.5f) * vph;
    return true;
}

Camera make_cam() {
    Camera cam;
    cam.set_target(128.0f, 128.0f);
    cam.set_distance(300.0f);
    cam.set_yaw(0.0f);
    cam.set_pitch(0.9f);
    return cam;
}

} // namespace

TEST_CASE("Camera: screen_to_world round-trips projected points", "[camera]") {
    Camera cam = make_cam();
    constexpr f32 W = 3200.0f, H = 1800.0f;

    // Several points, some of them far in the south.
    const f32 pts[][2] = {
        {128, 128}, {24, 214}, {40, 20}, {200, 60}, {128, 250}, {10, 10},
    };
    for (auto& p : pts) {
        f32 sx, sy;
        REQUIRE(project_pt(cam, p[0], 0.0f, p[1], W, H, sx, sy));
        f32 ox, oz;
        REQUIRE(cam.screen_to_world(sx, sy, W, H, 0.0f, ox, oz));
        INFO("point (" + std::to_string(p[0]) + "," + std::to_string(p[1]) +
             ") -> screen (" + std::to_string(sx) + "," + std::to_string(sy) + ")");
        CHECK(ox == Approx(p[0]).margin(2.0f));
        CHECK(oz == Approx(p[1]).margin(2.0f));
    }
}

TEST_CASE("Camera: south-of-target point lands in lower half of screen", "[camera]") {
    Camera cam = make_cam();
    constexpr f32 W = 3200.0f, H = 1800.0f;

    f32 sx_n, sy_n, sx_s, sy_s;
    REQUIRE(project_pt(cam, 128, 0, 40, W, H, sx_n, sy_n));   // north (small z)
    REQUIRE(project_pt(cam, 128, 0, 220, W, H, sx_s, sy_s));  // south (big z)
    // South is below north.
    CHECK(sy_s > sy_n);
}

TEST_CASE("Camera: screen_to_world center pixel hits camera target", "[camera]") {
    Camera cam = make_cam();
    f32 ox, oz;
    REQUIRE(cam.screen_to_world(1600.0f, 900.0f, 3200.0f, 1800.0f, 0.0f, ox, oz));
    CHECK(ox == Approx(128.0f).margin(2.0f));
    CHECK(oz == Approx(128.0f).margin(2.0f));
}

TEST_CASE("water-plane reflection preserves screen coordinates on plane",
          "[camera][reflection]") {
    constexpr f32 water_y = 17.5f;
    const auto view = math::look_at(
        311.0f, 92.0f, 387.0f,
        256.0f, 24.0f, 256.0f,
        0.0f, 1.0f, 0.0f);
    const auto reflected =
        math::reflect_view_across_y_plane(view, water_y);
    const auto projection = math::perspective(
        0.785f, 16.0f / 9.0f, 1.0f, 5000.0f);
    const auto ordinary_vp = math::mat4_mul(projection, view);
    const auto reflected_vp = math::mat4_mul(projection, reflected);

    const auto clip = [](const std::array<f32, 16>& matrix,
                         f32 x, f32 y, f32 z) {
        std::array<f32, 4> result{};
        for (int row = 0; row < 4; ++row) {
            result[row] = matrix[row] * x + matrix[4 + row] * y
                        + matrix[8 + row] * z + matrix[12 + row];
        }
        return result;
    };

    // In the middle and far from it.
    const std::array<std::array<f32, 3>, 4> points = {{
        {256.0f, water_y, 256.0f},
        {128.0f, water_y, 320.0f},
        {400.0f, water_y, 300.0f},
        {470.0f, water_y, 110.0f},
    }};
    for (const auto& point : points) {
        const auto ordinary = clip(
            ordinary_vp, point[0], point[1], point[2]);
        const auto mirror = clip(
            reflected_vp, point[0], point[1], point[2]);
        REQUIRE(ordinary[3] > 0.0f);
        REQUIRE(mirror[3] > 0.0f);
        CHECK(ordinary[0] / ordinary[3] ==
              Approx(mirror[0] / mirror[3]).margin(1e-5f));
        CHECK(ordinary[1] / ordinary[3] ==
              Approx(mirror[1] / mirror[3]).margin(1e-5f));
    }

    // One above the water, seen in the mirror, is where its image below would be.
    const auto reflected_above = clip(
        reflected_vp, 350.0f, water_y + 23.0f, 275.0f);
    const auto ordinary_below = clip(
        ordinary_vp, 350.0f, water_y - 23.0f, 275.0f);
    REQUIRE(reflected_above[3] > 0.0f);
    REQUIRE(ordinary_below[3] > 0.0f);
    for (int component = 0; component < 3; ++component) {
        CHECK(reflected_above[component] / reflected_above[3] ==
              Approx(ordinary_below[component] / ordinary_below[3])
                  .margin(1e-5f));
    }
}

// From the ground to the screen and back again, with the camera turned and tilted.
TEST_CASE("screen_to_world inverts project round-trip", "[camera]") {
    using osc::renderer::Camera;
    const float W = 1600.0f, H = 900.0f;
    struct Cfg { float tx, tz, dist, yaw, pitch; };
    const Cfg cfgs[] = {
        {256.0f, 256.0f, 120.0f, 0.0f, 0.9f},
        {100.0f, 400.0f, 300.0f, 1.2f, 0.7f},
        {300.0f, 100.0f, 60.0f, -2.5f, 1.1f},
    };
    for (const auto& c : cfgs) {
        Camera cam;
        cam.set_target(c.tx, c.tz);
        cam.set_distance(c.dist);
        cam.set_yaw(c.yaw);
        cam.set_pitch(c.pitch);

        // At y = 0, like the way back.
        const float wx = c.tx + 20.0f, wz = c.tz - 15.0f;
        auto vp = cam.view_proj(W / H);
        // As WorldView::project does it.
        float cx = vp[0]*wx + vp[4]*0 + vp[8]*wz + vp[12];
        float cy = vp[1]*wx + vp[5]*0 + vp[9]*wz + vp[13];
        float cw = vp[3]*wx + vp[7]*0 + vp[11]*wz + vp[15];
        REQUIRE(cw > 0.0f);
        float sx = (cx/cw * 0.5f + 0.5f) * W;
        float sy = (cy/cw * 0.5f + 0.5f) * H;

        float ox = 0, oz = 0;
        REQUIRE(cam.screen_to_world(sx, sy, W, H, 0.0f, ox, oz));
        INFO("cfg yaw=" << c.yaw << " pitch=" << c.pitch
             << " world=(" << wx << "," << wz << ") got=(" << ox << "," << oz << ")");
        CHECK(std::abs(ox - wx) < 1.0f);
        CHECK(std::abs(oz - wz) < 1.0f);
    }
}

TEST_CASE("a pointer is at a side of the screen on its outermost point only", "[camera]") {
    const auto at = [](osc::f64 x, osc::f64 y, osc::f64 above = 0) {
        const ScreenSide side = screen_side(x, y, 1600, 900, above);
        return std::pair{side.x, side.y};
    };
    CHECK(at(0, 450) == std::pair{-1, 0});
    CHECK(at(0.4, 0.4) == std::pair{-1, -1});
    CHECK(at(1, 1) == std::pair{0, 0});
    CHECK(at(1599.6, 450) == std::pair{1, 0});
    CHECK(at(1598.9, 898.9) == std::pair{0, 0});
    CHECK(at(1599, 899) == std::pair{1, 1});
    // On another screen, whichever side that one is on.
    CHECK(at(-1, 450) == std::pair{0, 0});
    CHECK(at(-800, 0) == std::pair{0, 0});
    CHECK(at(1600, 899) == std::pair{0, 0});
    CHECK(at(800, -1) == std::pair{0, 0});
    CHECK(at(800, 900) == std::pair{0, 0});
    // Beside a MacBook's camera the screen goes on above the window.
    CHECK(at(800, -30, 32) == std::pair{0, -1});
    CHECK(at(800, -33, 32) == std::pair{0, 0});
}

TEST_CASE("Level Of Detail makes things count as farther, and no pixel larger",
          "[camera]") {
    for (const bool ortho : {false, true}) {
        INFO((ortho ? "minimap" : "main view"));
        Camera camera;
        camera.init(1024, 1024);
        camera.set_ortho(ortho);
        camera.set_viewport(1600, 900);
        camera.set_target(300, 400);
        camera.set_distance(80);
        const auto far_away = [&] { return lod_metric(camera.lod_plane(), 300, 0, 400); };
        const auto pixel = [&] { return lod_metric(camera.pixel_plane(1600), 300, 0, 400); };
        const f32 width = far_away(), one = pixel();
        CHECK(width == Approx(80).epsilon(0.01));
        CHECK(one * 1600 == Approx(width));
        for (const f32 scale : {0.7f, 0.9f, 1.2f}) {
            camera.set_lod_scale(scale);
            CHECK(far_away() == Approx(width * scale));
            CHECK(pixel() == one);
        }
        CHECK(lod_metric(camera.pixel_plane(800), 300, 0, 400) == Approx(2 * one));
    }
}
