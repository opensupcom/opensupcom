/// The log of who calls functions that the scripts define themselves. From it one decides
/// whether a function of ours is still needed, so it must not lose a call or say the wrong
/// thing about it: for each state its own phase, each caller by itself, and never an empty file
/// without a word.
#include <catch2/catch_test_macros.hpp>

#include "core/game_state.hpp"
#include "lua/deprecated_bindings.hpp"
#include "lua/lua_state.hpp"

#include <algorithm>
#include <atomic>
#include <memory>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

extern "C" {
#include <lauxlib.h>
#include <lua.h>
}

namespace {

/// A state with one function that is watched. Only functions of C are.
int noop_binding(lua_State*) { return 0; }

struct Fixture {
    osc::lua::LuaState state;
    std::string binding = "WatchedBinding";

    explicit Fixture(const char* vm_name) {
        lua_State* L = state.raw();
        lua_pushstring(L, binding.c_str());
        lua_pushcfunction(L, noop_binding);
        lua_rawset(L, LUA_GLOBALSINDEX);
        REQUIRE(osc::lua::install_deprecation_wrappers(L, vm_name, {{nullptr, "WatchedBinding"}}) == 1);
    }

    void call() {
        lua_State* L = state.raw();
        lua_pushstring(L, binding.c_str());
        lua_rawget(L, LUA_GLOBALSINDEX);
        REQUIRE(lua_isfunction(L, -1));
        REQUIRE(lua_pcall(L, 0, 0, 0) == 0);
    }
};

std::vector<std::string> read_rows(const std::string& path) {
    std::vector<std::string> rows;
    std::ifstream in(path);
    std::string line;
    while (std::getline(in, line)) {
        if (line.empty() || line[0] == '#') continue;
        if (line.rfind("binding\t", 0) == 0) continue; // column header
        rows.push_back(line);
    }
    return rows;
}

/// In the build's own folder.
std::string temp_path(const char* stem) {
    static std::atomic<unsigned> counter{0};
    std::filesystem::path dir = std::filesystem::path(OSC_TEST_TMP_DIR);
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    return (dir / (std::string(stem) + "-" +
                   std::to_string(counter++) + ".tsv")).string();
}

} // namespace

TEST_CASE("two states can be in different phases at once", "[deprecation]") {
    // The two states can be in different phases.
    osc::lua::reset_deprecation_evidence();
    Fixture sim("sim");
    Fixture user("user");

    osc::lua::set_deprecation_phase(sim.state.raw(), "game");
    osc::lua::set_deprecation_phase(user.state.raw(), "front-end");
    osc::lua::set_deprecation_scenario(sim.state.raw(), "scenario-a");
    osc::lua::set_deprecation_scenario(user.state.raw(), "scenario-a");

    sim.call();
    user.call();

    const std::string path = temp_path("phases");
    REQUIRE(osc::lua::write_deprecation_evidence(path.c_str()) == 2);
    const auto rows = read_rows(path);
    REQUIRE(rows.size() == 2);

    bool saw_sim_game = false, saw_user_frontend = false;
    for (const auto& r : rows) {
        if (r.find("\tsim\tscenario-a\tgame\t") != std::string::npos)
            saw_sim_game = true;
        if (r.find("\tuser\tscenario-a\tfront-end\t") != std::string::npos)
            saw_user_frontend = true;
    }
    REQUIRE(saw_sim_game);
    REQUIRE(saw_user_frontend);
    std::remove(path.c_str());
}

TEST_CASE("the same binding in two phases is two rows", "[deprecation]") {
    // A call in a later phase has a row of its own.
    osc::lua::reset_deprecation_evidence();
    Fixture f("sim");

    osc::lua::set_deprecation_phase(f.state.raw(), "boot");
    f.call();
    osc::lua::set_deprecation_phase(f.state.raw(), "game");
    f.call();
    f.call();

    const std::string path = temp_path("twophase");
    REQUIRE(osc::lua::write_deprecation_evidence(path.c_str()) == 2);
    const auto rows = read_rows(path);
    REQUIRE(rows.size() == 2);

    bool boot_once = false, game_twice = false;
    for (const auto& r : rows) {
        if (r.find("\tboot\t") != std::string::npos &&
            r.find("\t1\t") != std::string::npos)
            boot_once = true;
        if (r.find("\tgame\t") != std::string::npos &&
            r.find("\t2\t") != std::string::npos)
            game_twice = true;
    }
    REQUIRE(boot_once);
    REQUIRE(game_twice);
    std::remove(path.c_str());
}

TEST_CASE("the scenario dimension separates runs of the same phase", "[deprecation]") {
    osc::lua::reset_deprecation_evidence();
    Fixture f("sim");
    osc::lua::set_deprecation_phase(f.state.raw(), "game");

    osc::lua::set_deprecation_scenario(f.state.raw(), "massstub2-test");
    f.call();
    osc::lua::set_deprecation_scenario(f.state.raw(), "buildmenu-test");
    f.call();

    const std::string path = temp_path("scenario");
    REQUIRE(osc::lua::write_deprecation_evidence(path.c_str()) == 2);
    std::remove(path.c_str());
}

TEST_CASE("a Lua caller is recorded structurally, not by traceback text",
          "[deprecation]") {
    // With file and line, from the interpreter.
    osc::lua::reset_deprecation_evidence();
    Fixture f("sim");
    osc::lua::set_deprecation_phase(f.state.raw(), "game");

    lua_State* L = f.state.raw();
    const std::string src = "\n\n" + f.binding + "()\n";
    REQUIRE(luaL_loadbuffer(L, src.c_str(), src.size(), "=osc-test-chunk") == 0);
    REQUIRE(lua_pcall(L, 0, 0, 0) == 0);

    const std::string path = temp_path("caller");
    REQUIRE(osc::lua::write_deprecation_evidence(path.c_str()) == 1);
    const auto rows = read_rows(path);
    REQUIRE(rows.size() == 1);

    // A piece of text run by ourselves is not the game's.
    REQUIRE(rows[0].find("\tsynthetic-chunk\t") != std::string::npos);
    // By its name and line.
    REQUIRE(rows[0].find("=osc-test-chunk") != std::string::npos);
    REQUIRE(rows[0].find("\t3\t") != std::string::npos); // the call is on line 3
    std::remove(path.c_str());
}

TEST_CASE("a native call is a self-call unless a dispatcher says otherwise",
          "[deprecation]") {
    // A call from C++ is named so, and not taken for one that the game expects.
    osc::lua::reset_deprecation_evidence();
    Fixture f("sim");
    osc::lua::set_deprecation_phase(f.state.raw(), "game");
    f.call();

    const std::string path = temp_path("selfcall");
    REQUIRE(osc::lua::write_deprecation_evidence(path.c_str()) == 1);
    const auto rows = read_rows(path);
    REQUIRE(rows.size() == 1);
    REQUIRE(rows[0].find("\tnative\texported-binding-self-call\t") !=
            std::string::npos);
    REQUIRE(rows[0].find("engine-callback") == std::string::npos);
    std::remove(path.c_str());
}

TEST_CASE("a declared retail callback is recorded with its contract id",
          "[deprecation]") {
    // That is only said by whoever knows which call it is.
    osc::lua::reset_deprecation_evidence();
    Fixture f("sim");
    osc::lua::set_deprecation_phase(f.state.raw(), "game");
    {
        osc::lua::ScopedEngineCallback scope(f.state.raw(), "StartGameUI");
        f.call();
    }
    // And only for that one call.
    f.call();

    const std::string path = temp_path("route");
    REQUIRE(osc::lua::write_deprecation_evidence(path.c_str()) == 2);
    const auto rows = read_rows(path);
    REQUIRE(rows.size() == 2);

    bool saw_declared = false, saw_self = false;
    for (const auto& r : rows) {
        if (r.find("\tretail-callback:StartGameUI\t") != std::string::npos)
            saw_declared = true;
        if (r.find("\texported-binding-self-call\t") != std::string::npos)
            saw_self = true;
    }
    REQUIRE(saw_declared);
    REQUIRE(saw_self);
    std::remove(path.c_str());
}

TEST_CASE("caller fields with tabs or newlines cannot shift a column",
          "[deprecation]") {
    // A name with a tab in it does not shift the fields behind it.
    osc::lua::reset_deprecation_evidence();
    Fixture f("sim");
    lua_State* L = f.state.raw();
    const std::string src = f.binding + "()\n";
    REQUIRE(luaL_loadbuffer(L, src.c_str(), src.size(),
                            "=evil\tchunk\nname") == 0);
    REQUIRE(lua_pcall(L, 0, 0, 0) == 0);

    const std::string path = temp_path("escape");
    REQUIRE(osc::lua::write_deprecation_evidence(path.c_str()) == 1);
    const auto rows = read_rows(path);
    REQUIRE(rows.size() == 1);                       // still exactly ONE line
    REQUIRE(std::count(rows[0].begin(), rows[0].end(), '\t') == 10);
    REQUIRE(rows[0].find("evil\\tchunk\\nname") != std::string::npos);
    std::remove(path.c_str());
}

TEST_CASE("reset clears evidence without disarming the tracer", "[deprecation]") {
    // After a reset the functions still work.
    osc::lua::reset_deprecation_evidence();
    Fixture f("sim");
    f.call();

    const std::string before = temp_path("before");
    REQUIRE(osc::lua::write_deprecation_evidence(before.c_str()) == 1);
    std::remove(before.c_str());

    osc::lua::reset_deprecation_evidence();
    const std::string empty = temp_path("empty");
    REQUIRE(osc::lua::write_deprecation_evidence(empty.c_str()) == 0);

    // An empty file says why.
    std::ifstream in(empty);
    std::stringstream ss;
    ss << in.rdbuf();
    REQUIRE(ss.str().find("not proof") != std::string::npos);
    std::remove(empty.c_str());

    f.call();
    const std::string after = temp_path("after");
    REQUIRE(osc::lua::write_deprecation_evidence(after.c_str()) == 1);
    std::remove(after.c_str());
}

/// The phases as they come in the program: by GameStateManager, and through a match that is
/// loaded.
TEST_CASE("game-state transitions stamp both live VMs", "[deprecation]") {
    osc::lua::reset_deprecation_evidence();
    Fixture user("user");
    auto sim = std::make_unique<Fixture>("sim");

    osc::GameStateManager mgr;
    Fixture** sim_slot = new Fixture*(nullptr); // rebound below; freed at end
    *sim_slot = sim.get();
    mgr.set_sim_state_resolver([sim_slot]() -> lua_State* {
        return *sim_slot ? (*sim_slot)->state.raw() : nullptr;
    });

    SECTION("front-end -> loading -> game reaches both states") {
        mgr.transition_to(osc::GameState::FRONT_END, user.state.raw());
        user.call();
        sim->call();
        mgr.transition_to(osc::GameState::GAME, user.state.raw());
        user.call();
        sim->call();

        const std::string path = temp_path("transitions");
        REQUIRE(osc::lua::write_deprecation_evidence(path.c_str()) == 4);
        const auto rows = read_rows(path);
        int front_end = 0, game = 0;
        for (const auto& r : rows) {
            if (r.find("\tfront-end\t") != std::string::npos) front_end++;
            if (r.find("\tgame\t") != std::string::npos) game++;
        }
        REQUIRE(front_end == 2); // one per VM
        REQUIRE(game == 2);
        std::remove(path.c_str());
    }

    SECTION("a sim state recreated after the transition is still stamped") {
        // The simulation's state is made anew in the middle, and has to hear which phase it is.
        mgr.transition_to(osc::GameState::GAME, user.state.raw());
        sim.reset();
        *sim_slot = nullptr;

        auto fresh = std::make_unique<Fixture>("sim");
        *sim_slot = fresh.get();
        REQUIRE(mgr.transition_to(osc::GameState::GAME, user.state.raw()));

        fresh->call();
        const std::string path = temp_path("recreated");
        REQUIRE(osc::lua::write_deprecation_evidence(path.c_str()) == 1);
        const auto rows = read_rows(path);
        REQUIRE(rows.size() == 1);
        // It has.
        REQUIRE(rows[0].find("\tgame\t") != std::string::npos);
        std::remove(path.c_str());
        *sim_slot = nullptr;
    }

    SECTION("a null sim resolver does not stop the user state being stamped") {
        sim.reset();
        *sim_slot = nullptr;
        mgr.transition_to(osc::GameState::GAME, user.state.raw());
        user.call();
        const std::string path = temp_path("nosim");
        REQUIRE(osc::lua::write_deprecation_evidence(path.c_str()) == 1);
        REQUIRE(read_rows(path)[0].find("\tgame\t") != std::string::npos);
        std::remove(path.c_str());
    }

    delete sim_slot;
}
