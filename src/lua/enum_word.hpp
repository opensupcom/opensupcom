#pragma once
/// A word out of one of the engine's lists of names, as a script gives it (exe 0x004d9050).
/// The prefix of the list may be left out; if it is there, it has to be written as in the list.
/// In the name after it upper and lower case do not matter. A word that is not in the list is an
/// error. The original also takes a number, and several names with '|'
/// between them; no shipped script does that, and neither does this.

#include "core/same_word.hpp"
#include "core/types.hpp"

#include <cstring>
#include <initializer_list>

extern "C" {
#include <lauxlib.h>
#include <lua.h>
}

namespace osc::sim {
enum class Alliance : i32;
}

namespace osc::lua {

/// Which of `names` argument `index` is, counted from 0. RAISES when it is none of
/// them, past the destructors of the caller: read the word before making a string.
inline int enum_word(lua_State* L, int index, const char* prefix,
                     std::initializer_list<const char*> names) {
    const char* word = luaL_checkstring(L, index);
    const size_t length = std::strlen(prefix);
    const char* bare = std::strncmp(word, prefix, length) == 0 ? word + length : word;
    int at = 0;
    for (const char* name : names) {
        if (same_word(bare, name)) return at;
        ++at;
    }
    lua_pushstring(L, "");
    for (const char* name : names) {
        lua_pushfstring(L, "%s   %s\n", lua_tostring(L, -1), name);
        lua_remove(L, -2);
    }
    return luaL_error(L, "'%s' is none of these:\n%s", word,
                      lua_tostring(L, -1));
}

/// "Neutral", "Ally" or "Enemy" (sim_bindings.cpp). Raises like the other.
sim::Alliance alliance_word(lua_State* L, int index);

} // namespace osc::lua
