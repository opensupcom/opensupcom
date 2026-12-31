#pragma once

#include <string>

// The keys of the setup screen. Not GLFW's, so that tests need no window; whoever has one
// translates.

namespace osc::bootstrap {

enum class ShellKey {
    None,
    Tab,        // next in the focus ring
    ShiftTab,   // previous
    Enter,      // activate the focused widget
    Escape,     // quit, or go back
    Backspace,  // edit the focused field
    Delete,
    Left,
    Right,
    Up,
    Down,
    Home,
    End,
    Space,      // activate a Button/Choice without Enter
};

const char* shell_key_name(ShellKey key);

// In units of the layout.
struct ShellPointer {
    float x = 0.0f;
    float y = 0.0f;
};

}  // namespace osc::bootstrap
