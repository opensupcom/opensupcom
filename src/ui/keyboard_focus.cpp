#include "ui/keyboard_focus.hpp"

#include "ui/edit_control.hpp"
#include "ui/lua_call.hpp"
#include "ui/ui_control.hpp"

extern "C" {
#include <lua.h>
}

namespace osc::ui {

static void run_script(lua_State* L, UIControl& ctrl, const char* name) {
    if (ctrl.lua_table_ref() < 0) return;
    lua_rawgeti(L, LUA_REGISTRYINDEX, ctrl.lua_table_ref());
    lua_pushstring(L, name);
    lua_gettable(L, -2); // class chain, not just instance fields
    if (lua_isfunction(L, -1)) {
        lua_pushvalue(L, -2);
        call_lua(L, 1, 0, name, ctrl.name().c_str());
    } else {
        lua_pop(L, 1);
    }
    lua_pop(L, 1); // control table
}

void set_keyboard_focus(lua_State* L, UIControlRegistry& reg, UIControl* ctrl,
                        bool blocks_key_down) {
    auto* prev = reg.keyboard_focus();
    if (ctrl) ctrl->set_blocks_key_down(blocks_key_down);
    if (prev == ctrl) return;
    if (prev) prev->set_keyboard_focus(false);
    if (ctrl) ctrl->set_keyboard_focus(true);
    reg.set_keyboard_focus(ctrl);
    // Last, with the move complete: a handler may move the focus again.
    if (prev && !prev->destroyed())
        run_script(L, *prev, "OnKeyboardFocusChange");
}

void lose_keyboard_focus(lua_State* L, UIControlRegistry& reg) {
    auto* ctrl = reg.keyboard_focus();
    if (!ctrl) return;
    if (ctrl->control_type() == UIControl::ControlType::Edit)
        edit::abandon_focus(L, reg, *ctrl);
    if (!ctrl->destroyed()) run_script(L, *ctrl, "OnLoseKeyboardFocus");
}

} // namespace osc::ui
