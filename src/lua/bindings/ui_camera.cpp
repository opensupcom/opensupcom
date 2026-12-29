/// What GetCamera() gives the scripts: a table with the camera's name and no pointer, because
/// the scripts keep it longer than a view keeps its camera. Methods that only the films of the
/// campaign use are missing.
#include "lua/bindings/moho_internal.hpp"

#include "renderer/camera.hpp"
#include "renderer/input_handler.hpp"
#include "renderer/renderer.hpp"
#include "ui/world_view.hpp"

#include <cmath>
#include <string_view>

namespace osc::lua {

static constexpr const char* CAMERA_NAME = "__osc_camera_name";
/// Retail's heading of a camera that is not turned (CameraReset, EXE 0x7af65f); our
/// yaw counts from there.
static constexpr f32 NORTH_UP = 3.14159274f;

/// The main camera is there before the first view is, and without one.
static renderer::Camera* camera_named(lua_State* L, std::string_view name) {
    if (const auto* reg = get_ui_registry(L))
        if (auto* view = ui::find_world_view(*reg, name)) return view->camera();
    auto* r = name == "WorldCamera" ? get_renderer(L) : nullptr;
    return r ? &r->camera() : nullptr;
}

void track_selected_units(lua_State* L, const std::string& name) {
    // EXE 0x83a000
    auto* cam = camera_named(L, name);
    const auto* input = get_input_handler(L);
    if (!cam || !input) return;
    const std::vector<u32> units(input->selected().begin(), input->selected().end());
    if (units.empty() || units.front() == cam->followed()) cam->follow_nothing();
    else cam->follow(units);
}

/// The camera a method was called on, or null when its view is gone (or, for
/// the main one, when there is nothing to see it with).
static renderer::Camera* self_camera(lua_State* L) {
    if (!lua_istable(L, 1)) return nullptr;
    lua_pushstring(L, CAMERA_NAME);
    lua_rawget(L, 1);
    const char* name = lua_tostring(L, -1);
    auto* cam = camera_named(L, name ? name : "WorldCamera");
    lua_pop(L, 1);
    return cam;
}

/// GetCamera(name): nil for a name no view was made with (EXE 0x7b2702).
int l_GetCamera(lua_State* L) {
    const std::string name = luaL_checkstring(L, 1);
    if (name != "WorldCamera" && !camera_named(L, name)) {
        lua_pushnil(L);
        return 1;
    }
    lua_newtable(L);
    lua_pushstring(L, CAMERA_NAME);
    lua_pushstring(L, name.c_str());
    lua_rawset(L, -3);

    lua_pushstring(L, "moho");
    lua_rawget(L, LUA_GLOBALSINDEX);
    if (lua_istable(L, -1)) {
        lua_newtable(L); // the metatable
        lua_pushstring(L, "__index");
        lua_pushstring(L, "camera_methods");
        lua_rawget(L, -4);
        lua_rawset(L, -3);
        lua_setmetatable(L, -3);
    }
    lua_pop(L, 1); // moho
    return 1;
}

/// SyncPlayableRect(region): this part of the map is played on (exe 0x008c4649). What stands
/// outside it is hidden. A part that holds nothing of the map is reported and ignored, and the
/// script goes on (0x008acb90).
int l_SyncPlayableRect(lua_State* L) {
    luaL_checktype(L, 1, LUA_TTABLE);
    const auto field = [&](const char* name) {
        lua_pushstring(L, name);
        lua_gettable(L, 1);
        const f32 value = std::trunc(static_cast<f32>(lua_tonumber(L, -1)));
        lua_pop(L, 1);
        return value;
    };
    auto* reg = get_ui_registry(L);
    if (!reg) return 0;
    const ui::UIControlRegistry::PlayableRect rect{field("x0"), field("y0"),
                                                   field("x1"), field("y1")};
    const auto before = reg->playable_rect();
    reg->set_playable_rect(rect);
    // At once: the script resets the minimap's camera next.
    if (!(rect.x0 < rect.x1 && rect.z0 < rect.z1) || !ui::show_playable_rect(*reg)) {
        spdlog::warn("an invalid playable rect was refused: ({}, {}) to ({}, {})",
                     rect.x0, rect.z0, rect.x1, rect.z1);
        reg->set_playable_rect(before);
        ui::show_playable_rect(*reg);
    }
    return 0;
}

/// camera:SaveSettings() -> {Focus=<vector>, Zoom=, Pitch=, Heading=} (EXE 0x7b44f0).
/// Without a camera the same with noughts: FAF's reclaim.lua reads .Zoom unasked.
static int camera_SaveSettings(lua_State* L) {
    const auto* cam = self_camera(L);
    const f32 focus_x = cam ? cam->target_x() : 0.0f;
    const f32 focus_y = cam ? cam->target_y() : 0.0f;
    const f32 focus_z = cam ? cam->target_z() : 0.0f;
    const f32 zoom    = cam ? cam->distance() : 0.0f;
    const f32 pitch   = cam ? cam->pitch()    : 0.0f;
    const f32 heading = cam ? cam->yaw() + NORTH_UP : 0.0f;
    lua_newtable(L);
    lua_pushstring(L, "Focus");
    push_vector3(L, sim::Vector3{focus_x, focus_y, focus_z});
    lua_rawset(L, -3);
    lua_pushstring(L, "Zoom");    lua_pushnumber(L, zoom);    lua_rawset(L, -3);
    lua_pushstring(L, "Pitch");   lua_pushnumber(L, pitch);   lua_rawset(L, -3);
    lua_pushstring(L, "Heading"); lua_pushnumber(L, heading); lua_rawset(L, -3);
    return 1;
}

static f32 number_at(lua_State* L, int table, int i) {
    lua_rawgeti(L, table, i);
    const f32 n = static_cast<f32>(lua_tonumber(L, -1));
    lua_pop(L, 1);
    return n;
}
static f32 number_at(lua_State* L, int table, const char* field) {
    lua_pushstring(L, field);
    lua_rawget(L, table);
    const f32 n = static_cast<f32>(lua_tonumber(L, -1));
    lua_pop(L, 1);
    return n;
}

/// camera:RestoreSettings(settings): there at once, and then the camera turns and
/// tilts back to what it is at that zoom (EXE 0x7b46e0).
static int camera_RestoreSettings(lua_State* L) {
    auto* cam = self_camera(L);
    if (!cam || !lua_istable(L, 2)) return 0;
    lua_pushstring(L, "Focus");
    lua_rawget(L, 2);
    if (lua_istable(L, -1)) {
        const int focus = lua_gettop(L);
        cam->target_manual(number_at(L, focus, 1), number_at(L, focus, 3), number_at(L, 2, "Heading") - NORTH_UP,
                           number_at(L, 2, "Pitch"), number_at(L, 2, "Zoom"));
        cam->revert_rotation();
    }
    return 0;
}

/// camera:MoveTo(position, {heading, pitch, roll}, zoom, seconds) (DLL 0x10374930) and
/// camera:SnapTo(position, {heading, pitch, roll}, zoom), at once (0x10374740).
static int camera_MoveTo(lua_State* L) {
    luaL_checktype(L, 2, LUA_TTABLE);
    luaL_checktype(L, 3, LUA_TTABLE);
    const f32 zoom = static_cast<f32>(luaL_checknumber(L, 4)), seconds = static_cast<f32>(lua_tonumber(L, 5));
    if (auto* cam = self_camera(L))
        cam->target_manual(number_at(L, 2, 1), number_at(L, 2, 3), number_at(L, 3, 1) - NORTH_UP,
                           number_at(L, 3, 2), zoom, seconds);
    return 0;
}

/// camera:SetZoom(zoom, seconds): the pitch stays what it is (DLL 0x10375680).
static int camera_SetZoom(lua_State* L) {
    const f32 zoom = static_cast<f32>(luaL_checknumber(L, 2));
    if (auto* cam = self_camera(L)) cam->zoom_to(zoom, static_cast<f32>(lua_tonumber(L, 3)));
    return 0;
}

/// camera:GetFocusPosition(): the ground looked at (DLL 0x10375c00).
static int camera_GetFocusPosition(lua_State* L) {
    const auto* cam = self_camera(L);
    push_vector3(L, cam ? sim::Vector3{cam->target_x(), cam->target_y(), cam->target_z()} : sim::Vector3{});
    return 1;
}

static int camera_HoldRotation(lua_State* L) {
    if (auto* cam = self_camera(L)) cam->hold_rotation();
    return 0;
}

static int camera_GetZoom(lua_State* L) {
    const auto* cam = self_camera(L);
    lua_pushnumber(L, cam ? cam->distance() : 300);
    return 1;
}

static int camera_RevertRotation(lua_State* L) {
    if (auto* cam = self_camera(L)) cam->revert_rotation();
    return 0;
}

/// camera:GetTargetZoom(): where the zoom is on its way to (EXE 0x7b49e0).
static int camera_GetTargetZoom(lua_State* L) {
    const auto* cam = self_camera(L);
    lua_pushnumber(L, cam ? cam->target_distance() : 300);
    return 1;
}

/// camera:SetTargetZoom(zoom) (EXE 0x7b3f40)
static int camera_SetTargetZoom(lua_State* L) {
    const f32 zoom = static_cast<f32>(luaL_checknumber(L, 2));
    if (auto* cam = self_camera(L)) cam->set_target_distance(zoom);
    return 0;
}

/// camera:GetMinZoom(): cam_NearZoom, for every camera (EXE 0x7b4c60).
static int camera_GetMinZoom(lua_State* L) {
    lua_pushnumber(L, renderer::Camera::CAM_NEAR_ZOOM);
    return 1;
}

/// camera:GetMaxZoom() (EXE 0x7b4b20)
static int camera_GetMaxZoom(lua_State* L) {
    const auto* cam = self_camera(L);
    lua_pushnumber(L, cam ? cam->max_zoom() : 1000);
    return 1;
}

/// camera:SetMaxZoomMult(mult) (EXE 0x7b4d30). Both games set 1.4 on the main one.
static int camera_SetMaxZoomMult(lua_State* L) {
    const f32 mult = static_cast<f32>(luaL_checknumber(L, 2));
    if (auto* cam = self_camera(L)) cam->set_max_zoom_mult(mult);
    return 0;
}

/// camera:MoveToRegion(rect, [seconds]): all of it (DLL 0x10374430).
static int camera_MoveToRegion(lua_State* L) {
    luaL_checktype(L, 2, LUA_TTABLE);
    if (auto* cam = self_camera(L))
        cam->target_box(number_at(L, 2, "x0"), number_at(L, 2, "y0"), number_at(L, 2, "x1"), number_at(L, 2, "y1"),
                        static_cast<f32>(lua_tonumber(L, 3)));
    return 0;
}

/// camera:Reset(): the whole map (EXE 0x7b2f40)
static int camera_Reset(lua_State* L) {
    if (auto* cam = self_camera(L)) cam->reset();
    return 0;
}

const MethodEntry camera_methods[] = {
    {"SaveSettings",    camera_SaveSettings},
    {"RestoreSettings", camera_RestoreSettings},
    {"SetZoom",         camera_SetZoom},
    {"GetZoom",         camera_GetZoom},
    {"RevertRotation",  camera_RevertRotation},
    {"GetTargetZoom",   camera_GetTargetZoom},
    {"SetTargetZoom",   camera_SetTargetZoom},
    {"GetMinZoom",      camera_GetMinZoom},
    {"GetMaxZoom",      camera_GetMaxZoom},
    {"SetMaxZoomMult",  camera_SetMaxZoomMult},
    {"MoveToRegion",    camera_MoveToRegion},
    {"MoveTo",          camera_MoveTo},
    {"SnapTo",          camera_MoveTo},
    {"GetFocusPosition", camera_GetFocusPosition},
    {"HoldRotation",    camera_HoldRotation},
    {"Reset",           camera_Reset},
    {nullptr, nullptr},
};

} // namespace osc::lua
