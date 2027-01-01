#include "core/match_thread.hpp"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers.hpp>

#include <atomic>
#include <cfenv>
#include <chrono>
#include <stdexcept>
#include <thread>
#include <vector>

using osc::MatchThread;
using namespace std::chrono_literals;

TEST_CASE("one beat after the other is calculated on a thread of its own", "[match-thread]") {
    MatchThread match;
    std::vector<int> beats; // plain memory: who has the match hands it over with it
    std::thread::id there;
    for (int i = 0; i < 300; ++i) {
        match.start([&, i] {
            there = std::this_thread::get_id();
            beats.push_back(i);
        });
        match.finish();
        REQUIRE(beats.size() == static_cast<size_t>(i) + 1);
        beats.push_back(-i);
        beats.pop_back();
    }
    CHECK(there != std::this_thread::get_id());
    CHECK((beats.front() == 0 && beats.back() == 299));
}

TEST_CASE("nobody waits for a beat but who asks for its end", "[match-thread]") {
    MatchThread match;
    std::atomic<bool> go = false;
    match.start([&] { go.wait(false); });
    CHECK_FALSE(MatchThread::match_rests());
    CHECK_FALSE(match.wait_for(2ms));
    go = true;
    go.notify_all();
    match.wait();
    CHECK(MatchThread::match_rests());
    CHECK(match.wait_for(0ms));
}

TEST_CASE("a fault in a beat comes to who takes it in, once, and the thread lives on", "[match-thread]") {
    MatchThread match;
    match.start([] { throw std::runtime_error("the bridge is out"); });
    match.wait(); // is no place for it
    CHECK_THROWS_WITH(match.finish(), "the bridge is out");
    CHECK_NOTHROW(match.finish());
    int beats = 0;
    match.start([&] { ++beats; });
    match.finish();
    CHECK(beats == 1);
}

namespace {
/// So deep that it takes six megabytes; a new thread of the system has half of one on a Mac.
int deep(int levels) {
    volatile char room[1024];
    room[levels % 1024] = static_cast<char>(levels);
    return levels == 0 ? room[0] : deep(levels - 1) + (room[levels % 1024] != 0);
}
} // namespace

TEST_CASE("scripts that call each other deeply have as much room there as on the main thread", "[match-thread]") {
#ifdef OSC_SANITIZERS
    constexpr int LEVELS = 600; // each level is much larger there
#else
    constexpr int LEVELS = 6000;
#endif
    MatchThread match;
    int found = 0;
    match.start([&] { found = deep(LEVELS); });
    match.finish();
    CHECK(found == deep(LEVELS));
}

TEST_CASE("it rounds as the thread that made it", "[match-thread]") {
    const int before = std::fegetround();
    for (const int way : {FE_UPWARD, FE_TONEAREST}) {
        std::fesetround(way);
        MatchThread match;
        int there = -1;
        match.start([&] { there = std::fegetround(); });
        match.finish();
        CHECK(there == way);
    }
    std::fesetround(before);
}

TEST_CASE("who comes to the match while a beat is calculated waits, and it is counted", "[match-thread]") {
    MatchThread match;
    const auto before = MatchThread::intrusions();
    int state = 0;
    match.start([&] {
        MatchThread::ask("the match itself"); // its own scripts ask all the time
        std::this_thread::sleep_for(20ms);
        state = 7;
    });
    MatchThread::ask("a test");
    CHECK(state == 7);
    CHECK(MatchThread::intrusions() == before + 1);
    MatchThread::ask("a test"); // it rests
    CHECK(MatchThread::intrusions() == before + 1);
}

TEST_CASE("it goes only when the beat is over", "[match-thread]") {
    std::atomic<int> over = 0;
    for (int i = 0; i < 50; ++i) {
        MatchThread match;
        match.start([&] {
            std::this_thread::sleep_for(1ms);
            ++over;
        });
    }
    CHECK(over == 50);
    CHECK(MatchThread::match_rests());
}
