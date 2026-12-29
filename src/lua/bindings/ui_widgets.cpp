/// Texts, text fields, lists and scrollbars.
#include "lua/bindings/moho_internal.hpp"

#include "ui/edit_control.hpp"
#include "ui/scrolling.hpp"
#include "ui/ui_control.hpp"
#include "ui/font_metrics_provider.hpp"
#include "renderer/renderer.hpp"
#include "lua/moho_bindings.hpp"
#include "lua/string_bindings.hpp"

namespace osc::lua {

/// From the font, or by estimate if the file is not there.
void update_font_metrics(ui::UIControl* ctrl) {
    f32 ps = static_cast<f32>(ctrl->font_pointsize());
    auto& fmp = ui::FontMetricsProvider::instance();
    ui::FontMetricsProvider::Metrics m;
    if (fmp.get_metrics(ctrl->font_family(), ctrl->font_pointsize(), m)) {
        ctrl->set_font_ascent(m.ascent);
        ctrl->set_font_descent(m.descent);
        ctrl->set_font_external_leading(m.external_leading);
    } else {
        ctrl->set_font_ascent(ps * 0.8f);
        ctrl->set_font_descent(ps * 0.2f);
        ctrl->set_font_external_leading(ps * 0.05f);
    }
}

/// The width of the present text.
void update_text_advance(ui::UIControl* ctrl) {
    ctrl->set_text_advance(ui::FontMetricsProvider::instance().string_advance(
        ctrl->font_family(), ctrl->font_pointsize(), ctrl->text_content()));
}

/// Calls SetValue on the lazy variable self[name] (exe 0x0078af70).
void set_lazyvar_value(lua_State* L, int self_idx, const char* name, f32 value) {
    if (self_idx < 0) self_idx = lua_gettop(L) + self_idx + 1;
    int top = lua_gettop(L);
    lua_pushstring(L, name);
    lua_rawget(L, self_idx);
    if (lua_istable(L, -1)) {
        lua_pushstring(L, "SetValue");
        lua_gettable(L, -2); // use gettable to check metatables
        if (lua_isfunction(L, -1)) {
            lua_pushvalue(L, -2); // LazyVar self
            lua_pushnumber(L, value);
            if (lua_pcall(L, 2, 0, 0) != 0) {
                spdlog::warn("the LazyVar {} did not take its value: {}", name,
                             lua_isstring(L, -1) ? lua_tostring(L, -1)
                                                 : "(unknown)");
            }
        } else {
            // Before lazyvar.lua is loaded there are only plain values.
            lua_pushnumber(L, value);
            lua_rawseti(L, top + 1, 1);
        }
    }
    lua_settop(L, top); // restore stack cleanly
}

/// Puts the numbers of the font and the width of the text into the control's lazy variables.
void push_font_lazyvars(lua_State* L, int self_idx, ui::UIControl* ctrl) {
    if (self_idx < 0) self_idx = lua_gettop(L) + self_idx + 1;
    set_lazyvar_value(L, self_idx, "FontAscent", ctrl->font_ascent());
    set_lazyvar_value(L, self_idx, "FontDescent", ctrl->font_descent());
    set_lazyvar_value(L, self_idx, "FontExternalLeading", ctrl->font_external_leading());
    set_lazyvar_value(L, self_idx, "TextAdvance", ctrl->text_advance());

    // Width and Height are the scripts' own and stay as they are: text.lua computes them from
    // these numbers, and a value set here would end that for good.
}

/// text:SetNewFont(family, pointsize)
static int text_SetNewFont(lua_State* L) {
    auto* ctrl = check_control(L);
    if (!ctrl) return 0;
    if (lua_type(L, 2) == LUA_TSTRING) {
        ctrl->set_font_family(lua_tostring(L, 2));
    }
    if (lua_isnumber(L, 3)) {
        ctrl->set_font_pointsize(static_cast<i32>(lua_tonumber(L, 3)));
    }
    update_font_metrics(ctrl);
    update_text_advance(ctrl);
    push_font_lazyvars(L, 1, ctrl);
    return 0;
}

/// A color such as "ffFFFFFF".
static int text_SetNewColor(lua_State* L) {
    auto* ctrl = check_control(L);
    if (!ctrl) return 0;
    if (lua_type(L, 2) == LUA_TSTRING) {
        ctrl->set_text_color(check_color(L, 2));
    }
    return 0;
}

/// text:SetText(text)
static int text_SetText(lua_State* L) {
    auto* ctrl = check_control(L);
    if (!ctrl) return 0;
    if (lua_type(L, 2) == LUA_TSTRING) {
        ctrl->set_text_content(lua_tostring(L, 2));
    } else if (lua_isnumber(L, 2)) {
        // A number is written out.
        ctrl->set_text_content(std::to_string(static_cast<int>(lua_tonumber(L, 2))));
    } else {
        ctrl->set_text_content("");
    }
    update_text_advance(ctrl);
    push_font_lazyvars(L, 1, ctrl);
    return 0;
}

static int text_GetText(lua_State* L) {
    auto* ctrl = check_control(L);
    if (!ctrl) { lua_pushstring(L, ""); return 1; }
    lua_pushstring(L, ctrl->text_content().c_str());
    return 1;
}

static int text_SetDropShadow(lua_State* L) {
    auto* ctrl = check_control(L);
    if (ctrl) ctrl->set_drop_shadow(lua_toboolean(L, 2) != 0);
    return 0;
}

static int text_SetNewClipToWidth(lua_State* L) {
    auto* ctrl = check_control(L);
    if (ctrl) ctrl->set_clip_to_width(lua_toboolean(L, 2) != 0);
    return 0;
}

static int text_SetCenteredVertically(lua_State* L) {
    auto* ctrl = check_control(L);
    if (ctrl) ctrl->set_centered_vertically(lua_toboolean(L, 2) != 0);
    return 0;
}

static int text_SetCenteredHorizontally(lua_State* L) {
    auto* ctrl = check_control(L);
    if (ctrl) ctrl->set_centered_horizontally(lua_toboolean(L, 2) != 0);
    return 0;
}

/// text:GetStringAdvance(text): its width in the present font.
static int text_GetStringAdvance(lua_State* L) {
    auto* ctrl = check_control(L);
    if (!ctrl) { lua_pushnumber(L, 0); return 1; }
    if (lua_type(L, 2) != LUA_TSTRING) { lua_pushnumber(L, 0); return 1; }
    const char* s = lua_tostring(L, 2);
    if (!s) { lua_pushnumber(L, 0); return 1; }
    lua_pushnumber(L, ui::FontMetricsProvider::instance().string_advance(
                          ctrl->font_family(), ctrl->font_pointsize(), s));
    return 1;
}

// clang-format off
const MethodEntry ui_text_methods[] = {
    {"SetNewFont",              text_SetNewFont},
    {"SetNewColor",             text_SetNewColor},
    {"SetText",                 text_SetText},
    {"GetText",                 text_GetText},
    {"SetDropShadow",           text_SetDropShadow},
    {"SetNewClipToWidth",       text_SetNewClipToWidth},
    {"SetCenteredVertically",   text_SetCenteredVertically},
    {"SetCenteredHorizontally", text_SetCenteredHorizontally},
    {"GetStringAdvance",        text_GetStringAdvance},
    {nullptr, nullptr},
};
// clang-format on

// Text, caret, selection and keys live in ui/edit_control.cpp; these hand over
// to it.

static int edit_SetText(lua_State* L) {
    auto* ctrl = check_control(L);
    if (ctrl && lua_isstring(L, 2)) ui::edit::set_text(L, *ctrl, lua_tostring(L, 2));
    return 0;
}

static int edit_GetText(lua_State* L) {
    auto* ctrl = check_control(L);
    if (!ctrl) { lua_pushstring(L, ""); return 1; }
    lua_pushstring(L, ctrl->text_content().c_str());
    return 1;
}

static int edit_ClearText(lua_State* L) {
    auto* ctrl = check_control(L);
    if (ctrl) ui::edit::clear_text(L, *ctrl);
    return 0;
}

static int edit_SetNewFont(lua_State* L) {
    auto* ctrl = check_control(L);
    if (!ctrl) return 0;
    if (lua_type(L, 2) == LUA_TSTRING)
        ctrl->set_font_family(lua_tostring(L, 2));
    if (lua_isnumber(L, 3))
        ctrl->set_font_pointsize(static_cast<i32>(lua_tonumber(L, 3)));
    update_font_metrics(ctrl);
    return 0;
}

static int edit_SetNewForegroundColor(lua_State* L) {
    auto* ctrl = check_control(L);
    if (!ctrl) return 0;
    if (lua_type(L, 2) == LUA_TSTRING)
        ctrl->set_foreground_color(check_color(L, 2));
    return 0;
}

static int edit_GetForegroundColor(lua_State* L) {
    auto* ctrl = check_control(L);
    if (!ctrl) { lua_pushstring(L, "ffffffff"); return 1; }
    char buf[9];
    snprintf(buf, sizeof(buf), "%08x", ctrl->foreground_color());
    lua_pushstring(L, buf);
    return 1;
}

static int edit_SetNewBackgroundColor(lua_State* L) {
    auto* ctrl = check_control(L);
    if (!ctrl) return 0;
    if (lua_type(L, 2) == LUA_TSTRING)
        ctrl->set_background_color(check_color(L, 2));
    return 0;
}

static int edit_GetBackgroundColor(lua_State* L) {
    auto* ctrl = check_control(L);
    if (!ctrl) { lua_pushstring(L, "ff000000"); return 1; }
    char buf[9];
    snprintf(buf, sizeof(buf), "%08x", ctrl->background_color());
    lua_pushstring(L, buf);
    return 1;
}

static int edit_ShowBackground(lua_State* L) {
    auto* ctrl = check_control(L);
    if (ctrl) ctrl->set_bg_visible(lua_toboolean(L, 2) != 0);
    return 0;
}

static int edit_IsBackgroundVisible(lua_State* L) {
    auto* ctrl = check_control(L);
    lua_pushboolean(L, ctrl ? ctrl->bg_visible() : 0);
    return 1;
}

static int edit_SetNewCaretColor(lua_State* L) {
    auto* ctrl = check_control(L);
    if (!ctrl) return 0;
    if (lua_type(L, 2) == LUA_TSTRING)
        ctrl->set_caret_color(check_color(L, 2));
    return 0;
}

static int edit_GetCaretColor(lua_State* L) {
    auto* ctrl = check_control(L);
    if (!ctrl) { lua_pushstring(L, "ffffffff"); return 1; }
    char buf[9];
    snprintf(buf, sizeof(buf), "%08x", ctrl->caret_color());
    lua_pushstring(L, buf);
    return 1;
}

static int edit_ShowCaret(lua_State* L) {
    auto* ctrl = check_control(L);
    if (ctrl) ctrl->set_caret_visible(lua_toboolean(L, 2) != 0);
    return 0;
}

static int edit_IsCaretVisible(lua_State* L) {
    auto* ctrl = check_control(L);
    lua_pushboolean(L, ctrl ? ctrl->caret_visible() : 0);
    return 1;
}

static int edit_SetCaretPosition(lua_State* L) {
    auto* ctrl = check_control(L);
    if (ctrl && lua_isnumber(L, 2))
        ui::edit::set_caret(L, *ctrl, static_cast<i32>(lua_tonumber(L, 2)));
    return 0;
}

static int edit_GetCaretPosition(lua_State* L) {
    auto* ctrl = check_control(L);
    lua_pushnumber(L, ctrl ? ctrl->caret_position() : 0);
    return 1;
}

/// edit:SetCaretCycle(seconds, minAlpha, maxAlpha), the alphas in 0..255
static int edit_SetCaretCycle(lua_State* L) {
    auto* ctrl = check_control(L);
    if (!ctrl) return 0;
    f32 secs = lua_isnumber(L, 2) ? static_cast<f32>(lua_tonumber(L, 2)) : 1.0f;
    f32 min_a = lua_isnumber(L, 3) ? static_cast<f32>(lua_tonumber(L, 3)) : 0.0f;
    f32 max_a = lua_isnumber(L, 4) ? static_cast<f32>(lua_tonumber(L, 4)) : 255.0f;
    ctrl->set_caret_cycle(secs, min_a, max_a);
    return 0;
}

static int edit_SetNewHighlightForegroundColor(lua_State* L) {
    auto* ctrl = check_control(L);
    if (!ctrl) return 0;
    if (lua_type(L, 2) == LUA_TSTRING)
        ctrl->set_highlight_fg_color(check_color(L, 2));
    return 0;
}

static int edit_GetHighlightForegroundColor(lua_State* L) {
    auto* ctrl = check_control(L);
    if (!ctrl) { lua_pushstring(L, "ffffffff"); return 1; }
    char buf[9];
    snprintf(buf, sizeof(buf), "%08x", ctrl->highlight_fg_color());
    lua_pushstring(L, buf);
    return 1;
}

static int edit_SetNewHighlightBackgroundColor(lua_State* L) {
    auto* ctrl = check_control(L);
    if (!ctrl) return 0;
    if (lua_type(L, 2) == LUA_TSTRING)
        ctrl->set_highlight_bg_color(check_color(L, 2));
    return 0;
}

static int edit_GetHighlightBackgroundColor(lua_State* L) {
    auto* ctrl = check_control(L);
    if (!ctrl) { lua_pushstring(L, "ff0000ff"); return 1; }
    char buf[9];
    snprintf(buf, sizeof(buf), "%08x", ctrl->highlight_bg_color());
    lua_pushstring(L, buf);
    return 1;
}

static int edit_SetMaxChars(lua_State* L) {
    auto* ctrl = check_control(L);
    if (ctrl && lua_isnumber(L, 2))
        ui::edit::set_max_chars(*ctrl, static_cast<i32>(lua_tonumber(L, 2)));
    return 0;
}

static int edit_GetMaxChars(lua_State* L) {
    auto* ctrl = check_control(L);
    lua_pushnumber(L, ctrl ? ctrl->max_chars() : 0);
    return 1;
}

static int edit_SetDropShadow(lua_State* L) {
    auto* ctrl = check_control(L);
    if (ctrl) ctrl->set_drop_shadow(lua_toboolean(L, 2) != 0);
    return 0;
}

static int edit_EnableInput(lua_State* L) {
    auto* ctrl = check_control(L);
    auto* reg = get_ui_registry(L);
    if (ctrl && reg) ui::edit::set_enabled(L, *reg, *ctrl, true);
    return 0;
}

static int edit_DisableInput(lua_State* L) {
    auto* ctrl = check_control(L);
    auto* reg = get_ui_registry(L);
    if (ctrl && reg) ui::edit::set_enabled(L, *reg, *ctrl, false);
    return 0;
}

static int edit_IsEnabled(lua_State* L) {
    auto* ctrl = check_control(L);
    lua_pushboolean(L, ctrl ? ctrl->input_enabled() : 0);
    return 1;
}

static int edit_GetFontHeight(lua_State* L) {
    auto* ctrl = check_control(L);
    if (!ctrl) { lua_pushnumber(L, 0); return 1; }
    f32 ps = static_cast<f32>(ctrl->font_pointsize());
    lua_pushnumber(L, ps); // font height ≈ point size
    return 1;
}

static int edit_GetStringAdvance(lua_State* L) {
    auto* ctrl = check_control(L);
    if (!ctrl) { lua_pushnumber(L, 0); return 1; }
    if (lua_type(L, 2) != LUA_TSTRING) { lua_pushnumber(L, 0); return 1; }
    const char* s = lua_tostring(L, 2);
    if (!s) { lua_pushnumber(L, 0); return 1; }
    lua_pushnumber(L, ui::FontMetricsProvider::instance().string_advance(
                          ctrl->font_family(), ctrl->font_pointsize(), s));
    return 1;
}

static int edit_AcquireFocus(lua_State* L) {
    auto* ctrl = check_control(L);
    auto* reg = get_ui_registry(L);
    if (ctrl && reg) ui::edit::acquire_focus(L, *reg, *ctrl);
    return 0;
}

static int edit_AbandonFocus(lua_State* L) {
    auto* ctrl = check_control(L);
    auto* reg = get_ui_registry(L);
    if (ctrl && reg) ui::edit::abandon_focus(L, *reg, *ctrl);
    return 0;
}

// clang-format off
const MethodEntry ui_edit_methods[] = {
    {"SetText",                         edit_SetText},
    {"GetText",                         edit_GetText},
    {"ClearText",                       edit_ClearText},
    {"SetNewFont",                      edit_SetNewFont},
    {"SetNewForegroundColor",           edit_SetNewForegroundColor},
    {"GetForegroundColor",              edit_GetForegroundColor},
    {"SetNewBackgroundColor",           edit_SetNewBackgroundColor},
    {"GetBackgroundColor",              edit_GetBackgroundColor},
    {"ShowBackground",                  edit_ShowBackground},
    {"IsBackgroundVisible",             edit_IsBackgroundVisible},
    {"SetNewCaretColor",                edit_SetNewCaretColor},
    {"GetCaretColor",                   edit_GetCaretColor},
    {"ShowCaret",                       edit_ShowCaret},
    {"IsCaretVisible",                  edit_IsCaretVisible},
    {"SetCaretPosition",                edit_SetCaretPosition},
    {"GetCaretPosition",                edit_GetCaretPosition},
    {"SetCaretCycle",                   edit_SetCaretCycle},
    {"SetNewHighlightForegroundColor",  edit_SetNewHighlightForegroundColor},
    {"GetHighlightForegroundColor",     edit_GetHighlightForegroundColor},
    {"SetNewHighlightBackgroundColor",  edit_SetNewHighlightBackgroundColor},
    {"GetHighlightBackgroundColor",     edit_GetHighlightBackgroundColor},
    {"SetMaxChars",                     edit_SetMaxChars},
    {"GetMaxChars",                     edit_GetMaxChars},
    {"SetDropShadow",                   edit_SetDropShadow},
    {"EnableInput",                     edit_EnableInput},
    {"DisableInput",                    edit_DisableInput},
    {"IsEnabled",                       edit_IsEnabled},
    {"GetFontHeight",                   edit_GetFontHeight},
    {"GetStringAdvance",                edit_GetStringAdvance},
    {"AcquireFocus",                    edit_AcquireFocus},
    {"AbandonFocus",                    edit_AbandonFocus},
    {nullptr, nullptr},
};
// clang-format on

static int itemlist_AddItem(lua_State* L) {
    auto* ctrl = check_control(L);
    if (!ctrl) return 0;
    if (lua_type(L, 2) == LUA_TSTRING)
        ctrl->add_item(lua_tostring(L, 2));
    else if (lua_isnumber(L, 2))
        ctrl->add_item(std::to_string(static_cast<int>(lua_tonumber(L, 2))));
    return 0;
}

/// The indices count from 0.
static int itemlist_DeleteItem(lua_State* L) {
    auto* ctrl = check_control(L);
    if (ctrl && lua_isnumber(L, 2))
        ctrl->delete_item(static_cast<i32>(lua_tonumber(L, 2)));
    return 0;
}

static int itemlist_DeleteAllItems(lua_State* L) {
    auto* ctrl = check_control(L);
    if (ctrl) ctrl->delete_all_items();
    return 0;
}

/// item_list:ModifyItem(index, string) — 0-based
static int itemlist_ModifyItem(lua_State* L) {
    auto* ctrl = check_control(L);
    if (!ctrl) return 0;
    i32 idx = lua_isnumber(L, 2) ? static_cast<i32>(lua_tonumber(L, 2)) : -1;
    if (lua_type(L, 3) == LUA_TSTRING)
        ctrl->modify_item(idx, lua_tostring(L, 3));
    return 0;
}

/// item_list:GetItem(index) → string — 0-based
static int itemlist_GetItem(lua_State* L) {
    auto* ctrl = check_control(L);
    if (!ctrl) { lua_pushstring(L, ""); return 1; }
    i32 idx = lua_isnumber(L, 2) ? static_cast<i32>(lua_tonumber(L, 2)) : -1;
    lua_pushstring(L, ctrl->get_item(idx).c_str());
    return 1;
}

static int itemlist_GetItemCount(lua_State* L) {
    auto* ctrl = check_control(L);
    lua_pushnumber(L, ctrl ? ctrl->item_count() : 0);
    return 1;
}

static int itemlist_Empty(lua_State* L) {
    auto* ctrl = check_control(L);
    lua_pushboolean(L, ctrl ? (ctrl->item_count() == 0) : 1);
    return 1;
}

/// -1 if there is none.
static int itemlist_GetSelection(lua_State* L) {
    auto* ctrl = check_control(L);
    lua_pushnumber(L, ctrl ? ctrl->selection() : -1);
    return 1;
}

/// item_list:SetSelection(index) — 0-based
static int itemlist_SetSelection(lua_State* L) {
    auto* ctrl = check_control(L);
    if (ctrl && lua_isnumber(L, 2))
        ctrl->set_selection(static_cast<i32>(lua_tonumber(L, 2)));
    return 0;
}

static int itemlist_GetRowHeight(lua_State* L) {
    auto* ctrl = check_control(L);
    lua_pushnumber(L, ctrl ? ui::item_row_height(*ctrl) : 0.0f);
    return 1;
}

static int itemlist_SetNewFont(lua_State* L) {
    auto* ctrl = check_control(L);
    if (!ctrl) return 0;
    if (lua_type(L, 2) == LUA_TSTRING)
        ctrl->set_font_family(lua_tostring(L, 2));
    if (lua_isnumber(L, 3))
        ctrl->set_font_pointsize(static_cast<i32>(lua_tonumber(L, 3)));
    update_font_metrics(ctrl);
    return 0;
}

/// SetNewColors(fg, bg, sel_fg, sel_bg, mo_fg, mo_bg)
static int itemlist_SetNewColors(lua_State* L) {
    auto* ctrl = check_control(L);
    if (!ctrl) return 0;
    if (lua_type(L, 2) == LUA_TSTRING)
        ctrl->set_item_fg_color(check_color(L, 2));
    if (lua_type(L, 3) == LUA_TSTRING)
        ctrl->set_item_bg_color(check_color(L, 3));
    if (lua_type(L, 4) == LUA_TSTRING)
        ctrl->set_item_sel_fg_color(check_color(L, 4));
    if (lua_type(L, 5) == LUA_TSTRING)
        ctrl->set_item_sel_bg_color(check_color(L, 5));
    if (lua_type(L, 6) == LUA_TSTRING)
        ctrl->set_item_mo_fg_color(check_color(L, 6));
    if (lua_type(L, 7) == LUA_TSTRING)
        ctrl->set_item_mo_bg_color(check_color(L, 7));
    return 0;
}

static int itemlist_GetStringAdvance(lua_State* L) {
    auto* ctrl = check_control(L);
    if (!ctrl) { lua_pushnumber(L, 0); return 1; }
    if (lua_type(L, 2) != LUA_TSTRING) { lua_pushnumber(L, 0); return 1; }
    const char* s = lua_tostring(L, 2);
    if (!s) { lua_pushnumber(L, 0); return 1; }
    lua_pushnumber(L, ui::FontMetricsProvider::instance().string_advance(
                          ctrl->font_family(), ctrl->font_pointsize(), s));
    return 1;
}

static int itemlist_ScrollToTop(lua_State* L) {
    auto* ctrl = check_control(L);
    if (ctrl) ctrl->set_scroll_top(0);
    return 0;
}

static int itemlist_ScrollToBottom(lua_State* L) {
    auto* ctrl = check_control(L);
    if (ctrl) ui::item_scroll_to(L, *ctrl, ctrl->item_count());
    return 0;
}

/// item_list:ShowItem(index) — scroll to make item visible, if it is not
static int itemlist_ShowItem(lua_State* L) {
    auto* ctrl = check_control(L);
    const i32 row = ctrl && lua_isnumber(L, 2)
                        ? static_cast<i32>(lua_tonumber(L, 2)) : -1;
    if (row >= 0) ui::item_show(L, *ctrl, row);
    return 0;
}

static int itemlist_NeedsScrollBar(lua_State* L) {
    auto* ctrl = check_control(L);
    lua_pushboolean(L, ctrl && ui::item_visible_rows(L, *ctrl) < ctrl->item_count());
    return 1;
}

static int itemlist_ShowSelection(lua_State* L) {
    auto* ctrl = check_control(L);
    if (ctrl) ctrl->set_show_selection(lua_toboolean(L, 2) != 0);
    return 0;
}

static int itemlist_ShowMouseoverItem(lua_State* L) {
    auto* ctrl = check_control(L);
    if (ctrl) ctrl->set_show_mouseover(lua_toboolean(L, 2) != 0);
    return 0;
}

// clang-format off
const MethodEntry ui_item_list_methods[] = {
    {"AddItem",             itemlist_AddItem},
    {"DeleteItem",          itemlist_DeleteItem},
    {"DeleteAllItems",      itemlist_DeleteAllItems},
    {"ModifyItem",          itemlist_ModifyItem},
    {"GetItem",             itemlist_GetItem},
    {"GetItemCount",        itemlist_GetItemCount},
    {"Empty",               itemlist_Empty},
    {"GetSelection",        itemlist_GetSelection},
    {"SetSelection",        itemlist_SetSelection},
    {"GetRowHeight",        itemlist_GetRowHeight},
    {"SetNewFont",          itemlist_SetNewFont},
    {"SetNewColors",        itemlist_SetNewColors},
    {"GetStringAdvance",    itemlist_GetStringAdvance},
    {"ScrollToTop",         itemlist_ScrollToTop},
    {"ScrollToBottom",      itemlist_ScrollToBottom},
    {"ShowItem",            itemlist_ShowItem},
    {"NeedsScrollBar",      itemlist_NeedsScrollBar},
    {"ShowSelection",       itemlist_ShowSelection},
    {"ShowMouseoverItem",   itemlist_ShowMouseoverItem},
    // SetAlpha is every control's. Naming it here as well would make ClassUI fail as ambiguous.
    {nullptr, nullptr},
};
// clang-format on

static int scrollbar_SetScrollable(lua_State* L) {
    auto* ctrl = check_control(L);
    if (!ctrl) return 0;
    // What it scrolls.
    if (lua_istable(L, 2)) {
        if (ctrl->scrollable_ref() >= 0)
            luaL_unref(L, LUA_REGISTRYINDEX, ctrl->scrollable_ref());
        lua_pushvalue(L, 2);
        int ref = luaL_ref(L, LUA_REGISTRYINDEX);
        ctrl->set_scrollable_ref(ref);
    }
    return 0;
}

/// SetNewTextures(background, thumbMiddle, thumbTop, thumbBottom)
static int scrollbar_SetNewTextures(lua_State* L) {
    auto* ctrl = check_control(L);
    if (!ctrl) return 0;
    if (lua_type(L, 2) == LUA_TSTRING)
        ctrl->set_sb_bg_texture(lua_tostring(L, 2));
    if (lua_type(L, 3) == LUA_TSTRING)
        ctrl->set_sb_thumb_mid(lua_tostring(L, 3));
    if (lua_type(L, 4) == LUA_TSTRING)
        ctrl->set_sb_thumb_top(lua_tostring(L, 4));
    if (lua_type(L, 5) == LUA_TSTRING)
        ctrl->set_sb_thumb_bot(lua_tostring(L, 5));
    return 0;
}

static int scrollbar_DoScrollLines(lua_State* L) {
    auto* ctrl = check_control(L);
    if (!ctrl) return 0;
    f32 lines = lua_isnumber(L, 2) ? static_cast<f32>(lua_tonumber(L, 2)) : 0.0f;
    ui::scroll_lines(L, ctrl->scrollable_ref(), ctrl->scroll_axis(), lines);
    return 0;
}

static int scrollbar_DoScrollPages(lua_State* L) {
    auto* ctrl = check_control(L);
    if (!ctrl) return 0;
    f32 pages = lua_isnumber(L, 2) ? static_cast<f32>(lua_tonumber(L, 2)) : 0.0f;
    ui::scroll_pages(L, ctrl->scrollable_ref(), ctrl->scroll_axis(), pages);
    return 0;
}

// clang-format off
const MethodEntry ui_scrollbar_methods[] = {
    {"SetScrollable",       scrollbar_SetScrollable},
    {"SetNewTextures",      scrollbar_SetNewTextures},
    {"DoScrollLines",       scrollbar_DoScrollLines},
    {"DoScrollPages",       scrollbar_DoScrollPages},
    {nullptr, nullptr},
};

} // namespace osc::lua
