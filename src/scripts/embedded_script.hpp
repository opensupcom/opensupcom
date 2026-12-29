#pragma once

#include "core/types.hpp"

extern "C" {
#include <lua.h>
}

#include <concepts>
#include <optional>
#include <string>
#include <string_view>

namespace osc::scripts {

/// A .lua file of ours that the build has packed into the program (cmake/embed_lua.cmake).
struct EmbeddedScript {
    const char* chunk; ///< "@" and its path, so that an error names file and line
    std::string_view text;
};

inline void push(lua_State* L, bool v) { lua_pushboolean(L, v); }
inline void push(lua_State* L, std::string_view v) { lua_pushlstring(L, v.data(), v.size()); }
inline void push(lua_State* L, const char* v) { lua_pushstring(L, v); }
template <typename T>
    requires(std::integral<T> || std::floating_point<T>) && (!std::same_as<T, bool>)
void push(lua_State* L, T v) { lua_pushnumber(L, static_cast<lua_Number>(v)); }

inline void push(lua_State* L, lua_CFunction v) { lua_pushcfunction(L, v); }
/// A value that is on the stack already, counted from the bottom.
struct OnStack { int index; };
inline void push(lua_State* L, OnStack v) { lua_pushvalue(L, v.index); }
/// A value that Lua's registry holds.
struct InRegistry { int ref; };
inline void push(lua_State* L, InRegistry v) { lua_rawgeti(L, LUA_REGISTRYINDEX, v.ref); }

/// Runs the file as it stands. What it returns is on the stack, `results` values of it
/// (LUA_MULTRET for all). An error is returned, and then the stack is as it was.
std::optional<std::string> run(lua_State* L, const EmbeddedScript& script, int results = 0);

namespace detail {
std::optional<std::string> push_function(lua_State* L, const EmbeddedScript& script);
std::optional<std::string> pcall(lua_State* L, int arguments, int results);
} // namespace detail

/// For a file that says `return function(army, name) ... end`: calls that function with the
/// values. Values belong here and not into the text of a script.
template <typename... Args>
std::optional<std::string> call(lua_State* L, const EmbeddedScript& script, int results,
                                const Args&... args) {
    if (auto error = detail::push_function(L, script)) return error;
    (push(L, args), ...);
    return detail::pcall(L, sizeof...(args), results);
}

} // namespace osc::scripts
