#include "bootstrap/shell_input.hpp"

namespace osc::bootstrap {

// What the Lua gets.
const char* shell_key_name(ShellKey key) {
    switch (key) {
        case ShellKey::None:      return "none";
        case ShellKey::Tab:       return "tab";
        case ShellKey::ShiftTab:  return "shift-tab";
        case ShellKey::Enter:     return "enter";
        case ShellKey::Escape:    return "escape";
        case ShellKey::Backspace: return "backspace";
        case ShellKey::Delete:    return "delete";
        case ShellKey::Left:      return "left";
        case ShellKey::Right:     return "right";
        case ShellKey::Up:        return "up";
        case ShellKey::Down:      return "down";
        case ShellKey::Home:      return "home";
        case ShellKey::End:       return "end";
        case ShellKey::Space:     return "space";
    }
    return "none";
}

}  // namespace osc::bootstrap
