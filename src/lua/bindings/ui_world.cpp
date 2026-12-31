/// The parts of the interface that show the world: the view itself, meshes in it, and the
/// object that the scripts build the game's interface with.
#include "lua/bindings/moho_internal.hpp"

#include "ui/ui_control.hpp"
#include "ui/world_view.hpp"
#include "ui/wld_ui_provider.hpp"
#include "ui/ui_dispatch.hpp"
#include "ui/command_mode.hpp"
#include "renderer/renderer.hpp"
#include "ui/input_handler.hpp"
#include "sim/sim_state.hpp"
#include "sim/unit.hpp"
#include "sim/entity_registry.hpp"
#include "lua/moho_bindings.hpp"
#include "lua/string_bindings.hpp"
#include "lua/lua_state.hpp"

#include <array>
#include <limits>
#include <vector>

namespace osc::lua {

// WorldMesh (exe 0x00871710..0x00873240). The renderer draws what is set here.
// ====================================================================

static ui::WorldMesh* check_world_mesh(lua_State* L) {
    auto* ctrl = check_control(L);
    return ctrl ? ctrl->world_mesh() : nullptr;
}

/// `count` numbers from the array part of the table at `idx`; those that are not
/// there stay as they are.
static void read_numbers(lua_State* L, int idx, f32* out, int count) {
    if (!lua_istable(L, idx)) return;
    for (int i = 0; i < count; ++i) {
        lua_pushnumber(L, i + 1);
        lua_gettable(L, idx);
        if (lua_isnumber(L, -1)) out[i] = static_cast<f32>(lua_tonumber(L, -1));
        lua_pop(L, 1);
    }
}

static int worldmesh_Destroy(lua_State* L) {
    auto* ctrl = check_control(L);
    if (ctrl) ctrl->mark_destroyed();
    return 0;
}

static int worldmesh_SetMesh(lua_State* L) {
    auto* mesh = check_world_mesh(L);
    if (!mesh || !lua_istable(L, 2)) return 0;
    const auto text = [&](const char* key, std::string& out) {
        lua_pushstring(L, key);
        lua_gettable(L, 2);
        out = lua_isstring(L, -1) ? lua_tostring(L, -1) : "";
        lua_pop(L, 1);
    };
    const auto number = [&](const char* key, f32& out, f32 otherwise) {
        lua_pushstring(L, key);
        lua_gettable(L, 2);
        out = lua_isnumber(L, -1) ? static_cast<f32>(lua_tonumber(L, -1)) : otherwise;
        lua_pop(L, 1);
    };
    text("BlueprintID", mesh->blueprint_id);
    text("MeshName", mesh->mesh_name);
    text("TextureName", mesh->texture_name);
    text("ShaderName", mesh->shader_name);
    number("UniformScale", mesh->uniform_scale, 1.0f);
    number("LODCutoff", mesh->lod_cutoff, 1000.0f);
    mesh->born = -1.0f;
    return 0;
}

static int worldmesh_SetStance(lua_State* L) {
    if (auto* mesh = check_world_mesh(L)) {
        read_numbers(L, 2, mesh->position.data(), 3);
        read_numbers(L, 3, mesh->orientation.data(), 4);
    }
    return 0;
}

static int worldmesh_SetHidden(lua_State* L) {
    if (auto* mesh = check_world_mesh(L)) mesh->hidden = lua_toboolean(L, 2) != 0;
    return 0;
}

static int worldmesh_IsHidden(lua_State* L) {
    const auto* mesh = check_world_mesh(L);
    lua_pushboolean(L, mesh ? mesh->hidden : 1);
    return 1;
}

/// The team colour. No shipped script sets it on a mesh, and it is not drawn.
static int worldmesh_SetColor(lua_State* /*L*/) { return 0; }

static int worldmesh_SetScale(lua_State* L) {
    if (auto* mesh = check_world_mesh(L)) read_numbers(L, 2, mesh->scale.data(), 3);
    return 0;
}

template <f32 ui::WorldMesh::*Parameter>
static int worldmesh_SetParameter(lua_State* L) {
    if (auto* mesh = check_world_mesh(L); mesh && lua_isnumber(L, 2))
        mesh->*Parameter = static_cast<f32>(lua_tonumber(L, 2));
    return 0;
}

static int worldmesh_GetInterpolatedPosition(lua_State* L) {
    const auto* mesh = check_world_mesh(L);
    lua_newtable(L);
    for (int i = 0; i < 3; ++i) {
        lua_pushnumber(L, mesh ? mesh->position[static_cast<size_t>(i)] : 0.0f);
        lua_rawseti(L, -2, i + 1);
    }
    return 1;
}

static int worldmesh_GetInterpolatedAlignedBox(lua_State* L) {
    return worldmesh_GetInterpolatedPosition(L);
}

static int worldmesh_GetInterpolatedOrientedBox(lua_State* L) {
    return worldmesh_GetInterpolatedPosition(L);
}

static int worldmesh_GetInterpolatedScroll(lua_State* L) {
    return worldmesh_GetInterpolatedPosition(L);
}

static int worldmesh_GetInterpolatedSphere(lua_State* L) {
    return worldmesh_GetInterpolatedPosition(L);
}

const MethodEntry ui_world_mesh_methods[] = {
    {"Destroy",                       worldmesh_Destroy},
    {"SetMesh",                       worldmesh_SetMesh},
    {"SetStance",                     worldmesh_SetStance},
    {"SetHidden",                     worldmesh_SetHidden},
    {"IsHidden",                      worldmesh_IsHidden},
    {"SetColor",                      worldmesh_SetColor},
    {"SetScale",                      worldmesh_SetScale},
    {"SetAuxiliaryParameter",         worldmesh_SetParameter<&ui::WorldMesh::auxiliary>},
    {"SetFractionCompleteParameter",  worldmesh_SetParameter<&ui::WorldMesh::fraction_complete>},
    {"SetFractionHealthParameter",    worldmesh_SetParameter<&ui::WorldMesh::fraction_health>},
    {"SetLifetimeParameter",          worldmesh_SetParameter<&ui::WorldMesh::lifetime>},
    {"GetInterpolatedPosition",       worldmesh_GetInterpolatedPosition},
    {"GetInterpolatedAlignedBox",     worldmesh_GetInterpolatedAlignedBox},
    {"GetInterpolatedOrientedBox",    worldmesh_GetInterpolatedOrientedBox},
    {"GetInterpolatedScroll",         worldmesh_GetInterpolatedScroll},
    {"GetInterpolatedSphere",         worldmesh_GetInterpolatedSphere},
    {nullptr, nullptr},
};

int l_InternalCreateWorldMesh(lua_State* L) {
    auto* reg = get_ui_registry(L);
    if (!reg) return luaL_error(L, "InternalCreateWorldMesh: no UIControlRegistry");
    if (!lua_istable(L, 1))
        return luaL_error(L, "InternalCreateWorldMesh: arg 1 must be self table");

    u32 id = reg->create();
    auto* ctrl = reg->get(id);
    if (!ctrl) return luaL_error(L, "InternalCreateWorldMesh: failed to create control");
    ctrl->make_world_mesh();

    lua_pushvalue(L, 1);
    int ref = luaL_ref(L, LUA_REGISTRYINDEX);
    ctrl->set_lua_table_ref(ref);

    lua_pushstring(L, "_c_object");
    lua_pushlightuserdata(L, ctrl);
    lua_rawset(L, 1);

    call_on_init(L, 1, "InternalCreateWorldMesh");

    spdlog::debug("InternalCreateWorldMesh: control #{}", id);
    return 0;
}

static int wlduiprovider_Destroy(lua_State* /*L*/) { return 0; }

const MethodEntry ui_wlduiprovider_methods[] = {
    {"Destroy", wlduiprovider_Destroy},
    {nullptr, nullptr},
};

int l_InternalCreateWldUIProvider(lua_State* L) {
    if (!lua_istable(L, 1))
        return luaL_error(L, "InternalCreateWldUIProvider: arg 1 must be self table");

    // main.cpp keeps it.
    lua_pushstring(L, "__osc_wld_ui_provider");
    lua_rawget(L, LUA_REGISTRYINDEX);
    auto* provider = static_cast<ui::WldUIProvider*>(lua_touserdata(L, -1));
    lua_pop(L, 1);
    if (!provider) return luaL_error(L, "WldUIProvider not initialized");

    lua_pushstring(L, "_c_object");
    lua_pushlightuserdata(L, provider);
    lua_rawset(L, 1);

    // The table as well, because the engine calls its methods: CreateGameInterface,
    // StartLoadingDialog, StopLoadingDialog.
    lua_pushstring(L, "__osc_wld_ui_provider_table");
    lua_pushvalue(L, 1);
    lua_rawset(L, LUA_REGISTRYINDEX);

    // No metatable: the script's class has set one already.

    spdlog::info("InternalCreateWldUIProvider: created real provider");
    return 0;
}

/// What a view needs: a camera, its size in points, so that it speaks of the same places as the
/// mouse, and the ground. A minimap has a camera of its own; all other views share that of the
/// picture. The one on 'WorldCamera' is the main view, kept in the registry by its address
/// until it is destroyed.
static void connect_world_view(lua_State* L, ui::WorldView* wv,
                               const std::string& camera_name) {
    auto* r = get_renderer(L);
    const auto* sim = get_sim(L);
    // The ground as it is drawn, or without a picture that of the match.
    const auto* terrain = r && r->terrain() ? r->terrain() : sim ? sim->terrain() : nullptr;
    wv->set_renderer(r);
    if (wv->is_minimap()) {
        if (terrain)
            wv->create_camera(camera_name, terrain,
                              static_cast<f32>(terrain->map_width()),
                              static_cast<f32>(terrain->map_height()));
        return;
    }
    wv->register_camera(camera_name, r ? &r->camera() : wv->camera());
    if (r) wv->set_viewport(r->ui_width(), r->ui_height());
    if (sim) wv->set_terrain(terrain);

    if (camera_name == "WorldCamera") {
        lua_pushstring(L, "__osc_world_view");
        lua_pushlightuserdata(L, wv);
        lua_rawset(L, LUA_REGISTRYINDEX);
    }
}

void forget_main_world_view(lua_State* L, const ui::WorldView* wv) {
    lua_pushstring(L, "__osc_world_view");
    lua_rawget(L, LUA_REGISTRYINDEX);
    const bool is_main = lua_touserdata(L, -1) == static_cast<const void*>(wv);
    lua_pop(L, 1);
    if (!is_main) return;
    lua_pushstring(L, "__osc_world_view");
    lua_pushnil(L);
    lua_rawset(L, LUA_REGISTRYINDEX);
}

/// __init(self, parentControl, cameraName, depth, isMiniMap, trackCamera)
static int worldview_init(lua_State* L) {
    auto* reg = get_ui_registry(L);
    if (!reg) return luaL_error(L, "UIWorldView.__init: no UIControlRegistry");
    if (!lua_istable(L, 1))
        return luaL_error(L, "UIWorldView.__init: self must be table");

    auto wv = std::make_unique<ui::WorldView>();
    auto* wv_ptr = wv.get();
    u32 id = reg->add(std::move(wv));

    lua_pushvalue(L, 1);
    int ref = luaL_ref(L, LUA_REGISTRYINDEX);
    wv_ptr->set_lua_table_ref(ref);

    lua_pushstring(L, "_c_object");
    lua_pushlightuserdata(L, wv_ptr);
    lua_rawset(L, 1);

    if (lua_istable(L, 2)) {
        auto* parent = check_control(L, 2);
        if (parent) {
            wv_ptr->set_parent(parent); // set_parent already calls add_child
        }
    }

    std::string cam_name = "WorldCamera";
    if (lua_type(L, 3) == LUA_TSTRING) {
        cam_name = lua_tostring(L, 3);
        wv_ptr->set_name(std::string("WorldView_") + cam_name);
    }
    if (lua_isboolean(L, 5) && lua_toboolean(L, 5)) {
        wv_ptr->set_minimap(true);
    }
    if (lua_type(L, 6) == LUA_TSTRING)
        wv_ptr->set_tracked_camera(lua_tostring(L, 6));
    reg->add_world_view(wv_ptr);
    connect_world_view(L, wv_ptr, cam_name);

    // The lazy variables of a control.
    create_lazyvar(L, 1, "Left");
    create_lazyvar(L, 1, "Top");
    create_lazyvar(L, 1, "Right");
    create_lazyvar(L, 1, "Bottom");
    create_lazyvar(L, 1, "Width");
    create_lazyvar(L, 1, "Height");
    create_lazyvar(L, 1, "Depth");

    // OnInit, as for every control.
    call_on_init(L, 1, "UIWorldView.__init");

    // The depth is counted from the parent's, and stays so when that changes.
    if (lua_isnumber(L, 4)) {
        f64 depth_offset = lua_tonumber(L, 4);
        // A function with named arguments, because `arg` cannot be read here.
        static const char kDepthOffset[] =
            "return function(self, offset)\n"
            "    self.Depth:Set(function()\n"
            "        local p = self:GetParent()\n"
            "        if p and p.Depth then return p.Depth() + offset end\n"
            "        return offset\n"
            "    end)\n"
            "end\n";
        if (luaL_loadbuffer(L, kDepthOffset, sizeof(kDepthOffset) - 1,
                            "=wv-depth-offset") == 0 &&
            lua_pcall(L, 0, 1, 0) == 0 && lua_isfunction(L, -1)) {
            lua_pushvalue(L, 1);            // self
            lua_pushnumber(L, depth_offset); // offset
            if (lua_pcall(L, 2, 0, 0) != 0) {
                spdlog::warn("UIWorldView depth offset error: {}",
                             lua_tostring(L, -1));
                lua_pop(L, 1);
            }
        } else {
            spdlog::warn("UIWorldView depth chunk error: {}",
                         lua_tostring(L, -1));
            lua_pop(L, 1);
        }
    }

    spdlog::debug("UIWorldView.__init: WorldView control #{}, camera='{}'",
                  id, cam_name);
    return 0;
}

/// Both games reset the minimap in its second frame, "so a view is created,
/// this causes a fully zoomed out map" (EXE 0x877680).
static int worldview_CameraReset(lua_State* L) {
    auto* wv = check_world_view(L);
    if (wv && wv->camera()) wv->camera()->reset();
    lua_settop(L, 1);
    return 1;
}

/// (EXE 0x879070)
static int worldview_EnableResourceRendering(lua_State* L) {
    if (auto* wv = check_world_view(L))
        wv->set_resources_shown(lua_toboolean(L, 2) != 0);
    return 0;
}

/// GetRightMouseButtonOrder(): what a right click would be here, by its RULEUCC_
/// name (exe 0x00877920). Nil in a command mode, and when it would be nothing. The
/// shipped OnUpdateCursor takes the cursor from it, and the click does the same.
static int worldview_GetRightMouseButtonOrder(lua_State* L) {
    auto* wv = check_world_view(L);
    auto* sim = get_sim(L);
    auto* ih = get_input_handler(L);
    auto* r = get_renderer(L);
    if (!wv || !sim || !ih || !r || !wv->camera()) {
        lua_pushnil(L);
        return 1;
    }
    // Nil while a command mode is on, for that decides about the cursor then.
    if (ui::query_command_mode(L).active()) {
        lua_pushnil(L);
        return 1;
    }
    // The mouse as GetMouseWorldPos has it, so that the cursor and the click agree.
    wv->set_viewport(r->ui_width(), r->ui_height());
    const f32 mx = static_cast<f32>(r->ui_dispatch().mouse_x());
    const f32 my = static_cast<f32>(r->ui_dispatch().mouse_y());

    const ui::RightMouseOrder rmb = ui::resolve_right_mouse_order(
        *sim, *wv, ih->player_army(), ih->commanded(*sim), mx, my,
        ui::ui_select_tolerance(L));
    if (rmb.name.empty()) lua_pushnil(L);
    else lua_pushstring(L, rmb.name.c_str());
    return 1;
}

static int worldview_GetScreenPos(lua_State* L) {
    lua_pushnil(L);
    return 1;
}

/// GetsGlobalCameraCommands(bool getsCommands): it sets, for all its name.
static int worldview_GetsGlobalCameraCommands(lua_State* L) {
    if (auto* wv = check_world_view(L))
        wv->set_global_camera_commands(lua_toboolean(L, 2) != 0);
    return 0;
}

/// Whether the mouse is on the mark of an order, in whichever view (EXE 0x877b20).
static int worldview_HasHighlightCommand(lua_State* L) {
    const auto* reg = get_ui_registry(L);
    lua_pushboolean(L, reg && reg->world_cursor().order != 0);
    return 1;
}

static int worldview_IsCartographic(lua_State* L) {
    auto* wv = check_world_view(L);
    lua_pushboolean(L, (wv && wv->is_cartographic()) ? 1 : 0);
    return 1;
}

static int worldview_IsInputLocked(lua_State* L) {
    auto* wv = check_world_view(L);
    lua_pushboolean(L, (wv && wv->is_input_locked()) ? 1 : 0);
    return 1;
}

static int worldview_IsResourceRenderingEnabled(lua_State* L) {
    auto* wv = check_world_view(L);
    lua_pushboolean(L, (wv && wv->resources_shown()) ? 1 : 0);
    return 1;
}

static int worldview_LockInput(lua_State* L) {
    auto* wv = check_world_view(L);
    if (wv) wv->lock_input();
    return 0;
}

/// VECTOR2 Project(self, VECTOR3): a world point in the view's coordinates
/// (EXE 0x878a80). nil without a camera.
static int worldview_Project(lua_State* L) {
    auto* wv = check_world_view(L);
    if (!wv || !wv->camera()) {
        lua_pushnil(L);
        return 1;
    }

    // In points, like the mouse.
    auto* r = get_renderer(L);
    if (r) wv->set_viewport(r->ui_width(), r->ui_height());

    // Positions are numbered; names are taken as well.
    sim::Vector3 p{};
    if (!read_vector3(L, 2, p))
        return luaL_error(L, "UIWorldView.Project: expected a vector");
    f32 sx = 0, sy = 0;
    wv->project_unclipped(p.x, p.y, p.z, sx, sy);
    push_vector2(L, sx, sy);
    return 1;
}

static int worldview_ProjectMultiple(lua_State* L) {
    lua_newtable(L);
    return 1;
}

static int worldview_SetCartographic(lua_State* L) {
    auto* wv = check_world_view(L);
    if (wv && lua_isboolean(L, 2))
        wv->set_cartographic(lua_toboolean(L, 2) != 0);
    return 0;
}
static int worldview_SetCustomRender(lua_State* L) {
    if (lua_gettop(L) != 2)
        return luaL_error(L, "SetCustomRender expected 2 arguments, got %d",
                          lua_gettop(L));
    auto* wv = check_world_view(L);
    if (!wv) return luaL_error(L, "SetCustomRender expected a WorldView");
    wv->set_custom_render_enabled(lua_toboolean(L, 2) != 0);
    return 0;
}

namespace {

std::array<f32, 3> read_draw_vector(lua_State* L, int index,
                                    const char* primitive) {
    if (!lua_istable(L, index))
        luaL_error(L, "%s expected a vector at argument %d", primitive,
                   index);
    std::array<f32, 3> result{};
    for (int i = 0; i < 3; ++i) {
        lua_rawgeti(L, index, i + 1);
        if (!lua_isnumber(L, -1)) {
            lua_pop(L, 1);
            luaL_error(L, "%s expected a numeric vector component %d",
                       primitive, i + 1);
        }
        result[static_cast<size_t>(i)] =
            static_cast<f32>(lua_tonumber(L, -1));
        lua_pop(L, 1);
    }
    return result;
}

renderer::Renderer* begin_draw_primitive(lua_State* L, const char* name) {
    auto* renderer = get_renderer(L);
    // Without a renderer nothing happens, as in FAF. With one, a call outside OnRenderWorld is
    // an error.
    if (!renderer) return nullptr;
    if (!renderer->custom_world_render_active())
        luaL_error(L, "%s draws only while OnRenderWorld runs", name);
    return renderer;
}

} // namespace

int l_UI_DrawRect(lua_State* L) {
    auto* renderer = begin_draw_primitive(L, "DrawRect");
    if (!renderer) return 0;
    const auto pos = read_draw_vector(L, 1, "UI_DrawRect");
    const f32 size = static_cast<f32>(luaL_checknumber(L, 2));
    const auto color = check_color_components(L, 3);
    const f32 thickness = static_cast<f32>(luaL_optnumber(L, 4, 0.15));
    renderer->queue_map_paint_rect(pos, size, color, thickness);
    return 0;
}

int l_UI_DrawCircle(lua_State* L) {
    auto* renderer = begin_draw_primitive(L, "DrawCircle");
    if (!renderer) return 0;
    const auto pos = read_draw_vector(L, 1, "UI_DrawCircle");
    const f32 radius = static_cast<f32>(luaL_checknumber(L, 2));
    const auto color = check_color_components(L, 3);
    const f32 thickness = static_cast<f32>(luaL_optnumber(L, 4, 0.15));
    renderer->queue_map_paint_circle(pos, radius, color, thickness);
    return 0;
}

int l_UI_DrawLine(lua_State* L) {
    auto* renderer = begin_draw_primitive(L, "DrawLine");
    if (!renderer) return 0;
    const auto from = read_draw_vector(L, 1, "UI_DrawLine");
    const auto to = read_draw_vector(L, 2, "UI_DrawLine");
    const auto color = check_color_components(L, 3);
    const f32 thickness = static_cast<f32>(luaL_optnumber(L, 4, 0.15));
    renderer->queue_map_paint_line(from, to, color, thickness);
    return 0;
}

static int worldview_SetHighlightEnabled(lua_State* L) {
    auto* wv = check_world_view(L);
    if (wv && lua_isboolean(L, 2))
        wv->set_highlight_enabled(lua_toboolean(L, 2) != 0);
    return 0;
}

static int worldview_ShowConvertToPatrolCursor(lua_State* L) {
    lua_pushboolean(L, 0);
    return 1;
}

static int worldview_UnlockInput(lua_State* L) {
    auto* wv = check_world_view(L);
    if (wv) wv->unlock_input();
    return 0;
}

static int worldview_ZoomScale(lua_State* L) {
    auto* wv = check_world_view(L);
    if (!wv) return 0;
    f32 x = static_cast<f32>(luaL_optnumber(L, 2, 0));
    f32 y = static_cast<f32>(luaL_optnumber(L, 3, 0));
    f32 rotation = static_cast<f32>(luaL_optnumber(L, 4, 0));
    f32 delta = static_cast<f32>(luaL_optnumber(L, 5, 0));
    wv->zoom_scale(x, y, rotation, delta);
    return 0;
}

/// worldview:HitTest(x, y). The main view covers the window; the minimap only
/// where it is.
static int worldview_HitTest(lua_State* L) {
    const auto* wv = check_world_view(L);
    lua_pushboolean(L, !wv || !wv->has_own_camera() ||
                           wv->contains(static_cast<f32>(luaL_optnumber(L, 2, 0)),
                                        static_cast<f32>(luaL_optnumber(L, 3, 0))));
    return 1;
}

/// UnProject(view, {x, y}) -> {x, y, z}: the place on the ground under that point of the view.
/// NaN where the ground is not met, which the scripts test for.
int l_UnProject(lua_State* L) {
    auto* wv = check_world_view(L, 1);

    // By number, or by name.
    f32 sx = 0, sy = 0;
    bool have = false;
    if (lua_istable(L, 2)) {
        lua_rawgeti(L, 2, 1);
        lua_rawgeti(L, 2, 2);
        if (lua_isnumber(L, -2) && lua_isnumber(L, -1)) {
            sx = static_cast<f32>(lua_tonumber(L, -2));
            sy = static_cast<f32>(lua_tonumber(L, -1));
            have = true;
        }
        lua_pop(L, 2);
        if (!have) {
            lua_pushstring(L, "x"); lua_rawget(L, 2);
            lua_pushstring(L, "y"); lua_rawget(L, 2);
            if (lua_isnumber(L, -2) && lua_isnumber(L, -1)) {
                sx = static_cast<f32>(lua_tonumber(L, -2));
                sy = static_cast<f32>(lua_tonumber(L, -1));
                have = true;
            }
            lua_pop(L, 2);
        }
    }

    // In points, like Project.
    auto* r = get_renderer(L);
    if (wv && r) wv->set_viewport(r->ui_width(), r->ui_height());

    f32 wx = 0, wy = 0, wz = 0;
    if (have && wv && wv->get_mouse_world_pos(sx, sy, wx, wy, wz)) {
        push_vector3(L, sim::Vector3{wx, wy, wz});
    } else {
        const f32 nan = std::numeric_limits<f32>::quiet_NaN();
        push_vector3(L, sim::Vector3{nan, nan, nan});
    }
    return 1;
}

const MethodEntry ui_worldview_methods[] = {
    {"__init",                     worldview_init},
    {"CameraReset",                worldview_CameraReset},
    {"EnableResourceRendering",    worldview_EnableResourceRendering},
    {"GetRightMouseButtonOrder",   worldview_GetRightMouseButtonOrder},
    {"GetScreenPos",               worldview_GetScreenPos},
    {"GetsGlobalCameraCommands",   worldview_GetsGlobalCameraCommands},
    {"HasHighlightCommand",        worldview_HasHighlightCommand},
    {"HitTest",                    worldview_HitTest},
    {"IsCartographic",             worldview_IsCartographic},
    {"IsInputLocked",              worldview_IsInputLocked},
    {"IsResourceRenderingEnabled", worldview_IsResourceRenderingEnabled},
    {"LockInput",                  worldview_LockInput},
    {"Project",                    worldview_Project},
    {"ProjectMultiple",            worldview_ProjectMultiple},
    {"SetCartographic",            worldview_SetCartographic},
    {"SetCustomRender",            worldview_SetCustomRender},
    {"SetHighlightEnabled",        worldview_SetHighlightEnabled},
    {"ShowConvertToPatrolCursor",   worldview_ShowConvertToPatrolCursor},
    {"UnlockInput",                worldview_UnlockInput},
    {"ZoomScale",                  worldview_ZoomScale},
    {nullptr, nullptr},
};

} // namespace osc::lua
