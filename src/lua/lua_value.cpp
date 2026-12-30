#include "lua/lua_value.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>

extern "C" {
#include <lua.h>
}

namespace osc::lua {

namespace {

std::optional<LuaValue> read_at(lua_State* L, int idx, int depth) {
    switch (lua_type(L, idx)) {
    case LUA_TNIL:
        return LuaValue{};
    case LUA_TBOOLEAN:
        return LuaValue(lua_toboolean(L, idx) != 0);
    case LUA_TNUMBER:
        return LuaValue(static_cast<f64>(lua_tonumber(L, idx)));
    case LUA_TSTRING: {
        const char* s = lua_tostring(L, idx);
        return LuaValue(std::string(s, lua_strlen(L, idx)));
    }
    case LUA_TTABLE: {
        if (depth >= kMaxLuaValueDepth) {
            spdlog::warn("lua marshal: table deeper than {} — subtree dropped "
                         "(cycle?)", kMaxLuaValueDepth);
            return std::nullopt;
        }
        LuaValue::Table out;
        lua_pushnil(L);
        while (lua_next(L, idx) != 0) {
            const int key_idx = lua_gettop(L) - 1;
            const int val_idx = lua_gettop(L);
            // Only numbers and text can be keys on the other side.
            const int kt = lua_type(L, key_idx);
            if (kt == LUA_TNUMBER || kt == LUA_TSTRING) {
                auto k = read_at(L, key_idx, depth + 1);
                auto v = read_at(L, val_idx, depth + 1);
                if (k && v) out.push_back(LuaPair{std::move(*k), std::move(*v)});
            }
            lua_pop(L, 1); // pop value, keep key for lua_next
        }
        return LuaValue(std::move(out));
    }
    default:
        return std::nullopt; // function/userdata/thread never cross
    }
}

} // namespace

const LuaValue* LuaValue::find(std::string_view key) const {
    const Table* t = as_table();
    if (!t) return nullptr;
    for (const auto& kv : *t) {
        const std::string* k = kv.key.as_string();
        if (k && *k == key) return &kv.value;
    }
    return nullptr;
}

void LuaValue::set(std::string key, LuaValue v) {
    if (is_nil()) value = Table{};
    Table* t = std::get_if<Table>(&value);
    if (!t) return;
    for (auto& kv : *t) {
        const std::string* k = kv.key.as_string();
        if (k && *k == key) {
            kv.value = std::move(v);
            return;
        }
    }
    t->push_back(LuaPair{LuaValue(std::move(key)), std::move(v)});
}

LuaValue sorted(LuaValue v) {
    if (auto* table = std::get_if<LuaValue::Table>(&v.value)) {
        for (auto& pair : *table) pair.value = sorted(std::move(pair.value));
        std::sort(table->begin(), table->end(), [](const LuaPair& a, const LuaPair& b) {
            const f64 *m = a.key.as_number(), *n = b.key.as_number();
            if (m || n) return m && (!n || *m < *n);
            const std::string *s = a.key.as_string(), *t = b.key.as_string();
            return s && t && *s < *t;
        });
    }
    return v;
}

std::optional<LuaValue> read_lua_value(lua_State* L, int idx) {
    // Absolute, because the calls below push.
    if (idx < 0 && idx > LUA_REGISTRYINDEX) idx = lua_gettop(L) + idx + 1;
    return read_at(L, idx, 0);
}

void push_lua_value(lua_State* L, const LuaValue& v) {
    std::visit(
        [&](const auto& held) {
            using T = std::decay_t<decltype(held)>;
            if constexpr (std::is_same_v<T, LuaValue::Nil>) {
                lua_pushnil(L);
            } else if constexpr (std::is_same_v<T, bool>) {
                lua_pushboolean(L, held ? 1 : 0);
            } else if constexpr (std::is_same_v<T, f64>) {
                lua_pushnumber(L, static_cast<lua_Number>(held));
            } else if constexpr (std::is_same_v<T, std::string>) {
                lua_pushlstring(L, held.data(), held.size());
            } else if constexpr (std::is_same_v<T, LuaValue::Table>) {
                lua_newtable(L);
                for (const auto& kv : held) {
                    push_lua_value(L, kv.key);
                    push_lua_value(L, kv.value);
                    lua_rawset(L, -3);
                }
            }
        },
        v.value);
}

} // namespace osc::lua
