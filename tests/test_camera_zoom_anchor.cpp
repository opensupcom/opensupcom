// The place under the mouse stays there when the wheel brings the camera closer. As in retail
// (Moho 0x103727c0, FAF 0x007b0c8e to 0x007b0da3): in every frame in which the zoom has got
// smaller, the ground under the mouse is looked for, and focus = hit + (focus - hit) * (new /
// old). Going out the point looked at stays.
// The camera also gets flatter on the way in, for which retail does not make up, so a point
// away from the middle moves a little, up or down. That is measured below.

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include "map/terrain.hpp"
#include "renderer/camera.hpp"
#include "ui/world_view.hpp"

#include <cmath>
#include <vector>

using osc::f32;
using osc::u16;
using osc::renderer::Camera;
using Catch::Matchers::WithinAbs;
using Catch::Matchers::WithinRel;

namespace {

constexpr f32 VIEW_W = 1600.0f;
constexpr f32 VIEW_H = 900.0f;
constexpr f32 MAP = 512.0f;
// The ground is at 20 and not at 0, where a search at height 0 would not be noticed.
constexpr f32 GROUND = 20.0f;

/// With the matrix that draws, as WorldView::project does it.
bool project(const Camera& cam, f32 wx, f32 wy, f32 wz, f32& sx, f32& sy) {
    const auto vp = cam.view_proj(VIEW_W / VIEW_H);
    const f32 cw = vp[3] * wx + vp[7] * wy + vp[11] * wz + vp[15];
    if (cw <= 0.0f) return false;
    const f32 cx = vp[0] * wx + vp[4] * wy + vp[8] * wz + vp[12];
    const f32 cy = vp[1] * wx + vp[5] * wy + vp[9] * wz + vp[13];
    sx = (cx / cw * 0.5f + 0.5f) * VIEW_W;
    sy = (cy / cw * 0.5f + 0.5f) * VIEW_H;
    return true;
}

/// As in the program: 60 frames a second, until it has arrived.
void settle(Camera& cam, int frames = 120) {
    for (int i = 0; i < frames; ++i) cam.step_zoom(1.0f / 60.0f);
}

osc::map::Terrain make_flat_terrain() {
    // 20.0 everywhere, without water.
    return osc::map::Terrain(
        osc::map::Heightmap(static_cast<osc::u32>(MAP),
                            static_cast<osc::u32>(MAP), 0.1f,
                            std::vector<u16>(513 * 513, 200)),
        0.0f, false);
}

/// Where the mouse is on the ground, worked out here and not by the function that is tested.
bool ground_point_under(const Camera& cam, f32 px, f32 py,
                        f32& wx, f32& wy, f32& wz) {
    if (!cam.screen_to_world(px, py, VIEW_W, VIEW_H, GROUND, wx, wz))
        return false;
    wy = GROUND;
    return true;
}

// How far a point may move, in pixels. In one step at most 9 across and 19 up or down,
// measured; over three steps 47 and 54. If the zoom went to the middle it would be 153 and 72
// in one step.
constexpr f32 STEP_TOL_X = VIEW_W * 0.010f; // 16 px    (measured < 9)
constexpr f32 STEP_TOL_Y = VIEW_H * 0.025f; // 22.5 px  (measured 18.6)
constexpr f32 CUM_TOL_X = VIEW_W * 0.040f;  // 64 px    (measured 47.0)
constexpr f32 CUM_TOL_Y = VIEW_H * 0.075f;  // 67.5 px  (measured 54.0)

} // namespace

TEST_CASE("scroll zoom anchors the world point under the cursor",
          "[renderer][camera]") {
    auto terrain = make_flat_terrain();
    Camera cam;
    cam.init(MAP, MAP);
    cam.set_terrain(&terrain);

    // Well away from the middle, where it would be right by chance.
    const struct { f32 x, y; } cursors[] = {
        {VIEW_W * 0.20f, VIEW_H * 0.25f},
        {VIEW_W * 0.75f, VIEW_H * 0.70f},
        {VIEW_W * 0.10f, VIEW_H * 0.85f},
        {VIEW_W * 0.50f, VIEW_H * 0.50f},
    };
    // From close by to far up (512 + 5) * 1.1 = 568.7.
    const f32 starts[] = {8.0f, 30.0f, 120.0f, 400.0f, 550.0f};

    SECTION("N eased wheel notches IN keep the pixel under the cursor") {
        for (const auto& cur : cursors) {
            for (f32 start : starts) {
                CAPTURE(cur.x, cur.y, start);
                cam.set_target(MAP * 0.5f, MAP * 0.5f);
                cam.set_distance(start);
                cam.set_zoom_pivot(cur.x, cur.y, VIEW_W, VIEW_H);

                // The point before the first step, worked out here; the program's own has to be
                // the same.
                f32 w0x = 0, w0y = 0, w0z = 0;
                REQUIRE(ground_point_under(cam, cur.x, cur.y, w0x, w0y, w0z));
                f32 ix = 0, iy = 0, iz = 0;
                REQUIRE(cam.zoom_pivot_surface_point(ix, iy, iz));
                CHECK_THAT(iy, WithinAbs(GROUND, 1e-2f));
                CHECK_THAT(ix, WithinAbs(w0x, 0.05f));
                CHECK_THAT(iz, WithinAbs(w0z, 0.05f));
                // And back it is under the mouse.
                f32 sx = 0, sy = 0;
                REQUIRE(project(cam, w0x, w0y, w0z, sx, sy));
                REQUIRE_THAT(sx, WithinAbs(cur.x, 0.5f));
                REQUIRE_THAT(sy, WithinAbs(cur.y, 0.5f));

                for (int notch = 1; notch <= 3; ++notch) {
                    // At each step: what was under the mouse is there afterwards.
                    f32 wx = 0, wy = 0, wz = 0;
                    REQUIRE(ground_point_under(cam, cur.x, cur.y, wx, wy, wz));
                    cam.set_target_distance(cam.wheel_target_zoom(1.0f));
                    settle(cam);
                    CAPTURE(notch, cam.distance());
                    REQUIRE(project(cam, wx, wy, wz, sx, sy));

                    // Not where the camera may not go any further (ClampTargetPos): then the
                    // ground moves under the mouse, as in retail.
                    const f32 mz = cam.max_zoom();
                    const f32 tc = std::clamp(cam.distance(), 0.0f, mz) / mz;
                    const f32 cm = tc * MAP * 0.5f;
                    if (wx >= cm && wx <= MAP - cm &&
                        wz >= cm && wz <= MAP - cm) {
                        CHECK_THAT(sx, WithinAbs(cur.x, STEP_TOL_X));
                        CHECK_THAT(sy, WithinAbs(cur.y, STEP_TOL_Y));
                    }
                }

                // And over all three steps not too far. With the same exception.
                REQUIRE(project(cam, w0x, w0y, w0z, sx, sy));
                {
                    const f32 mz = cam.max_zoom();
                    const f32 tc = std::clamp(cam.distance(), 0.0f, mz) / mz;
                    const f32 cm = tc * MAP * 0.5f;
                    if (w0x >= cm && w0x <= MAP - cm &&
                        w0z >= cm && w0z <= MAP - cm) {
                        CHECK_THAT(sx, WithinAbs(cur.x, CUM_TOL_X));
                        CHECK_THAT(sy, WithinAbs(cur.y, CUM_TOL_Y));
                    }
                }
            }
        }
    }

    SECTION("the anchor holds on EVERY frame of the ease, not just at the end") {
        cam.set_target(MAP * 0.5f, MAP * 0.5f);
        cam.set_distance(120.0f);
        const f32 px = VIEW_W * 0.25f, py = VIEW_H * 0.30f;
        cam.set_zoom_pivot(px, py, VIEW_W, VIEW_H);
        f32 wx = 0, wy = 0, wz = 0;
        REQUIRE(ground_point_under(cam, px, py, wx, wy, wz));
        cam.set_target_distance(cam.wheel_target_zoom(1.0f));
        for (int frame = 0; frame < 120; ++frame) {
            cam.step_zoom(1.0f / 60.0f);
            f32 sx = 0, sy = 0;
            CAPTURE(frame, cam.distance());
            REQUIRE(project(cam, wx, wy, wz, sx, sy));
            CHECK_THAT(sx, WithinAbs(px, STEP_TOL_X));
            CHECK_THAT(sy, WithinAbs(py, STEP_TOL_Y));
        }
    }

    SECTION("zoom OUT does not anchor: the focus stays put (retail's gate)") {
        for (f32 start : {30.0f, 120.0f}) {
            CAPTURE(start);
            cam.set_target(MAP * 0.5f, MAP * 0.5f);
            cam.set_distance(start);
            cam.set_zoom_pivot(VIEW_W * 0.20f, VIEW_H * 0.25f, VIEW_W, VIEW_H);
            const f32 tx = cam.target_x(), tz = cam.target_z();
            for (int notch = 0; notch < 3; ++notch) {
                cam.set_target_distance(cam.wheel_target_zoom(-1.0f));
                settle(cam);
            }
            CHECK(cam.target_x() == tx);
            CHECK(cam.target_z() == tz);
        }
    }

    SECTION("a round trip N in, N out returns zoom without touching the "
            "focus on the way back") {
        cam.set_target(MAP * 0.5f, MAP * 0.5f);
        cam.set_distance(120.0f);
        cam.set_zoom_pivot(VIEW_W * 0.75f, VIEW_H * 0.70f, VIEW_W, VIEW_H);
        for (int notch = 0; notch < 2; ++notch) {
            cam.set_target_distance(cam.wheel_target_zoom(1.0f));
            settle(cam);
        }
        const f32 tx_in = cam.target_x(), tz_in = cam.target_z();
        for (int notch = 0; notch < 2; ++notch) {
            cam.set_target_distance(cam.wheel_target_zoom(-1.0f));
            settle(cam);
        }
        CHECK_THAT(cam.distance(), WithinRel(120.0f, 1e-3f));
        CHECK(cam.target_x() == tx_in);
        CHECK(cam.target_z() == tz_in);
    }

    SECTION("no pivot armed (no wheel event yet) means a centred zoom") {
        Camera fresh;
        fresh.init(MAP, MAP);
        fresh.set_terrain(&terrain);
        fresh.set_target(200.0f, 300.0f);
        fresh.set_distance(120.0f);
        REQUIRE_FALSE(fresh.zoom_pivot_armed());
        fresh.set_target_distance(fresh.wheel_target_zoom(1.0f));
        settle(fresh);
        CHECK(fresh.target_x() == 200.0f);
        CHECK(fresh.target_z() == 300.0f);
    }
}

TEST_CASE("ZoomScale drives the retail pivot + wheel law, not the old law",
          "[ui][worldview][camera]") {
    // By the function that the scripts call for the wheel (view:ZoomScale).
    auto terrain = make_flat_terrain();
    Camera cam;
    cam.init(MAP, MAP);
    cam.set_terrain(&terrain);
    cam.set_target(MAP * 0.5f, MAP * 0.5f);
    cam.set_distance(100.0f);

    osc::ui::WorldView wv;
    wv.register_camera("WorldCamera", &cam);
    wv.set_viewport(static_cast<osc::u32>(VIEW_W),
                    static_cast<osc::u32>(VIEW_H));

    // One step in is a factor of 2^-0.4.
    wv.zoom_scale(VIEW_W * 0.20f, VIEW_H * 0.25f, 120.0f, 120.0f);
    CHECK_THAT(cam.target_distance(), WithinRel(75.7858f, 1e-4f));
    CHECK_THAT(cam.distance(), WithinRel(100.0f, 1e-5f)); // target only — eased
    CHECK(cam.zoom_pivot_armed());

    // The place under the mouse is on the ground.
    f32 wx = 0, wy = 0, wz = 0;
    REQUIRE(ground_point_under(cam, VIEW_W * 0.20f, VIEW_H * 0.25f,
                               wx, wy, wz));
    f32 ix = 0, iy = 0, iz = 0;
    REQUIRE(cam.zoom_pivot_surface_point(ix, iy, iz));
    CHECK_THAT(iy, WithinAbs(GROUND, 1e-2f));
    f32 sx = 0, sy = 0;
    REQUIRE(project(cam, wx, wy, wz, sx, sy));
    CHECK_THAT(sx, WithinAbs(VIEW_W * 0.20f, 0.5f));
    CHECK_THAT(sy, WithinAbs(VIEW_H * 0.25f, 0.5f));

    // And stays under it.
    settle(cam);
    REQUIRE(project(cam, wx, wy, wz, sx, sy));
    CHECK_THAT(sx, WithinAbs(VIEW_W * 0.20f, STEP_TOL_X));
    CHECK_THAT(sy, WithinAbs(VIEW_H * 0.25f, STEP_TOL_Y));

    // One step out is 100 again.
    wv.zoom_scale(VIEW_W * 0.20f, VIEW_H * 0.25f, -120.0f, 120.0f);
    CHECK_THAT(cam.target_distance(), WithinRel(100.0f, 1e-4f));

    // A WheelDelta of 0 does nothing.
    wv.zoom_scale(0.0f, 0.0f, 120.0f, 0.0f);
    CHECK_THAT(cam.target_distance(), WithinRel(100.0f, 1e-4f));
}
