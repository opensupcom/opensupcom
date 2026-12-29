#pragma once

#include "core/types.hpp"

#include <string>

struct lua_State;
struct GLFWwindow;

/// The engine's half of maui/edit.lua, retail's CMauiEdit: every keystroke, the caret, the
/// selection, the scrolling and the calls of OnCharPressed, OnTextChanged, OnEnterPressed,
/// OnEscPressed and OnNonTextKeyPressed. The shipped class is only colours, fonts and empty
/// callbacks. Positions are counted in code points. Addresses are those of
/// SupremeCommander.exe.
namespace osc::ui {

class UIControl;
class UIControlRegistry;
struct UIEvent;

/// The system's clipboard, or a private one while there is no window.
class Clipboard {
public:
    void set_window(GLFWwindow* window) { window_ = window; }
    std::string get() const;
    void set(const std::string& text);

private:
    GLFWwindow* window_ = nullptr;
    std::string local_;
};

namespace edit {

/// What CMauiEdit's constructor sets up (0x7965c0 onwards).
void construct(UIControl& c);

/// Replace the text; the caret goes to its end. Cut to MaxChars.
/// (0x796910; clear_text is 0x796a50)
void set_text(lua_State* L, UIControl& c, const std::string& text);
void clear_text(lua_State* L, UIControl& c);
void set_max_chars(UIControl& c, i32 n);
void set_caret(lua_State* L, UIControl& c, i32 pos);
/// Enable or disable typing; disabling gives up the focus.
void set_enabled(lua_State* L, UIControlRegistry& reg, UIControl& c, bool on);

void acquire_focus(lua_State* L, UIControlRegistry& reg, UIControl& c);
void abandon_focus(lua_State* L, UIControlRegistry& reg, UIControl& c);

/// CMauiEdit::HandleEvent (0x797a00). It takes left presses and keys, never
/// calls the script's own HandleEvent, and never consumes: a press goes on to
/// bubble to the parents.
void handle_event(lua_State* L, UIControlRegistry& reg, UIControl& c,
                  const UIEvent& ev, Clipboard& clipboard);

/// Selecting with the mouse: from the press until the button comes up.
void drag_to(lua_State* L, UIControl& c, f64 mouse_x);
void drag_end(lua_State* L, UIControl& c, f64 mouse_x);

/// How many characters fit in `width` from the first one shown.
i32 visible_count(const UIControl& c, f32 width);

} // namespace edit
} // namespace osc::ui
