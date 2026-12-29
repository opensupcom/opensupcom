/// The game's drop-down list, with a real mouse: `--combo-test`.

#include "diagnostics/suite_tools.hpp"
#include "diagnostics/integration_tests.hpp"

#include "core/types.hpp"
#include "lua/lua_state.hpp"
#include "ui/scrolling.hpp"
#include "ui/ui_control.hpp"
#include "ui/ui_dispatch.hpp"

extern "C" {
#include <lua.h>
}

#include <spdlog/spdlog.h>

#include <string>

namespace osc::test {

int test_combo(lua::LuaState& ui_lua_state, ui::UIControlRegistry& registry) {
    lua_State* L = ui_lua_state.raw();
    int pass = 0, fail = 0;
    spdlog::info("=== COMBO TEST (retail lua/ui/controls/combo.lua) ===");

    auto lua_bool = [&](const std::string& code, bool* ok) -> bool {
        auto r = ui_lua_state.do_string(code);
        if (!r) {
            spdlog::warn("  Lua error: {}", r.error().message);
            *ok = false;
            return false;
        }
        bool v = lua_toboolean(L, -1) != 0;
        lua_pop(L, 1);
        *ok = true;
        return v;
    };
    auto report = [&](bool ok, const char* name) {
        if (ok) { pass++; spdlog::info("[PASS] {}", name); }
        else { fail++; spdlog::error("[FAIL] {}", name); }
    };

    auto ctrl_ptr = [&](const char* lua_expr) -> osc::ui::UIControl* {
        std::string code = std::string("return (") + lua_expr + ")._c_object";
        auto r = ui_lua_state.do_string(code);
        if (!r) return nullptr;
        auto* p = static_cast<osc::ui::UIControl*>(lua_touserdata(L, -1));
        lua_pop(L, 1);
        return p;
    };
    auto root_frame = [&]() -> osc::ui::UIControl* {
        osc::ui::UIControl* root = nullptr;
        lua_pushstring(L, "__osc_root_frame");
        lua_rawget(L, LUA_REGISTRYINDEX);
        if (lua_istable(L, -1)) {
            lua_pushstring(L, "_c_object");
            lua_rawget(L, -2);
            if (lua_islightuserdata(L, -1))
                root = static_cast<osc::ui::UIControl*>(lua_touserdata(L, -1));
            lua_pop(L, 1);
        }
        lua_pop(L, 1);
        return root;
    };

    // -- 1: uimain.lua is loaded once, and the engine and the module have the same functions --
    {
        lua_pushstring(L, "OnMouseButtonPress");
        lua_rawget(L, LUA_GLOBALSINDEX);
        bool global_ok = lua_isfunction(L, -1);
        lua_pop(L, 1);
        bool ok = false;
        bool shared = lua_bool(
            "return import('/lua/ui/uimain.lua').AddOnMouseClickedFunc"
            " == rawget(_G, 'AddOnMouseClickedFunc')", &ok);
        report(global_ok && ok && shared,
               "Test 1: uimain import wiring (global OnMouseButtonPress + shared module)");
    }

    // -- 2: a list of the game --
    {
        const auto made = ask(L, script::suite_ui_combo);
        if (!made) spdlog::warn("  Lua error: {}", made.error);
        report(static_cast<bool>(made), "Test 2: retail Combo created, dropdown initially hidden");
    }

    // For the tests below
    double cx = 0, cy = 0;
    {
        auto r = ui_lua_state.do_string(
            "local c = rawget(_G, '__combo_test')\n"
            "return c.Left() + c.Width() / 2, c.Top() + c.Height() / 2");
        if (r) {
            cy = lua_tonumber(L, -1);
            cx = lua_tonumber(L, -2);
            lua_pop(L, 2);
        }
    }
    auto* combo_ctrl = ctrl_ptr("rawget(_G, '__combo_test')");
    auto* list_ctrl = ctrl_ptr("rawget(_G, '__combo_test')._list");
    auto* root = root_frame();
    if (!combo_ctrl || !list_ctrl || !root) {
        fail++;
        spdlog::error("[FAIL] combo test: missing control pointers");
        spdlog::info("Combo test: {}/{} passed", pass, pass + fail);
        return 1;
    }

    // -- 3: the mouse finds it --
    {
        osc::ui::UIDispatch dispatch;
        auto* hit = dispatch.hit_test(L, root, cx, cy);
        report(hit == combo_ctrl, "Test 3: hit_test on closed combo hits combo");
    }

    // -- 4: a press opens it --
    {
        osc::ui::UIDispatch dispatch;
        dispatch.on_cursor_pos(cx, cy);
        dispatch.on_mouse_button(0, 1, 0);
        dispatch.dispatch_events(L, registry);
        bool ok = false;
        bool open = lua_bool(
            "local c = rawget(_G, '__combo_test')\n"
            "return not c._dropdown:IsHidden() and c._listhidden == false", &ok);
        report(ok && open, "Test 4: ButtonPress opens the dropdown");
    }

    {
        bool ok = false;
        bool raised = lua_bool(
            "local c = rawget(_G, '__combo_test')\n"
            "local top = GetFrame(0):GetTopmostDepth()\n"
            "return top > 0 and c._dropdown.Depth() > 0"
            " and c._dropdown.Depth() >= top - 10", &ok);
        report(ok && raised,
               "Test 5: GetTopmostDepth non-stub, dropdown depth raised");
    }

    // The second row, "Beta".
    double row_x = 0, row_y = 0;
    {
        auto r = ui_lua_state.do_string(
            "local c = rawget(_G, '__combo_test')\n"
            "return c._list.Left() + 10, c._list.Top()");
        if (r) {
            row_y = lua_tonumber(L, -1);
            row_x = lua_tonumber(L, -2);
            lua_pop(L, 2);
        }
        row_y += 1.5 * osc::ui::item_row_height(*list_ctrl); // middle of row 1
    }

    // -- 5 and 6: the open list is in front of the menu --
    {
        osc::ui::UIDispatch dispatch;
        auto* hit = dispatch.hit_test(L, root, row_x, row_y);
        report(hit == list_ctrl,
               "Test 6: hit_test on dropdown row hits ItemList");
    }

    // -- 7: a click on "Beta" chooses it and closes the list --
    {
        osc::ui::UIDispatch dispatch;
        dispatch.on_cursor_pos(row_x, row_y);
        dispatch.on_mouse_button(0, 1, 0);
        dispatch.dispatch_events(L, registry);
        bool ok = false;
        bool selected = lua_bool(
            "local c = rawget(_G, '__combo_test')\n"
            "return c._list:GetSelection() == 1"
            " and c._text:GetText() == 'Beta'"
            " and c._dropdown:IsHidden()"
            " and rawget(_G, '__combo_click_index') == 2"
            " and rawget(_G, '__combo_click_text') == 'Beta'"
            " and rawget(_G, '__combo_over_index') == 2", &ok);
        report(ok && selected,
               "Test 7: row click selects 'Beta', fires OnClick/OnOverItem, closes");
    }

    // -- 8: a click elsewhere closes it --
    {
        osc::ui::UIDispatch dispatch;
        dispatch.on_cursor_pos(cx, cy);
        dispatch.on_mouse_button(0, 1, 0);
        dispatch.dispatch_events(L, registry);

        osc::ui::UIDispatch dispatch2;
        dispatch2.on_cursor_pos(1500, 850);
        dispatch2.on_mouse_button(0, 1, 0);
        dispatch2.dispatch_events(L, registry);
        bool ok = false;
        bool closed = lua_bool(
            "local c = rawget(_G, '__combo_test')\n"
            "return c._dropdown:IsHidden()", &ok);
        report(ok && closed,
               "Test 8: outside click closes dropdown via UIMain global handler");
    }

    // -- 9: a list of pictures, as the lobby has for factions --
    // A class of its own. Made as the lobby makes it: it is there, has a size and can be
    // clicked.
    {
        const auto combo = ask(L, script::suite_ui_picture_combo);
        if (!combo) spdlog::warn("  Lua error: {}", combo.error);
        const bool made = combo.yes();
        report(made, "Test 9: BitmapCombo (lobby faction selector) builds");

        if (made) {
            auto* c = ctrl_ptr("rawget(_G, '__bmpcombo_test')");
            osc::ui::UIDispatch d;
            const f32 l = c ? d.read_control_edge(L, c, "Left") : 0;
            const f32 t = c ? d.read_control_edge(L, c, "Top") : 0;
            const f32 r = c ? d.read_control_edge(L, c, "Right") : 0;
            const f32 b = c ? d.read_control_edge(L, c, "Bottom") : 0;
            spdlog::info("[DIAG] BitmapCombo rect: L={:.0f} T={:.0f} R={:.0f} "
                         "B={:.0f} hidden={}", l, t, r, b,
                         c ? c->hidden() : true);
            // Its height comes from a picture, so 0 means that the picture was not found.
            const bool sized = (r - l) > 1.0f && (b - t) > 1.0f;
            osc::ui::UIDispatch d2;
            d2.on_cursor_pos((l + r) * 0.5, (t + b) * 0.5);
            d2.dispatch_events(L, registry);
            auto* hit = c ? d2.hit_test(L, root_frame(),
                                        (l + r) * 0.5, (t + b) * 0.5) : nullptr;
            bool reachable = false;
            for (const osc::ui::UIControl* p = hit; p; p = p->parent())
                if (p == c) { reachable = true; break; }
            if (!reachable) {
                std::string chain;
                for (const osc::ui::UIControl* p = hit; p; p = p->parent()) {
                    if (!chain.empty()) chain += " < ";
                    chain += p->name().empty()
                                 ? "#" + std::to_string(p->control_id())
                                 : p->name();
                }
                spdlog::warn("[DIAG] BitmapCombo click landed on: {}",
                             chain.empty() ? "(nothing)" : chain);
            }
            report(sized && reachable,
                   "Test 10: BitmapCombo is sized and hit-testable");
        }
    }

    spdlog::info("Combo test: {}/{} passed", pass, pass + fail);
    return fail;
}

} // namespace osc::test
