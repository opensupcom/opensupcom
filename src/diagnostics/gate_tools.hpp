#pragma once
/// What the gates that play through the shipped interface have in common.

#include "diagnostics/answer.hpp"
#include "diagnostics/main_helpers.hpp"

#include <string>

namespace osc::diagnostics {

/// Counts what holds and what does not, and says each in the log.
struct UiGate {
    const char* name = "session";
    int pass = 0;
    int fail = 0;
    bool check(bool ok, const std::string& what) {
        if (ok) {
            ++pass;
            spdlog::info("[{}] [PASS] {}", name, what);
        } else {
            ++fail;
            spdlog::error("[{}] [FAIL] {}", name, what);
        }
        return ok;
    }
};

/// A chunk's first result as a string ("true"/"false" for booleans, "" for
/// nil). A raise fails the gate.
inline std::string eval(UiGate& g, osc::lua::LuaState& state, const std::string& chunk) {
    auto r = state.do_string(chunk);
    lua_State* L = state.raw();
    if (!r) {
        g.check(false, "probe raised: " + r.error().message);
        lua_settop(L, 0);
        return {};
    }
    std::string out;
    if (lua_gettop(L) > 0) {
        if (lua_isboolean(L, -1)) out = lua_toboolean(L, -1) ? "true" : "false";
        else if (lua_isstring(L, -1)) out = lua_tostring(L, -1);
    }
    lua_settop(L, 0);
    return out;
}

/// The same for a .lua file of ours, with the values that it takes.
template <typename... Args>
std::string eval(UiGate& g, osc::lua::LuaState& state, const scripts::EmbeddedScript& file,
                 const Args&... args) {
    const Answer answer = ask(state.raw(), file, args...);
    if (!answer) g.check(false, "probe raised: " + answer.error);
    return answer.text();
}

/// Click the button labelled `text`, or with `press` false only look whether the mouse
/// could. False while no such label is on the screen with its button under it.
inline bool click_label(const osc::BootContext& ctx, const std::string& text,
                        bool press = true) {
    lua_State* L = ctx.ui_lua_state.raw();
    for (const auto& owned : ctx.ui_registry.all()) {
        const auto* label = owned.get();
        if (!label || label->destroyed() || label->lua_table_ref() < 0 ||
            text.empty() || label->text_content() != text)
            continue;
        lua_settop(L, 0);
        lua_rawgeti(L, LUA_REGISTRYINDEX, label->lua_table_ref());
        lua_setglobal(L, "osc_label");
        const auto r = ctx.ui_lua_state.do_string(
            "local c = rawget(_G, 'osc_label') rawset(_G, 'osc_label', nil) "
            "return c.Left() + c.Width() / 2, c.Top() + c.Height() / 2");
        if (!r || !lua_isnumber(L, -1) || !lua_isnumber(L, -2)) continue;
        const double x = lua_tonumber(L, -2), y = lua_tonumber(L, -1);
        lua_settop(L, 0);

        osc::ui::UIDispatch d;
        d.set_frame_context(1600, 900, nullptr);
        d.on_cursor_pos(x, y);
        d.dispatch_events(L, ctx.ui_registry);
        const osc::ui::UIControl* hit = d.hover_control();
        while (hit && hit != label->parent()) hit = hit->parent();
        if (!hit) continue; // covered, or hidden
        if (!press) return true;
        d.on_mouse_button(0, 1, 0);
        d.dispatch_events(L, ctx.ui_registry);
        d.on_mouse_button(0, 0, 0);
        d.dispatch_events(L, ctx.ui_registry);
        return true;
    }
    return false;
}

} // namespace osc::diagnostics
