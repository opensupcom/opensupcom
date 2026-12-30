/// The base of all controls, and the three that are little more: group, frame and bitmap.
#include "lua/bindings/moho_internal.hpp"

#include "core/picture_file.hpp"
#include "ui/edit_control.hpp"
#include "ui/keyboard_focus.hpp"
#include "ui/ui_control.hpp"
#include "ui/world_view.hpp"
#include "ui/ui_dispatch.hpp"
#include "ui/font_metrics_provider.hpp"
#include "renderer/renderer.hpp"
#include "lua/moho_bindings.hpp"
#include "lua/string_bindings.hpp"
#include "lua/lua_state.hpp"
#include "vfs/virtual_file_system.hpp"

namespace osc::lua {

ui::UIControlRegistry* get_ui_registry(lua_State* L) {
    lua_pushstring(L, "osc_ui_registry");
    lua_rawget(L, LUA_REGISTRYINDEX);
    auto* reg = static_cast<ui::UIControlRegistry*>(lua_touserdata(L, -1));
    lua_pop(L, 1);
    return reg;
}

ui::UIControl* check_control(lua_State* L, int idx) {
    if (!lua_istable(L, idx)) return nullptr;
    lua_pushstring(L, "_c_object");
    lua_rawget(L, idx);
    auto* ctrl = static_cast<ui::UIControl*>(lua_touserdata(L, -1));
    lua_pop(L, 1);
    return ctrl;
}

ui::WorldView* check_world_view(lua_State* L, int idx) {
    auto* ctrl = check_control(L, idx);
    if (!ctrl) return nullptr;
    return dynamic_cast<ui::WorldView*>(ctrl);
}

renderer::Renderer* get_renderer(lua_State* L) {
    lua_pushstring(L, "__osc_renderer");
    lua_rawget(L, LUA_REGISTRYINDEX);
    auto* r = static_cast<renderer::Renderer*>(lua_touserdata(L, -1));
    lua_pop(L, 1);
    return r;
}

/// Destroys a control with everything below it. OnDestroy runs and the table is let go at once;
/// the object itself stays in the tree until purge_deleted() at the end of the frame, so a
/// control may destroy itself from inside its own handler.
static void destroy_control_recursive(lua_State* L, osc::ui::UIControl* ctrl,
                                      osc::ui::UIControlRegistry* reg) {
    if (!ctrl || ctrl->destroyed()) return;

    // A copy, because an OnDestroy may move other controls.
    std::vector<osc::ui::UIControl*> kids(ctrl->children().begin(),
                                          ctrl->children().end());
    for (auto* k : kids) destroy_control_recursive(L, k, reg);

    int ref = ctrl->lua_table_ref();
    if (ref >= 0) {
        lua_rawgeti(L, LUA_REGISTRYINDEX, ref);
        if (lua_istable(L, -1)) {
            lua_pushstring(L, "OnDestroy");
            lua_gettable(L, -2); // metatable chain: class OnDestroy overrides
            if (lua_isfunction(L, -1)) {
                lua_pushvalue(L, -2);
                if (lua_pcall(L, 1, 0, 0) != 0) {
                    spdlog::warn("OnDestroy error: {}", lua_tostring(L, -1));
                    lua_pop(L, 1);
                }
            } else {
                lua_pop(L, 1);
            }
            // OnDestroy may have come back here for the same control: build
            // mode's gives up the keyboard focus, whose change ends build
            // mode, which destroys it. That call finished the job.
            if (ctrl->destroyed()) {
                lua_pop(L, 1);
                return;
            }
            lua_pushstring(L, "_c_object");
            lua_pushlightuserdata(L, nullptr);
            lua_rawset(L, -3);
        }
        lua_pop(L, 1);
        ctrl->set_lua_table_ref(LUA_NOREF);
        luaL_unref(L, LUA_REGISTRYINDEX, ref);
    }
    // What a scrollbar scrolls, with all that hangs on it, would stay for the
    // rest of the process.
    if (ctrl->scrollable_ref() >= 0) {
        luaL_unref(L, LUA_REGISTRYINDEX, ctrl->scrollable_ref());
        ctrl->set_scrollable_ref(LUA_NOREF);
    }

    // The tree lets go of it in purge_deleted().
    if (auto* wv = dynamic_cast<ui::WorldView*>(ctrl))
        forget_main_world_view(L, wv);
    reg->destroy(ctrl->control_id());
}

static int control_Destroy(lua_State* L) {
    auto* ctrl = check_control(L);
    if (!ctrl) return 0;
    auto* reg = get_ui_registry(L);
    if (!reg) return 0;

    // The engine's own root frame cannot be destroyed, as in retail. replay.lua tries it, when a replay is
    // loaded from within another: its dialog hangs there.
    if (ctrl->is_frame()) {
        spdlog::warn("Destroy: Cannot destroy the root frame");
        return 0;
    }

    destroy_control_recursive(L, ctrl, reg);
    return 0;
}

static int control_GetParent(lua_State* L) {
    auto* ctrl = check_control(L);
    if (!ctrl || !ctrl->parent()) {
        lua_pushnil(L);
        return 1;
    }
    auto* parent = ctrl->parent();
    if (parent->lua_table_ref() >= 0) {
        lua_rawgeti(L, LUA_REGISTRYINDEX, parent->lua_table_ref());
    } else {
        lua_pushnil(L);
    }
    return 1;
}

static int control_SetParent(lua_State* L) {
    auto* ctrl = check_control(L);
    if (!ctrl) return 0;
    auto* new_parent = check_control(L, 2);
    ctrl->set_parent(new_parent);
    return 0;
}

static int control_ClearChildren(lua_State* L) {
    auto* ctrl = check_control(L);
    if (ctrl) ctrl->clear_children();
    return 0;
}

static int control_ApplyFunction(lua_State* L) {
    auto* ctrl = check_control(L);
    if (!ctrl || ctrl->destroyed()) return 0;
    luaL_checktype(L, 2, LUA_TFUNCTION);
    // Itself first, then each direct child and none below those (exe 0x0078ef20). What the
    // callback returns does not matter.
    auto apply = [&](ui::UIControl* c) {
        if (c->destroyed() || c->lua_table_ref() < 0) return true;
        lua_pushvalue(L, 2);
        lua_rawgeti(L, LUA_REGISTRYINDEX, c->lua_table_ref());
        return lua_pcall(L, 1, 0, 0) == 0;
    };
    if (!apply(ctrl)) return lua_error(L);
    bool ok = true;
    if (!ctrl->destroyed()) {
        const auto children = ctrl->children();
        for (auto* child : children) {
            if (child->parent() == ctrl && !apply(child)) {
                ok = false;
                break;
            }
        }
    } // release the snapshot before a possible Lua longjmp
    if (!ok) return lua_error(L);
    return 0;
}

static void set_hidden_with_notifications(lua_State* L,
                                          osc::ui::UIControl* ctrl, bool hidden);

static int control_Show(lua_State* L) {
    set_hidden_with_notifications(L, check_control(L), false);
    return 0;
}

/// For the log: which script hid the control whose name is in the global __osc_trace_hide.
static void trace_hide(lua_State* L, const osc::ui::UIControl* ctrl) {
    if (!ctrl) return;
    lua_pushstring(L, "__osc_trace_hide");
    lua_rawget(L, LUA_GLOBALSINDEX);
    const bool want = lua_isstring(L, -1) && ctrl->name() == lua_tostring(L, -1);
    lua_pop(L, 1);
    if (!want) return;

    std::string tb;
    lua_pushstring(L, "debug");
    lua_rawget(L, LUA_GLOBALSINDEX);
    if (lua_istable(L, -1)) {
        lua_pushstring(L, "traceback");
        lua_rawget(L, -2);
        if (lua_isfunction(L, -1) && lua_pcall(L, 0, 1, 0) == 0 &&
            lua_isstring(L, -1)) {
            tb = lua_tostring(L, -1);
        }
        lua_pop(L, 1);
    }
    lua_pop(L, 1);
    spdlog::warn("[TRACE-HIDE] '{}' hidden by:\n{}", ctrl->name(), tb);
}

static int control_Hide(lua_State* L) {
    auto* ctrl = check_control(L);
    if (ctrl) {
        trace_hide(L, ctrl);
        set_hidden_with_notifications(L, ctrl, true);
    }
    return 0;
}

static void set_hidden_with_notifications(lua_State* L,
                                          osc::ui::UIControl* ctrl, bool hidden) {
    if (!ctrl || ctrl->destroyed()) return;
    // If OnHide returns true, neither the control nor its children change (exe 0x0078e700).
    bool suppress = false;
    if (ctrl->lua_table_ref() >= 0) {
        lua_rawgeti(L, LUA_REGISTRYINDEX, ctrl->lua_table_ref());
        lua_pushstring(L, "OnHide");
        lua_gettable(L, -2);
        if (lua_isfunction(L, -1)) {
            lua_pushvalue(L, -2);
            lua_pushboolean(L, hidden);
            if (lua_pcall(L, 2, 1, 0) != 0) {
                spdlog::warn("OnHide error: {}",
                             lua_isstring(L, -1) ? lua_tostring(L, -1)
                                                 : "(unknown)");
            } else {
                suppress = lua_toboolean(L, -1);
            }
            lua_pop(L, 1);
        } else {
            lua_pop(L, 1);
        }
        lua_pop(L, 1);
    }
    if (suppress || ctrl->destroyed()) return;
    ctrl->set_hidden(hidden);
    // A copy of the list, because the scripts may change it.
    const auto children = ctrl->children();
    for (auto* child : children) {
        if (child->parent() == ctrl)
            set_hidden_with_notifications(L, child, hidden);
    }
}

static int control_SetHidden(lua_State* L) {
    auto* ctrl = check_control(L);
    const bool hidden = lua_toboolean(L, 2) != 0;
    if (hidden) trace_hide(L, ctrl);
    set_hidden_with_notifications(L, ctrl, hidden);
    return 0;
}

void initialize_control_visibility(lua_State* L, ui::UIControl* ctrl) {
    // A new control is hidden if its parent is (exe 0x0078ded7). SetParent later does not do
    // that.
    if (ctrl && ctrl->parent())
        set_hidden_with_notifications(L, ctrl, ctrl->parent()->hidden());
}

static int control_IsHidden(lua_State* L) {
    auto* ctrl = check_control(L);
    lua_pushboolean(L, ctrl && ctrl->hidden());
    return 1;
}

/// CMauiControl::DisableHitTest (MohoEngine.dll 0x10351500).
static void set_hit_test_disabled(ui::UIControl& ctrl, bool disabled,
                                  bool recursive) {
    ctrl.set_hit_test_disabled(disabled);
    if (!recursive) return;
    for (auto* child : ctrl.children())
        set_hit_test_disabled(*child, disabled, true);
}

// Control:DisableHitTest([recursive]) and EnableHitTest([recursive]): the
// second argument takes everything below the control along (EXE 0x78f5c0,
// 0x78f740).
static int control_DisableHitTest(lua_State* L) {
    if (auto* ctrl = check_control(L))
        set_hit_test_disabled(*ctrl, true, lua_toboolean(L, 2) != 0);
    return 0;
}

static int control_EnableHitTest(lua_State* L) {
    if (auto* ctrl = check_control(L))
        set_hit_test_disabled(*ctrl, false, lua_toboolean(L, 2) != 0);
    return 0;
}

static int control_IsHitTestDisabled(lua_State* L) {
    auto* ctrl = check_control(L);
    lua_pushboolean(L, ctrl && ctrl->hit_test_disabled());
    return 1;
}

static void set_alpha_recursive(ui::UIControl* ctrl, f32 a) {
    ctrl->set_alpha(a);
    for (auto* child : ctrl->children())
        set_alpha_recursive(child, a);
}

static int control_SetAlpha(lua_State* L) {
    auto* ctrl = check_control(L);
    if (!ctrl) return 0;
    f32 a = static_cast<f32>(luaL_checknumber(L, 2));
    bool apply_children = lua_toboolean(L, 3) != 0;
    ctrl->set_alpha(a);
    if (apply_children) {
        for (auto* child : ctrl->children())
            set_alpha_recursive(child, a);
    }
    return 0;
}

static int control_GetAlpha(lua_State* L) {
    auto* ctrl = check_control(L);
    lua_pushnumber(L, ctrl ? ctrl->alpha() : 1.0);
    return 1;
}

static int control_SetRenderPass(lua_State* L) {
    auto* ctrl = check_control(L);
    if (ctrl) ctrl->set_render_pass(static_cast<i32>(luaL_checknumber(L, 2)));
    return 0;
}

static int control_GetRenderPass(lua_State* L) {
    auto* ctrl = check_control(L);
    lua_pushnumber(L, ctrl ? ctrl->render_pass() : 0);
    return 1;
}

static int control_AcquireKeyboardFocus(lua_State* L) {
    auto* ctrl = check_control(L);
    auto* reg = get_ui_registry(L);
    if (ctrl && reg)
        ui::set_keyboard_focus(L, *reg, ctrl, lua_toboolean(L, 2) != 0);
    return 0;
}

static int control_AbandonKeyboardFocus(lua_State* L) {
    auto* ctrl = check_control(L);
    auto* reg = get_ui_registry(L);
    if (!ctrl || !reg) return 0;
    if (ctrl->control_type() == ui::UIControl::ControlType::Edit)
        ui::edit::abandon_focus(L, *reg, *ctrl);
    else if (reg->keyboard_focus() == ctrl)
        ui::set_keyboard_focus(L, *reg, nullptr, true);
    return 0;
}

/// The control with the keyboard, or nil.
static int control_GetCurrentFocusControl(lua_State* L) {
    auto* reg = get_ui_registry(L);
    ui::UIControl* focus = reg ? reg->keyboard_focus() : nullptr;
    if (focus && focus->lua_table_ref() >= 0) {
        lua_rawgeti(L, LUA_REGISTRYINDEX, focus->lua_table_ref());
    } else {
        lua_pushnil(L);
    }
    return 1;
}

static int control_NeedsFrameUpdate(lua_State* L) {
    auto* ctrl = check_control(L);
    lua_pushboolean(L, ctrl && ctrl->needs_frame_update());
    return 1;
}

static int control_SetNeedsFrameUpdate(lua_State* L) {
    auto* ctrl = check_control(L);
    if (ctrl) ctrl->set_needs_frame_update(lua_toboolean(L, 2) != 0);
    return 0;
}

static int control_SetName(lua_State* L) {
    auto* ctrl = check_control(L);
    if (!ctrl) return 0;
    const char* n = luaL_checkstring(L, 2);
    ctrl->set_name(n ? n : "");
    return 0;
}

static int control_GetName(lua_State* L) {
    auto* ctrl = check_control(L);
    if (ctrl) {
        lua_pushstring(L, ctrl->name().c_str());
    } else {
        lua_pushstring(L, "");
    }
    return 1;
}

static int control_Dump(lua_State* L) {
    auto* ctrl = check_control(L);
    if (ctrl) {
        spdlog::info("UIControl#{} '{}' hidden={} alpha={:.2f} hit_test_disabled={} "
                     "needs_update={} children={}",
                     ctrl->control_id(), ctrl->name(), ctrl->hidden(),
                     ctrl->alpha(), ctrl->hit_test_disabled(),
                     ctrl->needs_frame_update(),
                     ctrl->children().size());
    }
    return 0;
}

static int control_GetRootFrame(lua_State* L) {
    auto* ctrl = check_control(L);
    if (!ctrl) { lua_pushnil(L); return 1; }
    auto* root = ctrl;
    while (root->parent()) root = root->parent();

    // Always the root frame if there is one, since callers use the result as a frame. Walking
    // up is for the time before it exists.
    lua_pushstring(L, "__osc_root_frame");
    lua_rawget(L, LUA_REGISTRYINDEX);
    if (lua_istable(L, -1)) return 1;
    lua_pop(L, 1); // __osc_root_frame (or nil)

    if (root->lua_table_ref() >= 0) {
        lua_rawgeti(L, LUA_REGISTRYINDEX, root->lua_table_ref());
    } else {
        lua_pushnil(L);
    }
    return 1;
}

// clang-format off
const MethodEntry ui_control_methods[] = {
    {"Destroy",                 control_Destroy},
    {"GetParent",               control_GetParent},
    {"SetParent",               control_SetParent},
    {"ClearChildren",           control_ClearChildren},
    {"ApplyFunction",           control_ApplyFunction},
    {"Show",                    control_Show},
    {"Hide",                    control_Hide},
    {"SetHidden",               control_SetHidden},
    {"IsHidden",                control_IsHidden},
    {"DisableHitTest",          control_DisableHitTest},
    {"EnableHitTest",           control_EnableHitTest},
    {"IsHitTestDisabled",       control_IsHitTestDisabled},
    {"SetAlpha",                control_SetAlpha},
    {"GetAlpha",                control_GetAlpha},
    {"SetRenderPass",           control_SetRenderPass},
    {"GetRenderPass",           control_GetRenderPass},
    {"AcquireKeyboardFocus",    control_AcquireKeyboardFocus},
    {"AbandonKeyboardFocus",    control_AbandonKeyboardFocus},
    {"GetCurrentFocusControl",  control_GetCurrentFocusControl},
    {"NeedsFrameUpdate",        control_NeedsFrameUpdate},
    {"SetNeedsFrameUpdate",     control_SetNeedsFrameUpdate},
    {"SetName",                 control_SetName},
    {"GetName",                 control_GetName},
    {"Dump",                    control_Dump},
    {"GetRootFrame",            control_GetRootFrame},
    {nullptr, nullptr},
};

const MethodEntry ui_group_methods[] = {
    {nullptr, nullptr},
};

static int frame_GetTopmostDepth(lua_State* L) {
    // The highest Depth of all controls: scripts add 1 to it to be on top.
    auto* reg = get_ui_registry(L);
    f32 max_depth = 0.0f;
    if (reg) {
        for (const auto& p : reg->all()) {
            ui::UIControl* c = p.get();
            if (!c || c->destroyed() || c->lua_table_ref() < 0) continue;
            lua_rawgeti(L, LUA_REGISTRYINDEX, c->lua_table_ref());
            if (lua_istable(L, -1)) {
                lua_pushstring(L, "Depth");
                lua_rawget(L, -2);
                if (lua_istable(L, -1)) {
                    // A LazyVar, so it is called; that may fail for a control without a parent.
                    if (lua_pcall(L, 0, 1, 0) == 0) {
                        if (lua_isnumber(L, -1)) {
                            f32 d = static_cast<f32>(lua_tonumber(L, -1));
                            if (d > max_depth) max_depth = d;
                        }
                    }
                    lua_pop(L, 1); // result or error
                } else if (lua_isnumber(L, -1)) {
                    f32 d = static_cast<f32>(lua_tonumber(L, -1));
                    if (d > max_depth) max_depth = d;
                    lua_pop(L, 1);
                } else {
                    lua_pop(L, 1); // nil/other
                }
            }
            lua_pop(L, 1); // control table
        }
    }
    lua_pushnumber(L, max_depth);
    return 1;
}

static int frame_GetTargetHead(lua_State* L) {
    lua_pushnumber(L, 0); // single monitor
    return 1;
}

static int frame_SetTargetHead(lua_State* L) {
    return 0; // no-op, single monitor
}

const MethodEntry ui_frame_methods[] = {
    {"GetTopmostDepth",         frame_GetTopmostDepth},
    {"GetTargetHead",           frame_GetTargetHead},
    {"SetTargetHead",           frame_SetTargetHead},
    {nullptr, nullptr},
};

/// Width and height of a picture, 0x0 if there is none. Remembered by path until the mounted
/// files change, since reading unpacks the whole file and scripts ask on every frame.
static std::pair<i32, i32> file_dimensions(lua_State* L, const std::string& path) {
    auto* vfs = lua::LuaState::get_vfs(L);
    if (!vfs) return {0, 0};

    static std::unordered_map<std::string, std::pair<i32, i32>> cache;
    static u64 cache_generation = 0;
    if (vfs->generation() != cache_generation) {
        cache.clear();
        cache_generation = vfs->generation();
    }
    auto cached = cache.find(path);
    if (cached != cache.end()) return cached->second;
    // Also remembers that a picture is not there.
    auto memo = [&](std::pair<i32, i32> dims) {
        cache.emplace(path, dims);
        return dims;
    };

    const auto data = vfs->read_file(path);
    const auto size = data ? picture_size(*data) : std::nullopt;
    if (!size) return memo({0, 0});
    return memo({static_cast<i32>(size->first), static_cast<i32>(size->second)});
}

std::optional<std::pair<i32, i32>> picture_dimensions(lua_State* L, const std::string& path,
                                                      i32 border) {
    const auto [width, height] = file_dimensions(L, path);
    if (width <= 0 || height <= 0) return std::nullopt;
    return std::pair{width - 2 * border, height - 2 * border};
}

bool picture_is_readable(lua_State* L, const std::string& path) {
    if (auto* r = get_renderer(L)) {
        auto& pictures = r->texture_cache();
        if (pictures.get_blocking(path)) return true; // and it is kept, to be drawn
        if (pictures.missing(path)) return false;
    }
    return picture_dimensions(L, path, 0).has_value(); // there is no screen
}

/// BitmapWidth and BitmapHeight are lazy variables, as in retail (exe 0x00786ee0), so what a
/// script has computed from them follows when the picture changes.
static void set_bitmap_size(lua_State* L, int tbl_idx, ui::UIControl* ctrl,
                            i32 w, i32 h) {
    ctrl->set_bitmap_width(w);
    ctrl->set_bitmap_height(h);
    set_lazyvar_value(L, tbl_idx, "BitmapWidth", static_cast<f32>(w));
    set_lazyvar_value(L, tbl_idx, "BitmapHeight", static_cast<f32>(h));
}

static int bitmap_SetNewTexture(lua_State* L) {
    auto* ctrl = check_control(L);
    if (!ctrl) return 0;
    i32 border = 1;
    if (lua_type(L, 3) == LUA_TNUMBER) border = static_cast<i32>(lua_tonumber(L, 3));
    ctrl->set_texture_border(border);

    // The old visual goes first, whatever the argument turns out to be
    // (EXE 0x7884e0 erases the vector before it looks at the names).
    std::vector<std::string> textures;
    if (lua_type(L, 2) == LUA_TTABLE) {
        // A list of files.
        int n = luaL_getn(L, 2);
        for (int i = 1; i <= n; i++) {
            lua_rawgeti(L, 2, i);
            if (lua_type(L, -1) == LUA_TSTRING)
                textures.emplace_back(lua_tostring(L, -1));
            lua_pop(L, 1);
        }
    } else if (lua_type(L, 2) == LUA_TSTRING) {
        textures.emplace_back(lua_tostring(L, 2));
    }
    ctrl->replace_with_textures(std::move(textures));
    if (!ctrl->texture_path().empty()) {
        // For a file it cannot load the engine puts in a picture of one colour
        // (EXE 0x7886b8, in a list 0x788827), and those are 2x2 (0x4478c0).
        const auto [w, h] = picture_dimensions(L, ctrl->texture_path(), border)
                                .value_or(std::pair{2, 2});
        set_bitmap_size(L, 1, ctrl, w, h);
    }

    // Width and Height are the scripts' own and are not touched: bitmap.lua computes them from
    // BitmapWidth, and a number set here would undo a layout.
    return 0;
}

static int bitmap_InternalSetSolidColor(lua_State* L) {
    auto* ctrl = check_control(L);
    if (!ctrl) return 0;
    if (lua_type(L, 2) == LUA_TSTRING) {
        const u32 color = check_color(L, 2);
        // In place of the texture, not under it.
        ctrl->replace_with_solid_color(color);
        // 2x2, as retail makes it (exe 0x004478c0).
        set_bitmap_size(L, 1, ctrl, 2, 2);
    }
    return 0;
}

/// FAF's own: tints the picture and leaves its transparency.
static int bitmap_SetColorMask(lua_State* L) {
    auto* ctrl = check_control(L);
    if (!ctrl) return 0;
    if (lua_type(L, 2) == LUA_TSTRING)
        ctrl->set_color_mask(check_color(L, 2) | 0xff000000u);
    return 0;
}

static int bitmap_SetUV(lua_State* L) {
    auto* ctrl = check_control(L);
    if (!ctrl) return 0;
    f32 u0 = static_cast<f32>(lua_tonumber(L, 2));
    f32 v0 = static_cast<f32>(lua_tonumber(L, 3));
    f32 u1 = static_cast<f32>(lua_tonumber(L, 4));
    f32 v1 = static_cast<f32>(lua_tonumber(L, 5));
    ctrl->set_uv(u0, v0, u1, v1);
    return 0;
}

static int bitmap_SetTiled(lua_State* L) {
    auto* ctrl = check_control(L);
    if (ctrl) ctrl->set_tiled(lua_toboolean(L, 2) != 0);
    return 0;
}

static int bitmap_UseAlphaHitTest(lua_State* L) {
    auto* ctrl = check_control(L);
    if (ctrl) ctrl->set_alpha_hit_test(lua_toboolean(L, 2) != 0);
    return 0;
}

static int bitmap_BitmapWidth(lua_State* L) {
    auto* ctrl = check_control(L);
    lua_pushnumber(L, ctrl ? ctrl->bitmap_width() : 0);
    return 1;
}

static int bitmap_BitmapHeight(lua_State* L) {
    auto* ctrl = check_control(L);
    lua_pushnumber(L, ctrl ? ctrl->bitmap_height() : 0);
    return 1;
}

static int bitmap_SetFrame(lua_State* L) {
    auto* ctrl = check_control(L);
    if (ctrl) {
        // Retail's frame (+0x174) is an index into the frame PATTERN, clamped
        // to its size (EXE 0x7876a0); the picture is textures[pattern[frame]].
        const auto& pattern = ctrl->frame_pattern();
        i32 f = static_cast<i32>(lua_tonumber(L, 2));
        i32 n = pattern.empty() ? ctrl->num_frames()
                                : static_cast<i32>(pattern.size());
        if (n > 0) f = std::max(0, std::min(f, n - 1));
        if (pattern.empty()) {
            ctrl->set_current_frame(f);
        } else {
            ctrl->set_pattern_index(f);
            ctrl->set_current_frame(pattern[f]);
        }
    }
    return 0;
}

static int bitmap_GetFrame(lua_State* L) {
    auto* ctrl = check_control(L);
    lua_pushnumber(L, !ctrl ? 0
                      : ctrl->frame_pattern().empty() ? ctrl->current_frame()
                                                      : ctrl->pattern_index());
    return 1;
}

static int bitmap_GetNumFrames(lua_State* L) {
    // The size of the frame PATTERN (EXE 0x7898d0), not of the texture list.
    auto* ctrl = check_control(L);
    lua_pushnumber(L, !ctrl ? 0
                      : ctrl->frame_pattern().empty()
                          ? ctrl->num_frames()
                          : static_cast<i32>(ctrl->frame_pattern().size()));
    return 1;
}

static int bitmap_SetFrameRate(lua_State* L) {
    auto* ctrl = check_control(L);
    if (ctrl) ctrl->set_frame_rate(static_cast<f32>(lua_tonumber(L, 2)));
    return 0;
}

static int bitmap_SetFramePattern(lua_State* L) {
    auto* ctrl = check_control(L);
    if (!ctrl || !lua_istable(L, 2)) return 0;
    std::vector<i32> pattern;
    int n = luaL_getn(L, 2);
    for (int i = 1; i <= n; i++) {
        lua_rawgeti(L, 2, i);
        pattern.push_back(static_cast<i32>(lua_tonumber(L, -1)));
        lua_pop(L, 1);
    }
    ctrl->set_frame_pattern(std::move(pattern));
    return 0;
}

static int bitmap_SetForwardPattern(lua_State* L) {
    auto* ctrl = check_control(L);
    if (!ctrl || ctrl->num_frames() <= 0) return 0;
    i32 n = ctrl->num_frames();
    std::vector<i32> pat(n);
    for (i32 i = 0; i < n; i++) pat[i] = i;
    ctrl->set_frame_pattern(std::move(pat));
    return 0;
}

static int bitmap_SetBackwardPattern(lua_State* L) {
    auto* ctrl = check_control(L);
    if (!ctrl || ctrl->num_frames() <= 0) return 0;
    i32 n = ctrl->num_frames();
    std::vector<i32> pat(n);
    for (i32 i = 0; i < n; i++) pat[i] = n - 1 - i;
    ctrl->set_frame_pattern(std::move(pat));
    return 0;
}

static int bitmap_SetPingPongPattern(lua_State* L) {
    auto* ctrl = check_control(L);
    if (!ctrl || ctrl->num_frames() <= 0) return 0;
    i32 n = ctrl->num_frames();
    std::vector<i32> pat;
    for (i32 i = 0; i < n; i++) pat.push_back(i);
    for (i32 i = n - 2; i >= 0; i--) pat.push_back(i);
    ctrl->set_frame_pattern(std::move(pat));
    return 0;
}

static int bitmap_SetLoopPingPongPattern(lua_State* L) {
    // PingPong, but over and over.
    bitmap_SetPingPongPattern(L);
    auto* ctrl = check_control(L);
    if (ctrl) ctrl->set_anim_looping(true);
    return 0;
}

static int bitmap_Play(lua_State* L) {
    auto* ctrl = check_control(L);
    if (ctrl) ctrl->set_anim_playing(true);
    return 0;
}

static int bitmap_Stop(lua_State* L) {
    auto* ctrl = check_control(L);
    // Only an animation can be stopped: with one texture or none this neither
    // changes the state nor calls the script (EXE 0x7894b0).
    if (ctrl && ctrl->textures().size() > 1) {
        ctrl->set_anim_playing(false);
        lua_pushstring(L, "OnAnimationStopped");
        lua_gettable(L, 1); // class chain
        if (lua_isfunction(L, -1)) {
            lua_pushvalue(L, 1);
            if (lua_pcall(L, 1, 0, 0) != 0) {
                spdlog::warn("OnAnimationStopped error: {}", lua_tostring(L, -1));
                lua_pop(L, 1);
            }
        } else {
            lua_pop(L, 1);
        }
    }
    return 0;
}

static int bitmap_Loop(lua_State* L) {
    auto* ctrl = check_control(L);
    if (ctrl) ctrl->set_anim_looping(lua_toboolean(L, 2) != 0);
    return 0;
}

static int bitmap_ShareTextures(lua_State* L) {
    auto* ctrl = check_control(L);
    auto* other = check_control(L, 2);
    if (ctrl && other) {
        ctrl->share_visual_from(*other);
        set_bitmap_size(L, 1, ctrl, other->bitmap_width(),
                        other->bitmap_height());
        ctrl->set_texture_border(other->texture_border());
    }
    return 0;
}

const MethodEntry ui_bitmap_methods[] = {
    {"SetNewTexture",           bitmap_SetNewTexture},
    {"InternalSetSolidColor",   bitmap_InternalSetSolidColor},
    {"SetColorMask",            bitmap_SetColorMask},
    {"SetUV",                   bitmap_SetUV},
    {"SetTiled",                bitmap_SetTiled},
    {"UseAlphaHitTest",         bitmap_UseAlphaHitTest},
    {"BitmapWidth",             bitmap_BitmapWidth},
    {"BitmapHeight",            bitmap_BitmapHeight},
    {"SetFrame",                bitmap_SetFrame},
    {"GetFrame",                bitmap_GetFrame},
    {"GetNumFrames",            bitmap_GetNumFrames},
    {"SetFrameRate",            bitmap_SetFrameRate},
    {"SetFramePattern",         bitmap_SetFramePattern},
    {"SetForwardPattern",       bitmap_SetForwardPattern},
    {"SetBackwardPattern",      bitmap_SetBackwardPattern},
    {"SetPingPongPattern",      bitmap_SetPingPongPattern},
    {"SetLoopPingPongPattern",  bitmap_SetLoopPingPongPattern},
    {"Play",                    bitmap_Play},
    {"Stop",                    bitmap_Stop},
    {"Loop",                    bitmap_Loop},
    {"ShareTextures",           bitmap_ShareTextures},
    {nullptr, nullptr},
};

} // namespace osc::lua
