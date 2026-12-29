#include "ui/lua_call.hpp"

#include "core/types.hpp"

#include <spdlog/spdlog.h>

#include <string>
#include <unordered_map>

extern "C" {
#include <lua.h>
}

namespace osc::ui {

namespace {

/// Adds the traceback to the message, so that the log names the line.
int msgh_traceback(lua_State* L) {
    lua_getglobal(L, "debug");
    if (lua_istable(L, -1)) {
        lua_pushstring(L, "traceback");
        lua_rawget(L, -2);
        if (lua_isfunction(L, -1)) {
            // In Lua 5.0 this takes only the message; anything more would be glued to it.
            lua_pushvalue(L, 1);   // message
            lua_pcall(L, 1, 1, 0); // returns message + "\nstack traceback:..."
            return 1;
        }
    }
    lua_pushvalue(L, 1); // no debug library — pass the message through
    return 1;
}

/// How often each error has come.
std::unordered_map<std::string, osc::u32>& error_counts() {
    static std::unordered_map<std::string, osc::u32> counts;
    return counts;
}

/// The first three times, and then at 4, 8, 16 and so on.
bool should_log(osc::u32 n) {
    return n <= 3 || (n & (n - 1)) == 0;
}

} // namespace

int push_traceback_handler(lua_State* L) {
    lua_pushcfunction(L, msgh_traceback);
    return lua_gettop(L);
}

bool call_lua(lua_State* L, int nargs, int nresults,
              const char* site, const char* subject) {
    int fn_idx = lua_gettop(L) - nargs;
    lua_pushcfunction(L, msgh_traceback);
    lua_insert(L, fn_idx);
    int msgh_idx = fn_idx;

    int rc = lua_pcall(L, nargs, nresults, msgh_idx);
    lua_remove(L, msgh_idx); // handler, wherever the results ended up

    if (rc == 0) return true;

    const char* msg = lua_tostring(L, -1);
    std::string text = msg ? msg : "(non-string error)";
    lua_pop(L, 1);

    std::string key = std::string(site) + '\0' + (subject ? subject : "") +
                      '\0' + text;
    osc::u32 n = ++error_counts()[key];

    // A cycle in a layout is how control.lua says that a constraint is missing, so it is
    // nothing to warn of. Once for each control and field, for whoever is looking for it.
    if (text.find("circular dependency in lazy evaluation") !=
        std::string::npos) {
        if (n == 1) {
            spdlog::debug("{} unresolvable on '{}': circular dependency — this "
                          "control is short a layout constraint (control.lua "
                          "needs 4 of its 6 pinned). The HUD census "
                          "UNRESOLVABLE LAYOUT line counts them.",
                          site, subject ? subject : "?");
        }
        return false;
    }

    if (should_log(n)) {
        if (n == 1) {
            spdlog::warn("{} error on '{}': {}", site,
                         subject ? subject : "?", text);
        } else {
            spdlog::warn("{} error on '{}' (occurrence {}): {}", site,
                         subject ? subject : "?", n, text);
        }
    }
    return false;
}

void reset_lua_call_log() { error_counts().clear(); }

} // namespace osc::ui
