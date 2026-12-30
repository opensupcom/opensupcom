// How many ticks a frame plays, and how fast a game says that it goes.
#include <catch2/catch_test_macros.hpp>

#include "core/due_ticks.hpp"
#include "core/game_profile.hpp"
#include "core/game_state.hpp"

#include <algorithm>

namespace {

constexpr double kTick = 0.1, kTime = 0.012;

/// So many frames of a game at `speed`, in which a tick costs `cost` seconds and the picture the rest of
/// a sixtieth, or 4 ms.
struct Game {
    double clock = 0, owed = 0, longest = 0;
    int ticks = 0, dropped = 0, most = 0;

    Game(double speed, double cost, int frames) {
        double dt = 1.0 / 60;
        for (int i = 0; i < frames; ++i) {
            owed += dt * speed;
            const double begin = clock;
            const auto played = osc::play_due_ticks(owed, kTick, kTime, [&] { return clock; },
                                                    [&] { return clock += cost, true; });
            ticks += played.played;
            dropped += played.dropped;
            most = std::max(most, played.played);
            longest = std::max(longest, clock - begin);
            clock = std::max(clock + 0.004, begin + 1.0 / 60);
            dt = clock - begin;
        }
    }
};

} // namespace

TEST_CASE("Ticks that are quick enough come as fast as the speed asks", "[speed]") {
    for (const double speed : {0.1, 1.0, 2.5, 10.0}) {
        const Game game(speed, 0.0005, 600);
        CAPTURE(speed);
        CHECK(std::abs(game.ticks - speed * game.clock / kTick) <= 1.5);
        CHECK(game.dropped == 0);
    }
}

TEST_CASE("Slow ticks leave the frame its picture, and are not owed", "[speed]") {
    for (const double cost : {0.003, 0.03, 0.2}) {
        const Game game(100, cost, 600);
        CAPTURE(cost);
        CHECK(game.longest <= kTime + cost);
        CHECK(game.ticks >= 600 * std::max(1.0, kTime / cost) - 60);
        CHECK(game.dropped > 0);
        CHECK(game.owed < kTick);
    }
    // At the usual speed nothing is dropped as long as a tick has time in a frame or in six of them.
    CHECK(Game(1, 0.08, 600).dropped == 0);
}

TEST_CASE("As fast as it goes is no more than a hundred ticks a frame", "[speed]") {
    const Game game(100000, 0, 10);
    CHECK(game.most == osc::kMostTicksPerFrame);
    CHECK(game.ticks == 1000);
}

TEST_CASE("No tick follows one that has stopped the game", "[speed]") {
    double owed = 1;
    const auto ticks = osc::play_due_ticks(owed, kTick, kTime, [] { return 0.0; }, [n = 0]() mutable { return ++n < 3; });
    CHECK(ticks.played == 3);
    CHECK(ticks.dropped == 0);
    CHECK(owed <= kTick); // and does not come all at once when it goes on
}

TEST_CASE("The speed that is kept is the one asked for, until ticks are dropped", "[speed]") {
    osc::GameStateManager game;
    REQUIRE(game.ask_game_speed(10));
    CHECK(game.kept_speed() == 10);
    game.note_ticks(0.5, 5, 45);
    CHECK(game.kept_speed() == 10); // not before a second is over
    game.note_ticks(0.5, 5, 45);
    CHECK(game.kept_speed() == 0);
    game.note_ticks(1, 40, 60);
    CHECK(game.kept_speed() == 6);
    game.note_ticks(1, 100, 0);
    CHECK(game.kept_speed() == 10);
    game.note_ticks(1, 40, 60);
    REQUIRE(game.ask_game_speed(-10));
    CHECK(game.kept_speed() == -10);
    game.note_ticks(1, 0, 0); // a tick every second, and this one had none
    CHECK(game.kept_speed() == -10);
}

TEST_CASE("The original ends at ten times, FAF nowhere", "[speed]") {
    const auto before = osc::game_profile();
    osc::GameStateManager game;
    osc::set_game_profile(osc::GameProfile::VanillaExe);
    REQUIRE(game.ask_game_speed(99));
    CHECK(game.game_speed() == 10);
    osc::set_game_profile(osc::GameProfile::FafExe);
    REQUIRE(game.ask_game_speed(99));
    CHECK(game.game_speed() == 50);
    REQUIRE(game.ask_game_speed(-99));
    CHECK(game.game_speed() == -10);
    osc::set_game_profile(before);
}
