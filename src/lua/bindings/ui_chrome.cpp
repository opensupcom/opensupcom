/// Borders, dragging, the mouse cursor, films, the lobby's map preview and the histogram. Also
/// the capture of all input by one control, which windows use.
#include "lua/bindings/moho_internal.hpp"

#include <string_view>

#include "ui/ui_control.hpp"
#include "ui/ui_dispatch.hpp"
#include "renderer/renderer.hpp"
#include "video/video_decoder.hpp"
#include "map/scmap_parser.hpp"
#include "renderer/terrain_preview.hpp"
#include "lua/moho_bindings.hpp"
#include "lua/string_bindings.hpp"
#include "lua/lua_state.hpp"
#include "vfs/virtual_file_system.hpp"

namespace osc::lua {

static int border_SetNewTextures(lua_State* L) {
    auto* ctrl = check_control(L);
    if (!ctrl) return 0;
    if (lua_type(L, 2) == LUA_TSTRING)
        ctrl->set_border_tex_vert(lua_tostring(L, 2));
    if (lua_type(L, 3) == LUA_TSTRING)
        ctrl->set_border_tex_horiz(lua_tostring(L, 3));
    if (lua_type(L, 4) == LUA_TSTRING)
        ctrl->set_border_tex_ul(lua_tostring(L, 4));
    if (lua_type(L, 5) == LUA_TSTRING)
        ctrl->set_border_tex_ur(lua_tostring(L, 5));
    if (lua_type(L, 6) == LUA_TSTRING)
        ctrl->set_border_tex_ll(lua_tostring(L, 6));
    if (lua_type(L, 7) == LUA_TSTRING)
        ctrl->set_border_tex_lr(lua_tostring(L, 7));

    // As wide as the picture of the sides and as high as that of the top and bottom
    // (EXE 0x78c2f0), each when that picture is given.
    if (lua_type(L, 2) == LUA_TSTRING)
        if (const auto size = picture_dimensions(L, lua_tostring(L, 2), ui::kPictureBorder))
            set_lazyvar_value(L, 1, "BorderWidth", static_cast<f32>(size->first));
    if (lua_type(L, 3) == LUA_TSTRING)
        if (const auto size = picture_dimensions(L, lua_tostring(L, 3), ui::kPictureBorder))
            set_lazyvar_value(L, 1, "BorderHeight", static_cast<f32>(size->second));
    return 0;
}

static int border_SetSolidColor(lua_State* L) {
    auto* ctrl = check_control(L);
    if (!ctrl) return 0;
    if (lua_type(L, 2) == LUA_TSTRING) {
        u32 color = check_color(L, 2);
        ctrl->set_border_solid_color(color);
        ctrl->set_has_border_solid_color(true);
    }
    return 0;
}

const MethodEntry ui_border_methods[] = {
    {"SetNewTextures", border_SetNewTextures},
    {"SetSolidColor",  border_SetSolidColor},
    {nullptr, nullptr},
};

int l_InternalCreateBorder(lua_State* L) {
    auto* reg = get_ui_registry(L);
    if (!reg) return luaL_error(L, "InternalCreateBorder: no UIControlRegistry");
    if (!lua_istable(L, 1))
        return luaL_error(L, "InternalCreateBorder: arg 1 must be self table");

    u32 id = reg->create();
    auto* ctrl = reg->get(id);
    if (!ctrl) return luaL_error(L, "InternalCreateBorder: failed to create control");

    lua_pushvalue(L, 1);
    int ref = luaL_ref(L, LUA_REGISTRYINDEX);
    ctrl->set_lua_table_ref(ref);

    lua_pushstring(L, "_c_object");
    lua_pushlightuserdata(L, ctrl);
    lua_rawset(L, 1);

    if (lua_istable(L, 2)) {
        auto* parent = check_control(L, 2);
        if (parent) ctrl->set_parent(parent);
    }

    create_lazyvar(L, 1, "Left");
    create_lazyvar(L, 1, "Top");
    create_lazyvar(L, 1, "Right");
    create_lazyvar(L, 1, "Bottom");
    create_lazyvar(L, 1, "Width");
    create_lazyvar(L, 1, "Height");
    create_lazyvar(L, 1, "Depth");
    create_lazyvar(L, 1, "BorderWidth");
    create_lazyvar(L, 1, "BorderHeight");

    call_on_init(L, 1, "InternalCreateBorder");

    spdlog::debug("InternalCreateBorder: control #{}", id);
    return 0;
}

static int dragger_Destroy(lua_State* L) {
    auto* ctrl = check_control(L);
    if (!ctrl) return 0;
    ctrl->mark_destroyed();
    return 0;
}

const MethodEntry ui_dragger_methods[] = {
    {"Destroy", dragger_Destroy},
    {nullptr, nullptr},
};

int l_InternalCreateDragger(lua_State* L) {
    auto* reg = get_ui_registry(L);
    if (!reg) return luaL_error(L, "InternalCreateDragger: no UIControlRegistry");
    if (!lua_istable(L, 1))
        return luaL_error(L, "InternalCreateDragger: arg 1 must be self table");

    u32 id = reg->create();
    auto* ctrl = reg->get(id);
    if (!ctrl) return luaL_error(L, "InternalCreateDragger: failed to create control");

    lua_pushvalue(L, 1);
    int ref = luaL_ref(L, LUA_REGISTRYINDEX);
    ctrl->set_lua_table_ref(ref);

    lua_pushstring(L, "_c_object");
    lua_pushlightuserdata(L, ctrl);
    lua_rawset(L, 1);

    spdlog::debug("InternalCreateDragger: control #{}", id);
    return 0;
}

/// The mouse button a script names to PostDragger, as `event.KeyCode` has it:
/// 1, 2, 3, the toolkit's 301, 302, 304, or the enum's name (EXE 0x7958dd to
/// 0x7959ec).
static int dragger_button(lua_State* L, int idx) {
    int key = 0;
    if (lua_type(L, idx) == LUA_TNUMBER) {
        key = static_cast<int>(lua_tonumber(L, idx));
    } else if (lua_type(L, idx) == LUA_TSTRING) {
        std::string_view name = lua_tostring(L, idx);
        if (name.substr(0, 5) == "MKEY_") name.remove_prefix(5);
        if (name == "LBUTTON") key = 301;
        else if (name == "RBUTTON") key = 302;
        else if (name == "MBUTTON") key = 304;
    }
    switch (key) {
    case 1: case 301: return 1;
    case 2: case 304: return 2;
    case 3: case 302: return 3;
    default:
        return luaL_error(L, "PostDragger knows the keys LBUTTON, MBUTTON "
                             "and RBUTTON only");
    }
}

/// PostDragger(originFrame, keycode, dragger): until that mouse button is released, all mouse
/// input goes to the dragger's OnMove, OnRelease and OnCancel; nil cancels the present one.
/// ui_dispatch.cpp reads the three registry keys written here. When the origin frame goes, the
/// drag is cancelled.
int l_PostDragger(lua_State* L) {
    const int button = dragger_button(L, 2);

    // nil cancels the present one.
    if (lua_isnil(L, 3)) {
        lua_pushstring(L, "__osc_active_dragger");
        lua_rawget(L, LUA_REGISTRYINDEX);
        if (lua_istable(L, -1)) {
            lua_pushstring(L, "OnCancel");
            lua_gettable(L, -2); // class chain: a subclass owns its handlers
            if (lua_isfunction(L, -1)) {
                lua_pushvalue(L, -2); // dragger self
                if (lua_pcall(L, 1, 0, 0) != 0) {
                    spdlog::warn("PostDragger(nil) OnCancel error: {}",
                                 lua_tostring(L, -1));
                    lua_pop(L, 1);
                }
            } else {
                lua_pop(L, 1);
            }
        }
        lua_pop(L, 1); // dragger table / nil
        lua_pushstring(L, "__osc_active_dragger");
        lua_pushnil(L);
        lua_rawset(L, LUA_REGISTRYINDEX);
        return 0;
    }
    if (!lua_istable(L, 3)) return 0;

    lua_pushstring(L, "__osc_active_dragger");
    lua_pushvalue(L, 3);
    lua_rawset(L, LUA_REGISTRYINDEX);

    // Only the release of this button ends it.
    lua_pushstring(L, "__osc_dragger_keycode");
    lua_pushnumber(L, button);
    lua_rawset(L, LUA_REGISTRYINDEX);

    // -1 without one. By its id, since the frame may go.
    int origin_id = -1;
    if (lua_istable(L, 1)) {
        if (auto* frame = check_control(L, 1))
            origin_id = static_cast<int>(frame->control_id());
    }
    lua_pushstring(L, "__osc_dragger_origin_id");
    lua_pushnumber(L, origin_id);
    lua_rawset(L, LUA_REGISTRYINDEX);
    return 0;
}

/// While something has the capture, all input goes to the control that took it last and those
/// below that.
int l_AddInputCapture(lua_State* L) {
    auto* reg = get_ui_registry(L);
    auto* ctrl = check_control(L, 1);
    if (reg && ctrl) reg->push_input_capture(ctrl);
    return 0;
}

/// Its latest entry.
int l_RemoveInputCapture(lua_State* L) {
    auto* reg = get_ui_registry(L);
    auto* ctrl = check_control(L, 1);
    if (reg && ctrl) reg->remove_input_capture(ctrl);
    return 0;
}

/// GetInputCapture() — the control that has the capture; nil without one.
int l_GetInputCapture(lua_State* L) {
    auto* reg = get_ui_registry(L);
    ui::UIControl* top = reg ? reg->input_capture_top() : nullptr;
    if (top && top->lua_table_ref() >= 0) {
        lua_rawgeti(L, LUA_REGISTRYINDEX, top->lua_table_ref());
    } else {
        lua_pushnil(L);
    }
    return 1;
}

/// AnyInputCapture() — whether the capture stack has an entry.
int l_AnyInputCapture(lua_State* L) {
    auto* reg = get_ui_registry(L);
    lua_pushboolean(L, reg && reg->any_input_capture());
    return 1;
}

static int cursor_SetNewTexture(lua_State* L) {
    auto* ctrl = check_control(L);
    if (!ctrl) return 0;
    if (lua_type(L, 2) == LUA_TSTRING) {
        std::string path = lua_tostring(L, 2);
        ctrl->set_cursor_texture(path);
        // An arrow is no part of the interface to the engine, and has no border.
        const auto [w, h] = picture_dimensions(L, path, 0).value_or(std::pair{0, 0});
        ctrl->set_bitmap_width(w);
        ctrl->set_bitmap_height(h);
    }
    f32 hx = lua_isnumber(L, 3) ? static_cast<f32>(lua_tonumber(L, 3)) : 0.0f;
    f32 hy = lua_isnumber(L, 4) ? static_cast<f32>(lua_tonumber(L, 4)) : 0.0f;
    ctrl->set_cursor_hotspot(hx, hy);
    return 0;
}

static int cursor_SetDefaultTexture(lua_State* L) {
    auto* ctrl = check_control(L);
    if (!ctrl) return 0;
    if (lua_type(L, 2) == LUA_TSTRING)
        ctrl->set_cursor_default_texture(lua_tostring(L, 2));
    f32 hx = lua_isnumber(L, 3) ? static_cast<f32>(lua_tonumber(L, 3)) : 0.0f;
    f32 hy = lua_isnumber(L, 4) ? static_cast<f32>(lua_tonumber(L, 4)) : 0.0f;
    ctrl->set_cursor_default_hotspot(hx, hy);
    return 0;
}

static int cursor_ResetToDefault(lua_State* L) {
    auto* ctrl = check_control(L);
    if (!ctrl) return 0;
    ctrl->set_cursor_texture(ctrl->cursor_default_texture());
    ctrl->set_cursor_hotspot(ctrl->cursor_default_hotspot_x(),
                              ctrl->cursor_default_hotspot_y());
    return 0;
}

static int cursor_Show(lua_State* L) {
    auto* ctrl = check_control(L);
    if (!ctrl) return 0;
    ctrl->set_cursor_visible(true);
    return 0;
}

static int cursor_Hide(lua_State* L) {
    auto* ctrl = check_control(L);
    if (!ctrl) return 0;
    ctrl->set_cursor_visible(false);
    return 0;
}

const MethodEntry ui_cursor_methods[] = {
    {"SetNewTexture",     cursor_SetNewTexture},
    {"SetDefaultTexture", cursor_SetDefaultTexture},
    {"ResetToDefault",    cursor_ResetToDefault},
    {"Show",              cursor_Show},
    {"Hide",              cursor_Hide},
    {nullptr, nullptr},
};

int l_c_CreateCursor(lua_State* L) {
    auto* reg = get_ui_registry(L);
    if (!reg) return luaL_error(L, "_c_CreateCursor: no UIControlRegistry");
    if (!lua_istable(L, 1))
        return luaL_error(L, "_c_CreateCursor: arg 1 must be self table");

    u32 id = reg->create();
    auto* ctrl = reg->get(id);
    if (!ctrl) return luaL_error(L, "_c_CreateCursor: failed to create control");

    lua_pushvalue(L, 1);
    int ref = luaL_ref(L, LUA_REGISTRYINDEX);
    ctrl->set_lua_table_ref(ref);

    lua_pushstring(L, "_c_object");
    lua_pushlightuserdata(L, ctrl);
    lua_rawset(L, 1);

    spdlog::debug("_c_CreateCursor: control #{}", id);
    return 0;
}

/// InternalSet(filename) -> bool (exe 0x007a6570). Ours is true for a film that is missing or
/// damaged as well: it ends when it starts. Otherwise the campaign's screen would wait for it
/// for ever.
static int movie_InternalSet(lua_State* L) {
    auto* ctrl = check_control(L);
    if (!ctrl) return 0;
    const char* path = lua_type(L, 2) == LUA_TSTRING ? lua_tostring(L, 2) : nullptr;
    if (!path) { lua_pushboolean(L, 0); return 1; }
    ctrl->set_movie_filename(path);
    ctrl->set_video_decoder(nullptr);
    ctrl->set_movie_loaded(false);

    auto* vfs = lua::LuaState::get_vfs(L);
    if (vfs) {
        // The .mpg beside it first.
        std::string mpg_path(path);
        auto dot = mpg_path.rfind('.');
        if (dot != std::string::npos)
            mpg_path = mpg_path.substr(0, dot) + ".mpg";

        auto data = vfs->read_file(mpg_path);
        if (!data) data = vfs->read_file(path);

        if (data) {
            auto dec = std::make_unique<osc::video::VideoDecoder>();
            if (dec->open_file(reinterpret_cast<const osc::u8*>(data->data()), data->size())) {
                spdlog::info("MovieControl: opened '{}' ({}x{})",
                             path, dec->width(), dec->height());
                ctrl->set_video_decoder(std::move(dec));
            } else {
                spdlog::warn("MovieControl: failed to decode '{}'", path);
            }
        } else {
            spdlog::warn("MovieControl: file not found '{}'", path);
        }
        ctrl->set_movie_loaded(true);
    }
    // Lazy variables, as a bitmap's size (exe 0x007a646a): movie.lua asks for them without `self`, and
    // what is laid out by them follows.
    const auto* film = ctrl->video_decoder();
    set_lazyvar_value(L, 1, "MovieWidth", film ? static_cast<f32>(film->width()) : 0.0f);
    set_lazyvar_value(L, 1, "MovieHeight", film ? static_cast<f32>(film->height()) : 0.0f);
    lua_pushboolean(L, ctrl->movie_loaded() ? 1 : 0);
    return 1;
}

static int movie_IsLoaded(lua_State* L) {
    auto* ctrl = check_control(L);
    lua_pushboolean(L, ctrl ? ctrl->movie_loaded() : 0);
    return 1;
}

static int movie_Play(lua_State* L) {
    auto* ctrl = check_control(L);
    if (ctrl) {
        ctrl->set_movie_playing(true);
        if (ctrl->video_decoder() && ctrl->video_decoder()->is_open()) {
            ctrl->video_decoder()->decode_next_frame();
            ctrl->set_video_needs_upload(true);
        }
    }
    return 0;
}

static int movie_Stop(lua_State* L) {
    auto* ctrl = check_control(L);
    if (ctrl) ctrl->set_movie_playing(false);
    return 0;
}

static int movie_Loop(lua_State* L) {
    auto* ctrl = check_control(L);
    if (ctrl) {
        bool loop = lua_toboolean(L, 2) != 0;
        ctrl->set_movie_looping(loop);
        if (ctrl->video_decoder())
            ctrl->video_decoder()->set_loop(loop);
    }
    return 0;
}

static int movie_GetFrameRate(lua_State* L) {
    auto* ctrl = check_control(L);
    if (ctrl && ctrl->video_decoder() && ctrl->video_decoder()->is_open())
        lua_pushnumber(L, ctrl->video_decoder()->framerate());
    else
        lua_pushnumber(L, 30.0);
    return 1;
}

static int movie_GetNumFrames(lua_State* L) {
    auto* ctrl = check_control(L);
    if (ctrl && ctrl->video_decoder() && ctrl->video_decoder()->is_open())
        lua_pushnumber(L, ctrl->video_decoder()->total_frames());
    else
        lua_pushnumber(L, 0);
    return 1;
}

static int movie_MovieWidth(lua_State* L) {
    auto* ctrl = check_control(L);
    lua_pushnumber(L, (ctrl && ctrl->video_decoder())
                          ? ctrl->video_decoder()->width()
                          : 0);
    return 1;
}

static int movie_MovieHeight(lua_State* L) {
    auto* ctrl = check_control(L);
    lua_pushnumber(L, (ctrl && ctrl->video_decoder())
                          ? ctrl->video_decoder()->height()
                          : 0);
    return 1;
}

const MethodEntry ui_movie_methods[] = {
    {"InternalSet",  movie_InternalSet},
    {"IsLoaded",     movie_IsLoaded},
    {"Play",         movie_Play},
    {"Stop",         movie_Stop},
    {"Loop",         movie_Loop},
    {"GetFrameRate", movie_GetFrameRate},
    {"GetNumFrames", movie_GetNumFrames},
    {"MovieWidth",   movie_MovieWidth},
    {"MovieHeight",  movie_MovieHeight},
    {nullptr, nullptr},
};

int l_InternalCreateMovie(lua_State* L) {
    auto* reg = get_ui_registry(L);
    if (!reg) return luaL_error(L, "InternalCreateMovie: no UIControlRegistry");
    if (!lua_istable(L, 1))
        return luaL_error(L, "InternalCreateMovie: arg 1 must be self table");

    u32 id = reg->create();
    auto* ctrl = reg->get(id);
    if (!ctrl) return luaL_error(L, "InternalCreateMovie: failed to create control");

    lua_pushvalue(L, 1);
    int ref = luaL_ref(L, LUA_REGISTRYINDEX);
    ctrl->set_lua_table_ref(ref);

    lua_pushstring(L, "_c_object");
    lua_pushlightuserdata(L, ctrl);
    lua_rawset(L, 1);

    if (lua_istable(L, 2)) {
        auto* parent = check_control(L, 2);
        if (parent) ctrl->set_parent(parent);
    }

    create_lazyvar(L, 1, "Left");
    create_lazyvar(L, 1, "Top");
    create_lazyvar(L, 1, "Right");
    create_lazyvar(L, 1, "Bottom");
    create_lazyvar(L, 1, "Width");
    create_lazyvar(L, 1, "Height");
    create_lazyvar(L, 1, "Depth");
    create_lazyvar(L, 1, "MovieWidth");
    create_lazyvar(L, 1, "MovieHeight");

    // A film must not take the mouse from the controls above it.
    ctrl->set_hit_test_disabled(true);

    call_on_init(L, 1, "InternalCreateMovie");

    spdlog::debug("InternalCreateMovie: control #{}", id);
    return 0;
}

static int mappreview_SetTexture(lua_State* L) {
    auto* ctrl = check_control(L);
    if (!ctrl) { lua_pushboolean(L, 0); return 1; }
    const char* path = luaL_checkstring(L, 2);

    // False for one that nobody can read as well: the scripts of both games then
    // ask for the picture in the map itself.
    if (!picture_is_readable(L, path)) {
        lua_pushboolean(L, 0);
        return 1;
    }

    ctrl->set_texture_path(path);
    ctrl->set_has_solid_color(false);
    lua_pushboolean(L, 1);
    return 1;
}

static int mappreview_SetTextureFromMap(lua_State* L) {
    auto* ctrl = check_control(L);
    if (!ctrl) return 0;
    const char* scmap_path = luaL_checkstring(L, 2);

    auto* vfs = lua::LuaState::get_vfs(L);
    if (!vfs) return 0;

    auto file_data = vfs->read_file(scmap_path);
    if (!file_data || file_data->empty()) {
        spdlog::warn("MapPreview: SCMAP not found '{}'", scmap_path);
        return 0;
    }

    // The picture that the map file holds.
    auto parse_result = osc::map::parse_scmap(
        std::vector<u8>(file_data->begin(), file_data->end()));
    if (!parse_result) {
        spdlog::warn("MapPreview: SCMAP parse failed: {}", parse_result.error().message);
        return 0;
    }
    auto& scmap = parse_result.value();

    std::string tex_key = std::string("__osc_mappreview_") + scmap_path;

    auto* r = get_renderer(L);

    // Try embedded preview DDS first
    if (!scmap.preview_dds.empty() && r) {
        auto* gpu_tex = r->texture_cache().get_raw(tex_key, scmap.preview_dds);
        if (gpu_tex) {
            ctrl->set_texture_path(tex_key);
            ctrl->set_has_solid_color(false);
            spdlog::info("MapPreview: loaded SCMAP preview DDS for '{}'", scmap_path);
            return 0;
        }
    }

    // Without one, a picture of the heights.
    if (!scmap.heightmap.empty() && r) {
        auto pixels = ::osc::renderer::generate_terrain_preview(
            scmap.heightmap.data(), scmap.map_width, scmap.map_height,
            scmap.height_scale, scmap.water_elevation, scmap.has_water, 512);

        auto* gpu_tex = r->texture_cache().upload_rgba(
            tex_key, pixels.data(), 512, 512);
        if (gpu_tex) {
            ctrl->set_texture_path(tex_key);
            ctrl->set_has_solid_color(false);
            spdlog::info("MapPreview: generated heightmap preview for '{}'", scmap_path);
        }
    }

    return 0;
}

static int mappreview_ClearTexture(lua_State* L) {
    auto* ctrl = check_control(L);
    if (ctrl) ctrl->set_texture_path("");
    return 0;
}

const MethodEntry ui_map_preview_methods[] = {
    {"SetTexture",        mappreview_SetTexture},
    {"SetTextureFromMap", mappreview_SetTextureFromMap},
    {"ClearTexture",      mappreview_ClearTexture},
    {nullptr, nullptr},
};

int l_InternalCreateMapPreview(lua_State* L) {
    auto* reg = get_ui_registry(L);
    if (!reg) return luaL_error(L, "InternalCreateMapPreview: no UIControlRegistry");
    if (!lua_istable(L, 1))
        return luaL_error(L, "InternalCreateMapPreview: self must be a table");

    u32 id = reg->create();
    auto* ctrl = reg->get(id);
    if (!ctrl) return luaL_error(L, "InternalCreateMapPreview: failed to create control");

    lua_pushvalue(L, 1);
    int ref = luaL_ref(L, LUA_REGISTRYINDEX);
    ctrl->set_lua_table_ref(ref);

    lua_pushstring(L, "_c_object");
    lua_pushlightuserdata(L, ctrl);
    lua_rawset(L, 1);

    if (lua_istable(L, 2)) {
        auto* parent = check_control(L, 2);
        if (parent) ctrl->set_parent(parent);
    }

    create_lazyvar(L, 1, "Left");
    create_lazyvar(L, 1, "Top");
    create_lazyvar(L, 1, "Right");
    create_lazyvar(L, 1, "Bottom");
    create_lazyvar(L, 1, "Width");
    create_lazyvar(L, 1, "Height");
    create_lazyvar(L, 1, "Depth");

    call_on_init(L, 1, "MapPreview");

    spdlog::debug("MapPreview: control #{}", id);
    return 0;
}

static int histogram_SetData(lua_State* L) {
    (void)L;
    return 0; // no-op
}

static int histogram_SetXIncrement(lua_State* L) {
    (void)L;
    return 0;
}

static int histogram_SetYIncrement(lua_State* L) {
    (void)L;
    return 0;
}

const MethodEntry ui_histogram_methods[] = {
    {"SetData",       histogram_SetData},
    {"SetXIncrement", histogram_SetXIncrement},
    {"SetYIncrement", histogram_SetYIncrement},
    {nullptr, nullptr},
};

int l_InternalCreateHistogram(lua_State* L) {
    auto* reg = get_ui_registry(L);
    if (!reg) return luaL_error(L, "InternalCreateHistogram: no UIControlRegistry");
    if (!lua_istable(L, 1))
        return luaL_error(L, "InternalCreateHistogram: arg 1 must be self table");

    u32 id = reg->create();
    auto* ctrl = reg->get(id);
    if (!ctrl) return luaL_error(L, "InternalCreateHistogram: failed to create control");

    lua_pushvalue(L, 1);
    int ref = luaL_ref(L, LUA_REGISTRYINDEX);
    ctrl->set_lua_table_ref(ref);

    lua_pushstring(L, "_c_object");
    lua_pushlightuserdata(L, ctrl);
    lua_rawset(L, 1);

    if (lua_istable(L, 2)) {
        auto* parent = check_control(L, 2);
        if (parent) ctrl->set_parent(parent);
    }

    create_lazyvar(L, 1, "Left");
    create_lazyvar(L, 1, "Top");
    create_lazyvar(L, 1, "Right");
    create_lazyvar(L, 1, "Bottom");
    create_lazyvar(L, 1, "Width");
    create_lazyvar(L, 1, "Height");
    create_lazyvar(L, 1, "Depth");

    call_on_init(L, 1, "InternalCreateHistogram");

    spdlog::debug("InternalCreateHistogram: control #{}", id);
    return 0;
}

} // namespace osc::lua
