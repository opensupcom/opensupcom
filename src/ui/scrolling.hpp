#pragma once
/// The engine's half of ItemList and Scrollbar. Every control has five scroll methods
/// (CMauiControl, vtable +0x48 to +0x58). Those of the base class call the script's of the same
/// name, which is how a Grid scrolls; CMauiItemList has its own. A Scrollbar asks whatever it
/// is connected to. Rows count from 0. Addresses are those of SupremeCommander.exe.

#include "core/types.hpp"

#include <string>

struct lua_State;

namespace osc::ui {

class UIControl;
struct UIEvent;

/// Height of a row: the font's, with the leading it asks for between lines
/// (0x7a3898).
f32 item_row_height(const UIControl& list);

/// How many whole rows fit, no more than there are; also pulls the first row
/// back when fewer than a page are left below it (0x7a1cc0).
i32 item_visible_rows(lua_State* L, UIControl& list);

/// Bring a row into view: to the top, unless it can be seen already (0x7a1e50).
void item_show(lua_State* L, UIControl& list, i32 row);

/// Scroll so that `top` is the first row, or as near as there are rows.
void item_scroll_to(lua_State* L, UIControl& list, i32 top);

/// CMauiItemList::HandleEvent (0x7a16f0), after the script's has declined.
/// Returns true if it used the event.
bool item_list_event(lua_State* L, UIControl& list, const UIEvent& ev);

struct ScrollValues {
    f32 min = 0, max = 0;    ///< all there is
    f32 top = 0, bottom = 0; ///< what is seen of it
};

/// `scrollable` is a registry reference to the control's table.
ScrollValues scroll_values(lua_State* L, int scrollable, const std::string& axis);
void scroll_lines(lua_State* L, int scrollable, const std::string& axis, f32 lines);
void scroll_pages(lua_State* L, int scrollable, const std::string& axis, f32 pages);
void scroll_set_top(lua_State* L, int scrollable, const std::string& axis, f32 top);

/// Where a scrollbar's thumb is, between the bar's ends `lo` and `hi`: as much
/// of the bar as is seen of the whole. All of it when there is nothing to
/// scroll (0x7a8830).
struct ScrollThumb {
    f32 from = 0, to = 0;
};
ScrollThumb scroll_thumb(const ScrollValues& values, f32 lo, f32 hi);

/// A thumb being dragged (CMauiScrollbar is its own IMauiDragger).
struct ScrollDrag {
    u32 bar = 0;      ///< control id, 0 = none
    f32 mouse = 0;    ///< along the bar, where it was taken
    f32 top = 0;      ///< first line in view then
};

/// CMauiScrollbar::HandleEvent (0x7a8750). A press on the thumb fills `drag`.
bool scrollbar_event(lua_State* L, UIControl& bar, const UIEvent& ev,
                     ScrollDrag& drag);
/// CMauiScrollbar::DragMove (0x7a89a0).
void scrollbar_drag_to(lua_State* L, UIControl& bar, const UIEvent& ev,
                       const ScrollDrag& drag);

} // namespace osc::ui
