#pragma once
/// Runs the .lua files of the tests (src/diagnostics/scripts) and holds what they return.

#include "scripts/diagnostics.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <cstddef>
#include <optional>
#include <string>
#include <vector>

namespace osc::diagnostics {

namespace script = osc::scripts::diagnostics;

/// The values that a script returned, or its error.
struct Answer {
    struct Value {
        std::string text; ///< "true" or "false" for a boolean, "" for nil
        double number = 0;
        bool is_number = false;
        bool yes = false; ///< neither nil nor false
    };
    std::string error; ///< "" if the script ran to its end
    std::vector<Value> values;

    explicit operator bool() const { return error.empty(); }
    std::string text(std::size_t i = 0) const { return i < values.size() ? values[i].text : ""; }
    double number(std::size_t i = 0, double otherwise = -1) const {
        return i < values.size() && values[i].is_number ? values[i].number : otherwise;
    }
    int whole(std::size_t i = 0, int otherwise = -1) const {
        return static_cast<int>(number(i, otherwise));
    }
    u32 id(std::size_t i = 0) const { return static_cast<u32>(number(i, 0)); }
    bool yes(std::size_t i = 0) const { return i < values.size() && values[i].yes; }

    /// Puts an error into the log, under the test's name.
    const Answer& logged(const char* test) const {
        if (!error.empty()) spdlog::error("[{}] probe raised: {}", test, error);
        return *this;
    }
};

/// Takes what a script has left above `top` off the stack.
inline Answer take_answer(lua_State* L, int top, const std::optional<std::string>& error) {
    Answer a;
    if (error) {
        a.error = *error;
        return a;
    }
    for (int i = top + 1; i <= lua_gettop(L); ++i) {
        Answer::Value v;
        v.yes = lua_toboolean(L, i) != 0;
        v.is_number = lua_isnumber(L, i) != 0;
        if (v.is_number) v.number = lua_tonumber(L, i);
        if (lua_isboolean(L, i)) v.text = v.yes ? "true" : "false";
        else if (lua_isstring(L, i)) v.text = std::string(lua_tostring(L, i), lua_strlen(L, i));
        a.values.push_back(std::move(v));
    }
    lua_settop(L, top);
    return a;
}

/// Runs a script. Without values it is run as it stands; with values the file has to return a
/// function, which gets them.
template <typename... Args>
Answer ask(lua_State* L, const scripts::EmbeddedScript& file, const Args&... args) {
    const int top = lua_gettop(L);
    if constexpr (sizeof...(Args) == 0) return take_answer(L, top, scripts::run(L, file, LUA_MULTRET));
    else return take_answer(L, top, scripts::call(L, file, LUA_MULTRET, args...));
}

/// The parts of a list, without the empty ones.
inline std::vector<std::string> pieces(const std::string& list, char between) {
    std::vector<std::string> out;
    for (std::size_t from = 0; from < list.size();) {
        const std::size_t to = std::min(list.find(between, from), list.size());
        if (to > from) out.push_back(list.substr(from, to - from));
        from = to + 1;
    }
    return out;
}

} // namespace osc::diagnostics
