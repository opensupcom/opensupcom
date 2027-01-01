// What a yielded value means to the scheduler, as in both programs: a count n resumes the
// thread max(1, n - 1) ticks later, zero runs it again inside the same tick, no value ends it,
// and a value that is not a count ends it with an error. And SuspendCurrentThread, ResumeThread
// and CurrentThread.

#include <catch2/catch_test_macros.hpp>

#include "lua/engine_bindings.hpp"
#include "lua/lua_state.hpp"
#include "sim/thread_manager.hpp"
#include "sim/waitable.hpp"

extern "C" {
#include <lua.h>
#include <lauxlib.h>
#include <lualib.h>
}

#include <algorithm>
#include <random>
#include <string>
#include <vector>

using osc::sim::ThreadManager;

namespace {

struct WaitFixture {
    osc::lua::LuaState state;
    lua_State* L = state.raw();
    ThreadManager mgr{L};
    osc::u32 tick = 0;
    WaitFixture() {
        osc::lua::register_blueprint_bindings(state);
        lua_settop(L, 0);
        mgr.register_in_registry(L);
        REQUIRE(lua_dostring(L, "ran = {} now = 0 log = ''") == 0);
    }

    /// Fork `body`; every `mark()` in it records the tick it ran in.
    void fork(const std::string& body) {
        const std::string src =
            "local mark = function() ran[table_n + 1] = now "
            "table_n = table_n + 1 end\n" + body;
        REQUIRE(lua_dostring(L, "table_n = 0") == 0);
        REQUIRE(luaL_loadbuffer(L, src.c_str(), src.size(), "=t") == 0);
        mgr.fork_thread(L);
        lua_settop(L, 0);
    }
    /// Fork `body` as given and keep the thread in the global `name`.
    void fork_as(const char* name, const std::string& body) {
        REQUIRE(luaL_loadbuffer(L, body.c_str(), body.size(), name) == 0);
        mgr.fork_thread(L);
        lua_setglobal(L, name);
        lua_settop(L, 0);
    }
    std::string log() {
        lua_getglobal(L, "log");
        const std::string v = lua_tostring(L, -1);
        lua_settop(L, 0);
        return v;
    }
    void run(int ticks) {
        for (int i = 0; i < ticks; ++i) {
            ++tick;
            lua_pushnumber(L, tick);
            lua_setglobal(L, "now");
            mgr.resume_all(tick);
        }
    }
    std::vector<int> ran() {
        std::vector<int> out;
        lua_getglobal(L, "ran");
        for (int i = 1;; ++i) {
            lua_rawgeti(L, -1, i);
            if (!lua_isnumber(L, -1)) break;
            out.push_back(static_cast<int>(lua_tonumber(L, -1)));
            lua_pop(L, 1);
        }
        lua_settop(L, 0);
        return out;
    }
};

} // namespace

TEST_CASE("a yielded count n resumes the thread max(1, n - 1) ticks later",
          "[thread][wait]") {
    for (int n : {1, 2, 3, 11, 21}) {
        WaitFixture f;
        f.fork("mark() coroutine.yield(" + std::to_string(n) + ") mark()");
        f.run(n + 3);
        const std::vector<int> want = {1, 1 + std::max(1, n - 1)};
        CAPTURE(n);
        CHECK(f.ran() == want);
        CHECK(f.mgr.error_count() == 0);
    }
}

TEST_CASE("a fractional count is truncated before the rule applies",
          "[thread][wait]") {
    WaitFixture f;
    f.fork("mark() coroutine.yield(3.9) mark()");
    f.run(8);
    CHECK(f.ran() == std::vector<int>{1, 3});
}

TEST_CASE("a count of zero runs the thread again in the same tick",
          "[thread][wait]") {
    WaitFixture f;
    f.fork("mark() coroutine.yield(0) mark() coroutine.yield(0.5) mark()"
           " coroutine.yield(1) mark()");
    f.run(4);
    CHECK(f.ran() == std::vector<int>{1, 1, 1, 2});
}

TEST_CASE("a thread that yields no count is finished", "[thread][wait]") {
    struct Row { const char* yielded; size_t errors; };
    for (const Row& row : {Row{"", 0}, Row{"nil", 1}, Row{"'2'", 1},
                           Row{"-2", 1}, Row{"1e30", 1}}) {
        WaitFixture f;
        f.fork(std::string("mark() coroutine.yield(") + row.yielded +
               ") mark()");
        f.run(6);
        CAPTURE(row.yielded);
        CHECK(f.ran() == std::vector<int>{1});
        CHECK(f.mgr.error_count() == row.errors);
        CHECK(f.mgr.active_count() == 0);
    }
}

namespace {
/// Appends the thread's letter once per wake, asleep in between.
std::string sleeper(const char* letter) {
    return std::string("while true do log = log .. '") + letter +
           "' SuspendCurrentThread() end";
}
struct TestWaitable : osc::sim::Waitable {
    explicit TestWaitable(osc::Side side = osc::Side::Match) : Waitable(side) {}
    bool is_done() const override { return false; }
    bool is_cancelled() const override { return false; }
};
} // namespace

TEST_CASE("a suspended thread sleeps until ResumeThread, then runs once",
          "[thread][suspend]") {
    WaitFixture f;
    f.fork_as("a", sleeper("a"));
    f.run(20);
    CHECK(f.log() == "a");
    REQUIRE(lua_dostring(f.L, "ResumeThread(a) ResumeThread(a)") == 0);
    f.run(20);
    CHECK(f.log() == "aa");
    CHECK(f.mgr.error_count() == 0);
}

TEST_CASE("a resumed thread runs in the pass that resumed it, last",
          "[thread][suspend]") {
    WaitFixture f;
    f.fork_as("a", sleeper("a"));
    f.fork_as("b", "coroutine.yield(3) log = log .. 'b' ResumeThread(a)"
                   " log = log .. 'B'");
    f.fork_as("c", "coroutine.yield(3) log = log .. 'c'");
    f.run(3);
    CHECK(f.log() == "abBca");
    f.run(5);
    CHECK(f.log() == "abBca");
}

TEST_CASE("ResumeThread also ends a timed wait", "[thread][suspend]") {
    WaitFixture f;
    f.fork_as("a", "coroutine.yield(100) log = log .. 'a' coroutine.yield(100)"
                   " log = log .. 'A'");
    f.run(5);
    CHECK(f.log().empty());
    REQUIRE(lua_dostring(f.L, "ResumeThread(a)") == 0);
    f.run(1);
    CHECK(f.log() == "a");
    f.run(98);
    CHECK(f.log() == "a");
    f.run(1);
    CHECK(f.log() == "aA");
}

TEST_CASE("ResumeThread leaves a WaitFor wait alone, its event ends it",
          "[thread][suspend]") {
    WaitFixture f;
    TestWaitable event;
    lua_pushstring(f.L, "event");
    lua_pushlightuserdata(f.L, static_cast<osc::sim::Waitable*>(&event));
    lua_rawset(f.L, LUA_GLOBALSINDEX);
    f.fork_as("a", "coroutine.yield(event) log = log .. 'a' coroutine.yield(9)"
                   " log = log .. 'A'");
    f.run(2);
    REQUIRE(event.waiting_thread_ref() >= 0);
    REQUIRE(lua_dostring(f.L, "ResumeThread(a)") == 0);
    f.run(3);
    CHECK(f.log().empty());
    f.mgr.wake_thread(event.waiting_thread_ref());
    f.run(1);
    CHECK(f.log() == "a");
    // A second signal must not cut the timed wait that followed short.
    f.mgr.wake_thread(event.waiting_thread_ref());
    f.run(7);
    CHECK(f.log() == "a");
    f.run(1);
    CHECK(f.log() == "aA");
}

TEST_CASE("among many threads that come, sleep and go the right one is ended and woken",
          "[thread][suspend][kill]") {
    WaitFixture f;
    std::mt19937 random(5);
    const auto lua = [&](const std::string& text) { REQUIRE(lua_dostring(f.L, text.c_str()) == 0); };
    // Orders from outside, and orders from a thread in the middle of a pass.
    lua("count, asked, thread, todo = {}, {}, {}, {}\n"
        "function sleep_and_count(i) while true do SuspendCurrentThread() coroutine.yield(1) "
        "count[i] = count[i] + 1 end end");
    f.fork_as("driver", "while true do for i, what in todo do what() todo[i] = nil end coroutine.yield(1) end");
    std::vector<int> expected, alive;
    for (int round = 0; round < 400; ++round) {
        if (round % 2 == 0) {
            const int i = static_cast<int>(expected.size()) + 1;
            lua("count[" + std::to_string(i) + "] = 0");
            f.fork_as("last", "return sleep_and_count(" + std::to_string(i) + ")");
            lua("thread[" + std::to_string(i) + "] = last");
            expected.push_back(0);
            f.run(1); // now it sleeps
            alive.push_back(i);
        }
        const int i = 1 + static_cast<int>(random() % expected.size());
        const auto living = std::find(alive.begin(), alive.end(), i);
        const bool ends = random() % 4 == 0; // also one that is over already
        const std::string order = (ends ? "thread[" : "ResumeThread(thread[") + std::to_string(i) +
                                  (ends ? "]:Destroy()" : "])");
        if (random() % 2) lua(order);
        else lua("todo[1] = function() " + order + " end");
        if (living != alive.end()) {
            if (ends) alive.erase(living);
            else ++expected[static_cast<size_t>(i) - 1];
        }
        f.run(3);
        for (size_t k = 0; k < expected.size(); ++k) {
            lua("found = count[" + std::to_string(k + 1) + "]");
            lua_getglobal(f.L, "found");
            REQUIRE(static_cast<int>(lua_tonumber(f.L, -1)) == expected[k]);
            lua_settop(f.L, 0);
        }
        REQUIRE(f.mgr.active_count() == alive.size() + 1);
    }
    CHECK(f.mgr.error_count() == 0);
    CHECK(alive.size() > 20);
}

TEST_CASE("each side knows of its own waitables", "[thread][suspend]") {
    using osc::Side, osc::sim::Waitable;
    const Waitable* gone = nullptr;
    {
        const TestWaitable event{Side::Match}, camera{Side::Watcher};
        CHECK(Waitable::is_live(Side::Match, &event));
        CHECK_FALSE(Waitable::is_live(Side::Watcher, &event));
        CHECK(Waitable::is_live(Side::Watcher, &camera));
        CHECK_FALSE(Waitable::is_live(Side::Match, &camera));
        gone = &event;
    }
    CHECK_FALSE(Waitable::is_live(Side::Match, gone));
}

TEST_CASE("CurrentThread is the handle ForkThread returned",
          "[thread][suspend]") {
    WaitFixture f;
    f.fork_as("a", "if CurrentThread() == a then log = 'same' end"
                   " SuspendCurrentThread() log = log .. ' woke'");
    f.run(1);
    CHECK(f.log() == "same");
    REQUIRE(lua_dostring(f.L, "ResumeThread(a)") == 0);
    f.run(1);
    CHECK(f.log() == "same woke");
}

TEST_CASE("suspending outside a forked thread is a script error, resuming "
          "a finished thread is not", "[thread][suspend]") {
    WaitFixture f;
    CHECK(lua_dostring(f.L, "SuspendCurrentThread()") != 0);
    lua_settop(f.L, 0);
    f.fork_as("a", "log = 'a'");
    f.run(1);
    CHECK(lua_dostring(f.L, "ResumeThread(a)") == 0);
    f.run(2);
    CHECK(f.log() == "a");
}
