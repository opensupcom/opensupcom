#include "lua/lua_value.hpp"

#include "core/byte_reader.hpp"
#include "core/byte_writer.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <cmath>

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

enum class Kind : u8 { Nil = 0, False = 1, True = 2, Number = 3, Text = 4, Table = 5 };

bool is_key(const LuaValue& v) {
    const f64* number = v.as_number();
    return v.as_string() || (number && !std::isnan(*number));
}

bool read_bytes(ByteReader& r, LuaValue& v, int depth) {
    switch (static_cast<Kind>(r.read_u8())) {
    case Kind::Nil: v = {}; return r.ok();
    case Kind::False: v = false; return true;
    case Kind::True: v = true; return true;
    case Kind::Number: v = r.read_f64(); return r.ok();
    case Kind::Text: v = r.read_text(r.read_u32()); return r.ok();
    case Kind::Table: {
        if (depth >= kMaxLuaValueDepth) return false;
        LuaValue::Table table;
        const u32 count = r.read_u32();
        // An empty text as the key, and nil.
        if (!r.can_hold(count, 1 + 4 + 1)) return false;
        for (u32 i = 0; i < count; ++i) {
            LuaPair pair;
            if (!read_bytes(r, pair.key, depth + 1) || !is_key(pair.key) ||
                !read_bytes(r, pair.value, depth + 1))
                return false;
            table.push_back(std::move(pair));
        }
        v = std::move(table);
        return r.ok();
    }
    }
    return false;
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

void write_lua_value(std::vector<u8>& bytes, const LuaValue& v) {
    const auto kind = [&](Kind k) { put_u8(bytes, static_cast<u8>(k)); };
    if (const bool* on = v.as_bool()) {
        kind(*on ? Kind::True : Kind::False);
    } else if (const f64* number = v.as_number()) {
        kind(Kind::Number);
        put_f64(bytes, *number);
    } else if (const std::string* text = v.as_string()) {
        kind(Kind::Text);
        put_str(bytes, *text);
    } else if (const auto* table = v.as_table()) {
        kind(Kind::Table);
        put_u32(bytes, static_cast<u32>(table->size()));
        for (const auto& pair : *table) {
            write_lua_value(bytes, pair.key);
            write_lua_value(bytes, pair.value);
        }
    } else {
        kind(Kind::Nil);
    }
}

bool read_lua_value(ByteReader& bytes, LuaValue& v) { return read_bytes(bytes, v, 0); }

} // namespace osc::lua
