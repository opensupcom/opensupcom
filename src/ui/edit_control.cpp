#include "ui/edit_control.hpp"

#include "core/utf8.hpp"
#include "ui/font_metrics_provider.hpp"
#include "ui/keyboard_focus.hpp"
#include "ui/keymap.hpp"
#include "ui/lua_call.hpp"
#include "ui/ui_control.hpp"
#include "ui/ui_dispatch.hpp"

#include <GLFW/glfw3.h>

#include <algorithm>
#include <string_view>

extern "C" {
#include <lua.h>
}

namespace osc::ui {

std::string Clipboard::get() const {
    if (!window_) return local_;
    const char* text = glfwGetClipboardString(window_);
    return text ? text : "";
}

void Clipboard::set(const std::string& text) {
    if (window_) glfwSetClipboardString(window_, text.c_str());
    else local_ = text;
}

namespace edit {
namespace {

// ---- text measurement ------------------------------------------------------

f32 text_width(const UIControl& c, std::string_view text) {
    return FontMetricsProvider::instance().string_advance(
        c.font_family(), c.font_pointsize(), text);
}

/// Whole characters between the first one shown and `x` pixels further on.
i32 count_within(const UIControl& c, f32 x) {
    const std::string_view text = c.text_content();
    i32 n = 0;
    for (size_t pos = utf8::byte_offset(text, c.edit_scroll());
         pos < text.size(); ++n) {
        const size_t start = pos;
        pos = utf8::after(text, start);
        x -= text_width(c, text.substr(start, pos - start));
        if (x < 0.0f) break;
    }
    return n;
}

/// The control's Left or Width; 0 while its layout cannot be worked out.
f32 layout_value(lua_State* L, const UIControl& c, const char* name) {
    if (c.lua_table_ref() < 0) return 0.0f;
    const int top = lua_gettop(L);
    lua_rawgeti(L, LUA_REGISTRYINDEX, c.lua_table_ref());
    lua_pushstring(L, name);
    lua_rawget(L, -2);
    f32 v = 0.0f;
    // SetText is allowed before the layout is complete, so a circular LazyVar
    // is an ordinary answer here and not worth a log line.
    if (lua_istable(L, -1) && lua_pcall(L, 0, 1, 0) == 0)
        v = static_cast<f32>(lua_tonumber(L, -1));
    lua_settop(L, top);
    return v;
}

// ---- the script's side -----------------------------------------------------

bool push_callback(lua_State* L, const UIControl& c, const char* name) {
    if (c.destroyed() || c.lua_table_ref() < 0) return false;
    lua_rawgeti(L, LUA_REGISTRYINDEX, c.lua_table_ref());
    lua_pushstring(L, name);
    lua_gettable(L, -2);
    lua_insert(L, -2); // function, self
    if (lua_isfunction(L, -2)) return true;
    lua_pop(L, 2);
    return false;
}

/// Run a callback already pushed with `nargs` arguments after self, and take
/// its answer as a boolean.
bool call_bool(lua_State* L, const UIControl& c, const char* name, int nargs) {
    if (!call_lua(L, nargs + 1, 1, name, c.name().c_str())) return false;
    const bool yes = lua_toboolean(L, -1) != 0;
    lua_pop(L, 1);
    return yes;
}

/// OnTextChanged(newText, oldText). Not from inside itself: a handler that
/// corrects the text with SetText is not called again for that (0x190).
void notify_changed(lua_State* L, UIControl& c, const std::string& old) {
    if (c.edit_notifying() || !push_callback(L, c, "OnTextChanged")) return;
    c.set_edit_notifying(true);
    lua_pushstring(L, c.text_content().c_str());
    lua_pushstring(L, old.c_str());
    call_lua(L, 3, 0, "OnTextChanged", c.name().c_str());
    c.set_edit_notifying(false);
}

// ---- scrolling -------------------------------------------------------------

void show_end(lua_State* L, UIControl& c, i32 after) {
    const f32 width = layout_value(L, c, "Width");
    const std::string& text = c.text_content();
    if (width <= 0.0f || text_width(c, text) <= width) {
        c.set_edit_scroll(0);
        return;
    }
    i32 first = utf8::length(text) - after;
    f32 room = width;
    while (first > 0 &&
           (room -= text_width(c, utf8::substr(text, first - 1, 1))) >= 0.0f)
        --first;
    c.set_edit_scroll(first);
}

// ---- caret and selection ---------------------------------------------------

i32 text_length(const UIControl& c) { return utf8::length(c.text_content()); }

/// Whitespace as the edit control's word movement knows it (0xd951e8).
bool is_space(u32 cp) {
    return cp == ' ' || cp == '\n' || cp == '\t' || cp == '\r';
}

u32 char_at(const std::string& s, i32 index) {
    size_t pos = utf8::byte_offset(s, index);
    return pos < s.size() ? utf8::next(s, pos) : 0;
}

/// Start of the word before `pos` (0x96e940).
i32 word_start(const std::string& s, i32 pos) {
    if (utf8::length(s) <= 1) return 0;
    bool in_word = false;
    for (; pos > 0; --pos) {
        const bool space = is_space(char_at(s, pos - 1));
        if (in_word && space) break;
        if (!space) in_word = true;
    }
    return pos;
}

/// Start of the word after `pos` (0x96ea10).
i32 next_word_start(const std::string& s, i32 pos) {
    const i32 len = utf8::length(s);
    bool past_word = false;
    for (; pos < len; ++pos) {
        const bool space = is_space(char_at(s, pos));
        if (past_word && !space) break;
        if (space) past_word = true;
    }
    return std::min(pos, len);
}

bool has_selection(const UIControl& c) {
    return c.edit_sel_begin() != c.edit_sel_end();
}

std::string selected_text(const UIControl& c) {
    return utf8::substr(c.text_content(), c.edit_sel_begin(),
                        c.edit_sel_end() - c.edit_sel_begin());
}

/// Shift + movement to the left by `n` (0x798820) and right (0x7988a0): the
/// end of the selection the caret stands on moves with it.
void extend_selection(lua_State* L, UIControl& c, i32 delta) {
    if (!has_selection(c))
        c.set_edit_selection(c.caret_position(), c.caret_position());
    const i32 before = c.caret_position();
    set_caret(L, c, std::max(0, before + delta));
    const i32 caret = c.caret_position();
    if (caret == before) return;
    const i32 begin = c.edit_sel_begin(), end = c.edit_sel_end();
    if ((delta < 0 ? begin : end) == caret) c.set_edit_selection(0, 0);
    else if (delta < 0)
        c.set_edit_selection(begin < caret ? begin : caret,
                             begin < caret ? caret : end);
    else
        c.set_edit_selection(end > caret ? caret : begin,
                             end > caret ? end : caret);
}

/// Take the selected text out; the caret goes to where it was (0x797b20).
void delete_selection(lua_State* L, UIControl& c, bool notify) {
    if (!has_selection(c)) return;
    const std::string old = c.text_content();
    const i32 begin = c.edit_sel_begin();
    const i32 end = std::min(c.edit_sel_end(), text_length(c));
    c.set_caret_position(begin);
    c.set_text_content(utf8::substr(old, 0, begin) +
                       old.substr(utf8::byte_offset(old, end)));
    if (begin < c.edit_scroll()) c.set_edit_scroll(begin);
    c.set_edit_selection(0, 0);
    if (notify) notify_changed(L, c, old);
}

/// Backspace, or Delete when `forward`: the selection, else one character. The
/// script hears about it even when there was nothing to delete (0x7980d0).
void delete_char(lua_State* L, UIControl& c, bool forward) {
    const std::string old = c.text_content();
    const i32 caret = c.caret_position();
    const auto erase_at = [&](i32 index) {
        c.set_text_content(utf8::substr(old, 0, index) +
                           old.substr(utf8::byte_offset(old, index + 1)));
    };
    if (has_selection(c)) {
        delete_selection(L, c, true);
    } else if (forward) {
        if (caret < text_length(c)) erase_at(caret);
    } else if (caret > 0) {
        erase_at(caret - 1);
        set_caret(L, c, caret - 1);
        // Keep the character before the caret in view.
        if (c.caret_position() > 0 && c.caret_position() == c.edit_scroll())
            c.set_edit_scroll(c.edit_scroll() - 1);
    }
    notify_changed(L, c, old);
}

/// Put text at the caret, in place of the selection. What does not fit in
/// MaxChars is cut off, and when nothing fits nothing happens (0x797dc0).
void insert(lua_State* L, UIControl& c, const std::string& text) {
    const i32 room = c.max_chars() - text_length(c);
    if (room <= 0 && !text.empty()) return;
    const std::string piece = utf8::substr(text, 0, room);
    delete_selection(L, c, true);
    const std::string old = c.text_content();
    if (!piece.empty()) {
        std::string next = old;
        next.insert(utf8::byte_offset(old, c.caret_position()), piece);
        c.set_text_content(next);
        c.set_caret_position(c.caret_position() + utf8::length(piece));
        if (c.caret_position() >=
            c.edit_scroll() + visible_count(c, layout_value(L, c, "Width")))
            show_end(L, c, text_length(c) - c.caret_position());
    }
    notify_changed(L, c, old);
}

// ---- keys ------------------------------------------------------------------

/// Keys Windows reports as something other than a character, minus the
/// modifiers and locks, which it does not report as key presses at all.
bool is_non_text_key(i32 key) {
    return (key >= GLFW_KEY_F1 && key <= GLFW_KEY_F25) ||
           (key >= GLFW_KEY_KP_0 && key <= GLFW_KEY_KP_9) ||
           key == GLFW_KEY_UP || key == GLFW_KEY_DOWN ||
           key == GLFW_KEY_PAGE_UP || key == GLFW_KEY_PAGE_DOWN ||
           key == GLFW_KEY_PRINT_SCREEN || key == GLFW_KEY_PAUSE;
}

/// OnNonTextKeyPressed(keycode, event): a Windows VK code and the whole event
/// table (0x797aa0); chat.lua reads event.Modifiers from it.
void non_text_key(lua_State* L, UIControl& c, i32 code, const UIEvent& ev) {
    if (!push_callback(L, c, "OnNonTextKeyPressed")) return;
    lua_pushnumber(L, code);
    push_event_table(L, ev);
    call_lua(L, 3, 0, "OnNonTextKeyPressed", c.name().c_str());
}

void type_char(lua_State* L, UIControl& c, u32 cp, const UIEvent& ev) {
    // 0x799466: above 300 lie the toolkit's key codes, so a character from
    // there (Greek, Cyrillic, ...) reaches the script as a non-text key too.
    // FAF's edit.lua inserts it from there; the original game drops it.
    if (cp > 300) {
        non_text_key(L, c, static_cast<i32>(cp), ev);
        return;
    }
    if (push_callback(L, c, "OnCharPressed")) {
        lua_pushnumber(L, cp);
        if (call_bool(L, c, "OnCharPressed", 1)) return; // handled
    }
    if (c.destroyed()) return;
    std::string text;
    utf8::append(text, cp);
    insert(L, c, text);
}

/// The jump table at 0x7994d4 / 0x799560.
void press_key(lua_State* L, UIControlRegistry& reg, UIControl& c,
               const UIEvent& ev, Clipboard& clipboard) {
    const bool shift = (ev.modifiers & GLFW_MOD_SHIFT) != 0;
    const bool ctrl = (ev.modifiers & GLFW_MOD_CONTROL) != 0;
    const bool alt = (ev.modifiers & GLFW_MOD_ALT) != 0;
    // Command is the clipboard modifier on macOS.
    const bool super = (ev.modifiers & GLFW_MOD_SUPER) != 0;
    const i32 caret = c.caret_position();
    const i32 len = text_length(c);

    const auto ask = [&](const char* name) {
        if (!push_callback(L, c, name)) return false;
        lua_pushstring(L, c.text_content().c_str());
        return call_bool(L, c, name, 1);
    };
    const auto move_to = [&](i32 pos) {
        set_caret(L, c, pos);
        c.set_edit_selection(0, 0);
    };

    switch (ev.key_code) {
    case GLFW_KEY_BACKSPACE:
        if (alt) return;
        if (ctrl) {
            const i32 word = word_start(c.text_content(), caret);
            if (word != caret) extend_selection(L, c, word - caret);
            delete_selection(L, c, false);
        } else {
            delete_char(L, c, false);
        }
        return;
    case GLFW_KEY_DELETE:
        if (shift) {
            clipboard.set(selected_text(c));
            delete_selection(L, c, false);
        } else if (ctrl) {
            const i32 word = next_word_start(c.text_content(), caret);
            if (word != caret) extend_selection(L, c, word - caret);
            delete_selection(L, c, false);
        } else {
            delete_char(L, c, true);
        }
        return;
    case GLFW_KEY_ENTER:
    case GLFW_KEY_KP_ENTER:
        // True keeps the text; otherwise the field is emptied for the next.
        if (!ask("OnEnterPressed") && !c.destroyed()) clear_text(L, c);
        return;
    case GLFW_KEY_ESCAPE:
        // The first Esc empties the field, the next one leaves it.
        if (ask("OnEscPressed") || c.destroyed()) return;
        if (c.text_content().empty()) abandon_focus(L, reg, c);
        else clear_text(L, c);
        return;
    case GLFW_KEY_HOME:
        if (shift) extend_selection(L, c, -caret);
        else move_to(0);
        return;
    case GLFW_KEY_END:
        if (shift) extend_selection(L, c, len - caret);
        else move_to(len);
        return;
    case GLFW_KEY_LEFT: {
        const i32 to = ctrl ? word_start(c.text_content(), caret)
                            : std::max(0, caret - 1);
        if (shift) extend_selection(L, c, to - caret);
        else move_to(to);
        return;
    }
    case GLFW_KEY_RIGHT: {
        const i32 to = ctrl ? next_word_start(c.text_content(), caret)
                            : std::min(len, caret + 1);
        if (shift) extend_selection(L, c, to - caret);
        else move_to(to);
        return;
    }
    case GLFW_KEY_INSERT:
        if (shift) insert(L, c, clipboard.get());
        else if (ctrl) clipboard.set(selected_text(c));
        return;
    case GLFW_KEY_TAB:
        // A character like any other to the edit control; every shipped script
        // turns it down in OnCharPressed.
        if (!ctrl && !super) type_char(L, c, '\t', ev);
        return;
    default:
        break;
    }

    if (ctrl || super) {
        if (ev.key_code == GLFW_KEY_C) {
            clipboard.set(selected_text(c));
        } else if (ev.key_code == GLFW_KEY_V) {
            insert(L, c, clipboard.get());
        } else if (ev.key_code == GLFW_KEY_X) {
            clipboard.set(selected_text(c));
            delete_selection(L, c, false);
        }
        return;
    }
    if (is_non_text_key(ev.key_code))
        non_text_key(L, c, glfw_key_to_vk(ev.key_code), ev);
}

// ---- mouse -----------------------------------------------------------------

/// The character under `mouse_x`, counted in the text that is shown (0x426680
/// CD3DFont::GetNearestCharacterIndex: the one the point is inside, not the
/// nearer gap).
i32 shown_index_at(lua_State* L, const UIControl& c, f64 mouse_x) {
    const f32 x = static_cast<f32>(mouse_x) - layout_value(L, c, "Left");
    return std::min(count_within(c, x),
                    visible_count(c, layout_value(L, c, "Width")));
}

/// 0x798b50.
void press_mouse(lua_State* L, UIControlRegistry& reg, UIControl& c,
                 const UIEvent& ev) {
    acquire_focus(L, reg, c);
    if (c.destroyed()) return;
    const i32 scroll = c.edit_scroll();
    const i32 index = shown_index_at(L, c, ev.mouse_x);
    if (ev.type == UIEventType::BUTTON_PRESS) {
        c.set_edit_sel_anchor(scroll + index);
        set_caret(L, c, scroll + index);
        return;
    }
    // Double-click: the word under the mouse, of the text that is shown.
    const std::string shown = utf8::substr(
        c.text_content(), scroll,
        visible_count(c, layout_value(L, c, "Width")));
    const i32 begin = word_start(shown, index);
    i32 end = begin;
    const i32 len = utf8::length(shown);
    while (end < len && !is_space(char_at(shown, end))) ++end;
    c.set_edit_selection(scroll + begin, scroll + end);
    set_caret(L, c, scroll + end);
}

} // namespace

// ---- interface -------------------------------------------------------------

void construct(UIControl& c) {
    c.set_control_type(UIControl::ControlType::Edit);
    c.set_max_chars(1024);
    c.set_caret_visible(false); // until it has the focus
    c.set_caret_cycle(1.5f, 62.0f, 255.0f);
    c.set_needs_frame_update(true); // for the caret
}

i32 visible_count(const UIControl& c, f32 width) {
    if (width > 0.0f) return count_within(c, width);
    return std::max(0, utf8::length(c.text_content()) - c.edit_scroll());
}

void set_text(lua_State* L, UIControl& c, const std::string& text) {
    const std::string old = c.text_content();
    c.set_text_content(utf8::substr(text, 0, c.max_chars()));
    c.set_caret_position(text_length(c));
    show_end(L, c, 0);
    notify_changed(L, c, old);
}

void clear_text(lua_State* L, UIControl& c) {
    const std::string old = c.text_content();
    c.set_text_content("");
    c.set_caret_position(0);
    c.set_edit_scroll(0);
    c.set_edit_selection(0, 0);
    notify_changed(L, c, old);
}

void set_max_chars(UIControl& c, i32 n) {
    c.set_max_chars(n);
    if (n < text_length(c))
        c.set_text_content(utf8::substr(c.text_content(), 0, n));
}

void set_caret(lua_State* L, UIControl& c, i32 pos) {
    if (pos < c.caret_position()) {
        c.set_caret_position(std::max(pos, 0));
        if (pos < c.edit_scroll()) c.set_edit_scroll(c.caret_position());
    } else if (pos > c.caret_position()) {
        const i32 len = text_length(c);
        c.set_caret_position(std::min(pos, len));
        if (c.caret_position() >=
            c.edit_scroll() + visible_count(c, layout_value(L, c, "Width")))
            show_end(L, c, len - c.caret_position());
    }
}

void set_enabled(lua_State* L, UIControlRegistry& reg, UIControl& c, bool on) {
    c.set_input_enabled(on);
    c.set_caret_visible(on);
    if (!on) abandon_focus(L, reg, c);
}

void acquire_focus(lua_State* L, UIControlRegistry& reg, UIControl& c) {
    if (!c.input_enabled()) return;
    c.set_caret_visible(true);
    set_keyboard_focus(L, reg, &c, true);
}

void abandon_focus(lua_State* L, UIControlRegistry& reg, UIControl& c) {
    c.set_caret_visible(false);
    if (reg.keyboard_focus() == &c) set_keyboard_focus(L, reg, nullptr, true);
}

void handle_event(lua_State* L, UIControlRegistry& reg, UIControl& c,
                  const UIEvent& ev, Clipboard& clipboard) {
    switch (ev.type) {
    case UIEventType::BUTTON_PRESS:
    case UIEventType::BUTTON_DCLICK:
        if (ev.key_code == GLFW_MOUSE_BUTTON_LEFT) press_mouse(L, reg, c, ev);
        break;
    case UIEventType::KEY_DOWN:
        press_key(L, reg, c, ev, clipboard);
        break;
    case UIEventType::CHAR:
        type_char(L, c, ev.char_code, ev);
        break;
    default:
        break;
    }
}

void drag_to(lua_State* L, UIControl& c, f64 mouse_x) {
    const i32 at = c.edit_scroll() + shown_index_at(L, c, mouse_x);
    const i32 anchor = c.edit_sel_anchor();
    if (at == anchor) {
        c.set_edit_selection(0, 0);
        return;
    }
    c.set_edit_selection(std::min(at, anchor), std::max(at, anchor));
    set_caret(L, c, at);
}

void drag_end(lua_State* L, UIControl& c, f64 mouse_x) {
    if (c.edit_scroll() + shown_index_at(L, c, mouse_x) == c.edit_sel_anchor())
        c.set_edit_selection(0, 0);
}

} // namespace edit
} // namespace osc::ui
