#pragma once

/// Functions that the scripts expect and that do nothing here. Each says so in the log the
/// first time it is called from a place, with its name and the line, for otherwise a missing
/// feature looks like one that had nothing to do.

extern "C" {
#include <lua.h>
}

#include <spdlog/spdlog.h>

#include <cstdint>
#include <mutex>
#include <set>
#include <string>

namespace lua_stubs {

/// Once for each place. The later calls must be cheap: they only look up a number.
inline void report(lua_State* L) {
    lua_Debug up;
    const bool have_site =
        lua_getstack(L, 1, &up) && lua_getinfo(L, "Sl", &up) && up.source;

    // The address of the chunk's name and the line, which need no text.
    const std::uint64_t key =
        have_site ? (reinterpret_cast<std::uint64_t>(up.source) << 20) ^
                        static_cast<std::uint64_t>(up.currentline)
                  : 0;
    static std::mutex both_sides;
    static std::set<std::uint64_t> seen;
    {
        const std::lock_guard lock(both_sides);
        if (!seen.insert(key).second) return;
    }

    // The name is the one the script used, and may be missing.
    std::string name = "?";
    lua_Debug ar;
    if (lua_getstack(L, 0, &ar) && lua_getinfo(L, "n", &ar) && ar.name &&
        *ar.name)
        name = ar.name;

    std::string site = "<no lua frame>";
    if (have_site && up.currentline > 0)
        site = std::string(up.short_src) + ":" + std::to_string(up.currentline);

    spdlog::warn("[stub] shipped Lua called UNIMPLEMENTED '{}' from {}", name,
                 site);
}

inline int noop(lua_State* L) { report(L); return 0; }
inline int return_false(lua_State* L) { report(L); lua_pushboolean(L, 0); return 1; }
inline int return_true(lua_State* L) { report(L); lua_pushboolean(L, 1); return 1; }

} // namespace lua_stubs
