#include "ui/keymap.hpp"

#include "ui/console_command.hpp"
#include "ui/lua_call.hpp"

#include <GLFW/glfw3.h>
#include <spdlog/spdlog.h>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <iterator>
#include <set>
#include <utility>

extern "C" {
#include <lua.h>
#include <lauxlib.h>
}

namespace osc::ui {

// -- Key codes: from GLFW's to Windows' --
// As numbers and not by GLFW's names. Digits, letters and space are the same in both.
int glfw_key_to_vk(int key) {
    struct Pair { int glfw; int vk; };
    static const Pair kMap[] = {
        // Punctuation
        {39,  0xDE}, {44,  0xBC}, {45,  0xBD}, {46,  0xBE}, {47,  0xBF},
        {59,  0xBA}, {61,  0xBB}, {91,  0xDB}, {92,  0xDC}, {93,  0xDD},
        {96,  0xC0},
        // The extra key next to the left Shift (`<>|` on a Swedish keyboard), VK_OEM_102. FAF
        // calls it Chevron; vanilla has no name for it.
        {161, 0xE2}, {162, 0xE2},
        {256, 0x1B}, {257, 0x0D}, {258, 0x09}, {259, 0x08}, {260, 0x2D},
        {261, 0x2E}, {262, 0x27}, {263, 0x25}, {264, 0x28}, {265, 0x26},
        {266, 0x21}, {267, 0x22}, {268, 0x24}, {269, 0x23},
        {280, 0x14}, {281, 0x91}, {282, 0x90}, {283, 0x2C}, {284, 0x13},
        {290, 0x70}, {291, 0x71}, {292, 0x72}, {293, 0x73}, {294, 0x74},
        {295, 0x75}, {296, 0x76}, {297, 0x77}, {298, 0x78}, {299, 0x79},
        {300, 0x7A}, {301, 0x7B},
        // Keypad
        {320, 0x60}, {321, 0x61}, {322, 0x62}, {323, 0x63}, {324, 0x64},
        {325, 0x65}, {326, 0x66}, {327, 0x67}, {328, 0x68}, {329, 0x69},
        {330, 0x6E}, {331, 0x6F}, {332, 0x6A}, {333, 0x6D}, {334, 0x6B},
        {335, 0x0D}, // keypad Enter is Enter
        // Left and right are the same.
        {340, 0x10}, {341, 0x11}, {342, 0x12}, {343, 0x5B},
        {344, 0x10}, {345, 0x11}, {346, 0x12}, {347, 0x5C},
        {348, 0x5D},
    };
    for (const auto& p : kMap) {
        if (p.glfw == key) return p.vk;
    }
    return key; // digits, letters, space, and anything we have no mapping for
}

int glfw_button_to_vk(int button) {
    switch (button) {
    case 0:  return 0x01;
    case 1:  return 0x02;
    case 2:  return 0x04;
    default: return button;
    }
}

int vk_to_key_code(int vk) {
    // EXE 0x9a8eb0; a key it does not know keeps its VK (0x9ab1d3).
    if (vk >= 0x60 && vk <= 0x69) return 326 + (vk - 0x60); // keypad 0..9
    if (vk >= 0x70 && vk <= 0x87) return 342 + (vk - 0x70); // F1..F24
    if (vk >= 0x21 && vk <= 0x2B) return 312 + (vk - 0x21); // PageUp..Execute
    switch (vk) {
    case 0x03: return 303; // Cancel
    case 0x0C: return 305; // Clear
    case 0x10: return 306; // Shift
    case 0x11: return 308; // Ctrl
    case 0x12: return 309; // Alt
    case 0x13: return 310; // Pause
    case 0x14: return 311; // CapsLock
    case 0x2D: return 324; // Insert
    case 0x2E: return 127; // Delete
    case 0x2F: return 325; // Help
    case 0x6A: return 391; // keypad *
    case 0x6B: return 392; // keypad +
    case 0x6D: return 394; // keypad -
    case 0x6E: return 395; // keypad .
    case 0x6F: return 396; // keypad /
    case 0x90: return 366; // NumLock
    case 0x91: return 367; // ScrollLock
    case 0xBA: return ';';
    case 0xBB: return '+';
    case 0xBC: return ',';
    case 0xBD: return '-';
    case 0xBE: return '.';
    case 0xBF: return '/';
    case 0xC0: return '~';
    case 0xDB: return '[';
    case 0xDC: return '\\';
    case 0xDD: return ']';
    case 0xDE: return '\'';
    default:   return vk;
    }
}

std::vector<int> glfw_keys_of(int key_code) {
    int vk = key_code;
    if (key_code == 127 || key_code > 302)
        for (int i = 0; i < 256; ++i)
            if (vk_to_key_code(i) == key_code) vk = i;
    std::vector<int> keys;
    if (vk > 255) return keys;
    for (int key = GLFW_KEY_SPACE; key <= GLFW_KEY_LAST; ++key) {
        const bool same = key == GLFW_KEY_SPACE || (key >= '0' && key <= '9') || (key >= 'A' && key <= 'Z');
        if (glfw_key_to_vk(key) == vk && (key != vk || same)) keys.push_back(key); // else GLFW has no such key
    }
    return keys;
}

std::optional<int> key_code_by_name(std::string_view name) {
    std::string upper(name);
    std::ranges::transform(upper, upper.begin(), [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
    constexpr std::pair<std::string_view, int> kAlone[] = {
        {"BACK", 8}, {"TAB", 9}, {"RETURN", 13}, {"ESCAPE", 27}, {"SPACE", 32}, {"DELETE", 127}};
    for (const auto& [known, code] : kAlone)
        if (upper == known) return code;
    // ALT is a number that no key has, there too: the scripts ask for MENU.
    constexpr std::string_view kFrom300[] = {
        "START", "LBUTTON", "RBUTTON", "CANCEL", "MBUTTON", "CLEAR", "SHIFT", "ALT", "CONTROL", "MENU",
        "PAUSE", "CAPITAL", "PRIOR", "NEXT", "END", "HOME", "LEFT", "UP", "RIGHT", "DOWN",
        "SELECT", "PRINT", "EXECUTE", "SNAPSHOT", "INSERT", "HELP",
        "NUMPAD0", "NUMPAD1", "NUMPAD2", "NUMPAD3", "NUMPAD4", "NUMPAD5", "NUMPAD6", "NUMPAD7", "NUMPAD8", "NUMPAD9",
        "MULTIPLY", "ADD", "SEPARATOR", "SUBTRACT", "DECIMAL", "DIVIDE",
        "F1", "F2", "F3", "F4", "F5", "F6", "F7", "F8", "F9", "F10", "F11", "F12"};
    const auto* at = std::ranges::find(kFrom300, upper);
    if (at == std::end(kFrom300)) return std::nullopt;
    return 300 + static_cast<int>(at - std::begin(kFrom300));
}

int glfw_button_to_key_code(int button) {
    switch (button) {
    case 0:  return 1;
    case 1:  return 3;
    case 2:  return 2;
    default: return button;
    }
}

// -- The names of keys, from the game's own file --

std::size_t KeyMapRegistry::load_key_names(lua_State* L) {
    key_names_.clear();

    // By import(), so FAF's copy counts where there is one.
    lua_pushstring(L, "import");
    lua_rawget(L, LUA_GLOBALSINDEX);
    if (!lua_isfunction(L, -1)) {
        lua_pop(L, 1);
        spdlog::error("KeyMapRegistry: no `import` in this Lua state — cannot "
                      "load /lua/keymap/keyNames.lua, so NO hotkey can resolve");
        return 0;
    }
    lua_pushstring(L, "/lua/keymap/keyNames.lua");
    if (lua_pcall(L, 1, 1, 0) != 0) {
        spdlog::error("KeyMapRegistry: unable to open default key names file: {}",
                      lua_isstring(L, -1) ? lua_tostring(L, -1) : "?");
        lua_pop(L, 1);
        return 0;
    }
    if (!lua_istable(L, -1)) {
        lua_pop(L, 1);
        spdlog::error("KeyMapRegistry: /lua/keymap/keyNames.lua did not return "
                      "a module table");
        return 0;
    }
    lua_pushstring(L, "keyNames");
    lua_rawget(L, -2);
    if (!lua_istable(L, -1)) {
        lua_pop(L, 2);
        spdlog::error("KeyMapRegistry: /lua/keymap/keyNames.lua has no global "
                      "`keyNames` table");
        return 0;
    }

    int rejected = 0;
    const int t = lua_gettop(L);
    lua_pushnil(L);
    while (lua_next(L, t) != 0) {
        // The key is a hexadecimal number as text, such as '1B'.
        if (lua_type(L, -2) == LUA_TSTRING && lua_type(L, -1) == LUA_TSTRING) {
            const char* hex = lua_tostring(L, -2);
            char* end = nullptr;
            long code = std::strtol(hex, &end, 16);
            // Anything else is refused, as in retail.
            if (end && *end == '\0' && code >= 0x00 && code <= 0xFF) {
                key_names_[static_cast<int>(code)] = lua_tostring(L, -1);
            } else {
                ++rejected;
                spdlog::warn("KeyMapRegistry: found incorrect key code in key "
                             "names: {}", hex);
            }
        }
        lua_pop(L, 1);
    }
    lua_pop(L, 2); // keyNames table, module table

    spdlog::info("KeyMapRegistry: loaded {} key names from "
                 "/lua/keymap/keyNames.lua ({} rejected)",
                 key_names_.size(), rejected);
    return key_names_.size();
}

void KeyMapRegistry::refresh_layout_names(
        const char* (*lookup)(int glfw_key, int scancode)) {
    layout_vk_.clear();
    if (!lookup) return;  // no layout to consult — physical is the answer

    // Only letters and digits; see the header for punctuation.
    auto consider = [&](int glfw_key) {
        const char* s = lookup(glfw_key, 0);
        if (!s || !s[0] || s[1] != '\0') return;   // not a single ASCII char
        unsigned char c = static_cast<unsigned char>(s[0]);
        if (c >= 'a' && c <= 'z') c = static_cast<unsigned char>(c - 'a' + 'A');
        const bool letter = (c >= 'A' && c <= 'Z');
        const bool digit  = (c >= '0' && c <= '9');
        if (!letter && !digit) return;
        if (static_cast<int>(c) != glfw_key_to_vk(glfw_key))
            layout_vk_[glfw_key] = static_cast<int>(c);
    };
    for (int k = GLFW_KEY_A; k <= GLFW_KEY_Z; ++k) consider(k);
    for (int k = GLFW_KEY_0; k <= GLFW_KEY_9; ++k) consider(k);

    if (!layout_vk_.empty()) {
        spdlog::info("KeyMapRegistry: active keyboard layout re-maps {} "
                     "letter/digit keys away from the US positions",
                     layout_vk_.size());
    }
}

int KeyMapRegistry::virtual_key(int glfw_key) const {
    const auto ov = layout_vk_.find(glfw_key);
    return ov != layout_vk_.end() ? ov->second : glfw_key_to_vk(glfw_key);
}

std::string KeyMapRegistry::key_name(int glfw_key, int mods) const {
    // Shift and the like alone have no name.
    if (glfw_key == GLFW_KEY_LEFT_SHIFT || glfw_key == GLFW_KEY_RIGHT_SHIFT ||
        glfw_key == GLFW_KEY_LEFT_CONTROL || glfw_key == GLFW_KEY_RIGHT_CONTROL ||
        glfw_key == GLFW_KEY_LEFT_ALT || glfw_key == GLFW_KEY_RIGHT_ALT ||
        glfw_key == GLFW_KEY_LEFT_SUPER || glfw_key == GLFW_KEY_RIGHT_SUPER) {
        return {};
    }

    if (mods & GLFW_MOD_SUPER) return {};

    auto it = key_names_.find(virtual_key(glfw_key));
    if (it == key_names_.end()) return {};

    // In retail's order: Ctrl-Shift-Alt-<key>.
    std::string name;
    if (mods & GLFW_MOD_CONTROL) name += "Ctrl-";
    if (mods & GLFW_MOD_SHIFT)   name += "Shift-";
    if (mods & GLFW_MOD_ALT)     name += "Alt-";
    name += it->second;
    return name;
}

std::vector<std::string> KeyMapRegistry::describe_key_names() const {
    std::vector<std::string> out;
    for (int k = 0; k <= GLFW_KEY_LAST; ++k) {
        std::string n = key_name(k, 0);
        if (n.empty()) continue;
        int vk = glfw_key_to_vk(k);
        auto ov = layout_vk_.find(k);
        const bool remapped = ov != layout_vk_.end();
        if (remapped) vk = ov->second;
        char buf[96];
        std::snprintf(buf, sizeof(buf), "GLFW %3d -> VK 0x%02X -> '%s'%s",
                      k, vk, n.c_str(), remapped ? "  (layout)" : "");
        out.emplace_back(buf);
    }
    return out;
}

void KeyMapRegistry::add(lua_State* L, int table_idx) {
    if (table_idx < 0) table_idx = lua_gettop(L) + table_idx + 1;
    if (!lua_istable(L, table_idx)) {
        spdlog::warn("IN_AddKeyMapTable takes a table");
        return;
    }

    KeyMapTable kmt;
    kmt.table_ptr = lua_topointer(L, table_idx);

    lua_pushvalue(L, table_idx);
    kmt.table_ref = luaL_ref(L, LUA_REGISTRYINDEX);

    // The values are {action = '<console command>', keyRepeat = <bool>, ...} of keyactions.lua.
    // The engine reads these two.
    int dropped = 0;
    lua_pushnil(L);
    while (lua_next(L, table_idx) != 0) {
        if (lua_type(L, -2) == LUA_TSTRING) {
            KeyBinding binding;
            binding.key_name = lua_tostring(L, -2);

            if (lua_isfunction(L, -1)) {
                // Ours: a function instead of a table, for tests and mods.
                lua_pushvalue(L, -1);
                binding.action_ref = luaL_ref(L, LUA_REGISTRYINDEX);
                binding.action_name = binding.key_name;
            } else if (lua_istable(L, -1)) {
                lua_pushstring(L, "action");
                lua_rawget(L, -2);
                if (lua_isfunction(L, -1)) {
                    binding.action_ref = luaL_ref(L, LUA_REGISTRYINDEX);
                    binding.action_name = binding.key_name;
                } else {
                    if (lua_type(L, -1) == LUA_TSTRING) {
                        binding.action_command = lua_tostring(L, -1);
                    }
                    lua_pop(L, 1);
                }
                lua_pushstring(L, "keyRepeat");
                lua_rawget(L, -2);
                binding.key_repeat = lua_toboolean(L, -1) != 0;
                lua_pop(L, 1);
            }

            if (binding.action_ref >= 0 || !binding.action_command.empty()) {
                kmt.bindings.push_back(std::move(binding));
            } else {
                ++dropped;
            }
        }

        lua_pop(L, 1); // pop value, keep key for lua_next
    }

    spdlog::debug("KeyMapRegistry: added table with {} bindings ({} dropped)",
                  kmt.bindings.size(), dropped);
    tables_.push_back(std::move(kmt));
}

void KeyMapRegistry::remove_by_keys(lua_State* L, int table_idx) {
    if (table_idx < 0) table_idx = lua_gettop(L) + table_idx + 1;
    if (!lua_istable(L, table_idx)) return;

    // By the keys, because the scripts pass another table than the one they have added.
    const int keys_idx = table_idx;
    std::vector<std::string> keys;
    lua_pushnil(L);
    while (lua_next(L, keys_idx) != 0) {
        if (lua_type(L, -2) == LUA_TSTRING) keys.emplace_back(lua_tostring(L, -2));
        lua_pop(L, 1);
    }

    std::size_t removed = 0;
    for (auto t = tables_.begin(); t != tables_.end();) {
        for (auto b = t->bindings.begin(); b != t->bindings.end();) {
            if (std::find(keys.begin(), keys.end(), b->key_name) != keys.end()) {
                if (b->action_ref >= 0)
                    luaL_unref(L, LUA_REGISTRYINDEX, b->action_ref);
                b = t->bindings.erase(b);
                ++removed;
            } else {
                ++b;
            }
        }
        if (t->bindings.empty()) {
            if (t->table_ref >= 0) luaL_unref(L, LUA_REGISTRYINDEX, t->table_ref);
            t = tables_.erase(t);
        } else {
            ++t;
        }
    }

    spdlog::debug("KeyMapRegistry: IN_RemoveKeyMapTable removed {} bindings "
                  "over {} keys", removed, keys.size());
}

const KeyBinding* KeyMapRegistry::find(const std::string& key_name) const {
    // The last one that was added comes first.
    for (int i = static_cast<int>(tables_.size()) - 1; i >= 0; --i) {
        for (const auto& b : tables_[i].bindings) {
            if (b.key_name == key_name) return &b;
        }
    }
    return nullptr;
}

int KeyMapRegistry::find_action(const std::string& key_name) const {
    const KeyBinding* b = find(key_name);
    return b ? b->action_ref : LUA_NOREF;
}

std::size_t KeyMapRegistry::binding_count() const {
    std::size_t n = 0;
    for (const auto& t : tables_) n += t.bindings.size();
    return n;
}

std::size_t KeyMapRegistry::install_default_key_map(lua_State* L) {
    lua_pushstring(L, "import");
    lua_rawget(L, LUA_GLOBALSINDEX);
    if (!lua_isfunction(L, -1)) {
        lua_pop(L, 1);
        spdlog::error("key map: no `import` to read "
                      "/lua/keymap/keymapper.lua with");
        return 0;
    }
    lua_pushstring(L, "/lua/keymap/keymapper.lua");
    if (lua_pcall(L, 1, 1, 0) != 0) {
        spdlog::error("key map: /lua/keymap/keymapper.lua raised: {}",
                      lua_isstring(L, -1) ? lua_tostring(L, -1) : "?");
        lua_pop(L, 1);
        return 0;
    }
    lua_pushstring(L, "GetKeyMappings");
    lua_rawget(L, -2);
    if (!lua_isfunction(L, -1)) {
        lua_pop(L, 2);
        spdlog::error("key map: keymapper.lua has no GetKeyMappings");
        return 0;
    }
    // Without arguments, as in retail, so the keys for cheats are left out.
    if (lua_pcall(L, 0, 1, 0) != 0) {
        spdlog::error("key map: GetKeyMappings raised: {}",
                      lua_isstring(L, -1) ? lua_tostring(L, -1) : "?");
        lua_pop(L, 2);
        return 0;
    }
    if (!lua_istable(L, -1)) {
        lua_pop(L, 2);
        spdlog::error("key map: GetKeyMappings gave no table");
        return 0;
    }

    const std::size_t before = binding_count();
    add(L, lua_gettop(L));
    const std::size_t installed = binding_count() - before;
    lua_pop(L, 2); // the key map, the module

    spdlog::info("KeyMapRegistry: installed {} default key bindings from "
                 "keymapper.GetKeyMappings()", installed);
    return installed;
}

bool KeyMapRegistry::dispatch(lua_State* L, const std::string& key_name,
                              bool is_repeat) {
    const KeyBinding* b = find(key_name);
    if (!b) return false;

    // Only those that ask for it repeat: zoom_in and zoom_out.
    if (is_repeat && !b->key_repeat) return false;

    if (b->action_ref >= 0) {
        lua_rawgeti(L, LUA_REGISTRYINDEX, b->action_ref);
        if (!lua_isfunction(L, -1)) {
            lua_pop(L, 1);
            return false;
        }
        // The key is used up because there is a binding, whether or not it works.
        call_lua(L, 0, 0, "KeyMap action", key_name.c_str());
        return true;
    }

    if (!b->action_command.empty()) {
        // A console command. The key is used up even if there is no such command.
        console_execute(L, b->action_command);
        return true;
    }

    return false;
}

void KeyMapRegistry::clear(lua_State* L) {
    for (auto& kmt : tables_) {
        for (auto& b : kmt.bindings) {
            if (b.action_ref >= 0) {
                luaL_unref(L, LUA_REGISTRYINDEX, b.action_ref);
            }
        }
        if (kmt.table_ref >= 0) {
            luaL_unref(L, LUA_REGISTRYINDEX, kmt.table_ref);
        }
    }
    tables_.clear();
    spdlog::debug("KeyMapRegistry: cleared all tables");
}

} // namespace osc::ui
