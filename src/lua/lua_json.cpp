#include "lua/lua_json.hpp"

#include <charconv>
#include <string>
#include <vector>

extern "C" {
#include <lua.h>
}

namespace osc::lua {

namespace {

nlohmann::json value_to_json_impl(lua_State* L, int idx,
                                  std::vector<const void*>& ancestors,
                                  int depth);

nlohmann::json table_to_json(lua_State* L, int idx,
                             std::vector<const void*>& ancestors,
                             int depth) {
    if (depth > kLuaJsonMaxDepth) return nullptr;

    if (idx < 0) idx = lua_gettop(L) + idx + 1;

    // A table inside itself becomes null.
    const void* self = lua_topointer(L, idx);
    for (const void* p : ancestors) {
        if (p == self) return nullptr;
    }
    ancestors.push_back(self);
    struct PopGuard {
        std::vector<const void*>& v;
        ~PopGuard() { v.pop_back(); }
    } pop_guard{ancestors};

    // A list has the keys 1 to n and no others.
    int count = 0;
    int max_key = 0;
    bool dense = true;
    lua_pushnil(L);
    while (lua_next(L, idx) != 0) {
        count++;
        if (lua_type(L, -2) != LUA_TNUMBER) {
            dense = false;
        } else {
            double k = lua_tonumber(L, -2);
            int ik = static_cast<int>(k);
            if (k != static_cast<double>(ik) || ik < 1) {
                dense = false;
            } else if (ik > max_key) {
                max_key = ik;
            }
        }
        lua_pop(L, 1); // value, keep key
    }

    nlohmann::json out;
    if (count == 0) {
        out = nlohmann::json::object();
    } else if (dense && max_key == count) {
        out = nlohmann::json::array();
        for (int i = 1; i <= count; i++) {
            lua_pushnumber(L, i);
            lua_rawget(L, idx);
            out.push_back(value_to_json_impl(L, -1, ancestors, depth));
            lua_pop(L, 1);
        }
    } else {
        out = nlohmann::json::object();
        lua_pushnil(L);
        while (lua_next(L, idx) != 0) {
            std::string key;
            if (lua_type(L, -2) == LUA_TSTRING) {
                key = lua_tostring(L, -2);
            } else if (lua_type(L, -2) == LUA_TNUMBER) {
                double k = lua_tonumber(L, -2);
                int ik = static_cast<int>(k);
                if (k == static_cast<double>(ik)) {
                    key = std::to_string(ik);
                } else {
                    key = std::to_string(k);
                }
            }
            if (!key.empty()) {
                out[key] = value_to_json_impl(L, -1, ancestors, depth);
            }
            lua_pop(L, 1); // value, keep key
        }
    }
    return out;
}

nlohmann::json value_to_json_impl(lua_State* L, int idx,
                                  std::vector<const void*>& ancestors,
                                  int depth) {
    switch (lua_type(L, idx)) {
        case LUA_TBOOLEAN:
            return lua_toboolean(L, idx) != 0;
        case LUA_TNUMBER: {
            double d = lua_tonumber(L, idx);
            long long i = static_cast<long long>(d);
            if (d == static_cast<double>(i)) return i;
            return d;
        }
        case LUA_TSTRING:
            return std::string(lua_tostring(L, idx));
        case LUA_TTABLE:
            return table_to_json(L, idx, ancestors, depth + 1);
        default:
            return nullptr; // nil, function, userdata, thread
    }
}

} // namespace

nlohmann::json lua_value_to_json(lua_State* L, int idx) {
    std::vector<const void*> ancestors;
    return value_to_json_impl(L, idx, ancestors, 0);
}

void push_json_value(lua_State* L, const nlohmann::json& value) {
    switch (value.type()) {
        case nlohmann::json::value_t::null:
        case nlohmann::json::value_t::binary: // no text file has one
        case nlohmann::json::value_t::discarded:
            lua_pushnil(L);
            return;
        case nlohmann::json::value_t::boolean:
            lua_pushboolean(L, value.get<bool>() ? 1 : 0);
            return;
        case nlohmann::json::value_t::number_integer:
        case nlohmann::json::value_t::number_unsigned:
        case nlohmann::json::value_t::number_float:
            lua_pushnumber(L, value.get<double>());
            return;
        case nlohmann::json::value_t::string:
            lua_pushstring(L, value.get_ref<const std::string&>().c_str());
            return;
        case nlohmann::json::value_t::array: {
            lua_newtable(L);
            int t = lua_gettop(L);
            int i = 1;
            for (const auto& elem : value) {
                lua_pushnumber(L, i++);
                push_json_value(L, elem);
                lua_rawset(L, t);
            }
            return;
        }
        case nlohmann::json::value_t::object: {
            lua_newtable(L);
            int t = lua_gettop(L);
            for (const auto& [key, elem] : value.items()) {
                // Keys that look like numbers become numbers again.
                long long ik = 0;
                const char* begin = key.data();
                const char* end = begin + key.size();
                auto [ptr, ec] = std::from_chars(begin, end, ik);
                if (ec == std::errc() && ptr == end && !key.empty() &&
                    key[0] != '+') {
                    lua_pushnumber(L, static_cast<double>(ik));
                } else {
                    lua_pushstring(L, key.c_str());
                }
                push_json_value(L, elem);
                lua_rawset(L, t);
            }
            return;
        }
    }
}

} // namespace osc::lua
