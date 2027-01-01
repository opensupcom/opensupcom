#pragma once

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

struct lua_State;

namespace osc::ui {

/// What `event.RawKeyCode` has, and what keyNames.lua goes by: Windows' virtual-key codes.
int glfw_key_to_vk(int key);

/// What `event.KeyCode` has: a numbering of its own (exe 0x009a8eb0). Enter, Escape, Tab,
/// Space, letters and digits are the same in both; F1 is 342 and Delete 127.
int vk_to_key_code(int vk);

/// And back: GLFW's keys for such a number, two for Shift. One that the numbering has not is a
/// virtual-key code already (exe 0x009a92c0): FAF asks IsKeyDown for 16, 17 and 18.
std::vector<int> glfw_keys_of(int key_code);

/// The number of a key by its name in the original without the MKEY_, in any case.
std::optional<int> key_code_by_name(std::string_view name);

/// As keyNames.lua has it: 1 left, 2 right, 4 middle.
int glfw_button_to_vk(int button);

/// For `event.KeyCode`: 1 left, 2 middle, 3 right.
int glfw_button_to_key_code(int button);

/// One binding, from keyactions.lua: {action = '<console command>', keyRepeat = <bool>, ...}.
/// The engine reads these two.
struct KeyBinding {
    std::string key_name;       // e.g., "A", "Shift-G", "Ctrl-Shift-1"
    std::string action_name;    // retail action name, when the table carries it
    std::string action_command; // retail `action`: a CONSOLE COMMAND string
    int action_ref = -2;        // NON-RETAIL: a Lua function value (LUA_NOREF)
    bool key_repeat = false;    // retail `keyRepeat`: fire while held
};

struct KeyMapTable {
    int table_ref = -2;  // Lua registry ref — keeps the table alive; freed on removal/clear
    const void* table_ptr = nullptr;  // Lua pointer identity (diagnostics only)
    std::vector<KeyBinding> bindings;
};

/// The last one that was added comes first.
class KeyMapRegistry {
public:
    void add(lua_State* L, int table_idx);

    /// IN_RemoveKeyMapTable(t): takes away what has one of the keys of `t`. By the keys, since
    /// the scripts pass another table than the one they have added.
    void remove_by_keys(lua_State* L, int table_idx);

    /// IN_ClearKeyMap()
    void clear(lua_State* L);

    const KeyBinding* find(const std::string& key_name) const;
    int find_action(const std::string& key_name) const;

    /// Runs what is bound to the key. `is_repeat`: the key is held; only bindings with
    /// keyRepeat run then. True if there is a binding, whether or not it works.
    bool dispatch(lua_State* L, const std::string& key_name, bool is_repeat);

    std::size_t binding_count() const;
    std::size_t table_count() const { return tables_.size(); }
    const std::vector<KeyMapTable>& tables() const { return tables_; }

    /// Installs what GetKeyMappings() of /lua/keymap/keymapper.lua returns. The engine does it,
    /// since no script of vanilla does. Without arguments, so the keys for cheats are left out.
    /// Returns how many there are.
    std::size_t install_default_key_map(lua_State* L);

    /// Reads `keyNames` from /lua/keymap/keyNames.lua: the names by their codes in hexadecimal,
    /// 0x00 to 0xFF. Returns how many there are; with none no key works, and the log says so.
    std::size_t load_key_names(lua_State* L);

    /// With "Ctrl-" and the like before it. Empty for Shift and the like alone, and for a key
    /// without a name.
    std::string key_name(int glfw_key, int mods) const;
    /// What the key is on the layout in use, as Windows counts them: 'P' for P.
    int virtual_key(int glfw_key) const;

    /// Asks which letters are on the keys. Retail goes by what the keyboard's layout says, GLFW
    /// by where a key is on an American one. Here letters and digits go by the layout, so that
    /// A is A on a French keyboard, and all others by the place. For punctuation that is closer
    /// to retail: on a Swedish keyboard the key right of P has a letter without a name, and
    /// Windows calls it LeftBracket all the same.
    /// `lookup` is glfwGetKeyName, or null when there is no window. To be called again when the
    /// layout changes.
    void refresh_layout_names(const char* (*lookup)(int glfw_key, int scancode));

    /// For the log: every key that has a name.
    std::vector<std::string> describe_key_names() const;

    std::size_t key_name_count() const { return key_names_.size(); }

private:
    std::vector<KeyMapTable> tables_;
    std::unordered_map<int, std::string> key_names_;  // VK → name
    std::unordered_map<int, int> layout_vk_;          // GLFW key → VK override
};

} // namespace osc::ui
