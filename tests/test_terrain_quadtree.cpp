#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>
#include "map/terrain_quadtree.hpp"

#include <algorithm>
#include <random>
#include <vector>

using Catch::Matchers::WithinAbs;
using osc::f32;

TEST_CASE("Terrain quadtree build and basic query", "[quadtree]") {
    std::vector<osc::f32> heights = {
        0, 0, 0, 0,
        0, 5, 5, 0,
        0, 5, 5, 0,
        0, 0, 0, 0
    };
    osc::map::TerrainQuadtree qt;
    qt.build(heights.data(), 4, 4, 1.0f);

    osc::f32 hx, hy, hz;
    REQUIRE(qt.raycast(1.5f, 10.0f, 1.5f, 0, -1, 0, hx, hy, hz));
    REQUIRE_THAT(hy, WithinAbs(5.0, 0.5));
}

TEST_CASE("Terrain quadtree ray miss", "[quadtree]") {
    std::vector<osc::f32> heights(16, 0.0f);
    osc::map::TerrainQuadtree qt;
    qt.build(heights.data(), 4, 4, 1.0f);

    osc::f32 hx, hy, hz;
    REQUIRE_FALSE(qt.raycast(0, 10, 0, 1, 0, 0, hx, hy, hz));
}

TEST_CASE("Terrain quadtree unions camera-convex leaf AABBs",
          "[quadtree]") {
    std::vector<osc::f32> heights = {
        0, 0, 0, 0,
        0, 5, 5, 0,
        0, 5, 5, 0,
        0, 0, 0, 0
    };
    osc::map::TerrainQuadtree qt;
    qt.build(heights.data(), 4, 4, 1.0f);

    // Narrow, round the middle of one cell. The box of the whole cell comes back and not a
    // point, as in retail.
    osc::map::TerrainQuadtree::ConvexPlanes planes{{
        {{1, 0, 0, -1.1f}},  // x >= 1.1
        {{-1, 0, 0, 1.9f}},  // x <= 1.9
        {{0, 1, 0, 10.0f}},  // y >= -10
        {{0, -1, 0, 10.0f}}, // y <= 10
        {{0, 0, 1, -1.1f}},  // z >= 1.1
        {{0, 0, -1, 1.9f}},  // z <= 1.9
    }};
    osc::map::TerrainQuadtree::ConvexBounds bounds;
    REQUIRE(qt.convex_intersection(planes, bounds));
    CHECK(bounds.accepted_cells == 1);
    CHECK_THAT(bounds.min_x, WithinAbs(1.0, 1e-6));
    CHECK_THAT(bounds.max_x, WithinAbs(2.0, 1e-6));
    CHECK_THAT(bounds.min_z, WithinAbs(1.0, 1e-6));
    CHECK_THAT(bounds.max_z, WithinAbs(2.0, 1e-6));
    CHECK_THAT(bounds.min_y, WithinAbs(5.0, 1e-6));
    CHECK_THAT(bounds.max_y, WithinAbs(5.0, 1e-6));

    // Beside the map there is nothing.
    planes[0] = {{1, 0, 0, -8.0f}};
    CHECK_FALSE(qt.convex_intersection(planes, bounds));
    CHECK(bounds.accepted_cells == 0);
}

TEST_CASE("a block wholly in view counts for all its cells", "[quadtree]") {
    std::mt19937 random(815);
    const auto any = [&](osc::f32 lo, osc::f32 hi) {
        return std::uniform_real_distribution<osc::f32>(lo, hi)(random);
    };
    constexpr osc::u32 w = 61, h = 38; // samples
    std::vector<osc::f32> heights(w * h);
    for (auto& y : heights) y = any(0, 12);
    osc::map::TerrainQuadtree qt;
    qt.build(heights.data(), w, h, 1.0f);
    int all = 0, some = 0, none = 0;
    for (int round = 0; round < 400; ++round) {
        // Six planes about a point near the map, each at its own distance.
        const osc::f32 at[3] = {any(-10, 70), any(-5, 15), any(-10, 48)};
        osc::map::TerrainQuadtree::ConvexPlanes planes;
        for (auto& p : planes) {
            p = {any(-1, 1), any(-1, 1), any(-1, 1), 0};
            p[3] = any(-12, 60) - (p[0] * at[0] + p[1] * at[1] + p[2] * at[2]);
        }
        osc::map::TerrainQuadtree::ConvexBounds want, got;
        for (osc::u32 z = 0; z + 1 < h; ++z)
            for (osc::u32 x = 0; x + 1 < w; ++x) {
                const auto y = [&](osc::u32 dx, osc::u32 dz) { return heights[(z + dz) * w + x + dx]; };
                const auto [lo, hi] = std::minmax({y(0, 0), y(1, 0), y(0, 1), y(1, 1)});
                const osc::f32 b[2][3] = {{osc::f32(x), lo, osc::f32(z)},
                                          {osc::f32(x + 1), hi, osc::f32(z + 1)}};
                const bool in = std::all_of(planes.begin(), planes.end(), [&](const auto& p) {
                    return p[0] * b[p[0] >= 0][0] + p[1] * b[p[1] >= 0][1] +
                               p[2] * b[p[2] >= 0][2] + p[3] >= 0;
                });
                if (!in) continue;
                if (want.accepted_cells++ == 0)
                    want = {b[0][0], b[0][1], b[0][2], b[1][0], b[1][1], b[1][2], 1};
                want.min_x = std::min(want.min_x, b[0][0]);
                want.min_y = std::min(want.min_y, b[0][1]);
                want.min_z = std::min(want.min_z, b[0][2]);
                want.max_x = std::max(want.max_x, b[1][0]);
                want.max_y = std::max(want.max_y, b[1][1]);
                want.max_z = std::max(want.max_z, b[1][2]);
            }
        CHECK(qt.convex_intersection(planes, got) == (want.accepted_cells != 0));
        CHECK(got.accepted_cells == want.accepted_cells);
        CHECK((got.min_x == want.min_x && got.min_y == want.min_y && got.min_z == want.min_z));
        CHECK((got.max_x == want.max_x && got.max_y == want.max_y && got.max_z == want.max_z));
        (want.accepted_cells == 0 ? none : want.accepted_cells == (w - 1) * (h - 1) ? all : some)++;
    }
    CAPTURE(all, some, none);
    CHECK((some > 100 && none > 10));
}
