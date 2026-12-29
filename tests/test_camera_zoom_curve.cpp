#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include "renderer/camera.hpp"

#include <algorithm>
#include <cmath>

using osc::f32;
using osc::renderer::Camera;
using Catch::Matchers::WithinAbs;
using Catch::Matchers::WithinRel;

namespace {
constexpr f32 RAD2DEG = 57.29577951f;
}

// Pitch and field of view go by the logarithm of the zoom, between retail's own numbers (Moho
// 0x10899248 to 0x10899280; maxZoom 0x10370670, t 0x10372710, pitch 0x10372bb6, field of view
// 0x1037277c, the way there 0x103727c0, the wheel 0x103714c0). What is expected is worked out
// by hand from that.
TEST_CASE("camera zoom curve is retail's, not a hand-tuned easing",
          "[renderer][camera]") {
    Camera cam;
    cam.init(1024.0f, 1024.0f);

    SECTION("GetMaxZoom is (extent + 5) * cam_MaxZoomMult") {
        // (1024 + 5) * 1.1
        CHECK_THAT(cam.max_zoom(), WithinRel(1131.9f, 1e-5f));
        Camera oblong;
        oblong.init(512.0f, 1024.0f);
        CHECK_THAT(oblong.max_zoom(), WithinRel(1131.9f, 1e-5f));
    }

    SECTION("the endpoints are cam_NearPitch/cam_FarPitch and the FOVs") {
        cam.set_distance(Camera::CAM_NEAR_ZOOM);
        CHECK_THAT(cam.zoom_fraction(), WithinAbs(0.0f, 1e-6f));
        CHECK_THAT(cam.zoom_pitch() * RAD2DEG, WithinAbs(40.0f, 1e-3f));
        CHECK_THAT(cam.zoom_fov() * RAD2DEG, WithinAbs(65.0f, 1e-3f));

        cam.set_distance(cam.max_zoom());
        CHECK_THAT(cam.zoom_fraction(), WithinAbs(1.0f, 1e-6f));
        CHECK_THAT(cam.zoom_pitch() * RAD2DEG, WithinAbs(89.9f, 1e-3f));
        CHECK_THAT(cam.zoom_fov() * RAD2DEG, WithinAbs(60.0f, 1e-3f));
    }

    SECTION("t is LOGARITHMIC: the midpoint is the geometric mean") {
        // Half of the way is at sqrt(5 * 1131.9) = 75.229 and not in the middle between the
        // two: 40 + 0.5 * 49.9 = 64.95 degrees.
        const f32 geometric = std::sqrt(Camera::CAM_NEAR_ZOOM * 1131.9f);
        CHECK_THAT(geometric, WithinRel(75.2290f, 1e-4f));
        cam.set_distance(geometric);
        CHECK_THAT(cam.zoom_fraction(), WithinAbs(0.5f, 1e-5f));
        CHECK_THAT(cam.zoom_pitch() * RAD2DEG, WithinAbs(64.95f, 1e-3f));
        CHECK_THAT(cam.zoom_fov() * RAD2DEG, WithinAbs(62.5f, 1e-3f));

        // In the middle between them it is nearly there.
        cam.set_distance(568.45f);
        CHECK(cam.zoom_fraction() > 0.87f);
        CHECK(cam.zoom_pitch() * RAD2DEG > 83.0f);
    }

    SECTION("pitch and FOV are monotone in zoom across the whole range") {
        f32 previous_pitch = -1.0f;
        f32 previous_fov = 1e9f;
        for (f32 zoom = Camera::CAM_NEAR_ZOOM; zoom <= 1131.9f; zoom *= 1.25f) {
            cam.set_distance(zoom);
            const f32 pitch = cam.zoom_pitch();
            const f32 fov = cam.zoom_fov();
            CHECK(pitch >= previous_pitch);
            CHECK(fov <= previous_fov);
            previous_pitch = pitch;
            previous_fov = fov;
        }
        // Nearly at the top.
        CHECK_THAT(previous_pitch * RAD2DEG, WithinAbs(89.9f, 1.0f));
    }

    SECTION("the zoom is clamped to [cam_NearZoom, maxZoom] on every path") {
        cam.set_distance(1.0f);
        CHECK_THAT(cam.distance(), WithinRel(Camera::CAM_NEAR_ZOOM, 1e-6f));
        cam.set_distance(999999.0f);
        CHECK_THAT(cam.distance(), WithinRel(1131.9f, 1e-5f));
        cam.set_target_distance(999999.0f);
        CHECK_THAT(cam.target_distance(), WithinRel(1131.9f, 1e-5f));
    }

    SECTION("the wheel moves the TARGET by cam_ZoomAmount octaves") {
        cam.set_distance(100.0f);
        // 100 * 2^-0.4 = 75.7858, 100 * 2^0.4 = 131.951
        CHECK_THAT(cam.wheel_target_zoom(1.0f), WithinRel(75.7858f, 1e-4f));
        CHECK_THAT(cam.wheel_target_zoom(-1.0f), WithinRel(131.951f, 1e-4f));
        // Not beyond the top.
        cam.set_distance(cam.max_zoom());
        CHECK_THAT(cam.wheel_target_zoom(-3.0f), WithinRel(1131.9f, 1e-5f));
    }

    SECTION("the ease is a log2 approach that cannot overshoot") {
        // In a tenth of a second (1 * cam_ZoomSpeedLarge + cam_ZoomSpeedSmall) * 0.1 = 0.55 of
        // a doubling: 146.40857.
        CHECK_THAT(Camera::ease_zoom(100.0f, 200.0f, 0.1f),
                   WithinRel(146.40857f, 1e-5f));
        // The same the other way.
        CHECK_THAT(Camera::ease_zoom(200.0f, 100.0f, 0.1f),
                   WithinRel(136.60399f, 1e-5f));
        // And exactly there when there is time enough.
        CHECK_THAT(Camera::ease_zoom(100.0f, 200.0f, 10.0f),
                   WithinRel(200.0f, 1e-4f));
        CHECK_THAT(Camera::ease_zoom(200.0f, 100.0f, 10.0f),
                   WithinRel(100.0f, 1e-4f));
        // There already.
        CHECK_THAT(Camera::ease_zoom(137.0f, 137.0f, 0.016f),
                   WithinRel(137.0f, 1e-5f));
    }

    SECTION("a pinned pitch survives until the next zoom, then the curve wins") {
        cam.set_distance(1131.9f);
        REQUIRE_FALSE(cam.pitch_pinned());
        CHECK_THAT(cam.pitch() * RAD2DEG, WithinAbs(89.9f, 1e-3f));
        cam.set_pitch(0.5f);
        CHECK(cam.pitch_pinned());
        CHECK_THAT(cam.pitch(), WithinAbs(0.5f, 1e-6f));
        // A tilt by hand ends with the next zoom.
        cam.set_target_distance(300.0f);
        CHECK_FALSE(cam.pitch_pinned());
        CHECK_THAT(cam.pitch() * RAD2DEG, WithinAbs(89.9f, 1e-3f));
    }
}

// Retail's zoom is the width of the view at the point looked at, its field of view goes across
// the wider side, and the eye stands 0.5 * zoom / tan(fov / 2) from there (exe 0x007b18e2,
// 0x004f68d0, 0x007ae8a0).
TEST_CASE("the zoom is the width of the view", "[renderer][camera]") {
    struct Shape { f32 w, h; };
    for (const Shape shape : {Shape{1600, 900}, Shape{1024, 768}, Shape{900, 1600}}) {
        Camera cam;
        cam.set_viewport(shape.w, shape.h);
        cam.init(512.0f, 1024.0f);
        const f32 aspect = shape.w / shape.h;
        CAPTURE(shape.w, shape.h);
        // The whole map fits, whichever way it is longer.
        CHECK_THAT(cam.max_zoom(), WithinRel(std::max(517.0f, 1029.0f * aspect) * 1.1f, 1e-5f));
        for (const f32 zoom : {20.0f, 150.0f, 500.0f}) {
            cam.set_target(256.0f, 512.0f);
            cam.set_distance(zoom);
            CAPTURE(zoom);
            CHECK_THAT(cam.eye_distance(), WithinRel(0.5f * zoom / std::tan(cam.zoom_fov() * 0.5f), 1e-5f));
            // Across the middle of the picture, on the ground.
            f32 x0 = 0, z0 = 0, x1 = 0, z1 = 0;
            REQUIRE(cam.screen_to_world(0, shape.h / 2, shape.w, shape.h, 0, x0, z0));
            REQUIRE(cam.screen_to_world(shape.w, shape.h / 2, shape.w, shape.h, 0, x1, z1));
            const f32 seen = std::hypot(x1 - x0, z1 - z0);
            CHECK_THAT(seen, WithinRel(zoom * std::min(aspect, 1.0f), 1e-3f));
            // What LODs are compared to says the same (LODMetric).
            CHECK_THAT(osc::renderer::lod_metric(cam.lod_plane(), 256.0f, 0.0f, 512.0f), WithinRel(seen, 1e-3f));
            // A middle-drag right across the picture takes the ground along.
            const f32 x = cam.target_x();
            cam.pan(-0.1f * shape.w, 0, shape.w);
            CHECK_THAT(cam.target_x() - x, WithinRel(0.1f * zoom, 1e-2f));
        }
        // A capture's own lens: a distance and an angle from top to bottom.
        cam.set_distance(150.0f);
        cam.set_fov(0.785f);
        CHECK(cam.eye_distance() == 150.0f);
        CHECK(cam.fov_y(aspect) == 0.785f);
    }
}

// TimedMoveInit and InterpolateBasis (exe 0x007aea50, 0x007b1130): 3t^2 - 2t^3 of the way after
// t of the time, TargetBox (0x007af970), TargetManual (0x007b02d0).
TEST_CASE("the scripts' camera moves take the time they are given", "[renderer][camera]") {
    Camera cam;
    cam.set_viewport(1600, 900);
    cam.init(512, 512);
    const f32 far = cam.distance();
    CHECK_THAT(far, WithinRel(517 * 1.1f, 1e-5f)); // a new camera: the map from above
    CHECK((cam.target_x() == 256 && cam.target_z() == 256));

    SECTION("to a box, as at the start of a match") {
        cam.target_box(80, 380, 120, 410, 1);
        CHECK(cam.distance() == far);
        cam.frame(0.25f);
        const f32 part = 3.0f / 16 - 2.0f / 64;
        CHECK_THAT(cam.distance(), WithinRel(far + (40 - far) * part, 1e-4f));
        CHECK_THAT(cam.target_x(), WithinRel(256 + (100 - 256.0f) * part, 1e-4f));
        CHECK_THAT(cam.target_z(), WithinRel(256 + (395 - 256.0f) * part, 1e-4f));
        CHECK_THAT(cam.pitch(), WithinAbs(cam.zoom_pitch(), 1e-5f));
        cam.frame(0.75f);
        CHECK((cam.distance() == 40 && cam.target_x() == 100 && cam.target_z() == 395));
        cam.frame(1);
        CHECK_THAT(cam.distance(), WithinRel(40.0f, 1e-5f));
        CHECK((cam.target_x() == 100 && cam.target_z() == 395));
    }
    SECTION("the player may turn the wheel and pan on the way") {
        cam.target_box(80, 380, 120, 420, 1);
        cam.frame(0.5f);
        cam.set_target_distance(90);
        const f32 x = cam.target_x();
        cam.pan(-160, 0, 1600);
        CHECK(cam.target_x() == x);
        cam.frame(0.5f);
        CHECK(cam.distance() == 90);
        CHECK(cam.target_x() > 100);
        // What sends it elsewhere at once ends the move.
        cam.target_box(80, 380, 120, 420, 1);
        cam.set_target(300, 300);
        cam.frame(0.5f);
        CHECK((cam.target_x() == 300 && cam.target_z() == 300));
    }
    SECTION("turned and tilted, until that is reverted") {
        cam.target_manual(100, 400, 6, 0.5f, 60, 1); // a little to the other side is shorter
        cam.frame(0.5f);
        CHECK_THAT(cam.yaw(), WithinAbs((6 - 6.28318531f) / 2, 1e-4f));
        cam.frame(0.5f);
        CHECK_THAT(cam.yaw(), WithinAbs(6 - 6.28318531f, 1e-4f));
        CHECK_THAT(cam.pitch(), WithinAbs(0.5f, 1e-5f));
        cam.zoom_to(200);
        CHECK(cam.distance() == 200);
        CHECK_THAT(cam.pitch(), WithinAbs(0.5f, 1e-5f));
        cam.revert_rotation();
        for (int i = 0; i < 60; ++i) cam.frame(1.0f / 60);
        CHECK(cam.yaw() == 0);
        CHECK_THAT(cam.pitch(), WithinAbs(cam.zoom_pitch(), 1e-5f));
    }
    SECTION("a unit it follows") {
        cam.set_distance(60);
        cam.follow({7, 9});
        CHECK((cam.followed() == 7 && cam.take_follow_change() && !cam.take_follow_change()));
        cam.look_at_followed(200, 0, 220);
        CHECK((cam.target_x() == 200 && cam.target_z() == 220));
        // High up it is in the middle of the picture too.
        cam.look_at_followed(200, 20, 220);
        CHECK(cam.target_x() == 200);
        CHECK_THAT(cam.target_z(), WithinAbs(220 - 20 / std::tan(cam.pitch()), 1e-3f));
        cam.followed_is_gone();
        CHECK((cam.followed() == 9 && !cam.take_follow_change()));
        cam.set_target_distance(30);
        cam.frame(0.1f);
        CHECK((cam.distance() < 60 && cam.followed() == 9));
        cam.pan(0, 0, 1000);
        CHECK(cam.followed() == 9);
        cam.pan(5, 0, 1000);
        CHECK((cam.followed() == 0 && cam.take_follow_change()));
        cam.follow({7});
        cam.target_box(80, 380, 120, 420);
        CHECK(cam.followed() == 0);
    }
    SECTION("where it goes at once at the edge of the map is where it stays") {
        const auto stays = [&](const char* how) {
            const f32 x = cam.target_x(), z = cam.target_z();
            cam.frame(0.1f);
            INFO(how);
            CHECK((cam.target_x() == x && cam.target_z() == z));
            CHECK((x > 400 && x < 512)); // the corner, and inside of it
        };
        cam.target_box(490, 490, 530, 530);
        stays("TargetBox");
        cam.target_manual(512, 512, 0, 1, 60);
        stays("TargetManual");
        cam.target_location(512, 512);
        stays("TargetLocation");
    }
    SECTION("a free one is not held by the edge") {
        cam.set_distance(60);
        for (const bool free : {true, false}) {
            cam.set_free(free);
            cam.set_target(-50, 100);
            cam.frame(0.1f);
            CHECK((cam.target_x() < 0) == free);
        }
    }
    SECTION("but not a capture's") {
        cam.hold_still();
        cam.target_box(80, 380, 120, 420, 1);
        cam.frame(1);
        CHECK_THAT(cam.distance(), WithinRel(far, 1e-5f));
        CHECK(cam.target_x() == 256);
        cam.target_box(80, 380, 120, 420);
        CHECK((cam.distance() == 40 && cam.target_x() == 100));
    }
}
