// In a network match and in a replay everybody has to calculate the same, to the last bit. The
// libraries of the systems do not agree about it (src/core/float_functions_linux.cpp).

#include "core/types.hpp"

#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <random>

using osc::f32;
using osc::f64;

#if defined(__linux__)
TEST_CASE("sin, atan2 and their like give the nearest float", "[simrand]") {
    std::mt19937 random(1);
    const auto between = [&](f32 lo, f32 hi) {
        return lo + (hi - lo) * (static_cast<f32>(random() >> 8) / 16777216.0f);
    };
    const auto nearest = [](f64 exact) { return static_cast<f32>(exact); };
    for (int i = 0; i < 100000; ++i) {
        const f32 x = between(-600, 600), y = between(-600, 600), share = between(-1, 1);
        CAPTURE(i, x, y, share);
        REQUIRE(std::atan2(x, y) == nearest(std::atan2(f64{x}, f64{y})));
        REQUIRE(std::sin(x) == nearest(std::sin(f64{x})));
        REQUIRE(std::cos(x) == nearest(std::cos(f64{x})));
        REQUIRE(std::tan(share) == nearest(std::tan(f64{share})));
        REQUIRE(std::asin(share) == nearest(std::asin(f64{share})));
        REQUIRE(std::acos(share) == nearest(std::acos(f64{share})));
        REQUIRE(std::atan(x) == nearest(std::atan(f64{x})));
        REQUIRE(std::exp(share) == nearest(std::exp(f64{share})));
        REQUIRE(std::log(std::abs(share) + 0.01f) == nearest(std::log(f64{std::abs(share) + 0.01f})));
        REQUIRE(std::pow(std::abs(x), share) == nearest(std::pow(f64{std::abs(x)}, f64{share})));
        // Two floats at a distance, as the simulation asks for them.
        REQUIRE(std::hypot(x, y) == nearest(std::sqrt(f64{x} * x + f64{y} * y)));
    }
}
#endif
