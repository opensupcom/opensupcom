#pragma once
/// Somebody at the shipped menus, with a mouse and a keyboard but without a window.

#include "app/match_start.hpp"
#include "app/menu_corner.hpp"
#include "diagnostics/gate_tools.hpp"
#include "renderer/input_handler.hpp"

#include <functional>
#include <initializer_list>
#include <set>
#include <string>

namespace osc::diagnostics {

struct MenuPlayer {
    UiGate& g;
    const osc::BootContext& ctx;
    osc::renderer::InputHandler input;
    bool setup_asked = false; // by a click on Change... in our own box

    std::string lua(const std::string& chunk) { return eval(g, ctx.ui_lua_state, chunk); }
    /// The same with `control`, the one of this name on the screen; "" without one.
    std::string on(const std::string& name, const std::string& chunk) {
        for (const auto& c : ctx.ui_registry.all()) {
            if (!c || c->destroyed() || c->lua_table_ref() < 0 || c->name() != name) continue;
            lua_State* L = ctx.ui_lua_state.raw();
            lua_rawgeti(L, LUA_REGISTRYINDEX, c->lua_table_ref());
            lua_setglobal(L, "osc_control");
            return lua("local control = rawget(_G, 'osc_control') rawset(_G, 'osc_control', nil) " +
                       chunk);
        }
        return {};
    }
    /// A label in the player's language.
    std::string words(const std::string& loc) { return lua("return LOC('" + loc + "')"); }

    /// Frames in real time, which the menu's animations wait for, and what the frame loop
    /// does behind them. True when `done` came true within `seconds`.
    bool wait(double seconds, const std::function<bool()>& done = [] { return false; }) {
        bool yes = false;
        pump_ui_frames_realtime(ctx.ui_lua_state, ctx.ui_thread_manager, ctx.ui_registry, seconds,
                                ctx.ui_frame_count, [&] {
                                    osc::serve_launch_request(ctx, {.input = &input});
                                    setup_asked |= osc::serve_menu_corner(ctx);
                                    return yes = done();
                                });
        return yes;
    }
    /// Press the button with this label once the mouse can reach it.
    bool press(const std::string& loc, double seconds = 10) {
        const std::string label = words(loc);
        if (wait(seconds, [&] { return click_label(ctx, label); })) return true;
        if (seconds > 5) spdlog::info("[{}] NOTE: no '{}' to press among: {}", g.name, label, screen());
        return false;
    }
    /// The labels on the screen, those out of the mouse's reach in brackets.
    std::string screen() {
        std::set<std::string> seen;
        std::string out;
        for (const auto& c : ctx.ui_registry.all()) {
            if (!c || c->destroyed() || c->hidden() || c->text_content().empty() ||
                c->text_content().size() > 40 || !seen.insert(c->text_content()).second)
                continue;
            const bool there = click_label(ctx, c->text_content(), false);
            out += (there ? " " : " (") + c->text_content() + (there ? "," : "),");
        }
        out += " on:"; // what they stand on, by name
        for (const auto& c : ctx.ui_registry.all())
            if (c && !c->destroyed() && !c->hidden() && c->parent() && !c->parent()->parent())
                out += " '" + c->name() + "' (" + std::to_string(c->children().size()) + ")";
        return out;
    }
    bool can_press(const std::string& loc) { return click_label(ctx, words(loc), false); }

    void key(osc::i32 code) {
        osc::ui::UIDispatch keys;
        keys.set_frame_context(1600, 900, nullptr);
        for (const osc::i32 action : {GLFW_PRESS, GLFW_RELEASE}) {
            keys.on_key(code, action, 0);
            keys.dispatch_events(ctx.ui_lua_state.raw(), ctx.ui_registry);
        }
    }
    void type(std::initializer_list<osc::u32> letters) {
        osc::ui::UIDispatch keys;
        for (const osc::u32 letter : letters) keys.on_char(letter);
        keys.dispatch_events(ctx.ui_lua_state.raw(), ctx.ui_registry);
    }
    /// Whether a text on the screen has `part` in it; dialogs break theirs into lines.
    bool reads(const std::string& part) const {
        for (const auto& c : ctx.ui_registry.all())
            if (c && !c->destroyed() && !c->hidden() &&
                c->text_content().find(part) != std::string::npos)
                return true;
        return false;
    }
    /// The same for a screen to stay: the menu slides in and out, and its buttons take
    /// no click meanwhile (main.lua, animation_active).
    bool settles(double seconds, const std::function<bool()>& done) {
        for (int i = 0; i < 4; ++i) {
            if (!wait(seconds, done)) return false;
            wait(1.5);
            if (done()) return true;
        }
        return false;
    }
    bool in_menu(double seconds = 12) {
        return settles(seconds, [&] { return can_press("<LOC _Skirmish>"); });
    }
    /// A button for something that is not there: a sentence with `word` in it, and
    /// the menu.
    void check_refused(const char* loc, const std::string& word, const std::string& what,
                       bool from_menu = true) {
        g.check(!reads(word) && press(loc) && wait(10, [&] { return reads(word); }),
                what + ": says that there is none");
        g.check(press("<LOC _Ok>") && wait(2, [&] { return !reads(word); }),
                what + ": which can be closed");
        if (from_menu) g.check(in_menu(), what + ": and the menu is there");
    }
};

} // namespace osc::diagnostics
