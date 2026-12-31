// What the log says at the end of a match, against the lengths themselves in order.
#include "core/frame_lengths.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <functional>
#include <numeric>
#include <random>
#include <vector>

using Catch::Approx;
using osc::FrameLengths;

TEST_CASE("the lengths of all frames of a match give the figures that the frames in order give", "[frames]") {
    std::mt19937 dice(7);
    // As in a match: most are alike, some are long, and a few are very long.
    const auto between = [&](double a, double b) { return a + (b - a) * (dice() % 10001) / 10000.0; };
    for (const int frames : {1, 2, 99, 100, 1000, 60000}) {
        FrameLengths lengths;
        std::vector<double> all;
        for (int i = 0; i < frames; ++i) {
            const auto kind = dice() % 1000;
            all.push_back(kind == 0 ? between(60, 900) : kind < 30 ? between(12, 60) : between(2, 12));
            lengths.add(all.back());
        }
        std::sort(all.begin(), all.end(), std::greater<>());
        const auto slowest = [&](size_t n) {
            n = std::max<size_t>(n, 1);
            return std::accumulate(all.begin(), all.begin() + static_cast<std::ptrdiff_t>(n), 0.0) / static_cast<double>(n);
        };
        INFO(frames << " frames");
        const auto f = lengths.figures();
        CHECK(f.frames == all.size());
        CHECK(f.seconds == Approx(std::accumulate(all.begin(), all.end(), 0.0) / 1000));
        CHECK(f.middle == Approx(all[all.size() / 2]).epsilon(0.005));
        CHECK(f.slowest_hundredth == Approx(slowest(all.size() / 100)).epsilon(0.005));
        CHECK(f.slowest_thousandth == Approx(slowest(all.size() / 1000)).epsilon(0.005));
        CHECK(f.longest == all.front());
        for (size_t i = 0; i < f.over.size(); ++i)
            CHECK(f.over[i] == static_cast<osc::u64>(std::ranges::count_if(
                                   all, [&](double ms) { return ms > FrameLengths::LIMITS[i]; })));
    }
}

TEST_CASE("a frame of no length and one of an hour are counted as well", "[frames]") {
    FrameLengths lengths;
    CHECK(lengths.figures().frames == 0);
    CHECK(lengths.figures().middle == 0);
    for (const double ms : {0.0, 0.0, 0.0, 3'600'000.0}) lengths.add(ms);
    const auto f = lengths.figures();
    CHECK(f.frames == 4);
    CHECK(f.middle < 0.02);
    CHECK(f.longest == 3'600'000.0);
    CHECK((f.slowest_hundredth > 60'000 && f.slowest_hundredth <= f.longest));
    CHECK(f.over == std::array<osc::u64, 3>{1, 1, 1});
}
