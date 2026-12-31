#include "core/app_clock.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <chrono>
#include <thread>

// Fixed, the interface's clock goes on by frames and not by time, from where it was. It is let
// go again for the other tests.
TEST_CASE("App clock: a run that takes pictures drives it by the frame", "[clock]") {
    using namespace osc::core;
    const double before = app_clock_seconds();
    pin_app_clock(0.25);
    const double start = app_clock_seconds();
    CHECK(start >= before);
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    CHECK(app_clock_seconds() == start);
    app_clock_next_frame();
    pin_app_clock(0.5); // the step changes, the time does not jump
    CHECK(app_clock_seconds() == Catch::Approx(start + 0.25));
    app_clock_next_frame();
    CHECK(app_clock_seconds() == Catch::Approx(start + 0.75));
    pinned_app_clock().step = 0;
    pinned_app_clock().now = 0;
    CHECK(app_clock_seconds() >= before + 0.02);
}
