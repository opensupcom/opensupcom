#include "scripts/embedded_script.hpp"

extern "C" {
#include <lauxlib.h>
}

namespace osc::scripts {
namespace detail {

std::optional<std::string> pcall(lua_State* L, int arguments, int results) {
    if (lua_pcall(L, arguments, results, 0) == 0) return std::nullopt;
    const char* text = lua_tostring(L, -1);
    std::string error = text ? text : "an error that is no text";
    lua_pop(L, 1);
    return error;
}

std::optional<std::string> push_function(lua_State* L, const EmbeddedScript& script) {
    if (auto error = run(L, script, 1)) return error;
    if (lua_isfunction(L, -1)) return std::nullopt;
    lua_pop(L, 1);
    return std::string(script.chunk + 1) + " does not return a function";
}

} // namespace detail

std::optional<std::string> run(lua_State* L, const EmbeddedScript& script, int results) {
    if (luaL_loadbuffer(L, script.text.data(), script.text.size(), script.chunk) != 0) {
        std::string error = lua_tostring(L, -1);
        lua_pop(L, 1);
        return error;
    }
    return detail::pcall(L, 0, results);
}

} // namespace osc::scripts
