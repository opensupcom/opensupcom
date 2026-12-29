// A thread that is ended never runs again, and nobody else is ended in its place: the numbers
// of threads are not used twice, so an old one hits nothing. One that ends itself goes on to
// its next wait, as in retail, and FAF's scripts need that.

#include <catch2/catch_test_macros.hpp>

#include "sim/thread_manager.hpp"

extern "C" {
#include <lua.h>
#include <lauxlib.h>
#include <lualib.h>
}

#include <cstring>

using osc::sim::ThreadManager;

namespace {

struct LuaFixture {
    lua_State* L = lua_open();   // Lua 5.0 — no luaL_newstate
    ThreadManager mgr{L};
    LuaFixture() {
        // They really have to wait, or they would stop by themselves. `yield` is a function of
        // C here, like the engine's own.
        lua_pushcfunction(L, [](lua_State* co) {
            lua_pushnumber(co, 1); // yielding no count ends a thread
            return lua_yield(co, 1);
        });
        lua_setglobal(L, "yield");
        mgr.register_in_registry(L);
    }
    ~LuaFixture() { lua_close(L); }

    /// Returns what ForkThread returns, by which it can be ended.
    lua_State* fork(const char* src) {
        REQUIRE(luaL_loadbuffer(L, src, std::strlen(src), "=t") == 0);
        mgr.fork_thread(L);          // consumes the function, pushes the thread
        REQUIRE(lua_type(L, -1) == LUA_TTHREAD);
        lua_State* co = lua_tothread(L, -1);
        lua_pop(L, 1);
        return co;
    }

    /// How often they have run.
    int counter() {
        lua_getglobal(L, "n");
        const int v = static_cast<int>(lua_tonumber(L, -1));
        lua_pop(L, 1);
        return v;
    }
    void set_counter(int v) {
        lua_pushnumber(L, v);
        lua_setglobal(L, "n");
    }
};

// Once a tick, for ever.
constexpr const char* kTicker = "while true do n = n + 1 yield() end";

} // namespace

TEST_CASE("killing a suspended thread stops it for good", "[thread][kill]") {
    LuaFixture f;
    f.set_counter(0);
    lua_State* h = f.fork(kTicker);

    f.mgr.resume_all(1);
    f.mgr.resume_all(2);
    const int before = f.counter();
    // More than once, because one with an error would run once.
    REQUIRE(before > 1);
    REQUIRE(f.mgr.error_count() == 0);

    f.mgr.kill_thread_by_coroutine(h);

    for (osc::u32 t = 3; t < 10; ++t) f.mgr.resume_all(t);
    REQUIRE(f.counter() == before); // not one more resume
}

TEST_CASE("a stale handle cannot kill the thread that came after it",
          "[thread][kill]") {
    // FAF's EngineerManager ends threads that are over already, all the time. Nobody else may
    // be hit.
    LuaFixture f;
    f.set_counter(0);

    lua_State* stale = f.fork("n = n + 100"); // finishes on its first resume
    f.mgr.resume_all(1);                       // runs, dies, gets reaped
    REQUIRE(f.counter() == 100);

    lua_State* live = f.fork(kTicker);
    REQUIRE(live != stale);                    // a reaped coroutine is not reused

    f.mgr.kill_thread_by_coroutine(stale);     // must hit nothing

    f.set_counter(0);
    f.mgr.resume_all(2);
    f.mgr.resume_all(3);
    REQUIRE(f.counter() > 1);                  // the live thread is untouched
    REQUIRE(f.mgr.error_count() == 0);
    f.mgr.kill_thread_by_coroutine(live);      // and is still killable
    const int after = f.counter();
    f.mgr.resume_all(4);
    REQUIRE(f.counter() == after);
}

TEST_CASE("a self-kill lets the current invocation finish, then never resumes",
          "[thread][kill]") {
    // The line after self.AIThread:Destroy() still runs.
    LuaFixture f;
    f.set_counter(0);
    lua_pushnil(f.L);
    lua_setglobal(f.L, "after_kill");

    const char* src =
        "self:Destroy()\n"            // kill myself...
        "after_kill = true\n"         // ...this MUST still run
        "yield()\n"
        "n = n + 1\n";                // ...but this must NOT
    REQUIRE(luaL_loadbuffer(f.L, src, std::strlen(src), "=t") == 0);
    // It gets itself by a global.
    f.mgr.fork_thread(f.L);
    lua_setglobal(f.L, "self");       // wrapper table, has :Destroy()

    f.mgr.resume_all(1);

    lua_getglobal(f.L, "after_kill");
    const bool ran_past_kill = lua_toboolean(f.L, -1) != 0;
    lua_pop(f.L, 1);
    REQUIRE(ran_past_kill);           // the continuation completed

    REQUIRE(f.mgr.error_count() == 0);   // it yielded cleanly, not errored

    for (osc::u32 t = 2; t < 8; ++t) f.mgr.resume_all(t);
    REQUIRE(f.counter() == 0);        // and it was never resumed again
}

TEST_CASE("killing an already-dead thread is a harmless no-op",
          "[thread][kill]") {
    LuaFixture f;
    f.set_counter(0);
    lua_State* h = f.fork(kTicker);
    f.mgr.resume_all(1);
    f.mgr.resume_all(2);
    REQUIRE(f.counter() > 1);
    REQUIRE(f.mgr.error_count() == 0);

    f.mgr.kill_thread_by_coroutine(h);
    f.mgr.kill_thread_by_coroutine(h);  // double Destroy() — TrashBag can do this
    f.mgr.kill_thread_by_coroutine(nullptr);  // a nil handle
    f.mgr.kill_thread(-1);  // Lua's LUA_NOREF sentinel, on the id path

    const int after = f.counter();
    for (osc::u32 t = 3; t < 8; ++t) f.mgr.resume_all(t);
    REQUIRE(f.counter() == after);
}
