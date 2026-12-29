/// What the minimap is drawn from and seen with.
#include "map/terrain.hpp"
#include "renderer/camera.hpp"
#include "renderer/cartographic_map.hpp"
#include "ui/world_view.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <set>

using namespace osc;
using Catch::Approx;

namespace {

/// 64 by 32 ogrids, rising from west to east: 0 at x = 0, 32 at x = 64.
map::Terrain slope(bool water) {
    constexpr u32 W = 64, H = 32;
    std::vector<u16> raw;
    for (u32 z = 0; z <= H; ++z)
        for (u32 x = 0; x <= W; ++x) raw.push_back(static_cast<u16>(x * 64));
    map::Terrain t(map::Heightmap(W, H, 1.0f / 128.0f, std::move(raw)),
                   water ? 16.0f : -10000.0f, water);
    map::ContourMap contour;
    contour.lines = 8;
    contour.argb = {0xFF010203u, 0xFF040506u, 0xFF070809u, 0xFF102030u,
                    0xFFF0E0D0u};
    t.set_contour_map(contour, water ? 8.0f : -10000.0f);
    return t;
}

} // namespace

TEST_CASE("The parallel camera is as wide as its zoom and looks straight down",
          "[camera][minimap]") {
    renderer::Camera cam;
    cam.init(1024, 512);
    const f32 perspective_max = cam.max_zoom();
    cam.set_viewport(300, 200);
    REQUIRE(cam.max_zoom() == perspective_max); // the map is the wider of the two

    cam.set_ortho(true);
    cam.set_max_zoom_mult(1.0f);
    // Whichever way the map is longer, all of it has to fit.
    REQUIRE(cam.max_zoom() == Approx(std::max(1029.0f, 517.0f * 1.5f)));
    cam.set_viewport(100, 400);
    REQUIRE(cam.max_zoom() == Approx(1029.0f));
    cam.set_viewport(400, 100);
    REQUIRE(cam.max_zoom() == Approx(517.0f * 4.0f));

    cam.set_viewport(300, 200);
    cam.set_target_distance(150);
    cam.target_location(500, 250);
    REQUIRE(cam.distance() == 150);
    f32 x = 0, z = 0;
    REQUIRE(cam.screen_to_world(150, 100, 300, 200, 0, x, z));
    CHECK(x == Approx(500));
    CHECK(z == Approx(250));
    REQUIRE(cam.screen_to_world(0, 0, 300, 200, 0, x, z));
    CHECK(x == Approx(500 - 75)); // west is left, north is up
    CHECK(z == Approx(250 - 50));

    // What it draws and what it picks agree, at any height.
    const auto vp = cam.view_proj(1.5f);
    for (const f32 y : {0.0f, 60.0f}) {
        const f32 cx = vp[0] * x + vp[4] * y + vp[8] * z + vp[12];
        const f32 cy = vp[1] * x + vp[5] * y + vp[9] * z + vp[13];
        CHECK(cx == Approx(-1.0f).margin(1e-4));
        CHECK(cy == Approx(-1.0f).margin(1e-4));
    }
    CHECK(renderer::lod_metric(cam.lod_plane(), 0, 0, 0) == renderer::lod_metric(cam.lod_plane(), 900, 0, 500));
}

TEST_CASE("The zoom gives way when the largest one shrinks", "[camera][minimap]") {
    renderer::Camera cam;
    cam.init(512, 512);
    cam.set_ortho(true);
    cam.set_max_zoom_mult(1.4f);
    cam.reset();
    REQUIRE(cam.distance() == Approx(517.0f * 1.4f));
    cam.set_max_zoom_mult(1.0f);
    cam.frame(0.02f);
    CHECK(cam.distance() == Approx(517.0f));
    CHECK(cam.target_x() == Approx(256));
}

TEST_CASE("A minimap measures from its own corner", "[minimap]") {
    const auto terrain = slope(true);
    ui::WorldView view;
    view.set_minimap(true);
    view.create_camera("MiniMap", &terrain, 64, 32);
    view.set_cartographic(true);
    view.set_viewport(1600, 900); // the window is not its viewport
    view.place(100, 50, 200, 100);
    REQUIRE(view.viewport_width() == 200);
    view.camera()->reset();
    f32 sx = 0, sy = 0, wx = 0, wy = 0, wz = 0;
    REQUIRE(view.project(32, 0, 16, sx, sy));
    CHECK(sx == Approx(200));
    CHECK(sy == Approx(100));
    f32 lx = 0, ly = 0;
    view.project_unclipped(32, 0, 16, lx, ly);
    CHECK(lx == Approx(100));
    CHECK(ly == Approx(50));
    REQUIRE(view.get_mouse_world_pos(200, 100, wx, wy, wz));
    CHECK(wx == Approx(32));
    CHECK(wz == Approx(16));
    CHECK(view.contains(101, 51));
    CHECK_FALSE(view.contains(99, 51));
}

TEST_CASE("The map's colours follow its heights, water and lines",
          "[cartographic]") {
    const auto terrain = slope(true); // 0..32, water at 16, deep at 8
    const auto map = renderer::build_cartographic_map(terrain);
    const auto& argb = terrain.contour_map().argb;
    const auto at = [&](f32 height) {
        return static_cast<size_t>(height / 32.0f * 255.0f);
    };
    CHECK(map.width == 32);
    CHECK(map.height == 16);
    CHECK(map.plane_y == 16.0f);
    // The deep takes the abyss's colour, as in the original.
    CHECK(map.color[at(2)] == argb[map::ContourMap::Abyss]);
    CHECK(map.color[at(7.5f)] == argb[map::ContourMap::Abyss]);
    CHECK(map.color[at(12)] == argb[map::ContourMap::Shallows]);
    CHECK(map.color[255] == argb[map::ContourMap::LandHigh]);
    CHECK((map.color[at(24)] & 0xFF) == Approx((0x30 + 0xD0) / 2).margin(2));

    // As many steps as the map asks for, upwards, from the deep on.
    CHECK(map.contour[at(7.5f)] == 0);
    std::set<u8> steps;
    for (size_t i = at(8.5f); i < map.contour.size(); ++i) {
        CHECK(map.contour[i] >= map.contour[i - 1]);
        steps.insert(map.contour[i]);
    }
    CHECK(steps.size() == 8);
    CHECK(*steps.rbegin() == 255);

    // Each sample is the point a step up and to the left of its own.
    CHECK(map.elevation.front() == 0.0f);
    const f32 step = 64.0f / 31.0f;
    CHECK(map.elevation[10] ==
          Approx((static_cast<i32>(10 * step) - 1) / 64.0f));

    const auto bytes = map.elevation_rgba();
    CHECK((bytes[40] * 256 + bytes[41]) / 65535.0f ==
          Approx(map.elevation[10]).margin(1e-4));
    const auto lookup = map.lookup_rgba();
    CHECK(lookup[255 * 4] == 0xF0);
    CHECK(lookup[255 * 4 + 2] == 0xD0);
    CHECK(lookup[255 * 4 + 3] == map.contour[255]);
}

TEST_CASE("A dry map's colours run over all of its heights", "[cartographic]") {
    const auto terrain = slope(false);
    const auto map = renderer::build_cartographic_map(terrain);
    const auto& argb = terrain.contour_map().argb;
    CHECK(map.plane_y == 0.0f);
    CHECK(map.color[0] == argb[map::ContourMap::LandLow]);
    CHECK(map.color[255] == argb[map::ContourMap::LandHigh]);
    CHECK(map.contour[0] > 0);
}
