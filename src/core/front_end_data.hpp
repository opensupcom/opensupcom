#pragma once

#include <string>
#include <unordered_map>

extern "C" {
#include <lua.h>
#include <lauxlib.h>
}

namespace osc {

/// What the menu hands over to the match (GetFrontEndData, SetFrontEndData), by name. It holds
/// references into the Lua state and does not give them back by itself; see clear().
class FrontEndData {
public:
    void set(lua_State* L, const std::string& key, int value_idx);
    void get(lua_State* L, const std::string& key);
    void clear(lua_State* L);

private:
    std::unordered_map<std::string, int> refs_; // key -> luaL_ref
};

} // namespace osc
