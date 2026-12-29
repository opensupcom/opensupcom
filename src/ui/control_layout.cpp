#include "ui/control_layout.hpp"

#include "ui/lua_call.hpp"
#include "ui/ui_control.hpp"

#include <spdlog/spdlog.h>

extern "C" {
#include <lua.h>
#include <lauxlib.h>
}

namespace osc::ui {

std::string control_label(const UIControl* c) {
    if (!c) return "?";
    if (!c->name().empty()) return c->name();
    return "#" + std::to_string(c->control_id());
}

f32 layout_var(lua_State* L, int tbl_idx, const char* field, bool* failed) {
    if (failed) *failed = false;
    if (tbl_idx < 0) tbl_idx = lua_gettop(L) + tbl_idx + 1;
    lua_pushstring(L, field);
    lua_rawget(L, tbl_idx);
    if (!lua_istable(L, -1)) {
        const f32 val = lua_isnumber(L, -1)
                            ? static_cast<f32>(lua_tonumber(L, -1)) : 0.0f;
        lua_pop(L, 1);
        return val;
    }
    // A LazyVar that is computed has its value at [1], and SetDirty() clears it (lazyvar.lua).
    // __call returns exactly that; the rest of its work is noting which LazyVar is asking, and
    // none is.
    lua_rawgeti(L, -1, 1);
    if (lua_isnumber(L, -1)) {
        const f32 val = static_cast<f32>(lua_tonumber(L, -1));
        lua_pop(L, 2);
        return val;
    }
    lua_pop(L, 1);
    // The LazyVar itself is called, so nothing is left on the stack but the result. One that
    // raises is logged with the control's name, and the control has no place in this frame:
    // control.lua's default layout is a cycle, so that means that a constraint is missing.
    std::string site = "LazyVar";
    lua_pushstring(L, "_c_object");
    lua_rawget(L, tbl_idx);
    if (lua_islightuserdata(L, -1) && lua_touserdata(L, -1)) {
        site += " on ";
        site += control_label(static_cast<UIControl*>(lua_touserdata(L, -1)));
    }
    lua_pop(L, 1);
    if (!call_lua(L, 0, 1, site.c_str(), field)) {
        if (failed) *failed = true;
        return 0.0f;
    }
    const f32 val = static_cast<f32>(lua_tonumber(L, -1));
    lua_pop(L, 1);
    return val;
}

f32 layout_var(lua_State* L, const UIControl& c, const char* field) {
    if (c.lua_table_ref() < 0) return 0.0f;
    lua_rawgeti(L, LUA_REGISTRYINDEX, c.lua_table_ref());
    const f32 val = layout_var(L, lua_gettop(L), field);
    lua_pop(L, 1);
    return val;
}

/// The two bounds of one axis, by the renderer's rule.
static bool within(lua_State* L, int tbl, const char* lo_var, const char* hi_var,
                   const char* extent_var, f32 at) {
    bool lo_failed = false, hi_failed = false;
    const f32 lo = layout_var(L, tbl, lo_var, &lo_failed);
    if (!lo_failed && at < lo) return false;
    const f32 hi = layout_var(L, tbl, hi_var, &hi_failed);
    const f32 extent = lo_failed || hi_failed ? layout_var(L, tbl, extent_var) : 0;
    return at >= lo &&
           at < lo + resolve_extent(lo, hi, !lo_failed, !hi_failed, extent);
}

bool layout_contains(lua_State* L, int tbl, f32 x, f32 y) {
    return within(L, tbl, "Left", "Right", "Width", x) &&
           within(L, tbl, "Top", "Bottom", "Height", y);
}

/// The root frame's table on top of the stack, or false and nothing.
static bool push_root_frame(lua_State* L) {
    lua_pushstring(L, "__osc_root_frame");
    lua_rawget(L, LUA_REGISTRYINDEX);
    if (lua_istable(L, -1)) return true;
    lua_pop(L, 1);
    return false;
}

/// LazyVar:SetValue, which also tells everything laid out from this one.
static void pin(lua_State* L, int tbl, const char* field, f32 value) {
    const int top = lua_gettop(L);
    lua_pushstring(L, field);
    lua_rawget(L, tbl);
    if (lua_istable(L, -1)) {
        lua_pushstring(L, "SetValue");
        lua_gettable(L, -2);
        if (lua_isfunction(L, -1)) {
            lua_pushvalue(L, -2);
            lua_pushnumber(L, value);
            call_lua(L, 2, 0, "root frame", field);
        } else { // made before lazyvar.lua was there: a plain value
            lua_pushnumber(L, value);
            lua_rawseti(L, top + 1, 1);
        }
    }
    lua_settop(L, top);
}

void set_root_frame_size(lua_State* L, u32 width, u32 height) {
    if (!push_root_frame(L)) return;
    const int root = lua_gettop(L);
    pin(L, root, "Left", 0);
    pin(L, root, "Top", 0);
    pin(L, root, "Width", static_cast<f32>(width));
    pin(L, root, "Height", static_cast<f32>(height));
    lua_pop(L, 1);
}

bool follow_window_size(lua_State* L, u32 width, u32 height) {
    if (width == 0 || height == 0 || !push_root_frame(L)) return false;
    const int root = lua_gettop(L);
    const bool same = layout_var(L, root, "Width") == static_cast<f32>(width) &&
                      layout_var(L, root, "Height") == static_cast<f32>(height);
    lua_pop(L, 1);
    if (same) return false;

    set_root_frame_size(L, width, height);
    spdlog::info("The window is {}x{} now", width, height);
    const int top = lua_gettop(L);
    lua_pushstring(L, "__modules");
    lua_rawget(L, LUA_GLOBALSINDEX);
    if (lua_istable(L, -1)) {
        lua_pushstring(L, "/lua/ui/uimain.lua");
        lua_rawget(L, -2);
    }
    if (lua_istable(L, -1)) {
        lua_pushstring(L, "OnApplicationResize");
        lua_rawget(L, -2);
        if (lua_isfunction(L, -1)) {
            lua_pushnumber(L, 0); // the head
            lua_pushnumber(L, width);
            lua_pushnumber(L, height);
            call_lua(L, 3, 0, "OnApplicationResize", "uimain");
        }
    }
    lua_settop(L, top);
    return true;
}

} // namespace osc::ui
