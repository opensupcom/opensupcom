#include "ui/scrolling.hpp"

#include "ui/control_layout.hpp"
#include "ui/lua_call.hpp"
#include "ui/ui_control.hpp"
#include "ui/ui_dispatch.hpp"

#include <GLFW/glfw3.h>

#include <algorithm>
#include <cmath>

extern "C" {
#include <lua.h>
#include <lauxlib.h>
}

namespace osc::ui {

// ---- ItemList -------------------------------------------------------------

f32 item_row_height(const UIControl& list) {
    const f32 row = list.font_ascent() + list.font_descent() +
                    list.font_external_leading();
    return row > 0.0f ? row : static_cast<f32>(list.font_pointsize());
}

i32 item_visible_rows(lua_State* L, UIControl& list) {
    const f32 row = item_row_height(list);
    const i32 count = list.item_count();
    const f32 height = layout_var(L, list, "Height");
    // The last row needs no leading under it.
    const i32 fit = row > 0.0f
        ? static_cast<i32>(std::floor(
              (height + list.font_external_leading()) / row)) : 0;
    if (fit > count) {
        list.set_scroll_top(0);
        return count;
    }
    if (list.scroll_top() + fit > count) list.set_scroll_top(count - fit);
    return fit;
}

void item_scroll_to(lua_State* L, UIControl& list, i32 top) {
    const i32 last = list.item_count() - item_visible_rows(L, list);
    list.set_scroll_top(std::max(std::min(top, last), 0));
}

void item_show(lua_State* L, UIControl& list, i32 row) {
    const i32 visible = item_visible_rows(L, list);
    if (row < list.scroll_top() || row >= list.scroll_top() + visible)
        item_scroll_to(L, list, row);
}

/// The row at a height on the screen, -1 for none (0x7a1640). The leading
/// between two rows belongs to neither.
static i32 item_row_at(lua_State* L, const UIControl& list, f64 y) {
    const f32 row = item_row_height(list);
    const f32 down = static_cast<f32>(y) - layout_var(L, list, "Top");
    if (!(row > 0.0f) || down < 0.0f) return -1;
    const i32 i = static_cast<i32>(down / row);
    if (list.scroll_top() + i >= list.item_count() ||
        std::fmod(down, row) >= row - list.font_external_leading())
        return -1;
    return list.scroll_top() + i;
}

/// list:<method>(row [, event])
static void tell_script(lua_State* L, const UIControl& list, const char* method,
                        i32 row, const UIEvent* ev = nullptr) {
    if (list.lua_table_ref() < 0) return;
    lua_rawgeti(L, LUA_REGISTRYINDEX, list.lua_table_ref());
    lua_pushstring(L, method);
    lua_gettable(L, -2);
    if (lua_isfunction(L, -1)) {
        lua_pushvalue(L, -2);
        lua_pushnumber(L, row);
        if (ev) push_event_table(L, *ev);
        call_lua(L, ev ? 3 : 2, 0, method, control_label(&list).c_str());
    } else {
        lua_pop(L, 1);
    }
    lua_pop(L, 1);
}

/// The keys that move the selection (0x7a1740). The script hears about it
/// through OnKeySelect; SetSelection from a script calls nothing.
static bool item_list_key(lua_State* L, UIControl& list, int key) {
    const i32 last = list.item_count() - 1;
    i32 row = list.selection();
    const auto page = [&](int pages, i32 when_at_the_end) {
        const i32 top = list.scroll_top();
        item_scroll_to(L, list, top + pages * item_visible_rows(L, list));
        return list.scroll_top() == top ? when_at_the_end
                                        : row - top + list.scroll_top();
    };
    switch (key) {
    case GLFW_KEY_UP: row = std::max(row - 1, 0); break;
    case GLFW_KEY_DOWN: row = std::min(row + 1, last); break;
    case GLFW_KEY_PAGE_UP: row = page(-1, 0); break;
    case GLFW_KEY_PAGE_DOWN: row = std::min(page(1, last), last); break;
    case GLFW_KEY_HOME: row = 0; break;
    case GLFW_KEY_END: row = last; break;
    default: return false;
    }
    list.set_selection(row >= 0 && row <= last ? row : -1);
    item_show(L, list, list.selection());
    tell_script(L, list, "OnKeySelect", list.selection());
    return true;
}

bool item_list_event(lua_State* L, UIControl& list, const UIEvent& ev) {
    switch (ev.type) {
    case UIEventType::BUTTON_PRESS:
    case UIEventType::BUTTON_DCLICK: {
        const i32 row = item_row_at(L, list, ev.mouse_y);
        if (row >= 0)
            tell_script(L, list, ev.type == UIEventType::BUTTON_PRESS
                                     ? "OnClick" : "OnDoubleClick", row, &ev);
        return true;
    }
    case UIEventType::MOUSE_MOTION: {
        if (!list.show_mouseover()) return false;
        const i32 row = item_row_at(L, list, ev.mouse_y);
        if (row != list.mouseover_row()) {
            list.set_mouseover_row(row);
            tell_script(L, list, "OnMouseoverItem", row);
        }
        return true;
    }
    case UIEventType::MOUSE_EXIT:
        if (list.mouseover_row() != -1) {
            list.set_mouseover_row(-1);
            tell_script(L, list, "OnMouseoverItem", -1);
        }
        return true;
    case UIEventType::MOUSE_WHEEL:
        item_scroll_to(L, list,
                       list.scroll_top() + (ev.wheel_delta > 0.0 ? -1 : 1));
        return true;
    case UIEventType::KEY_DOWN:
        return item_list_key(L, list, ev.key_code);
    default:
        return false;
    }
}

/// The table of what is scrolled, and whether it is an ItemList. False and nothing pushed if
/// there is none.
static bool push_scrollable(lua_State* L, int ref, UIControl*& item_list) {
    item_list = nullptr;
    if (ref < 0) return false;
    lua_rawgeti(L, LUA_REGISTRYINDEX, ref);
    if (!lua_istable(L, -1)) {
        lua_pop(L, 1);
        return false;
    }
    lua_pushstring(L, "_c_object");
    lua_rawget(L, -2);
    auto* c = static_cast<UIControl*>(lua_touserdata(L, -1));
    lua_pop(L, 1);
    if (!c) { // destroyed
        lua_pop(L, 1);
        return false;
    }
    if (c->control_type() == UIControl::ControlType::ItemList) item_list = c;
    return true;
}

ScrollValues scroll_values(lua_State* L, int ref, const std::string& axis) {
    ScrollValues v;
    UIControl* list = nullptr;
    if (!push_scrollable(L, ref, list)) return v;
    if (list) { // 0x7a1af0, whatever the axis
        const i32 visible = item_visible_rows(L, *list);
        v.max = static_cast<f32>(list->item_count());
        v.top = static_cast<f32>(list->scroll_top());
        v.bottom = static_cast<f32>(list->scroll_top() + visible);
    } else {
        lua_pushstring(L, "GetScrollValues");
        lua_gettable(L, -2);
        if (lua_isfunction(L, -1)) {
            lua_pushvalue(L, -2);
            lua_pushstring(L, axis.c_str());
            if (call_lua(L, 2, 4, "GetScrollValues", "scrollbar")) {
                v.min = static_cast<f32>(lua_tonumber(L, -4));
                v.max = static_cast<f32>(lua_tonumber(L, -3));
                v.top = static_cast<f32>(lua_tonumber(L, -2));
                v.bottom = static_cast<f32>(lua_tonumber(L, -1));
                lua_pop(L, 4);
            }
        } else {
            lua_pop(L, 1);
        }
    }
    lua_pop(L, 1);
    return v;
}

/// scrollable:<method>(axis, amount), or what an ItemList does instead.
template <typename OnList>
static void scroll(lua_State* L, int ref, const std::string& axis, f32 amount,
                   const char* method, OnList on_list) {
    UIControl* list = nullptr;
    if (!push_scrollable(L, ref, list)) return;
    if (list) {
        // fistp: to the nearest line, halves to the even one.
        item_scroll_to(L, *list, static_cast<i32>(std::nearbyint(on_list(*list))));
    } else {
        lua_pushstring(L, method);
        lua_gettable(L, -2);
        if (lua_isfunction(L, -1)) {
            lua_pushvalue(L, -2);
            lua_pushstring(L, axis.c_str());
            lua_pushnumber(L, amount);
            call_lua(L, 3, 0, method, "scrollbar");
        } else {
            lua_pop(L, 1);
        }
    }
    lua_pop(L, 1);
}

void scroll_lines(lua_State* L, int ref, const std::string& axis, f32 lines) {
    scroll(L, ref, axis, lines, "ScrollLines", [&](UIControl& list) {
        return static_cast<f32>(list.scroll_top()) + lines;
    });
}

void scroll_pages(lua_State* L, int ref, const std::string& axis, f32 pages) {
    scroll(L, ref, axis, pages, "ScrollPages", [&](UIControl& list) {
        const i32 visible = item_visible_rows(L, list);
        return static_cast<f32>(list.scroll_top()) +
               pages * static_cast<f32>(visible);
    });
}

void scroll_set_top(lua_State* L, int ref, const std::string& axis, f32 top) {
    scroll(L, ref, axis, top, "ScrollSetTop", [&](UIControl&) { return top; });
}

ScrollThumb scroll_thumb(const ScrollValues& v, f32 lo, f32 hi) {
    if (!(v.max > v.min)) return {lo, hi};
    const f32 scale = (hi - lo) / (v.max - v.min);
    return {lo + (v.top - v.min) * scale, lo + (v.bottom - v.min) * scale};
}

static bool vertical(const UIControl& bar) { return bar.scroll_axis() != "Horz"; }

static f32 along(const UIControl& bar, const UIEvent& ev) {
    return static_cast<f32>(vertical(bar) ? ev.mouse_y : ev.mouse_x);
}

bool scrollbar_event(lua_State* L, UIControl& bar, const UIEvent& ev,
                     ScrollDrag& drag) {
    const bool wheel = ev.type == UIEventType::MOUSE_WHEEL;
    const bool press = (ev.type == UIEventType::BUTTON_PRESS ||
                        ev.type == UIEventType::BUTTON_DCLICK) && ev.key_code == 0;
    if (!wheel && !press) return false;
    const int ref = bar.scrollable_ref();
    if (ref < 0) return true;
    const std::string axis = bar.scroll_axis();
    if (wheel) {
        if (vertical(bar))
            scroll_lines(L, ref, axis, ev.wheel_delta > 0.0 ? -1.0f : 1.0f);
        return true;
    }
    const f32 lo = layout_var(L, bar, vertical(bar) ? "Top" : "Left");
    const f32 hi = layout_var(L, bar, vertical(bar) ? "Bottom" : "Right");
    const f32 mouse = along(bar, ev);
    const ScrollValues values = scroll_values(L, ref, axis);
    const ScrollThumb thumb = scroll_thumb(values, lo, hi);
    if (mouse < lo) return true;
    if (mouse < thumb.from) scroll_pages(L, ref, axis, -1.0f);
    else if (mouse < thumb.to) drag = {bar.control_id(), mouse, values.top};
    else if (mouse < hi) scroll_pages(L, ref, axis, 1.0f);
    return true;
}

void scrollbar_drag_to(lua_State* L, UIControl& bar, const UIEvent& ev,
                       const ScrollDrag& drag) {
    const std::string axis = bar.scroll_axis();
    const ScrollValues v = scroll_values(L, bar.scrollable_ref(), axis);
    const f32 length = layout_var(L, bar, vertical(bar) ? "Bottom" : "Right") -
                       layout_var(L, bar, vertical(bar) ? "Top" : "Left");
    if (!(length > 0.0f)) return;
    scroll_set_top(L, bar.scrollable_ref(), axis,
                   drag.top + (along(bar, ev) - drag.mouse) * (v.max - v.min) /
                                  length);
}

} // namespace osc::ui
