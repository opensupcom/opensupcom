// The profiler answers two questions, "what is slow all the time?" and "what makes it
// stutter?", and an average mixes them up.

#include <catch2/catch_test_macros.hpp>

#include "core/profiler.hpp"

#include <algorithm>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>
#include <vector>

namespace {

/// On for the test, and off again: there is one profiler in the program.
struct Measuring {
    osc::Profiler& p = osc::Profiler::instance();
    Measuring() { p.set_enabled(true); }
    ~Measuring() { p.set_enabled(false); }
    template <class Work> void frame(Work work) {
        p.begin_frame();
        work();
        p.end_frame();
    }
};

void wait(int milliseconds) { std::this_thread::sleep_for(std::chrono::milliseconds(milliseconds)); }

const osc::ProfileZoneStats* zone(const char* name) {
    auto& p = osc::Profiler::instance();
    for (osc::u32 i = 0; i < p.zone_count(); ++i)
        if (std::strcmp(p.zone_stats()[i].name, name) == 0) return &p.zone_stats()[i];
    return nullptr;
}

} // namespace

TEST_CASE("Profiler: percentiles tell a steady cost from a stall", "[profiler]") {
    Measuring m;
    // A busy computer sleeps longer than it is asked to, so it is held against what it slept.
    std::vector<osc::f64> slept;
    // As many as it looks back on, or frames of an earlier test count.
    for (osc::u32 i = 0; i < osc::Profiler::HISTORY_SIZE; ++i)
        m.frame([&] {
            const auto from = std::chrono::steady_clock::now();
            wait(i % 20 == 19 ? 40 : 2);
            slept.push_back(std::chrono::duration<osc::f64, std::micro>(std::chrono::steady_clock::now() - from).count());
        });
    std::sort(slept.begin(), slept.end());
    osc::f64 p50 = 0, p95 = 0, p99 = 0, most = 0;
    m.p.frame_percentiles(p50, p95, p99, most);
    CHECK(p50 >= slept[slept.size() / 2 - 2]);
    CHECK(most >= slept.back());
    CHECK(p50 < most);
    CHECK((p50 <= p95 && p95 <= p99 && p99 <= most));
}

TEST_CASE("Profiler: a zone inside a zone", "[profiler]") {
    Measuring m;
    m.frame([] {
        PROFILE_ZONE("Outer zone");
        PROFILE_ZONE("Inner zone");
        wait(2);
    });
    const auto *outer = zone("Outer zone"), *inner = zone("Inner zone");
    REQUIRE((outer && inner));
    CHECK(inner->depth == outer->depth + 1);
    CHECK(inner->last_us >= 2000);
    CHECK(outer->last_us >= inner->last_us);
    CHECK(outer->self_us < inner->last_us);
}

TEST_CASE("Profiler: a zone that did not run has no time in that frame", "[profiler]") {
    Measuring m;
    m.frame([] {
        PROFILE_ZONE("Now and then");
        wait(2);
    });
    REQUIRE(zone("Now and then"));
    CHECK(zone("Now and then")->last_us >= 2000);
    m.frame([] {});
    CHECK(zone("Now and then")->last_us == 0);
    CHECK(zone("Now and then")->avg_us >= 2000); // of the frames it ran in
}

TEST_CASE("Profiler: every frame is a row of the file", "[profiler]") {
    const auto path = (std::filesystem::temp_directory_path() / "osc_profiler_rows.txt").string();
    {
        Measuring m;
        REQUIRE(m.p.record_rows(path.c_str()));
        for (osc::u32 tick : {7u, 8u}) {
            m.p.set_tick(tick);
            m.frame([&] {
                PROFILE_ZONE("In a row");
                m.p.count("rows", 5);
                wait(1);
            });
        }
        m.p.record_rows("/dev/null");
    }
    std::ifstream file(path);
    std::string line, all;
    int frames = 0;
    while (std::getline(file, line)) {
        all += line + '\n';
        frames += line.starts_with("F ");
    }
    INFO(all);
    CHECK(frames == 2);
    CHECK(all.find(" In a row\n") != std::string::npos);
    CHECK(all.find(" rows\n") != std::string::npos);
    CHECK(all.find("F 7 ") < all.find("F 8 "));
    file.close();
    std::filesystem::remove(path);
}

TEST_CASE("Profiler: a counter counts one frame", "[profiler]") {
    Measuring m;
    m.frame([&] {
        m.p.count("things", 3);
        m.p.count("things");
    });
    const osc::ProfileCounter* things = nullptr;
    for (osc::u32 i = 0; i < m.p.counter_count(); ++i)
        if (std::strcmp(m.p.counter_stats()[i].name, "things") == 0) things = &m.p.counter_stats()[i];
    REQUIRE(things);
    CHECK(things->last == 4);
    m.frame([] {});
    CHECK(things->last == 0);
    CHECK(things->total == 4);
}

TEST_CASE("Profiler: what another thread has measured comes to the frame that takes it over", "[profiler]") {
    Measuring m;
    const auto work = [&](int zones) {
        for (int i = 0; i < zones; ++i) {
            PROFILE_ZONE("On both threads");
            m.p.count("on both threads");
        }
    };
    osc::Profiler::Track track;
    m.frame([&] {
        std::thread other([&] {
            osc::Profiler::use(&track);
            PROFILE_ZONE("The other thread");
            work(3000);
        });
        PROFILE_ZONE("The main thread");
        work(2000);
        other.join();
    });
    REQUIRE((zone("On both threads") && zone("The other thread")));
    CHECK(zone("On both threads")->call_count == 2000);
    CHECK(zone("The other thread")->call_count == 0);

    m.frame([&] { m.p.take_over(track); });
    CHECK(zone("On both threads")->call_count == 3000);
    CHECK(zone("The other thread")->call_count == 1);
    CHECK(zone("The other thread")->last_us >= zone("On both threads")->last_us);
    CHECK(zone("On both threads")->depth == zone("The other thread")->depth + 1);

    m.frame([&] { m.p.take_over(track); });
    CHECK(zone("The other thread")->call_count == 0);
    for (osc::u32 i = 0; i < m.p.counter_count(); ++i)
        if (std::strcmp(m.p.counter_stats()[i].name, "on both threads") == 0)
            CHECK(m.p.counter_stats()[i].total == 5000);
}

TEST_CASE("Profiler: a zone can count its thread's instructions, waiting costs none", "[profiler]") {
    Measuring m;
    if (!m.p.set_unit(osc::ProfileUnit::Instructions)) { // then it stays with the time
        m.frame([] { PROFILE_ZONE("Little work, long wait"); wait(20); });
        CHECK(zone("Little work, long wait")->last_us > 10'000);
        return;
    }
    const auto work = [](int rounds) {
        volatile unsigned x = 1;
        for (int i = 0; i < rounds; ++i) x = x * 33 + 7;
    };
    m.frame([&] {
        { PROFILE_ZONE("Little work, long wait"); work(1'000'000); wait(20); }
        { PROFILE_ZONE("Ten times the work"); work(10'000'000); }
    });
    m.p.set_unit(osc::ProfileUnit::Microseconds);
    const auto little = zone("Little work, long wait")->last_us;
    const auto much = zone("Ten times the work")->last_us;
    INFO(little << " and " << much << " thousand instructions");
    CHECK(little > 1000); // at least one instruction a round
    CHECK(much > 8 * little);
    CHECK(much < 12 * little);
}
