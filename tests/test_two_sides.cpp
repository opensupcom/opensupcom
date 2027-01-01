// The scripts of the match and those of the interface at the same time, each on a thread. What both
// write into, even by a mere question, has to be there twice or be locked.

#include <catch2/catch_test_macros.hpp>

#include "core/category_index.hpp"
#include "core/log.hpp"
#include "lua/category_utils.hpp"
#include "lua/engine_bindings.hpp"
#include "lua/lua_state.hpp"
#include "lua/lua_stubs.hpp"
#include "sim/thread_manager.hpp"
#include "sim/waitable.hpp"

extern "C" {
#include <lua.h>
#include <lauxlib.h>
}

#include <array>
#include <memory>
#include <string>
#include <thread>
#include <vector>

namespace {

using osc::Side;

struct Event final : osc::sim::Waitable {
    explicit Event(Side side) : Waitable(side) {}
    bool is_done() const override { return false; }
    bool is_cancelled() const override { return false; }
};

/// What one side's scripts do all the time. `said` is what they were told.
void run_scripts(Side side, std::string& said) {
    osc::lua::LuaState state;
    lua_State* L = state.raw();
    osc::lua::set_category_side(L, side);
    osc::lua::register_blueprint_bindings(state);
    osc::sim::ThreadManager threads{L};
    threads.register_in_registry(L);
    if (!state.do_string("turns = 0").ok()) said += "error";
    lua_settop(L, 0);
    for (int i = 0; i < 20; ++i) {
        const std::string body = "while true do turns = turns + 1 coroutine.yield(1) end";
        if (luaL_loadbuffer(L, body.c_str(), body.size(), "=turns") != 0) said += "error";
        threads.fork_thread(L);
        lua_settop(L, 0);
    }
    state.register_function("nothing", lua_stubs::noop);
    state.register_function("print", osc::log::l_print);
    const std::string mine = side == Side::Match ? "M" : "W";

    std::vector<std::unique_ptr<Event>> events;
    for (int i = 0; i < 6000; ++i) {
        const std::string name = "SIDE " + std::to_string(i % 500);
        osc::lua::push_category_name(L, name.c_str());
        osc::lua::push_category_name(L, (mine + std::to_string(i)).c_str());
        osc::lua::push_category_op(L, i % 2 ? "union" : "intersection", -2, -1);
        const osc::CategorySet unit{name, "SIDE OF NOBODY"};
        said += osc::lua::categories_match(L, -1, unit) ? 'y' : 'n';
        lua_settop(L, 0);

        events.push_back(std::make_unique<Event>(side));
        if (events.size() > 40) events.erase(events.begin() + i % 40);
        said += osc::sim::Waitable::is_live(side, events.back().get()) ? 'l' : 'd';
        threads.resume_all(static_cast<osc::u32>(i + 1));
    }
    lua_pushstring(L, "turns");
    lua_rawget(L, LUA_GLOBALSINDEX);
    said += std::to_string(static_cast<int>(lua_tonumber(L, -1)));
    if (!state.do_string("nothing()\nnothing()\nprint('" + mine + "')").ok()) said += "error";
}

} // namespace

TEST_CASE("the scripts of the match and of the interface can run at the same time", "[threads]") {
    std::string alone;
    run_scripts(Side::Match, alone);
    std::array<std::string, 2> beside;
    std::thread match([&] { run_scripts(Side::Match, beside[0]); });
    run_scripts(Side::Watcher, beside[1]);
    match.join();
    CHECK(beside[0] == alone);
    CHECK(beside[1] == alone);
    CHECK(alone.find("yl") != std::string::npos);
    CHECK(alone.find("nl") != std::string::npos);
    CHECK(alone.find("error") == std::string::npos);
    CHECK(alone.ends_with("120000")); // 20 threads, 6000 times
}
