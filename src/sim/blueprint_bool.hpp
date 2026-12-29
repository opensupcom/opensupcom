#pragma once

extern "C" {
#include <lua.h>
}

#include <cctype>
#include <string_view>

namespace osc::sim {

/// Retail reads a true/false field as text (exe 0x004d60cf) and knows 1, true and yes, 0, false
/// and no, in any case (0x0094d7f0). Anything else leaves `fallback`.
inline bool blueprint_bool(lua_State* L, int index, bool fallback) {
    switch (lua_type(L, index)) {
        case LUA_TBOOLEAN: return lua_toboolean(L, index) != 0;
        case LUA_TNUMBER: {
            const lua_Number n = lua_tonumber(L, index);
            return n == 1 ? true : n == 0 ? false : fallback;
        }
        case LUA_TSTRING: {
            const std::string_view text = lua_tostring(L, index);
            const auto is = [&](std::string_view word) {
                if (text.size() != word.size()) return false;
                for (size_t i = 0; i < word.size(); ++i)
                    if (std::tolower(static_cast<unsigned char>(text[i])) != word[i]) return false;
                return true;
            };
            if (is("1") || is("true") || is("yes")) return true;
            if (is("0") || is("false") || is("no")) return false;
            return fallback;
        }
        default: return fallback;
    }
}

} // namespace osc::sim
