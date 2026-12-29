/// __EngineStats, the engine's statistics as a table for the interface's scripts:
///   { Name = "Root", Children = { { Name = "Frame", Children = {
///       { Name = "Time", Type = "Float", Value = 16.7 }, ... } }, ... } }
/// Scripts of both games read it, and without it FAF's interface does not start.
#include "lua/engine_stats.hpp"

#include <string_view>
#include <type_traits>

extern "C" {
#include <lauxlib.h>
#include <lua.h>
}

namespace osc::lua {
namespace {

std::vector<EngineStatGroup>& groups() {
    static std::vector<EngineStatGroup> all;
    return all;
}

void set_text(lua_State* L, const char* key, std::string_view text) {
    lua_pushstring(L, key);
    lua_pushlstring(L, text.data(), text.size());
    lua_rawset(L, -3);
}

/// Type and Value into the table on top of the stack.
void set_value(lua_State* L, const EngineStat& stat) {
    std::visit([L](const auto& value) {
        using T = std::decay_t<decltype(value)>;
        if constexpr (std::is_same_v<T, std::string>) {
            set_text(L, "Type", "String");
            set_text(L, "Value", value);
        } else if constexpr (!std::is_same_v<T, std::monostate>) {
            set_text(L, "Type", std::is_same_v<T, f64> ? "Float" : "Integer");
            lua_pushstring(L, "Value");
            lua_pushnumber(L, static_cast<lua_Number>(value));
            lua_rawset(L, -3);
        }
    }, stat.value);
}

void push_children(lua_State* L, const std::vector<EngineStat>& children) {
    lua_newtable(L);
    int n = 0;
    for (const auto& child : children) {
        lua_newtable(L);
        set_text(L, "Name", child.name);
        set_value(L, child);
        if (!child.children.empty()) {
            lua_pushstring(L, "Children");
            push_children(L, child.children);
            lua_rawset(L, -3);
        }
        lua_rawseti(L, -2, ++n);
    }
}

/// A script reads Type, Value or Children of a group, which has only its name.
int group_index(lua_State* L) {
    const auto at = static_cast<size_t>(lua_tonumber(L, lua_upvalueindex(1)));
    const std::string_view key = lua_type(L, 2) == LUA_TSTRING ? lua_tostring(L, 2) : "";
    if (at >= groups().size() || (key != "Type" && key != "Value" && key != "Children"))
        return 0;
    const EngineStat stat = groups()[at].read();
    if (key == "Children") {
        if (stat.children.empty()) return 0;
        push_children(L, stat.children);
        return 1;
    }
    lua_newtable(L);
    set_value(L, stat);
    lua_pushvalue(L, 2);
    lua_rawget(L, -2);
    return 1;
}

/// The groups, which are the same tables from then on.
int root_index(lua_State* L) {
    if (lua_type(L, 2) != LUA_TSTRING || std::string_view(lua_tostring(L, 2)) != "Children")
        return 0;
    lua_newtable(L);
    for (size_t at = 0; at < groups().size(); ++at) {
        lua_newtable(L);
        set_text(L, "Name", groups()[at].name);
        lua_newtable(L);
        lua_pushstring(L, "__index");
        lua_pushnumber(L, static_cast<lua_Number>(at));
        lua_pushcclosure(L, group_index, 1);
        lua_rawset(L, -3);
        lua_setmetatable(L, -2);
        lua_rawseti(L, -2, static_cast<int>(at) + 1);
    }
    if (!groups().empty()) {
        lua_pushvalue(L, 2);
        lua_pushvalue(L, -2);
        lua_rawset(L, 1);
    }
    return 1;
}

} // namespace

void set_engine_stats(std::vector<EngineStatGroup> all) { groups() = std::move(all); }

void register_engine_stats(lua_State* L) {
    lua_pushstring(L, "__EngineStats");
    lua_newtable(L);
    set_text(L, "Name", "Root");
    lua_newtable(L);
    lua_pushstring(L, "__index");
    lua_pushcfunction(L, root_index);
    lua_rawset(L, -3);
    lua_setmetatable(L, -2);
    lua_rawset(L, LUA_GLOBALSINDEX);
}

} // namespace osc::lua
