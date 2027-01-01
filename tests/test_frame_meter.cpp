// What the performance overlay shows is worked out from times; here they are given.
#include "core/frame_meter.hpp"
#include "renderer/performance_overlay.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <numeric>

using Catch::Approx;
using osc::FrameMeter;
using Part = FrameMeter::Part;
using Show = FrameMeter::Show;

namespace {

/// A meter that is on for the life of a test; the overlay's own is left alone after it.
struct Meter {
    FrameMeter& of = FrameMeter::instance();
    double now = 1000;
    Meter() {
        of.show(Show::Nothing);
        of.show(Show::Figures);
        of.next_frame_at(now);
    }
    ~Meter() { of.show(Show::Nothing); }

    void spend(Part part, double ms) { of.lap_at(part, now += ms / 1000); }
    void frame(double game, double scene, double waiting, double rest) {
        spend(Part::Game, game);
        spend(Part::Scene, scene);
        spend(Part::Waiting, waiting);
        of.next_frame_at(now += rest / 1000);
    }
};

double sum(const auto& parts) {
    return std::accumulate(parts.begin(), parts.end(), 0.0);
}

} // namespace

TEST_CASE("performance overlay: frames a second times the time of one is a second",
          "[overlay]") {
    Meter meter;
    for (int i = 0; i < 700; ++i) meter.frame(i % 6 == 0 ? 4 : 0, 2 + i % 3, 5, 1.5);
    const auto now = meter.of.figures_at(meter.now);
    CHECK(now.fps * now.frame_ms == Approx(1000));
    CHECK(sum(now.part_ms) == Approx(now.frame_ms).epsilon(1e-4));
    CHECK(now.slowest_ms >= now.frame_ms);
    // Each frame's parts are all of it, whatever nobody named being the interface's.
    for (size_t n = 0; n < 50; ++n) {
        const auto& frame = meter.of.frame(n);
        CHECK(sum(frame.part) == Approx(frame.ms).epsilon(1e-4));
    }
}

TEST_CASE("performance overlay: a few slow frames show in the slowest hundredth",
          "[overlay]") {
    Meter meter;
    for (int i = 0; i < 1000; ++i) meter.frame(0, 4, 4, i % 100 == 50 ? 72 : 2);
    // One in a hundred is eight times as long as the others.
    const auto now = meter.of.figures_at(meter.now);
    CHECK(now.slowest_ms == Approx(80).epsilon(0.02));
    CHECK(now.frame_ms < 12);
    // Ten good seconds later it is forgotten.
    for (int i = 0; i < 1100; ++i) meter.frame(0, 4, 4, 2);
    CHECK(meter.of.figures_at(meter.now).slowest_ms == Approx(10).epsilon(0.02));
}

TEST_CASE("performance overlay: ticks against the speed that is asked for",
          "[overlay]") {
    for (const double speed : {1.0, 2.0, 4.0}) {
        Meter meter;
        meter.of.set_speed(speed, false);
        const double between = 100 / speed;
        osc::u64 scripts = 5'000'000; // of the match before the overlay was opened
        for (int i = 0; i < 200; ++i) {
            meter.now += 8.0 / 1000;
            meter.of.ticked_at(meter.now, scripts += 2000);
            meter.of.next_frame_at(meter.now += (between - 8) / 1000);
        }
        auto now = meter.of.figures_at(meter.now);
        CHECK(now.asked == Approx(10 * speed));
        CHECK(now.ticks_per_second == Approx(now.asked).epsilon(0.01));
        CHECK(now.may_take_ms * now.asked == Approx(1000));
        CHECK(now.tick_ms == Approx(8).epsilon(1e-3));
        CHECK(now.scripts == Approx(0.25).epsilon(1e-3));
        CHECK(now.slowest_tick_ms >= now.tick_ms * 0.999);
        // A game that stands still asks for none.
        meter.of.set_speed(speed, true);
        now = meter.of.figures_at(meter.now);
        CHECK(now.asked == 0);
        CHECK(now.ticks_per_second == 0);
    }
}

TEST_CASE("performance overlay: a tick beside the frames has its own time and takes none of theirs", "[overlay]") {
    Meter meter;
    osc::u64 scripts = 0;
    for (int i = 0; i < 100; ++i) {
        for (int n = 0; n < 6; ++n) meter.frame(0, 3, 12, 1);
        meter.of.ticked_beside_at(meter.now, 40, scripts += 10'000);
    }
    const auto now = meter.of.figures_at(meter.now);
    CHECK(now.tick_ms == Approx(40));
    CHECK(now.scripts == Approx(0.25).epsilon(1e-3));
    CHECK(now.frame_ms == Approx(16));
    CHECK(now.part_ms[static_cast<size_t>(Part::Game)] == 0);
}

TEST_CASE("performance overlay: nothing is measured or kept while it is not shown",
          "[overlay]") {
    auto& meter = FrameMeter::instance();
    meter.show(Show::Nothing);
    CHECK_FALSE(FrameMeter::on());
    const auto step = [] {
        FrameMeter::next_frame();
        FrameMeter::lap(Part::Scene);
        FrameMeter::ticked(17);
    };
    for (int i = 0; i < 3; ++i) step();
    CHECK(meter.frames() == 0);
    // Shown, the same calls count; the frame that is open is not one of them yet.
    meter.toggle(Show::Figures);
    for (int i = 0; i < 3; ++i) step();
    CHECK(meter.frames() == 2);
    meter.toggle(Show::Figures);
    CHECK(meter.shown() == Show::Nothing);
    CHECK(meter.frames() == 0);
}

TEST_CASE("performance overlay: what each key does", "[overlay]") {
    auto& meter = FrameMeter::instance();
    meter.show(Show::Nothing);
    // One of our own goes round.
    for (const Show next : {Show::Figures, Show::Chart, Show::Nothing}) {
        meter.cycle();
        CHECK(meter.shown() == next);
    }
    // The game's two each open theirs, change to it from the other, and close it.
    meter.toggle(Show::Figures);
    meter.toggle(Show::Chart);
    CHECK(meter.shown() == Show::Chart);
    meter.toggle(Show::Chart);
    CHECK(meter.shown() == Show::Nothing);
}

TEST_CASE("performance overlay: it lies free of the economy and of the buttons",
          "[overlay]") {
    using osc::renderer::PerformanceOverlay;
    // The economy panel ends at 340 and 66, the middle buttons reach 90 to either side.
    for (const osc::u32 width : {1024u, 1280u, 1440u, 1600u, 1920u, 2560u}) {
        const auto box = PerformanceOverlay::box(Show::Chart, width, 6);
        INFO(width);
        CHECK(box.x >= 340);
        CHECK(box.x + box.w <= static_cast<float>(width));
        const bool beside = box.x + box.w <= static_cast<float>(width) / 2 - 90;
        CHECK((beside || box.y >= 66));
        CHECK(box.h > PerformanceOverlay::box(Show::Figures, width, 6).h);
        CHECK(box.h > PerformanceOverlay::box(Show::Chart, width, 5).h);
    }
}

TEST_CASE("Frame_Time of the engine statistics is the original's running mean",
          "[overlay]") {
    osc::EngineFrameTime time;
    float expected = 0;
    for (const float dt : {0.02f, 0.02f, 0.5f, 0.01f}) {
        time.next(dt);
        expected = expected * 0.9f + dt * 0.1f; // EXE 0x7ffe60
        CHECK(time.seconds == Approx(expected));
    }
    for (int i = 0; i < 300; ++i) time.next(0.02f);
    CHECK(1 / time.seconds == Approx(50).epsilon(1e-3));
}
