#pragma once

#include "core/types.hpp"

#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

struct lua_State;

namespace osc {
class ByteReader;
}

namespace osc::lua {

/// Against tables inside themselves. Scripts of the game nest two or three deep.
inline constexpr int kMaxLuaValueDepth = 16;

struct LuaPair;

/// A Lua value outside of Lua, on its way from one state to the other: the sync table, and
/// SimCallback. Functions, userdata and threads do not cross, as in retail.
struct LuaValue {
    struct Nil {
        bool operator==(const Nil&) const = default;
    };
    /// In the order of lua_next, with every key written out.
    using Table = std::vector<LuaPair>;

    std::variant<Nil, bool, f64, std::string, Table> value;

    LuaValue() = default;
    LuaValue(bool b);
    LuaValue(f64 n);
    LuaValue(std::string s);
    LuaValue(const char* s);
    LuaValue(Table t);

    bool is_nil() const;
    const bool* as_bool() const;
    const f64* as_number() const;
    const std::string* as_string() const;
    const Table* as_table() const;

    /// Or null.
    const LuaValue* find(std::string_view key) const;

    /// Makes a table of an empty value. For calls that the engine itself makes.
    void set(std::string key, LuaValue v);
};

struct LuaPair {
    LuaValue key;
    LuaValue value;
};

/// Tables are equal with the same keys in the same order; `sorted` gives two of them one order.
inline bool operator==(const LuaValue& a, const LuaValue& b);
inline bool operator==(const LuaPair& a, const LuaPair& b) {
    return a.key == b.key && a.value == b.value;
}
inline bool operator==(const LuaValue& a, const LuaValue& b) { return a.value == b.value; }

inline LuaValue::LuaValue(bool b) : value(b) {}
inline LuaValue::LuaValue(f64 n) : value(n) {}
inline LuaValue::LuaValue(std::string s) : value(std::move(s)) {}
inline LuaValue::LuaValue(const char* s) : value(std::string(s ? s : "")) {}
inline LuaValue::LuaValue(Table t) : value(std::move(t)) {}

inline bool LuaValue::is_nil() const { return std::holds_alternative<Nil>(value); }
inline const bool* LuaValue::as_bool() const { return std::get_if<bool>(&value); }
inline const f64* LuaValue::as_number() const { return std::get_if<f64>(&value); }
inline const std::string* LuaValue::as_string() const {
    return std::get_if<std::string>(&value);
}
inline const LuaValue::Table* LuaValue::as_table() const {
    return std::get_if<Table>(&value);
}

/// The same with every table in the order of its keys, numbers before texts. lua_next has an
/// order that depends on how a table was filled, and what is made from this must not.
LuaValue sorted(LuaValue v);

/// Nothing for a value that does not cross, or that is nested too deep. Inside a table its key
/// is left out.
std::optional<LuaValue> read_lua_value(lua_State* L, int idx);

/// With lua_rawset, so no metamethod is called.
void push_lua_value(lua_State* L, const LuaValue& v);

/// As bytes. A table keeps its order, for lua_next goes by it in the table that is made from it.
void write_lua_value(std::vector<u8>& bytes, const LuaValue& v);
/// False when it is cut off or nested too deep, or when a table has a key that is neither a
/// number nor a text: Lua would end the program over some of them.
bool read_lua_value(ByteReader& bytes, LuaValue& v);

} // namespace osc::lua
