#pragma once
/// What a test needs to use the interface that `--hudui-test` has built: Lua both ways, frames,
/// and input that goes in where the window system's does. For maui_gate.cpp and mouse_gate.cpp,
/// which run in the same match.

#include "boot_context.hpp"
#include "diagnostics/main_helpers.hpp"

#include "core/game_state.hpp"
#include "core/utf8.hpp"
#include "lua/factory_queue.hpp"
#include "lua/moho_bindings.hpp"
#include "lua/session_chat.hpp"
#include "map/terrain.hpp"
#include "renderer/camera.hpp"
#include "renderer/input_handler.hpp"
#include "scripts/diagnostics.hpp"
#include "ui/ui_dispatch.hpp"
#include "ui/world_view.hpp"

#include <GLFW/glfw3.h>
#include <spdlog/spdlog.h>

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <limits>
#include <optional>
#include <string>
#include <vector>

extern "C" {
#include <lua.h>
#include <lauxlib.h>
}

namespace osc {

using HudCheck = std::function<void(bool, const std::string&)>;

inline std::string num(double v) {
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%.2f", v);
    return buf;
}

/// To two decimals, as num() writes it: where the tests put things.
inline double hundredths(double v) { return std::strtod(num(v).c_str(), nullptr); }

struct HudFixture {
    HudFixture(const BootContext& ctx, const HudCheck& check)
        : ctx_(ctx), check_(check), L_(ctx.ui_lua_state.raw()) {}

    bool lua(const char* src, const std::string& what = "") {
        if (luaL_loadbuffer(L_, src, std::strlen(src), "maui_gate") == 0 &&
            lua_pcall(L_, 0, 0, 0) == 0)
            return true;
        const std::string err = lua_isstring(L_, -1) ? lua_tostring(L_, -1) : "?";
        lua_pop(L_, 1);
        check_(false, what + " the script raised: " + err);
        return false;
    }

    /// One of our own files, with the values that its function takes.
    template <typename... Args>
    bool lua(const std::string& what, const scripts::EmbeddedScript& script, const Args&... args) {
        std::optional<std::string> error;
        if constexpr (sizeof...(args) == 0) error = scripts::run(L_, script);
        else error = scripts::call(L_, script, 0, args...);
        if (error) check_(false, what + " the script raised: " + *error);
        return !error;
    }

    /// Run `return <expr>` and leave the value on the stack (nil on error).
    void eval(const std::string& expr) {
        const std::string src = "return " + expr;
        if (luaL_loadbuffer(L_, src.c_str(), src.size(), "maui_gate") != 0 ||
            lua_pcall(L_, 0, 1, 0) != 0) {
            spdlog::error("[hudui] eval '{}' raised: {}", expr,
                          lua_isstring(L_, -1) ? lua_tostring(L_, -1) : "?");
            lua_pop(L_, 1);
            lua_pushnil(L_);
        }
    }
    double number(const std::string& expr) {
        eval(expr);
        const double v = lua_isnumber(L_, -1)
                             ? lua_tonumber(L_, -1)
                             : std::numeric_limits<double>::quiet_NaN();
        lua_pop(L_, 1);
        return v;
    }
    bool truth(const std::string& expr) {
        eval(expr);
        const bool v = lua_toboolean(L_, -1) != 0;
        lua_pop(L_, 1);
        return v;
    }
    std::string text(const std::string& expr) {
        eval(expr);
        const std::string v = lua_isstring(L_, -1) ? lua_tostring(L_, -1) : "";
        lua_pop(L_, 1);
        return v;
    }
    ui::UIControl* control(const std::string& expr) {
        eval(expr);
        ui::UIControl* c = nullptr;
        if (lua_istable(L_, -1)) {
            lua_pushstring(L_, "_c_object");
            lua_rawget(L_, -2);
            c = static_cast<ui::UIControl*>(lua_touserdata(L_, -1));
            lua_pop(L_, 1);
        }
        lua_pop(L_, 1);
        return c;
    }
    /// The controls in a global array the script filled.
    std::vector<ui::UIControl*> controls(const char* global) {
        std::vector<ui::UIControl*> out;
        const int n = static_cast<int>(
            number(std::string("table.getn(rawget(_G, '") + global + "'))"));
        for (int i = 1; i <= n; ++i)
            out.push_back(control(std::string("rawget(_G, '") + global +
                                  "')[" + std::to_string(i) + "]"));
        return out;
    }
    void registry_pointer(const char* key, void* p) {
        lua_pushstring(L_, key);
        if (p) lua_pushlightuserdata(L_, p);
        else lua_pushnil(L_);
        lua_rawset(L_, LUA_REGISTRYINDEX);
    }
    void* registry_pointer(const char* key) {
        lua_pushstring(L_, key);
        lua_rawget(L_, LUA_REGISTRYINDEX);
        void* p = lua_touserdata(L_, -1);
        lua_pop(L_, 1);
        return p;
    }

    void frame(double dt = 1.0 / 60.0) {
        osc::lua::deliver_chat(L_);
        ctx_.ui_thread_manager.resume_all(++ctx_.ui_frame_count);
        dispatch_.run_frame(L_, ctx_.ui_registry, dt);
    }
    void frames(int n) {
        while (n-- > 0) frame();
    }
    void mouse_to(double x, double y) {
        dispatch_.on_cursor_pos(x, y);
        frame();
    }
    void key(int code, int mods = 0) {
        dispatch_.on_key(code, GLFW_PRESS, mods);
        dispatch_.on_key(code, GLFW_RELEASE, mods);
        frame();
    }
    /// What the window system sends for typed text: a key and a character.
    void type(const std::string& utf8_text) {
        for (size_t pos = 0; pos < utf8_text.size();) {
            const u32 cp = utf8::next(utf8_text, pos);
            const int code = cp >= 'a' && cp <= 'z' ? static_cast<int>(cp) - 32
                             : cp < 127             ? static_cast<int>(cp)
                                                    : GLFW_KEY_UNKNOWN;
            dispatch_.on_key(code, GLFW_PRESS, 0);
            dispatch_.on_char(cp);
            dispatch_.on_key(code, GLFW_RELEASE, 0);
        }
        frame();
    }

    void press(double x, double y, int button = 0, int mods = 0) {
        dispatch_.on_cursor_pos(x, y);
        dispatch_.on_mouse_button(button, GLFW_PRESS, mods);
        frame();
    }
    void release(double x, double y, int button = 0, int mods = 0) {
        dispatch_.on_cursor_pos(x, y);
        dispatch_.on_mouse_button(button, GLFW_RELEASE, mods);
        frame();
    }

    /// A unit at a point on the map, 0 if it was refused.
    u32 create_unit(const std::string& blueprint, double x, double z, int army = 1) {
        lua_State* sL = ctx_.sim_lua_state->raw();
        const auto error = scripts::call(sL, scripts::diagnostics::hud_create_unit, 1, blueprint, army,
                                         hundredths(x), hundredths(z));
        const u32 id = error ? 0 : static_cast<u32>(lua_tonumber(sL, -1));
        lua_settop(sL, 0);
        if (id == 0)
            check_(false, blueprint + " could not be created (precondition)");
        return id;
    }

    void destroy_unit(u32 id) {
        if (auto error = scripts::call(ctx_.sim_lua_state->raw(), scripts::diagnostics::hud_destroy_unit, 0, id))
            check_(false, "could not be destroyed: " + *error);
    }

    bool stand_up() {
        // What the windowed loop provides and a headless run does not: the
        // selection, the queue display and a camera.
        input_.set_player_army(0);
        registry_pointer("__osc_input_handler", &input_);
        registry_pointer("__osc_factory_queue", &factory_queue_);
        const auto* terrain =
            ctx_.sim_state ? ctx_.sim_state->terrain() : nullptr;
        if (!terrain) {
            check_(false, "M0 a session with terrain (precondition)");
            return false;
        }
        // No tick has counted the commander's storage yet, and out of none the
        // shipped economy panel makes a bar of 0/0.
        if (auto* army = ctx_.sim_state->get_army(0)) army->give_storage(650, 4000);
        camera_.init(static_cast<f32>(terrain->map_width()),
                     static_cast<f32>(terrain->map_height()));
        camera_.set_terrain(terrain);
        camera_.set_distance(120.0f);
        width_ = number("GetFrame(0).Width()");
        height_ = number("GetFrame(0).Height()");
        dispatch_.set_frame_context(static_cast<u32>(width_),
                                    static_cast<u32>(height_), &camera_);
        const bool ok = lua(
            "import('/lua/ui/game/gamemain.lua').HideGameUI('off')", "M0");
        // Both games open with a camera move, on the wall clock, that ends by
        // selecting the commander; the original locks the input until then.
        // Whatever a check selects before that is over is lost.
        pump_ui_frames_realtime(
            ctx_.ui_lua_state, ctx_.ui_thread_manager, ctx_.ui_registry, 15.0,
            ctx_.ui_frame_count, [&] {
                return ctx_.ui_registry.input_capture_top() == nullptr &&
                       !input_.selected().empty();
            });
        // The loading picture covers everything for its first seconds of frames.
        for (int i = 0; i < 600 && !dynamic_cast<ui::WorldView*>(
                                       under(width_ / 2, height_ / 2)); ++i)
            frame();
        auto* holder = ctx_.ui_registry.input_capture_top();
        if (!holder) holder = ctx_.ui_registry.keyboard_focus();
        if (holder) {
            check_(false, "M0 nothing holds the input (precondition): '" +
                              holder->name() + "' #" +
                              std::to_string(holder->control_id()) + " does");
            return false;
        }
        check_(ok && width_ > 0 && height_ > 0,
               "M0 the shipped HUD is up and shown at " + num(width_) + "x" +
                   num(height_));
        return ok;
    }

    void select(const std::vector<u32>& ids) {
        input_.set_selected({ids.begin(), ids.end()});
        if (!core::push_gamemain_or_global(L_, "OnSelectionChanged")) return;
        lua_newtable(L_);                          // old
        lua::push_selected_units_for_ui(L_);       // new
        lua_pushvalue(L_, -1);                     // added
        lua_newtable(L_);                          // removed
        if (lua_pcall(L_, 4, 0, 0) != 0) {
            check_(false, std::string("OnSelectionChanged raised: ") +
                              lua_tostring(L_, -1));
            lua_pop(L_, 1);
        }
        frames(3);
    }

    // -- The main world view --

    static constexpr const char* kView =
        "import('/lua/ui/game/worldview.lua').viewLeft";

    /// The control a click at (x, y) would hit.
    ui::UIControl* under(double x, double y) {
        eval("GetFrame(0)._c_object");
        auto* root = static_cast<ui::UIControl*>(lua_touserdata(L_, -1));
        lua_pop(L_, 1);
        return dispatch_.hit_test(L_, root, x, y);
    }

    /// A point whose topmost control is (or is not) the main world view.
    bool find_point(const ui::WorldView* view, bool over_world, double& x,
                    double& y) {
        // The world where the ground is, a panel anywhere: with nothing selected
        // FAF's are all along the edges.
        for (double fy = over_world ? 0.35 : 0.02; fy < 1.0; fy += 0.04)
            for (double fx = over_world ? 0.4 : 0.02; fx < 1.0; fx += 0.05) {
                x = std::floor(width_ * fx);
                y = std::floor(height_ * fy);
                auto* hit = under(x, y);
                if (hit && (hit == view) == over_world &&
                    !(hit != view && dynamic_cast<ui::WorldView*>(hit)))
                    return true;
            }
        return false;
    }

    const BootContext& ctx_;
    const HudCheck& check_;
    lua_State* L_;
    ui::UIDispatch dispatch_;
    renderer::InputHandler input_;
    renderer::Camera camera_;
    lua::FactoryQueueDisplay factory_queue_;
    ui::WorldView* view_ = nullptr;
    double width_ = 0, height_ = 0;
};

} // namespace osc
