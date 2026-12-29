#pragma once

struct lua_State;

namespace osc::ui {

class UIControl;
class UIControlRegistry;

/// Move the keyboard focus to `ctrl`, or to nothing when it is null (retail
/// MAUI_SetKeyboardFocus, EXE 0x7a41a0). The control that had it hears ONE
/// callback, OnKeyboardFocusChange, whatever the reason for the move; build
/// mode ends on it (buildmode.lua:176).
void set_keyboard_focus(lua_State* L, UIControlRegistry& reg, UIControl* ctrl,
                        bool blocks_key_down);

/// A mouse button went down on a control that does not have the focus (EXE
/// 0x7ac299). The focused control hears OnLoseKeyboardFocus but KEEPS the
/// focus, unless it is an Edit, which gives it up first (0x798b30).
void lose_keyboard_focus(lua_State* L, UIControlRegistry& reg);

} // namespace osc::ui
