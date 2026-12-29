// How far the point looked at may go, by retail's ClampTargetPos (Moho 0x103724e0). With t =
// zoom / maxZoom it keeps t * extent / 2 away from each edge: anywhere on the map from close
// by, and only the middle from as far up as possible.

#include <catch2/catch_test_macros.hpp>
#include <catch2/catch_approx.hpp>

#include "renderer/camera.hpp"

#include <cmath>

using osc::f32;
using osc::renderer::Camera;
using Catch::Approx;

namespace {
constexpr f32 MAP = 512.0f;
}

TEST_CASE("ClampTargetPos: bound tightens monotonically with zoom",
          "[camera]") {
    Camera cam;
    cam.init(MAP, MAP);

    const f32 mz = cam.max_zoom();
    REQUIRE(mz > Camera::CAM_NEAR_ZOOM);

    // Pushed into a corner at several zooms: t * MAP / 2.
    f32 prev_lower = -1.0f;
    const int steps = 6;
    for (int i = 0; i <= steps; ++i) {
        const f32 frac = static_cast<f32>(i) / static_cast<f32>(steps);
        const f32 zoom = Camera::CAM_NEAR_ZOOM +
                         (mz - Camera::CAM_NEAR_ZOOM) * frac;
        cam.set_distance(zoom);
        cam.set_target(0.0f, 0.0f);
        cam.clamp_target_pos();

        const f32 t = std::clamp(zoom, 0.0f, mz) / mz;
        const f32 expected_margin = t * MAP * 0.5f;

        INFO("zoom=" << zoom << " t=" << t
             << " expected_lower=" << expected_margin
             << " actual=" << cam.target_x());
        CHECK(cam.target_x() == Approx(expected_margin).margin(0.5f));
        CHECK(cam.target_z() == Approx(expected_margin).margin(0.5f));

        // Less room the further up.
        CHECK(cam.target_x() >= prev_lower);
        prev_lower = cam.target_x();
    }
}

TEST_CASE("ClampTargetPos: at max zoom focus is pinned to map centre",
          "[camera]") {
    Camera cam;
    cam.init(MAP, MAP);

    const f32 mz = cam.max_zoom();
    cam.set_distance(mz);

    // Little from close by, but not nothing.
    for (f32 cx : {0.0f, MAP}) {
        for (f32 cz : {0.0f, MAP}) {
            cam.set_target(cx, cz);
            cam.clamp_target_pos();
            INFO("corner (" << cx << "," << cz << ")");
            CHECK(cam.target_x() == Approx(MAP * 0.5f).margin(0.5f));
            CHECK(cam.target_z() == Approx(MAP * 0.5f).margin(0.5f));
        }
    }
}

TEST_CASE("ClampTargetPos: near-zoom margin is small",
          "[camera]") {
    // From as far up as possible every corner gives the middle.
    Camera cam;
    cam.init(MAP, MAP);

    const f32 mz = cam.max_zoom();
    cam.set_distance(Camera::CAM_NEAR_ZOOM);
    cam.set_target(0.0f, 0.0f);
    cam.clamp_target_pos();

    const f32 t = Camera::CAM_NEAR_ZOOM / mz;
    const f32 expected_margin = t * MAP * 0.5f;
    CHECK(cam.target_x() == Approx(expected_margin).margin(0.5f));
    CHECK(expected_margin > 0.0f);
    CHECK(expected_margin < MAP * 0.05f); // under 5% of the map
}

TEST_CASE("ClampTargetPos: mid-zoom upper bound tightens symmetrically",
          "[camera]") {
    Camera cam;
    cam.init(MAP, MAP);

    const f32 mz = cam.max_zoom();
    const f32 zoom = Camera::CAM_NEAR_ZOOM + (mz - Camera::CAM_NEAR_ZOOM) * 0.5f;
    cam.set_distance(zoom);

    // The far edge: MAP less the same.
    cam.set_target(MAP, MAP);
    cam.clamp_target_pos();

    const f32 t = std::clamp(zoom, 0.0f, mz) / mz;
    const f32 expected_upper = MAP - t * MAP * 0.5f;
    CHECK(cam.target_x() == Approx(expected_upper).margin(0.5f));
    CHECK(cam.target_z() == Approx(expected_upper).margin(0.5f));
}

TEST_CASE("The camera keeps to the part of the map that is played on",
          "[camera]") {
    Camera cam;
    cam.init(MAP, MAP);
    const f32 whole = cam.max_zoom();
    CHECK(cam.plays_on(MAP, 0)); // on all of it, the edge too
    cam.set_playable_rect(100, 200, 356, 456); // half of it, each way
    CHECK(cam.plays_on(100, 200));
    CHECK(cam.plays_on(355.9f, 455.9f));
    CHECK_FALSE(cam.plays_on(99.9f, 300));
    CHECK_FALSE(cam.plays_on(300, 456));
    CHECK(cam.max_zoom() < whole);
    cam.reset();
    CHECK(cam.target_x() == Approx(228));
    CHECK(cam.target_z() == Approx(328));
    CHECK(cam.distance() == Approx(cam.max_zoom()));

    cam.set_distance(Camera::CAM_NEAR_ZOOM);
    for (const f32 corner : {0.0f, MAP}) {
        cam.set_target(corner, corner);
        cam.clamp_target_pos();
        CHECK(cam.target_x() > 100);
        CHECK(cam.target_x() < 356);
        CHECK(cam.target_z() > 200);
        CHECK(cam.target_z() < 456);
    }
    // Each edge is brought into the map, and a part with nothing of it is refused.
    CHECK(cam.set_playable_rect(-50, 100, MAP + 50, 300));
    cam.reset();
    CHECK(cam.target_x() == Approx(MAP / 2));
    CHECK(cam.target_z() == Approx(200));
    CHECK_FALSE(cam.set_playable_rect(MAP + 10, 0, MAP + 90, 100));
    CHECK_FALSE(cam.set_playable_rect(300, 0, 100, 100));
    CHECK_FALSE(cam.set_playable_rect(std::nanf(""), 0, 100, 100));
    cam.reset();
    CHECK(cam.target_z() == Approx(200)); // the old one stays
    cam.init(MAP, MAP); // the next match, on all of its map
    CHECK(cam.plays_on(0, 0));
    CHECK(cam.max_zoom() == Approx(whole));
}
