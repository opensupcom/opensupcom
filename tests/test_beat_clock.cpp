// When beats begin and when they are shown, played through with a match that takes so and so long.
#include "core/beat_clock.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <random>
#include <utility>

using Catch::Approx;
using osc::BeatClock;

namespace {

constexpr double BEAT = 0.1;

/// A frame loop as FrameLoop's, with its times made up.
struct Played {
    int shown = 0, calculated = 0, dropped = 0, busy = 0, frames = 0;
    double least_room = 1e9;    ///< from the beginning of a beat to where it is due, in real seconds
    double still = 0;           ///< real seconds in which nothing moved
    double latest_begin = 0;    ///< after the beat before was shown
};

/// The thread and the frames as they work on each other in FrameLoop: one beat after the other until there are as
/// many as were asked for, by then, or somebody has said that it is enough.
struct Thread {
    double takes, ready_at = 0;
    int asked = 0, done = 0;
    bool works = false, enough = false;

    void begin(double now, int beats) { *this = {takes, now + takes, beats, 0, true, false}; }
    void until(double now) {
        while (works && ready_at <= now) {
            ++done;
            works = done < asked && !enough;
            if (works) ready_at += takes;
        }
    }
};

/// `own` is what a frame does by itself before a beat begins.
Played play(double seconds, double speed, double later, double frame, double takes, unsigned seed = 1, double own = 0) {
    BeatClock clock(BEAT, later);
    Thread thread{takes};
    std::mt19937 dice(seed);
    Played p;
    int waiting = 0;
    double began = 0, since_shown = 0, late = 0;
    for (double now = 0; now < seconds; ++p.frames) {
        double dt = frame * (0.8 + 0.4 * (dice() % 1000) / 1000);
        now += dt;
        dt += std::exchange(late, 0);
        since_shown += dt;
        thread.until(now);
        if (thread.works) {
            const auto found = clock.at_work(now - began);
            thread.enough |= found.enough;
            if (found.wait) {
                late = std::min(thread.ready_at - now, BeatClock::TIME_FOR_ITS_END);
                now += late;
                thread.until(now + 1e-9);
            }
        }
        const bool rests = !thread.works;
        if (rests) {
            if (thread.enough && thread.done > 0 && thread.done < thread.asked) clock.cut_short();
            waiting += thread.done;
            p.calculated += std::exchange(thread.done, 0);
        } else {
            ++p.busy;
        }
        const double before = clock.share();
        clock.pass(dt, speed);
        CHECK((clock.share() >= 0 && clock.share() <= 1));
        if (before >= 1 && waiting == 0) p.still += dt;
        for (; clock.due() && waiting > 0; --waiting, ++p.shown) {
            clock.shown();
            since_shown = 0;
        }
        if (!rests) {
            thread.asked = clock.go_on(waiting);
            continue;
        }
        int dropped = 0;
        const int begun = clock.begin(waiting, dropped);
        p.dropped += dropped;
        if (begun == 0) continue;
        if (waiting == 0) p.latest_begin = std::max(p.latest_begin, since_shown);
        if (begun == 1) p.least_room = std::min(p.least_room, (BEAT - clock.owed()) / speed);
        now += own;
        late += own;
        thread.begin(began = now, begun);
    }
    return p;
}

} // namespace

TEST_CASE("a match that keeps up shows ten beats a second at every speed, none late and none lost", "[beat-clock]") {
    for (const double speed : {0.25, 1.0, 2.0, 4.0, 10.0})
        for (const double frame : {1 / 144.0, 1 / 60.0, 1 / 31.0}) {
            INFO("speed " << speed << ", frame " << frame);
            const auto p = play(60, speed, 0, frame, 0.0002);
            CHECK(p.shown == Approx(60 * speed / BEAT).epsilon(0.01));
            CHECK(p.dropped == 0);
            CHECK(p.still < 0.02 * 60);
            // Never more ahead than the next frame will show, or the beat after.
            CHECK(p.calculated - p.shown <= 2 + static_cast<int>(frame * 1.2 * speed / BEAT));
        }
}

TEST_CASE("a beat has the whole time until it is due, less what it waits for orders", "[beat-clock]") {
    for (const double later : {0.0, 0.03, 0.06}) {
        INFO("later " << later);
        const auto p = play(60, 1, later, 1 / 60.0, 0.01);
        const double frame = 1.2 / 60;
        CHECK(p.least_room > BEAT - later - 2 * frame);
        CHECK(p.latest_begin >= later);
        CHECK(p.latest_begin < later + 2 * frame);
        CHECK(p.dropped == 0);
    }
    // Slowed down there is no reason to begin early.
    CHECK(play(60, 0.25, 0, 1 / 60.0, 0.01).latest_begin > 0.25);
}

TEST_CASE("a beat that takes nearly all of its time is not late, and one that takes more loses no frame", "[beat-clock]") {
    const auto nearly = play(60, 1, 0, 1 / 60.0, 0.07);
    CHECK(nearly.dropped == 0);
    CHECK(nearly.shown == Approx(600).epsilon(0.01));
    CHECK(nearly.frames == play(60, 1, 0, 1 / 60.0, 0.001).frames);
    // Too slow for its speed: the match goes as fast as it can, and what is shown still glides from beat
    // to beat but for the end of each.
    const auto slow = play(60, 1, 0, 1 / 60.0, 0.15);
    CHECK(slow.shown < 60 / 0.15 + 1);
    CHECK(slow.shown > 60 / (0.15 + 2 * 1.2 / 60));
    CHECK(slow.dropped > 0);
    // It moves for four fifths of a beat's own time, 80 of 150 ms.
    CHECK(slow.still < (0.07 + 1.2 / 60) / 0.15 * 60);
    // Whatever is not shown of the game's time is given up, so the speed on the screen is right.
    CHECK(slow.shown + slow.dropped == Approx(60 / BEAT).epsilon(0.01));
    CHECK(slow.busy > slow.frames / 2);
}

TEST_CASE("a match that was too slow goes on, however long a beat waits for orders", "[beat-clock]") {
    for (const double later : {0.0, 0.02, 0.04, 0.09}) {
        INFO("waits " << later);
        // Always too slow: as many as can be calculated one after the other, less a frame for each.
        const auto slow = play(60, 1, later, 1 / 240.0, 0.13);
        CHECK(slow.shown > 60 / 0.13 * 0.9);
        CHECK(slow.shown + slow.dropped == Approx(60 / BEAT).epsilon(0.01));
        // Too slow only because it waits. After one that was late the next ten do not.
        const auto waits = play(60, 1, later, 1 / 240.0, 0.08);
        CHECK(waits.shown > 60 / BEAT * 0.9);
        CHECK(waits.still < 60 * 0.1);
    }
}

TEST_CASE("a fast game has the beats that there is time for, and glides or drops what is too much", "[beat-clock]") {
    // Ten times the speed is a hundred beats a second. Of 8 ms each they just fit.
    const auto fits = play(60, 10, 0, 1 / 60.0, 0.008);
    CHECK(fits.shown > 60 / BEAT * 10 * 0.85);
    CHECK(fits.shown + fits.dropped == Approx(60 / BEAT * 10).epsilon(0.01));
    // On a quicker screen, or without waiting for one, no fewer.
    CHECK(play(60, 10, 0, 1 / 240.0, 0.008).shown > 60 / BEAT * 10 * 0.85);
    // Of 20 ms half of them do, and a frame never waits for more than one.
    const auto many = play(60, 10, 0, 1 / 60.0, 0.02);
    CHECK(many.shown > 60 / 0.02 * 0.6);
    CHECK(many.shown + many.dropped == Approx(60 / BEAT * 10).epsilon(0.01));
}

TEST_CASE("a fast game keeps its speed on every screen, when one thread could", "[beat-clock]") {
    // A hundred beats a second of 6 ms leave 4 ms of each 10 for the frames.
    for (const double hertz : {30.0, 60.0, 90.0, 120.0, 144.0, 165.0, 240.0, 600.0})
        for (const double own : {0.0, 0.002, 0.004}) {
            if (own * hertz > 0.6) continue;
            INFO(hertz << " frames a second, " << own * 1000 << " ms of their own");
            const auto p = play(60, 10, 0, 1 / hertz, 0.006, 1, own);
            CHECK(p.shown > 60 / BEAT * 10 * 0.97);
        }
    // Slower than that it goes by the speed as well.
    for (const double speed : {1.6, 2.5, 4.0, 6.3}) {
        INFO("speed " << speed);
        CHECK(play(60, speed, 0, 1 / 144.0, 0.008, 1, 0.001).shown > 60 / BEAT * speed * 0.97);
    }
}

TEST_CASE("one long frame is caught up, for the match was ready", "[beat-clock]") {
    BeatClock clock(BEAT, 0);
    int dropped = 0;
    clock.pass(0.02, 1);
    REQUIRE(clock.begin(0, dropped) == 1);
    clock.pass(0.25, 1); // a map's textures are read, and one beat waits
    REQUIRE(clock.due());
    clock.shown();
    CHECK(clock.due());
    const int next = clock.begin(0, dropped);
    CHECK((next >= 1 && dropped == 0));
    // The match itself was late: what it has lost is lost.
    BeatClock slow(BEAT, 0);
    slow.pass(0.02, 1);
    slow.begin(0, dropped);
    slow.pass(0.25, 1);
    CHECK(slow.go_on(0) == 1); // and no second one, for the interface waits for its turn
    slow.shown();
    CHECK(slow.begin(0, dropped) >= 1);
    CHECK((dropped == 1 && slow.owed() == Approx(BEAT / 5)));
}
