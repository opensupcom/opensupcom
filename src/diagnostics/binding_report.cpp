#include "diagnostics/binding_report.hpp"

#include "blueprints/blueprint_store.hpp"
#include "core/log.hpp"
#include "lua/blueprint_bindings.hpp"
#include "lua/contract_runner.hpp"
#include "lua/deprecated_bindings.hpp"
#include "lua/engine_bindings.hpp"
#include "lua/lua_state.hpp"
#include "lua/lua_stubs.hpp"
#include "lua/moho_bindings.hpp"
#include "lua/sim_bindings.hpp"
#include "sim/sim_state.hpp"
#include "ui/ui_control.hpp"

extern "C" {
#include <lua.h>
#include <lauxlib.h>
}

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <set>
#include <spdlog/spdlog.h>
#include <vector>

namespace osc::diagnostics {

// -- Which functions are not real --
// Asked of the running state, because the source cannot tell which of two registrations counts.
// By the address of the function: those of lua_stubs.hpp have names, and those of
// register_front_end_fallback_bindings are collected from a state that has nothing else.
// Below: the names of the first kind. What each of them answers is what matters.
static const char* stub_thunk_name(lua_CFunction fn) {
    if (fn == lua_stubs::noop)               return "noop";
    if (fn == lua_stubs::return_false)       return "false";
    if (fn == lua_stubs::return_true)        return "true";
    return "other-stub";
}

static void collect_stub_thunks(std::set<lua_CFunction>& out) {
    out.insert(lua_stubs::noop);
    out.insert(lua_stubs::return_false);
    out.insert(lua_stubs::return_true);

    auto harvest = [](lua_State* L, std::set<lua_CFunction>& into) {
        lua_pushnil(L);
        while (lua_next(L, LUA_GLOBALSINDEX) != 0) {
            if (lua_type(L, -1) == LUA_TFUNCTION) {
                if (lua_CFunction fn = lua_tocfunction(L, -1)) into.insert(fn);
            }
            lua_pop(L, 1);
        }
    };

    std::set<lua_CFunction> baseline;
    {
        osc::lua::LuaState bare;
        harvest(bare.raw(), baseline);
    }
    std::set<lua_CFunction> with_fallback;
    {
        osc::lua::LuaState ref;
        osc::lua::register_front_end_fallback_bindings(ref);
        harvest(ref.raw(), with_fallback);
    }
    for (lua_CFunction fn : with_fallback)
        if (!baseline.count(fn)) out.insert(fn);
}

// -- --conformance --
// Calls every function with bad arguments. An error or no answer are both fine, but the program
// must not crash. Each line is written at once, so the last one names the function that did.
struct ProbeTarget {
    std::string table;   // empty => a _G global
    std::string name;
};

// As they come from scripts whose unit has died, or whose blueprint lacks a field. Without the
// object itself.
static const char* const kProbePatterns[] = {
    "",                  // no arguments at all
    "nil",               // the dead-object case
    "nil,nil,nil,nil",   // ... with the rest of the arguments missing too
    "'',0,false",        // present but wrong types
};

static void run_conformance(const char* state_name, lua_State* L) {
    // Not Lua's own functions: loadfile() and dofile() would wait for the keyboard.
    std::set<std::string> base_lib;
    {
        osc::lua::LuaState bare;
        lua_State* B = bare.raw();
        lua_pushnil(B);
        while (lua_next(B, LUA_GLOBALSINDEX) != 0) {
            if (lua_type(B, -2) == LUA_TSTRING) base_lib.insert(lua_tostring(B, -2));
            lua_pop(B, 1);
        }
    }

    // First a list, because a function may change the table.
    std::vector<ProbeTarget> targets;
    lua_pushnil(L);
    while (lua_next(L, LUA_GLOBALSINDEX) != 0) {
        if (lua_type(L, -2) == LUA_TSTRING && lua_type(L, -1) == LUA_TFUNCTION
            && lua_tocfunction(L, -1) != nullptr
            && base_lib.find(lua_tostring(L, -2)) == base_lib.end()) {
            targets.push_back({"", lua_tostring(L, -2)});
        }
        lua_pop(L, 1);
    }
    lua_getglobal(L, "moho");
    if (lua_istable(L, -1)) {
        const int moho_idx = lua_gettop(L);
        lua_pushnil(L);
        while (lua_next(L, moho_idx) != 0) {
            if (lua_type(L, -2) == LUA_TSTRING && lua_istable(L, -1)) {
                const std::string tbl = lua_tostring(L, -2);
                const int tbl_idx = lua_gettop(L);
                lua_pushnil(L);
                while (lua_next(L, tbl_idx) != 0) {
                    if (lua_type(L, -2) == LUA_TSTRING
                        && lua_type(L, -1) == LUA_TFUNCTION
                        && lua_tocfunction(L, -1) != nullptr) {
                        targets.push_back({tbl, lua_tostring(L, -2)});
                    }
                    lua_pop(L, 1);
                }
            }
            lua_pop(L, 1);
        }
    }
    lua_pop(L, 1);
    std::sort(targets.begin(), targets.end(),
              [](const ProbeTarget& a, const ProbeTarget& b) {
                  return a.table != b.table ? a.table < b.table : a.name < b.name;
              });

    for (const ProbeTarget& t : targets) {
        for (const char* pattern : kProbePatterns) {
            // By Lua, because a method needs an object, and that of a dead one is an empty
            // table.
            const std::string args = pattern;
            std::string call;
            if (t.table.empty()) {
                call = t.name + "(" + args + ")";
            } else {
                // An empty table as the object.
                call = "moho." + t.table + "." + t.name + "({"
                     + "}" + (args.empty() ? "" : "," + args) + ")";
            }
            const std::string chunk = "local r = {" + call + "} return r[1]";

            const int base = lua_gettop(L);
            std::string outcome;
            if (luaL_loadbuffer(L, chunk.c_str(), chunk.size(), "=probe") != 0) {
                outcome = "loadfail";
            } else if (lua_pcall(L, 0, 1, 0) != 0) {
                outcome = "raised";
            } else {
                outcome = std::string("ok:") + lua_typename(L, lua_type(L, -1));
            }
            lua_settop(L, base);
            std::printf("%s\t%s\t%s\t%s\t%s\n", state_name,
                        t.table.empty() ? "global" : t.table.c_str(),
                        t.name.c_str(), pattern, outcome.c_str());
            std::fflush(stdout);   // load-bearing: see the note above
        }
    }
}

// -- --dump-bindings --
// A line for each entry of _G and of the method tables, in both states:
//   <state>\t<kind>\t<name>\t<type>
// `kind` is "global" or "moho:<table>". With `stubs` only those that are not real. lua_tostring
// must not be used on a key that is a number, or lua_next would lose its way.
static void dump_state_globals(const char* state_name, lua_State* L,
                               const std::set<lua_CFunction>* stubs, std::FILE* out) {
    // By its address.
    auto is_stub = [&](int idx) {
        if (!stubs || lua_type(L, idx) != LUA_TFUNCTION) return false;
        lua_CFunction fn = lua_tocfunction(L, idx);
        return fn != nullptr && stubs->count(fn) != 0;
    };

    // Whether it is ours or a script's: a function of C or of Lua. A wrapper that we have put
    // round one is looked into and marked `-wrapped`. "other" for what is no function.
    auto origin_of = [&](int idx) -> const char* {
        if (lua_type(L, idx) != LUA_TFUNCTION) return "other";
        if (lua_tocfunction(L, idx) != nullptr) return "c";
        if (osc::lua::push_deprecation_original(L, idx)) {
            const bool orig_is_c = lua_tocfunction(L, -1) != nullptr;
            lua_pop(L, 1);
            return orig_is_c ? "c-wrapped" : "lua-wrapped";
        }
        return "lua";
    };

    // Sorted, because the file is in the repository.
    std::vector<std::string> rows;
    char buf[512];
    auto emit = [&](const char* fmt, auto... args) {
        std::snprintf(buf, sizeof(buf), fmt, args...);
        rows.emplace_back(buf);
    };

    // The globals, in Lua 5.0.
    lua_pushnil(L);
    while (lua_next(L, LUA_GLOBALSINDEX) != 0) {
        if (lua_type(L, -2) == LUA_TSTRING) {
            const char* name = lua_tostring(L, -2);
            int tp = lua_type(L, -1);
            const char* tn = lua_typename(L, tp);
            if (!stubs)
                emit("%s\tglobal\t%s\t%s\t%s", state_name, name, tn,
                     origin_of(-1));
            else if (is_stub(-1))
                emit("%s\tglobal\t%s\t%s", state_name, name,
                     stub_thunk_name(lua_tocfunction(L, -1)));
        }
        lua_pop(L, 1); // pop value, keep key for lua_next
    }

    // moho.<table>.<method>. By raw reads, because reading an unknown global raises an error,
    // and nothing would catch it here.
    lua_pushstring(L, "moho");
    lua_rawget(L, LUA_GLOBALSINDEX);
    if (lua_istable(L, -1)) {
        int moho_idx = lua_gettop(L);
        lua_pushnil(L);
        while (lua_next(L, moho_idx) != 0) {
            if (lua_type(L, -2) == LUA_TSTRING && lua_istable(L, -1)) {
                const char* tbl_name = lua_tostring(L, -2);
                int tbl_idx = lua_gettop(L);
                lua_pushnil(L);
                while (lua_next(L, tbl_idx) != 0) {
                    if (lua_type(L, -2) == LUA_TSTRING) {
                        const char* meth_name = lua_tostring(L, -2);
                        int tp = lua_type(L, -1);
                        const char* tn = lua_typename(L, tp);
                        if (!stubs)
                            emit("%s\tmoho:%s\t%s\t%s\t%s", state_name,
                                 tbl_name, meth_name, tn, origin_of(-1));
                        else if (is_stub(-1))
                            emit("%s\tmoho:%s\t%s\t%s", state_name, tbl_name,
                                 meth_name,
                                 stub_thunk_name(lua_tocfunction(L, -1)));
                    }
                    lua_pop(L, 1);
                }
            }
            lua_pop(L, 1); // pop method table, keep key
        }
    }
    lua_pop(L, 1); // pop moho

    std::sort(rows.begin(), rows.end());
    for (const auto& r : rows) std::fprintf(out, "%s\n", r.c_str());
}

/// What the simulation's state has, in one place for all who ask.
static void register_sim_surface(osc::lua::LuaState& L, osc::sim::SimState& sim) {
    osc::lua::register_blueprint_bindings(L);
    osc::lua::register_blueprint_store_bindings(L);
    osc::lua::register_moho_bindings(L, sim);
    osc::lua::register_sim_bindings(L, sim);
}

static void register_user_surface(osc::lua::LuaState& L, osc::sim::SimState& sim,
                                  osc::ui::UIControlRegistry& registry) {
    osc::lua::register_blueprint_bindings(L);
    osc::lua::register_blueprint_store_bindings(L);
    osc::lua::register_moho_bindings(L, sim);
    // And the interface's. As in the program, in the same order.
    osc::lua::register_ui_bindings(L, registry);
    // Last, because it only fills what is missing.
    osc::lua::register_front_end_fallback_bindings(L);
    osc::lua::register_economy_bindings(L);
}

/// Both states without a game: built here in the same order as in the program. It is a copy of
/// that, so whoever has a game at hand should take --dump-bindings-live.
int dump_bindings_and_exit(bool stub_mode, bool conformance) {
    // So that only the dump is on stdout.
    spdlog::set_level(spdlog::level::off);

    std::set<lua_CFunction> stub_thunks;
    const std::set<lua_CFunction>* stubs = nullptr;
    if (conformance) {
        std::printf("# conformance — state<TAB>table<TAB>name<TAB>args"
                    "<TAB>outcome\n");
        std::printf("# `raised` and `ok:<type>` are both correct. A CRASH ends "
                    "the run, and the last line names the binding that did "
                    "it.\n");
    } else if (stub_mode) {
        collect_stub_thunks(stub_thunks);
        stubs = &stub_thunks;
        std::printf("# live stubs — state<TAB>kind<TAB>name<TAB>answers\n");
        std::printf("# answers: noop returns nothing, zero returns 0, nil returns nil, and so on.\n");
        std::printf("# Of the globals and the tables of `moho`, one that is not here is no stub. The units of the\n");
        std::printf("# interface have a table of their own (ui_user_unit.cpp), which is not in this list.\n");
    } else {
        // A file made without the game says so in its first line, because the two look the same
        // otherwise.
        std::printf("# osc-replayed-binding-dump v1 (made without the game; --dump-bindings-live "
                    "makes one of a real start)\n");
        std::printf("# offered bindings — state<TAB>kind<TAB>name<TAB>luatype<TAB>origin(c|lua|other)\n");
        std::printf("# kind=global: a name in _G. kind=moho:<tbl>: a method of moho.<tbl>.\n");
    }

    // -- The simulation's state --
    // As sim_loader.cpp and init_loader.cpp do it.
    {
        osc::lua::LuaState sim_lua;
        osc::blueprints::BlueprintStore store(sim_lua.raw());
        osc::sim::SimState sim(sim_lua.raw(), &store);
        register_sim_surface(sim_lua, sim);

        if (conformance) run_conformance("sim", sim_lua.raw());
        else dump_state_globals("sim", sim_lua.raw(), stubs, stdout);
    }

    // -- The interface's state --
    // As main() does it.
    {
        osc::lua::LuaState ui_lua;
        osc::blueprints::BlueprintStore ui_store(ui_lua.raw());
        osc::sim::SimState ui_sim(ui_lua.raw(), &ui_store);
        osc::ui::UIControlRegistry ui_registry;

        register_user_surface(ui_lua, ui_sim, ui_registry);

        if (conformance) run_conformance("user", ui_lua.raw());
        else dump_state_globals("user", ui_lua.raw(), stubs, stdout);
    }

    return 0;
}

int run_contracts_and_exit(const std::string& file, bool selftest) {
    spdlog::set_level(spdlog::level::off);

    // Both at once, or a function in the wrong one could not be told from one that is missing.
    osc::lua::LuaState sim_lua;
    osc::blueprints::BlueprintStore sim_store(sim_lua.raw());
    osc::sim::SimState sim(sim_lua.raw(), &sim_store);
    register_sim_surface(sim_lua, sim);

    osc::lua::LuaState ui_lua;
    osc::blueprints::BlueprintStore ui_store(ui_lua.raw());
    osc::sim::SimState ui_sim(ui_lua.raw(), &ui_store);
    osc::ui::UIControlRegistry ui_registry;
    register_user_surface(ui_lua, ui_sim, ui_registry);

    return osc::lua::run_contracts(file, sim_lua.raw(), ui_lua.raw(), selftest);
}

int write_live_bindings(const std::string& dump_live_path, const std::string& init,
                        const std::string& map_path, osc::lua::LuaState* sim_lua_state,
                        osc::lua::LuaState& ui_lua_state) {
    std::FILE* out = std::fopen(dump_live_path.c_str(), "w");
    if (!out) {
        spdlog::error("--dump-bindings-live: cannot write {}",
                      dump_live_path);
        return 1;
    }
    // In the head of the file: which game, and which states there are. In the menu there is
    // no simulation, and its functions are not missing.
    std::fprintf(out, "# osc-live-binding-dump v1\n");
    std::fprintf(out, "# states-built=%s\n",
                 sim_lua_state ? "sim,user" : "user");
    // The name alone: this file goes into the repository, and the folder is that of one computer.
    std::fprintf(out, "# init=%s\n",
                 std::filesystem::path(init).filename().string().c_str());
    std::fprintf(out, "# map=%s\n",
                 map_path.empty() ? "<none>" : map_path.c_str());
    std::fprintf(out, "# engine=%s\n", osc::log::build_stamp());
    std::fprintf(out, "# columns: state<TAB>kind<TAB>name<TAB>luatype"
                      "<TAB>origin(c|lua|other), with -wrapped if the watch is round it\n");
    if (sim_lua_state)
        dump_state_globals("sim", sim_lua_state->raw(), nullptr, out);
    dump_state_globals("user", ui_lua_state.raw(), nullptr, out);
    std::fclose(out);
    spdlog::info("live binding dump written to {}", dump_live_path);
    return 0;
}

/// --contract-test without any ticks, in the menu or in a match.
int run_contract_test_frontend(osc::lua::LuaState* sim_lua_state,
                               osc::lua::LuaState& ui_lua_state,
                               const std::string& map_path,
                               const std::string& contract_file) {
    // What needs a match cannot be judged in the menu, and the other way round. The log says
    // how many.
    const auto boot = map_path.empty() ? osc::lua::BootLifetime::FrontEnd
                                       : osc::lua::BootLifetime::Game;
    spdlog::set_level(spdlog::level::off);
    const int rc = osc::lua::run_contracts(
        contract_file, sim_lua_state ? sim_lua_state->raw() : nullptr,
        ui_lua_state.raw(), /*selftest=*/false, boot);
    std::fflush(stdout);
    osc::log::shutdown();
    return rc;
}

/// --contract-test after some ticks.
int run_contract_test_after_ticks(osc::lua::LuaState* sim_lua_state,
                                  osc::lua::LuaState& ui_lua_state,
                                  const std::string& contract_file) {
    spdlog::set_level(spdlog::level::off);
    const int rc = osc::lua::run_contracts(
        contract_file, sim_lua_state ? sim_lua_state->raw() : nullptr,
        ui_lua_state.raw(), /*selftest=*/false,
        osc::lua::BootLifetime::Game);
    std::fflush(stdout);
    osc::log::shutdown();
    return rc;
}

} // namespace osc::diagnostics
