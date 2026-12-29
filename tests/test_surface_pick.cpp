// What a ray from the camera lands on.
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include "map/terrain.hpp"

#include <cmath>
#include <random>

using osc::f32;
using osc::u16;
using osc::u32;
using osc::map::Heightmap;
using osc::map::Terrain;
using Catch::Matchers::WithinAbs;

namespace {

constexpr u32 kSize = 32;
constexpr f32 kScale = 1.0f / 128.0f;

template <typename F>
Heightmap grid(F height) {
    std::vector<u16> raw;
    for (u32 z = 0; z <= kSize; ++z)
        for (u32 x = 0; x <= kSize; ++x)
            raw.push_back(static_cast<u16>(height(x, z) / kScale));
    return Heightmap(kSize, kSize, kScale, std::move(raw));
}

std::array<f32, 3> towards(const std::array<f32, 3>& from,
                           const std::array<f32, 3>& to) {
    const f32 x = to[0] - from[0], y = to[1] - from[1], z = to[2] - from[2];
    const f32 n = std::sqrt(x * x + y * y + z * z);
    return {x / n, y / n, z / n};
}

} // namespace

TEST_CASE("a ray lands on the first ground it meets", "[terrain][pick]") {
    // A wall across the map at z = 16, as high as the eye is low.
    const Terrain t(grid([](u32, u32 z) { return z == 16 ? 20.0f : 4.0f; }), 0.0f);
    std::array<f32, 3> hit{};
    const std::array<f32, 3> eye{10.3f, 12.0f, 30.0f};
    REQUIRE(t.intersect_surface(eye, towards(eye, {10.3f, 4.0f, 5.0f}), hit));
    CHECK(hit[2] > 16.0f);
    CHECK(hit[2] < 17.0f);
    CHECK_THAT(hit[1], WithinAbs(t.get_terrain_height(hit[0], hit[2]), 1e-3));
}

TEST_CASE("a ray lands on the water over deep ground", "[terrain][pick]") {
    const Terrain t(grid([](u32 x, u32) { return x < 16 ? 2.0f : 14.0f; }), 10.0f,
                    true);
    std::array<f32, 3> hit{};
    const std::array<f32, 3> eye{8.0f, 40.0f, 31.0f};
    REQUIRE(t.intersect_surface(eye, towards(eye, {8.0f, 10.0f, 9.0f}), hit));
    CHECK_THAT(hit[1], WithinAbs(10.0, 1e-4));
    CHECK_THAT(hit[2], WithinAbs(9.0, 1e-3));
    // Beyond the edge the water goes on.
    REQUIRE(t.intersect_surface(eye, towards(eye, {8.0f, 10.0f, -40.0f}), hit));
    CHECK_THAT(hit[1], WithinAbs(10.0, 1e-4));
    CHECK_THAT(hit[2], WithinAbs(-40.0, 1e-2));
    // Dry land stands out of it, and a ray over the horizon lands nowhere.
    REQUIRE(t.intersect_surface({24, 40, 20}, {0, -1, 0}, hit));
    CHECK_THAT(hit[1], WithinAbs(14.0, 1e-4));
    CHECK_FALSE(t.intersect_surface(eye, towards(eye, {8.0f, 41.0f, 0.0f}), hit));
}

TEST_CASE("no ground is above the ray before the point it lands on",
          "[terrain][pick]") {
    std::mt19937 rng(782);
    std::uniform_real_distribution<f32> height(0.0f, 9.0f), at(1.0f, 31.0f);
    const Heightmap map = grid([&](u32, u32) { return height(rng); });
    for (int n = 0; n < 2000; ++n) {
        const std::array<f32, 3> eye{at(rng), 10.0f + height(rng), at(rng)};
        const auto dir = towards(eye, {at(rng), 0.0f, at(rng)});
        const auto t = map.intersect(eye, dir);
        REQUIRE(t); // aimed at the floor inside the map: it cannot miss
        for (int i = 0; i <= 500; ++i) {
            const f32 s = *t * static_cast<f32>(i) / 500.0f;
            const f32 above = eye[1] + dir[1] * s -
                              map.get_height(eye[0] + dir[0] * s, eye[2] + dir[2] * s);
            if (i == 500) CHECK_THAT(above, WithinAbs(0.0, 5e-3));
            else REQUIRE(above > -5e-3f);
        }
    }
}
