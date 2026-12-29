#pragma once
/// Reading a control's layout out of its Lua table.

#include "core/types.hpp"

#include <algorithm>
#include <string>

struct lua_State;

namespace osc::ui {

class UIControl;

/// For the log: its name, or "#<id>" when it has none, as most.
std::string control_label(const UIControl* c);

/// One layout variable ("Left", "Depth", ...) of the control whose table is at
/// `table_idx`. A variable that raises, which is a control short of a
/// constraint, is logged and read as 0, with `failed` set if it is given.
f32 layout_var(lua_State* L, int table_idx, const char* field,
               bool* failed = nullptr);

/// The same for a control that is not on the stack; 0 if it has no table.
f32 layout_var(lua_State* L, const UIControl& c, const char* field);

/// One axis of a control's rectangle. The two edges decide, and the extent counts only when an
/// edge is missing, as in retail's hit test (exe 0x0078e800). FAF sets all three to values that
/// do not agree. `lo_ok` and `hi_ok` are false when that edge could not be read.
inline f32 resolve_extent(f32 lo, f32 hi, bool lo_ok, bool hi_ok, f32 extent) {
    // The edges count also when they cross, as those of a side strip of FAF's frames do round a
    // panel that is lower than its two corners. The renderer draws a picture of that kind
    // turned over.
    if (lo_ok && hi_ok) return std::max(hi - lo, 0.0f);
    // An edge is missing: the extent then, and the edges only if that is of no use.
    if (extent <= 0 && hi > lo) return hi - lo;
    return extent;
}

/// Whether a point is on the control whose table is at `table_idx`: within the
/// rectangle it is drawn in, and nothing else (retail CMauiControl::HitTest,
/// EXE 0x78e800).
bool layout_contains(lua_State* L, int table_idx, f32 x, f32 y);

/// Give the root frame the window's size: CMauiFrame::SetBounds (EXE 0x79dae0)
/// pins Left and Top at 0, Width and Height. Right and Bottom follow from them.
void set_root_frame_size(lua_State* L, u32 width, u32 height);

/// Once a frame. When the window no longer has the root frame's size, do what
/// CUIManager does (EXE 0x852bb0): the bounds, then uimain.lua's
/// OnApplicationResize(head, width, height), whose answer in both games is to
/// let go of the selection. True when that happened.
bool follow_window_size(lua_State* L, u32 width, u32 height);

} // namespace osc::ui
