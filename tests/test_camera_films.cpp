// What the films of the missions ask of the camera (exe 0x007b05c0 to 0x007b1130): to follow units
// from the time it is there, to turn by itself, to go by the time of the match, and to say when it
// has arrived.

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include "map/terrain.hpp"
#include "renderer/camera.hpp"

#include <cmath>
#include <vector>

using osc::f32;
using osc::renderer::Camera;
using Catch::Matchers::WithinAbs;
using Catch::Matchers::WithinRel;

namespace {
constexpr f32 TURN = 6.28318531f;

Camera over_map() {
    Camera cam;
    cam.set_viewport(1600, 900);
    cam.init(512, 512);
    return cam;
}
} // namespace

TEST_CASE("a film's camera follows units, and is there in the time it is given", "[renderer][camera]") {
    Camera cam = over_map();
    cam.target_manual(100, 400, 0, 0.7f, 60);
    cam.hold_rotation();
    cam.follow({7, 9}, {200, 300, 0.0f}, 20, 4);
    CHECK((cam.followed() == 7 && !cam.arrival().is_done()));
    cam.frame(2);
    CHECK_THAT(cam.target_x(), WithinRel(150.0f, 1e-4f));
    CHECK_THAT(cam.distance(), WithinRel(40.0f, 1e-4f));

    SECTION("it arrives where the unit is by then, and stays with it") {
        cam.look_at_followed(240, 0, 300);
        CHECK_THAT(cam.target_x(), WithinRel(150.0f, 1e-4f)); // still on its way
        cam.frame(1.9f);
        CHECK_FALSE(cam.arrival().is_done());
        cam.frame(0.2f);
        CHECK(cam.arrival().is_done());
        CHECK((cam.target_x() == 240 && cam.target_z() == 300 && cam.distance() == 20));
        CHECK_THAT(cam.pitch(), WithinAbs(0.7f, 1e-5f)); // as it was held
        cam.look_at_followed(250, 0, 300);
        cam.frame(1);
        CHECK((cam.target_x() == 250 && cam.followed() == 7));
    }
    SECTION("the unit dies on the way: on to the next, and to where the last one was") {
        cam.followed_is_gone();
        CHECK(cam.followed() == 9);
        cam.look_at_followed(180, 0, 260);
        cam.followed_is_gone();
        CHECK(cam.followed() == 0);
        cam.frame(3);
        CHECK(cam.arrival().is_done());
        CHECK((cam.target_x() == 180 && cam.target_z() == 260 && cam.distance() == 20));
    }
    SECTION("nobody to follow") {
        Camera other = over_map();
        other.follow({}, {}, 20, 4);
        CHECK((other.arrival().is_done() && other.target_x() == 256));
    }
}

TEST_CASE("a camera has arrived when a move with a time is over", "[renderer][camera]") {
    Camera cam = over_map();
    CHECK(cam.arrival().is_done());
    cam.target_manual(100, 400, 0, 0.7f, 60, 2);
    cam.frame(1);
    CHECK_FALSE(cam.arrival().is_done());
    // An order without a time takes its place, and whoever waited goes on waiting.
    cam.target_manual(300, 300, 0, 0.7f, 60);
    CHECK(cam.target_x() == 300);
    cam.frame(5);
    CHECK((cam.target_x() == 300 && !cam.arrival().is_done()));
    cam.target_box(80, 380, 120, 420, 1);
    cam.frame(1);
    CHECK(cam.arrival().is_done());
    // The player's wheel and hand do not end it, but change where.
    cam.target_manual(100, 400, 0, 0.7f, 60, 2);
    cam.set_target_distance(90);
    cam.pan(-160, 0, 1600);
    cam.frame(1);
    CHECK_FALSE(cam.arrival().is_done());
    cam.frame(1);
    CHECK((cam.arrival().is_done() && cam.distance() == 90 && cam.target_x() > 100));
}

TEST_CASE("a zoom that is set ends a move where it is", "[renderer][camera]") {
    Camera cam = over_map();
    cam.target_box(80, 380, 120, 420, 2);
    cam.frame(1);
    const f32 x = cam.target_x();
    REQUIRE(x > 100);
    cam.set_distance(50);
    cam.frame(1);
    CHECK(cam.target_x() == x);
    CHECK_THAT(cam.distance(), WithinRel(50.0f, 1e-5f));
}

TEST_CASE("a camera goes by the time of the match when it is told to", "[renderer][camera]") {
    Camera cam = over_map();
    cam.use_game_clock(true);
    cam.target_box(80, 380, 120, 420, 2);
    cam.frame(1, 0); // a pause
    CHECK((cam.target_x() == 256 && !cam.arrival().is_done()));
    cam.frame(0.1f, 1); // ten times as fast
    CHECK_THAT(cam.target_x(), WithinRel(178.0f, 1e-4f));
    cam.use_game_clock(false);
    cam.frame(1, 0);
    CHECK((cam.target_x() == 100 && cam.arrival().is_done()));
    // A new match has a new camera.
    cam.use_game_clock(true);
    cam.init(512, 512);
    cam.target_box(80, 380, 120, 420, 1);
    cam.frame(1, 0);
    CHECK(cam.arrival().is_done());
}

TEST_CASE("a camera turns by itself until something else moves it", "[renderer][camera]") {
    Camera cam = over_map();
    cam.target_manual(100, 400, 1, 0.7f, 60);
    cam.turn_by_itself(0.03f, 10);
    for (int i = 0; i < 120; ++i) cam.frame(1.0f / 60);
    CHECK_THAT(cam.yaw(), WithinAbs(1 + 0.03f * 2 * TURN, 1e-3f));
    CHECK_THAT(cam.pitch(), WithinAbs(0.7f, 1e-5f));
    CHECK_THAT(cam.target_distance(), WithinRel(60 + 10 * 2.0f, 1e-3f));
    CHECK(cam.distance() > 60);
    CHECK((cam.target_x() == 100 && cam.target_z() == 400));

    SECTION("a camera of the scripts that is let go turns back") {
        cam.revert_rotation();
        for (int i = 0; i < 60; ++i) cam.frame(1.0f / 60);
        CHECK((cam.yaw() == 0 && !cam.spinning()));
        CHECK_THAT(cam.pitch(), WithinAbs(cam.zoom_pitch(), 1e-5f));
    }
    SECTION("or is sent elsewhere") {
        cam.target_box(200, 200, 240, 240);
        const f32 yaw = cam.yaw();
        cam.frame(1);
        CHECK(cam.yaw() == yaw);
    }
    SECTION("the shorter way back, however it was turned") {
        cam.target_manual(100, 400, -4.5f, 0.7f, 60);
        const f32 turned = std::remainder(-4.5f, TURN);
        cam.revert_rotation();
        cam.frame(0);
        CHECK_THAT(std::remainder(cam.yaw(), TURN), WithinAbs(turned - 0.1f, 1e-3f));
    }
}

TEST_CASE("how a move begins and ends", "[renderer][camera]") {
    const auto after_a_quarter = [](Camera::Pace pace, bool ease) {
        Camera cam = over_map();
        cam.set_pace(pace);
        cam.set_ease(ease);
        cam.target_manual(100, 256, 0, 0.7f, 60, 4);
        cam.frame(1);
        return (256 - cam.target_x()) / (256 - 100);
    };
    const f32 eighth = TURN / 16;
    CHECK_THAT(after_a_quarter(Camera::Pace::Linear, false), WithinAbs(0.25f, 1e-4f));
    CHECK_THAT(after_a_quarter(Camera::Pace::Linear, true), WithinAbs(3.0f / 16 - 2.0f / 64, 1e-4f));
    CHECK_THAT(after_a_quarter(Camera::Pace::FastInSlowOut, false), WithinAbs(std::sin(eighth), 1e-4f));
    CHECK_THAT(after_a_quarter(Camera::Pace::SlowInOut, false), WithinAbs((1 - std::cos(2 * eighth)) / 2, 1e-4f));
}

TEST_CASE("a film's camera and the height of the ground", "[renderer][camera]") {
    // Flat at 20, and a ridge of 60 from north to south in the middle.
    constexpr osc::u32 size = 512;
    std::vector<osc::u16> heights((size + 1) * (size + 1), 200);
    for (osc::u32 z = 0; z <= size; ++z)
        for (osc::u32 x = 240; x <= 272; ++x) heights[z * (size + 1) + x] = 600;
    const osc::map::Terrain terrain(osc::map::Heightmap(size, size, 0.1f, std::move(heights)), 0, false);
    Camera cam = over_map();
    cam.set_terrain(&terrain);

    // A place above the ground is seen in the middle of the picture.
    cam.target_manual({100, 300, 30.0f}, 0, 0.7f, 60);
    CHECK_THAT(cam.target_y(), WithinAbs(20, 1e-3f));
    CHECK_THAT(cam.target_x(), WithinAbs(100, 1e-3f));
    CHECK_THAT(cam.target_z(), WithinAbs(300 - 10 / std::tan(0.7f), 0.05f));
    // And so is one under it.
    cam.target_manual({100, 300, 10.0f}, 0, 0.7f, 60);
    CHECK_THAT(cam.target_y(), WithinAbs(20, 1e-3f));
    CHECK_THAT(cam.target_z(), WithinAbs(300 + 10 / std::tan(0.7f), 0.05f));
    cam.target_manual({100, 300, 30.0f}, 0, 0.7f, 60);
    // It stays there when the camera goes round it.
    cam.turn_by_itself(0.25f, 0);
    cam.frame(1);
    CHECK_THAT(cam.target_x(), WithinAbs(100 - 10 / std::tan(0.7f), 0.05f));
    CHECK_THAT(cam.target_z(), WithinAbs(300, 0.05f));

    // From place to place it goes in a straight line, and not over the ridge.
    cam.target_manual(100, 300, 0, 0.7f, 60);
    cam.target_manual(412, 300, 0, 0.7f, 60, 2);
    cam.frame(1);
    CHECK_THAT(cam.target_x(), WithinAbs(256, 1e-2f));
    CHECK_THAT(cam.target_y(), WithinAbs(20, 1e-2f));
    cam.frame(1);
    CHECK((cam.target_x() == 412 && cam.target_z() == 300));
    // The player's hand brings it back to the ground.
    cam.revert_rotation();
    for (int i = 0; i < 60; ++i) cam.frame(1.0f / 60);
    cam.pan((412.0f - 256.0f) / 60 * 1600, 0, 1600);
    CHECK_THAT(cam.target_x(), WithinAbs(256, 1e-2f));
    CHECK_THAT(cam.target_y(), WithinAbs(60, 1e-2f));
}
