#include "ui/world_view.hpp"

#include "core/game_profile.hpp"
#include "map/terrain.hpp"
#include "renderer/camera.hpp"
#include "renderer/frustum.hpp"
#include "renderer/renderer.hpp"
#include "sim/bone_cache.hpp"
#include "sim/sim_state.hpp"
#include "sim/entity.hpp"
#include "sim/unit.hpp"
#include "ui/console_var.hpp"
#include "ui/control_layout.hpp"
#include "ui/drawn_entity.hpp"
#include "ui/lua_call.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <limits>
#include <unordered_map>
#include <utility>

extern "C" {
#include <lua.h>
}

namespace osc::ui {

namespace {

/// How a blueprint wants to be hit: the entity blueprint's fields (offsets
/// EXE 0x00519650 to 0x005196fb, defaults 0x005188c2 to 0x005188f2).
struct SelectionShape {
    f32 y_offset = 0.5f;   ///< SelectionYOffset: how much of the top does not count
    f32 scale_x = 1.0f;    ///< SelectionMeshScaleX and Z; this test leaves Y alone
    f32 scale_z = 1.0f;
    f32 top_amount = 0.0f; ///< SelectionMeshUseTopAmount: only so much of the top does
    f32 oob_zoom = 0.0f;   ///< UseOOBTestZoom: below this zoom the turned box itself
};

} // namespace

/// What blueprints say of being pointed at. Each is asked once, and in the interface's
/// own Lua state: in the sim's, when that collects its garbage would go by the mouse.
struct WorldView::Blueprints {
    struct Facts {
        SelectionShape shape;
        std::string upgrades_from; ///< General.UpgradesFrom, in lower case
    };
    lua_State* L = nullptr;
    blueprints::BlueprintStore* store = nullptr;
    std::unordered_map<std::string, Facts> by_blueprint;
    std::unique_ptr<sim::BoneCache> meshes;

    const Facts& of(std::string blueprint);
    /// Of what has no mesh of its own to ask: a prop, a building that is gone.
    const sim::BoneData* mesh(const sim::SimState& sim, const std::string& blueprint,
                              const std::string& other = {}) {
        if (!meshes && store && sim.bone_cache()) meshes = sim.bone_cache()->for_state_of(*store);
        return meshes ? meshes->get(blueprint, L, other) : nullptr;
    }
};

static std::string lower(std::string text) {
    std::transform(text.begin(), text.end(), text.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return text;
}

const WorldView::Blueprints::Facts& WorldView::Blueprints::of(std::string blueprint) {
    static const Facts nothing;
    if (!L) return nothing;
    blueprint = lower(std::move(blueprint));
    const auto [entry, fresh] = by_blueprint.try_emplace(blueprint);
    Facts& known = entry->second;
    if (!fresh) return known;
    const int top = lua_gettop(L);
    lua_pushstring(L, "__blueprints");
    lua_rawget(L, LUA_GLOBALSINDEX);
    const auto step = [&](const char* key) {
        if (!lua_istable(L, -1)) return false;
        lua_pushstring(L, key);
        lua_rawget(L, -2);
        return lua_istable(L, -1) != 0;
    };
    if (step(blueprint.c_str())) {
        const auto read = [&](const char* field, f32& into) {
            lua_pushstring(L, field);
            lua_rawget(L, -2);
            if (lua_type(L, -1) == LUA_TNUMBER) into = static_cast<f32>(lua_tonumber(L, -1));
            lua_pop(L, 1);
        };
        read("SelectionYOffset", known.shape.y_offset);
        read("SelectionMeshScaleX", known.shape.scale_x);
        read("SelectionMeshScaleZ", known.shape.scale_z);
        read("SelectionMeshUseTopAmount", known.shape.top_amount);
        read("UseOOBTestZoom", known.shape.oob_zoom);
        if (step("General")) {
            lua_pushstring(L, "UpgradesFrom");
            lua_rawget(L, -2);
            if (lua_type(L, -1) == LUA_TSTRING) known.upgrades_from = lower(lua_tostring(L, -1));
        }
    }
    lua_settop(L, top);
    return known;
}

WorldView::WorldView() : blueprints_(std::make_unique<Blueprints>()) {}
WorldView::~WorldView() = default;

void WorldView::set_lua(lua_State* L, blueprints::BlueprintStore* store) {
    blueprints_->L = L;
    blueprints_->store = store;
}

void WorldView::set_renderer(renderer::Renderer* r) {
    renderer_ = r;
    transforms_ = r ? &r->render_transforms() : nullptr;
}

static const renderer::RenderTransformInterpolator& transforms_of(
    const WorldView& view) {
    static const renderer::RenderTransformInterpolator no_history;
    return view.transforms() ? *view.transforms() : no_history;
}

std::vector<u32> same_type_selection(const WorldView& wv,
                                     const sim::SimState& sim, i32 army,
                                     u32 anchor, bool in_frustum) {
    std::vector<u32> selected;
    const auto* clicked = sim.entity_registry().find(anchor);
    if (army < 0 || !clicked || !clicked->is_unit() || clicked->destroyed() ||
        clicked->army() != army || clicked->blueprint_id().empty()) return selected;
    const auto& unit = static_cast<const sim::Unit&>(*clicked);
    // Moho 0x1042ae71 tests WALL only for the double-click expansion.
    if (in_frustum && unit.has_category("WALL") && !faf_double_click_takes_walls())
        return selected;
    if (in_frustum && (!wv.camera() || !wv.viewport_width() || !wv.viewport_height()))
        return selected;
    const renderer::Frustum frustum(wv.view_proj_matrix());
    const auto& transforms = transforms_of(wv);
    for (u32 id : sim.entity_registry().ordered_unit_ids()) {
        if (in_frustum && id == anchor) continue; // the first click owns this unit
        const auto* e = sim.entity_registry().find(id);
        if (!e || !e->is_unit() || e->destroyed() || e->army() != army ||
            e->blueprint_id() != unit.blueprint_id()) continue;
        const auto& candidate = static_cast<const sim::Unit&>(*e);
        // By death alone, as retail's IsDead; whether it is being built is asked elsewhere.
        if (e->is_killed()) continue;
        if (in_frustum) { // EXE 0x0086bb4d, 0x0086bb7f
            if (!unit_selectable(candidate) ||
                candidate.has_unit_state("BeingUpgraded")) continue;
        } else if (candidate.is_being_built()) continue;
        if (in_frustum) {
            // By the mesh's box at both ends of the tick's movement. Without a mesh the unit's
            // origin counts (Moho 0x1047b221).
            const auto* mesh = e->bone_data();
            const auto box = mesh && mesh->has_mesh_bounds
                ? drawn_bounds(transforms, *e, mesh->mesh_min, mesh->mesh_max,
                                            mesh->model_scale)
                : drawn_bounds(transforms, *e, {}, {}, 1);
            if (!frustum.is_box_visible(box[0].x,box[0].y,box[0].z,
                                        box[1].x,box[1].y,box[1].z)) continue;
        }
        selected.push_back(id);
    }
    return selected;
}

bool unit_selectable(const sim::Unit& u) {
    const bool mobile = !u.motion_type().empty() &&
                        u.motion_type() != "RULEUMT_None";
    if (u.carried() && mobile && !u.has_category("POD")) return false;
    if (u.unselectable() || u.is_killed()) return false;
    if (u.is_being_built() && !u.has_category("FACTORY") &&
        !(faf_unfinished_cquemov_selectable() && u.has_category("CQUEMOV")))
        return false;
    return u.has_category("SELECTABLE");
}

/// The part of the view inside a rectangle on the screen.
static renderer::Frustum box_volume(const WorldView& view,
                                    const WorldView::SelectionBox& box) {
    auto m = view.view_proj_matrix();
    const auto narrow = [&](int row, f32 origin, f32 from, f32 to, f32 size) {
        from -= origin;
        to -= origin;
        // At least a pixel: a drag along a line still has a volume.
        const f32 half = std::max(to - from, 1.0f) / size;
        const f32 middle = (from + to) / size - 1.0f;
        for (int column = 0; column < 4; ++column) {
            auto* c = &m[static_cast<size_t>(column) * 4];
            c[row] = (c[row] - middle * c[3]) / half;
        }
    };
    narrow(0, view.left(), box.x0, box.x1, static_cast<f32>(view.viewport_width()));
    narrow(1, view.top(), box.y0, box.y1, static_cast<f32>(view.viewport_height()));
    return renderer::Frustum(m);
}

std::vector<u32> WorldView::units_in_box(const sim::SimState& sim, i32 army,
                                         const SelectionBox& box) const {
    std::vector<u32> units;
    if (army < 0 || !camera_ || !viewport_w_ || !viewport_h_) return units;
    const auto volume = box_volume(*this, box);
    const auto& transforms = transforms_of(*this);
    for (u32 id : sim.entity_registry().ordered_unit_ids()) {
        const auto* e = sim.entity_registry().find(id);
        if (!e || !e->is_unit() || e->destroyed() || e->army() != army ||
            !unit_selectable(static_cast<const sim::Unit&>(*e)))
            continue;
        const auto* mesh = e->bone_data();
        const auto b = mesh && mesh->has_mesh_bounds
            ? drawn_bounds(transforms, *e, mesh->mesh_min, mesh->mesh_max,
                                        mesh->model_scale)
            : drawn_bounds(transforms, *e, {}, {}, 1);
        if (volume.is_box_visible(b[0].x, b[0].y, b[0].z,
                                  b[1].x, b[1].y, b[1].z))
            units.push_back(id);
    }
    return units;
}

bool WorldView::mesh_in_box(const sim::Entity& e, const SelectionBox& box,
                            const std::array<f32, 3>& scale) const {
    if (!camera_ || !viewport_w_ || !viewport_h_) return false;
    const auto root = drawn_place(transforms_of(*this), e);
    sim::Vector3 centre{}, half{};
    if (const auto* mesh = e.bone_data(); mesh && mesh->has_mesh_bounds) {
        const auto &lo = mesh->mesh_min, &hi = mesh->mesh_max;
        const f32 sx = mesh->model_scale * e.scale_x() * 0.5f;
        const f32 sy = mesh->model_scale * e.scale_y() * 0.5f;
        const f32 sz = mesh->model_scale * e.scale_z() * 0.5f;
        centre = {(lo.x + hi.x) * sx, (lo.y + hi.y) * sy, (lo.z + hi.z) * sz};
        half = {(hi.x - lo.x) * sx * scale[0], (hi.y - lo.y) * sy * scale[1],
                (hi.z - lo.z) * sz * scale[2]};
    }
    centre = sim::quat_rotate(root.orientation, centre);
    const sim::Vector3 axis[3] = {
        sim::quat_rotate(root.orientation, {half.x, 0, 0}),
        sim::quat_rotate(root.orientation, {0, half.y, 0}),
        sim::quat_rotate(root.orientation, {0, 0, half.z})};
    for (const auto& [a, b, c, d] : box_volume(*this, box).plane_equations()) {
        // The corner furthest inside this plane.
        f32 inside = a * (root.position.x + centre.x) +
                     b * (root.position.y + centre.y) +
                     c * (root.position.z + centre.z) + d;
        for (const auto& v : axis)
            inside += std::abs(a * v.x + b * v.y + c * v.z);
        if (!(inside > 0)) return false;
    }
    return true;
}

void WorldView::register_camera(const std::string& name,
                                renderer::Camera* cam) {
    if (own_camera_) return;
    camera_name_ = name;
    if (cam && cam != camera_) cam->set_lod_scale(console_var_float("cam_DefaultLOD", 1.0f));
    camera_ = cam;
}

void WorldView::create_camera(const std::string& name,
                              const map::Terrain* terrain, f32 map_width,
                              f32 map_height) {
    own_camera_ = std::make_unique<renderer::Camera>();
    camera_ = own_camera_.get();
    camera_name_ = name;
    terrain_ = terrain;
    camera_->set_terrain(terrain);
    camera_->init(map_width, map_height);
    camera_->set_lod_scale(console_var_float("cam_DefaultLOD", 1.0f));
    if (is_minimap_) { // EXE 0x8743c8..0x8743f2
        camera_->set_lod_scale(
            console_var_float("cam_DefaultMiniLOD", renderer::Camera::CAM_DEFAULT_MINI_LOD));
        camera_->set_can_shake(false);
    }
}

void WorldView::place(f32 left, f32 top, f32 width, f32 height) {
    if (!own_camera_) return;
    left_ = left;
    top_ = top;
    viewport_w_ = static_cast<u32>(std::max(width, 0.0f) + 0.5f);
    viewport_h_ = static_cast<u32>(std::max(height, 0.0f) + 0.5f);
    own_camera_->set_viewport(static_cast<f32>(viewport_w_),
                              static_cast<f32>(viewport_h_));
}

void WorldView::set_cartographic(bool c) {
    cartographic_ = c;
    if (!camera_) return;
    camera_->set_ortho(c);
    camera_->set_can_shake(!c);
}

WorldView* find_world_view(const UIControlRegistry& registry,
                           std::string_view camera_name) {
    for (auto* c : registry.world_views()) {
        auto* view = static_cast<WorldView*>(c);
        if (view->camera() && view->camera_name() == camera_name) return view;
    }
    return nullptr;
}

void set_camera_lod(const UIControlRegistry& registry, std::string_view camera_name, f32 scale) {
    if (auto* view = find_world_view(registry, camera_name)) view->camera()->set_lod_scale(scale);
}

void scale_camera_lod(const UIControlRegistry& registry, i32 detail) {
    constexpr f32 SCALE[] = {1.2f, 1.0f, 0.9f}; // EXE 0xfb8d54, 0xfb8d50, 0xfb8d4c
    if (detail < 0 || detail > 2) return;
    if (const auto* standard = find_console_var("cam_DefaultLOD"))
        console_var_apply(*standard, std::to_string(SCALE[detail]));
    set_camera_lod(registry, "WorldCamera", SCALE[detail]);
    set_camera_lod(registry, "WorldCamera2", SCALE[detail]);
}

bool show_playable_rect(const UIControlRegistry& registry) {
    const auto& rect = registry.playable_rect();
    bool shown = true;
    if (rect)
        for (auto* c : registry.world_views())
            if (auto* camera = static_cast<WorldView*>(c)->camera())
                shown &= camera->set_playable_rect(rect->x0, rect->z0, rect->x1, rect->z1);
    return shown;
}

void follow_units(const UIControlRegistry& registry, const picture::Picture& picture,
                  const renderer::RenderTransformInterpolator& drawn) {
    for (auto* c : registry.world_views()) {
        auto* camera = static_cast<WorldView*>(c)->camera();
        while (camera && camera->followed()) {
            const auto* unit = picture.find(camera->followed());
            if (unit && !unit->destroyed) {
                const auto at = drawn.position(*unit);
                camera->look_at_followed(at.x, at.y, at.z);
                break;
            }
            camera->followed_is_gone();
        }
    }
}

static void tell_of_following(lua_State* L, const WorldView& view) {
    static constexpr const char* kModule = "/lua/ui/game/tracking.lua";
    const int top = lua_gettop(L);
    lua_getglobal(L, "import");
    lua_pushstring(L, kModule);
    if (call_lua(L, 1, 1, "import", kModule) && lua_istable(L, -1)) {
        lua_pushstring(L, "OnTrackUnit");
        lua_gettable(L, -2);
        lua_pushstring(L, view.camera_name().c_str());
        lua_pushboolean(L, view.camera()->followed() != 0);
        call_lua(L, 2, 0, "OnTrackUnit", kModule);
    }
    lua_settop(L, top);
}

void frame_world_views(lua_State* L, blueprints::BlueprintStore* store,
                       const UIControlRegistry& registry, f32 dt) {
    show_playable_rect(registry);
    const bool free = console_var_bool("cam_Free", false);
    for (auto* c : registry.world_views()) {
        auto* view = static_cast<WorldView*>(c);
        if (view->camera()) view->camera()->set_free(free);
        view->set_lua(L, store);
        if (view->camera() && view->camera()->take_follow_change()) tell_of_following(L, *view);
        if (!view->has_own_camera()) continue;
        const f32 left = layout_var(L, *view, "Left");
        const f32 top = layout_var(L, *view, "Top");
        view->place(left, top, layout_var(L, *view, "Right") - left,
                    layout_var(L, *view, "Bottom") - top);
        view->camera()->frame(dt);
    }
}

std::array<f32, 16> WorldView::view_proj_matrix() const {
    if (!camera_ || viewport_w_ == 0 || viewport_h_ == 0) return {};
    const f32 aspect =
        static_cast<f32>(viewport_w_) / static_cast<f32>(viewport_h_);
    return camera_->view_proj(aspect);
}

bool WorldView::project(f32 wx, f32 wy, f32 wz, f32& sx, f32& sy) const {
    if (!camera_ || viewport_w_ == 0 || viewport_h_ == 0) return false;
    return project_with(view_proj_matrix(), wx, wy, wz, sx, sy);
}

bool WorldView::project_with(const std::array<f32, 16>& vp,
                             f32 wx, f32 wy, f32 wz, f32& sx, f32& sy) const {
    if (!camera_ || viewport_w_ == 0 || viewport_h_ == 0) return false;

    f32 cx = vp[0] * wx + vp[4] * wy + vp[8] * wz + vp[12];
    f32 cy = vp[1] * wx + vp[5] * wy + vp[9] * wz + vp[13];
    f32 cw = vp[3] * wx + vp[7] * wy + vp[11] * wz + vp[15];

    if (cw <= 0.0f) return false;

    f32 ndcx = cx / cw;
    f32 ndcy = cy / cw;

    // The projection has turned y over already.
    sx = left_ + (ndcx * 0.5f + 0.5f) * static_cast<f32>(viewport_w_);
    sy = top_ + (ndcy * 0.5f + 0.5f) * static_cast<f32>(viewport_h_);

    return true;
}

void WorldView::project_unclipped(f32 wx, f32 wy, f32 wz, f32& sx,
                                  f32& sy) const {
    if (!camera_ || viewport_w_ == 0 || viewport_h_ == 0) return;
    const auto vp = view_proj_matrix();
    const f32 cx = vp[0] * wx + vp[4] * wy + vp[8] * wz + vp[12];
    const f32 cy = vp[1] * wx + vp[5] * wy + vp[9] * wz + vp[13];
    const f32 cw = vp[3] * wx + vp[7] * wy + vp[11] * wz + vp[15];
    sx = (cx / cw * 0.5f + 0.5f) * static_cast<f32>(viewport_w_);
    sy = (cy / cw * 0.5f + 0.5f) * static_cast<f32>(viewport_h_);
}

f32 WorldView::camera_depth(f32 wx, f32 wy, f32 wz) const {
    return camera_depth_with(view_proj_matrix(), wx, wy, wz);
}

f32 WorldView::camera_depth_with(const std::array<f32, 16>& vp,
                                 f32 wx, f32 wy, f32 wz) const {
    if (!camera_ || viewport_w_ == 0 || viewport_h_ == 0) return -1.0f;

    f32 cw = vp[3] * wx + vp[7] * wy + vp[11] * wz + vp[15];
    if (cw <= 0.0f) return -1.0f;
    return cw;
}

bool pick_terrain_point(const renderer::Camera& cam, const map::Terrain* terrain,
                        f32 sx, f32 sy, f32 vw, f32 vh,
                        f32& wx, f32& wy, f32& wz) {
    return cam.surface_under(terrain, sx, sy, vw, vh, wx, wy, wz);
}

f32 pixel_size(const renderer::Camera& camera, f32 vw, f32 vh, f32 x, f32 y, f32 z) {
    return renderer::lod_metric(camera.pixel_plane(vw, vw / vh), x, y, z);
}

/// The first cell of a footprint with its middle at `at` (exe 0x0057fdd0).
static f32 first_cell(f32 at, f32 foot) { return std::nearbyint(at - 0.5f * foot); }

void snap_build_site(f32 foot_x, f32 foot_z, f32& wx, f32& wz) {
    // An odd footprint straddles a cell, so its centre sits on a cell centre
    // (x.5); an even one tiles between cells, so its centre sits on the
    // boundary (nearest integer).
    wx = first_cell(wx, foot_x) + 0.5f * foot_x;
    wz = first_cell(wz, foot_z) + 0.5f * foot_z;
}

std::vector<BuildLineSite> build_line_sites(f32 ax, f32 az, f32 bx, f32 bz,
                                            f32 foot_x, f32 foot_z,
                                            f32 step_x, f32 step_z) {
    f32 x = first_cell(ax, foot_x), z = first_cell(az, foot_z);
    const f32 dx = first_cell(bx, foot_x) - x, dz = first_cell(bz, foot_z) - z;
    const f32 along = std::max(std::fabs(dx), std::fabs(dz));
    const f32 step = std::fabs(dx) > std::fabs(dz) ? step_x : step_z;
    const bool row = along > 0 && step > 0;
    const int count = row ? static_cast<int>(std::floor(along / step)) + 1 : 1;
    const f32 part = row ? 1.0f / along : 0.0f;
    const f32 sx = part * dx * step, sz = part * dz * step;
    std::vector<BuildLineSite> out;
    for (int i = 0; i < count; ++i, x += sx, z += sz)
        out.push_back({std::nearbyint(x) + 0.5f * foot_x, std::nearbyint(z) + 0.5f * foot_z});
    return out;
}

bool WorldView::get_mouse_world_pos(f32 sx, f32 sy,
                                     f32& wx, f32& wy, f32& wz) const {
    if (!camera_ || viewport_w_ == 0 || viewport_h_ == 0) return false;
    return pick_terrain_point(*camera_, terrain_, sx - left_, sy - top_,
                              static_cast<f32>(viewport_w_),
                              static_cast<f32>(viewport_h_), wx, wy, wz);
}

void WorldView::zoom_scale(f32 x, f32 y, f32 rotation, f32 delta) {
    if (!camera_) return;

    // CUIWorldView::ZoomScale (exe 0x00878210): the camera's fixed point is the mouse, and the
    // distance to go to changes by the notches, rotation / delta. The rest happens each frame
    // in Camera::step_zoom().
    camera_->set_zoom_pivot(x - left_, y - top_,
                            static_cast<f32>(viewport_w_),
                            static_cast<f32>(viewport_h_));
    if (delta == 0.0f) return; // retail divides unguarded; shipped Lua always
                               // the WheelDelta of the event, 120
    camera_->set_target_distance(
        camera_->wheel_target_zoom(rotation / delta,
                                   console_var_float("cam_ZoomAmount",
                                                     renderer::Camera::CAM_ZOOM_AMOUNT)));
}

// -- What the mouse is on --

namespace {

/// The view through a square on the screen: four planes through the eye, near
/// and far (EXE 0x004711c0). Not box_volume: a square of less than nothing has
/// nothing in it, and FAF asks for one (a tolerance of -1000) to have nothing hit.
renderer::Frustum square_volume(const WorldView& view, const std::array<f32, 16>& m,
                                f32 x, f32 y, f32 tolerance) {
    const auto w = static_cast<f32>(view.viewport_width());
    const auto h = static_cast<f32>(view.viewport_height());
    // sign * (clip[row] - at * clip.w), for a point to be on the inner side of `at`.
    const auto plane = [&](int row, f32 at, f32 sign) {
        std::array<f32, 4> p{};
        for (int i = 0; i < 4; ++i) p[i] = sign * (m[i * 4 + row] - at * m[i * 4 + 3]);
        return p;
    };
    const auto across = [&](f32 sx) { return (sx - view.left()) / w * 2.0f - 1.0f; };
    const auto down = [&](f32 sy) { return (sy - view.top()) / h * 2.0f - 1.0f; };
    return renderer::Frustum(renderer::Frustum::PlaneEquations{
        plane(0, across(x - tolerance), 1.0f), plane(0, across(x + tolerance), -1.0f),
        plane(1, down(y - tolerance), 1.0f), plane(1, down(y + tolerance), -1.0f),
        plane(2, 0.0f, 1.0f), plane(2, 1.0f, -1.0f)});
}

/// A mesh's box where it is shown: its middle and its half sizes, not turned yet.
struct MeshBox {
    sim::Vector3 centre{}, half{};
};
MeshBox mesh_box(const sim::BoneData& mesh, f32 sx, f32 sy, f32 sz) {
    const auto &lo = mesh.mesh_min, &hi = mesh.mesh_max;
    const f32 k = mesh.model_scale * 0.5f;
    return {{(lo.x + hi.x) * k * sx, (lo.y + hi.y) * k * sy, (lo.z + hi.z) * k * sz},
            {(hi.x - lo.x) * k * sx, (hi.y - lo.y) * k * sy, (hi.z - lo.z) * k * sz}};
}

/// Does the line through the eye and the cursor meet the turned box?
bool line_meets(const MeshBox& box, const renderer::RenderTransform& at,
                const std::array<f32, 3>& from, const std::array<f32, 3>& dir) {
    const sim::Quaternion back{-at.orientation.x, -at.orientation.y, -at.orientation.z,
                               at.orientation.w};
    const auto o = sim::quat_rotate(back, {from[0] - at.position.x, from[1] - at.position.y,
                                           from[2] - at.position.z});
    const auto d = sim::quat_rotate(back, {dir[0], dir[1], dir[2]});
    f32 enter = -std::numeric_limits<f32>::max(), leave = -enter;
    const auto slab = [&](f32 start, f32 step, f32 half) {
        if (std::abs(step) < 1e-9f) return std::abs(start) <= half;
        const f32 a = (-half - start) / step, b = (half - start) / step;
        enter = std::max(enter, std::min(a, b));
        leave = std::min(leave, std::max(a, b));
        return enter <= leave;
    };
    return slab(o.x - box.centre.x, d.x, box.half.x) &&
           slab(o.y - box.centre.y, d.y, box.half.y) &&
           slab(o.z - box.centre.z, d.z, box.half.z);
}

/// Something the mouse may be on, as the player is shown it.
struct Shown {
    u32 id = 0;
    const sim::Entity* entity = nullptr;     ///< null for one only remembered
    const sim::BlipSnapshot* blip = nullptr; ///< known from this, not from sight
    renderer::RenderTransform at;
    const sim::BoneData* mesh = nullptr;
    f32 scale[3] = {1.0f, 1.0f, 1.0f};
    bool is_unit() const { return blip || entity->is_unit(); }
    const std::string& blueprint() const {
        if (!blip) return entity->blueprint_id();
        return blip->blueprint_id.empty() ? blip->source_blueprint : blip->blueprint_id;
    }
};

/// What carries it: a transport, a carrier, the factory it is built in.
const sim::Entity* carrier_of(const sim::SimState& sim, const sim::Entity* e) {
    if (!e) return nullptr;
    u32 id = e->parent_entity_id();
    if (!id && e->is_unit()) id = static_cast<const sim::Unit*>(e)->transport_id();
    const auto* by = id ? sim.entity_registry().find(id) : nullptr;
    return by && !by->destroyed() ? by : nullptr;
}

/// What retail never hits, whatever the mouse is on (EXE 0x008753d3 to 0x0087565f).
bool out_of_reach(const sim::SimState& sim, i32 army, const Shown& s) {
    if (s.blip ? s.blip->dead : s.entity->is_killed()) return true;
    const auto& is = s.entity ? s.entity->categories() : s.blip->categories;
    if (is.contains("UNTARGETABLE") && !is.contains("SELECTABLE") && !is.contains("FERRYBEACON"))
        return true;
    if (const auto* by = carrier_of(sim, s.entity); by && by->has_category("CARRIER"))
        return true;
    if (s.blip && (s.blip->flags & sim::kReconKnownFake)) return true;
    const i32 owner = s.blip ? s.blip->entity_army : s.entity->army();
    if (army >= 0 && owner == army) return false;
    return !sim.on_playable_ground(s.at.position) ||
           (s.entity && s.entity->is_unit() &&
            static_cast<const sim::Unit&>(*s.entity).carried());
}

/// Is `unit` what `old` is being upgraded to? `from` is what it says it comes from.
bool upgrades(const std::string& from, const sim::Unit& unit, const sim::Unit& old) {
    return old.build_target_id() == unit.entity_id() && old.has_unit_state("Upgrading") && // not a helper
           lower(old.blueprint_id()) == from;
}

} // namespace

u32 entity_under_mouse(const WorldView& view, const sim::SimState& sim, i32 army,
                       f32 mx, f32 my, f32 tolerance_px) {
    f32 gx = 0, gy = 0, gz = 0;
    if (!view.highlight_enabled() || !view.get_mouse_world_pos(mx, my, gx, gy, gz))
        return 0; // over the horizon there is nothing either (EXE 0x00875203)
    const auto vp = view.view_proj_matrix();
    const auto volume = square_volume(view, vp, mx, my, tolerance_px);
    const auto& transforms = transforms_of(view);
    auto& blueprints = view.blueprints();
    const auto& registry = sim.entity_registry();
    const f32 zoom = view.camera()->distance();
    std::array<f32, 3> from{}, dir{};
    view.camera()->screen_ray(mx - view.left(), my - view.top(),
                              static_cast<f32>(view.viewport_width()),
                              static_cast<f32>(view.viewport_height()), from, dir);

    u32 best = 0;
    bool best_is_unit = false;
    f32 best_distance = std::numeric_limits<f32>::max();

    const auto consider = [&](const Shown& s) {
        const bool unit = s.is_unit();
        if (best_is_unit && !unit) return; // a unit beats any prop
        if (out_of_reach(sim, army, s)) return;

        const auto& p = s.at.position;
        if (s.mesh && s.mesh->has_mesh_bounds) {
            const auto& shape = blueprints.of(s.blueprint()).shape;
            const auto box = mesh_box(*s.mesh, s.scale[0], s.scale[1], s.scale[2]);
            if (shape.oob_zoom > zoom && s.entity && s.entity->is_unit() &&
                static_cast<const sim::Unit&>(*s.entity).is_mobile()) {
                if (!line_meets(box, s.at, from, dir)) return;
            } else {
                // The upright box around the turned one, and of that the lower
                // part, or the upper (EXE 0x0087576f to 0x0087585a).
                auto c = sim::quat_rotate(s.at.orientation, box.centre);
                const auto x = sim::quat_rotate(s.at.orientation, {box.half.x, 0, 0});
                const auto y = sim::quat_rotate(s.at.orientation, {0, box.half.y, 0});
                const auto z = sim::quat_rotate(s.at.orientation, {0, 0, box.half.z});
                c = {c.x + p.x, c.y + p.y, c.z + p.z};
                const f32 hx = (std::abs(x.x) + std::abs(y.x) + std::abs(z.x)) * shape.scale_x;
                const f32 hy = std::abs(x.y) + std::abs(y.y) + std::abs(z.y);
                const f32 hz = (std::abs(x.z) + std::abs(y.z) + std::abs(z.z)) * shape.scale_z;
                f32 low = c.y - hy, high = c.y + hy;
                if (shape.top_amount > 0) low = high - 2 * hy * shape.top_amount;
                else high -= 2 * hy * shape.y_offset;
                if (!volume.is_box_visible(c.x - hx, low, c.z - hz, c.x + hx, high, c.z + hz))
                    return;
            }
        } else if (!volume.is_box_visible(p.x, p.y, p.z, p.x, p.y, p.z)) {
            return; // without a mesh it is a point
        }

        // The one whose origin is nearest to the cursor on the screen, not the
        // nearest to the camera (EXE 0x00875879 to 0x00875924).
        f32 sx = 0, sy = 0;
        if (!view.project_with(vp, p.x, p.y, p.z, sx, sy)) return;
        const f32 distance = (sx - mx) * (sx - mx) + (sy - my) * (sy - my);
        const bool better = best == 0 || (unit && !best_is_unit) || distance < best_distance ||
                            (distance == best_distance && s.id < best);
        if (!better) return;
        best = s.id;
        best_is_unit = unit;
        best_distance = distance;
    };

    // Who can be hit at all? Whatever reaches into the square stands beside the lines of sight
    // through its corners, from the eye to the lowest ground there can be, or by as much deeper
    // as the largest mesh reaches. That is a prop's, whose size is not known before it is asked
    // for. And what is shown is up to two ticks behind: at most 10 ogrids.
    f32 reach = 40;
    for (const auto* meshes : {sim.bone_cache(), blueprints.meshes.get()})
        if (meshes) reach = std::max(reach, meshes->largest_reach() + 10);
    f32 x0 = gx, x1 = gx, z0 = gz, z1 = gz;
    for (int corner = 0; corner < 4; ++corner) {
        std::array<f32, 3> eye{}, line{};
        const f32 off = std::max(tolerance_px, 0.0f);
        view.camera()->screen_ray(mx - view.left() + ((corner & 1) ? off : -off),
                                  my - view.top() + ((corner & 2) ? off : -off),
                                  static_cast<f32>(view.viewport_width()),
                                  static_cast<f32>(view.viewport_height()), eye, line);
        const f32 length = (eye[1] + reach) / std::max(-line[1], 0.001f);
        for (const f32 along : {0.0f, length}) {
            x0 = std::min(x0, eye[0] + line[0] * along);
            x1 = std::max(x1, eye[0] + line[0] * along);
            z0 = std::min(z0, eye[2] + line[2] * along);
            z1 = std::max(z1, eye[2] + line[2] * along);
        }
    }
    const auto nearby = registry.collect_in_rect(x0 - reach, z0 - reach, x1 + reach, z1 + reach);

    // Then a ball around its origin that holds the mesh however it is turned.
    const auto ball_near_cursor = [&](const sim::Vector3& p, const sim::BoneData* mesh, f32 sx,
                                      f32 sy, f32 sz, f32 moved) {
        f32 ball = 2 * moved;
        if (mesh && mesh->has_mesh_bounds) {
            const auto &lo = mesh->mesh_min, &hi = mesh->mesh_max;
            ball += mesh->model_scale * (std::max(std::abs(lo.x), std::abs(hi.x)) * sx +
                                         std::max(std::abs(lo.y), std::abs(hi.y)) * sy +
                                         std::max(std::abs(lo.z), std::abs(hi.z)) * sz);
        }
        return volume.is_sphere_visible(p.x, p.y, p.z, ball);
    };
    const auto near_cursor = [&](const sim::Entity& e, const sim::BoneData* mesh) {
        const auto& p = e.position();
        const auto& before = e.previous_published_position();
        return ball_near_cursor(
            p, mesh, e.scale_x(), e.scale_y(), e.scale_z(),
            std::abs(p.x - before.x) + std::abs(p.y - before.y) + std::abs(p.z - before.z));
    };
    const auto as_it_is = [&](const sim::Entity& e, const sim::BlipSnapshot* blip,
                              const sim::BoneData* mesh) {
        return Shown{e.entity_id(), &e, blip, drawn_place(transforms, e), mesh,
                     {e.scale_x(), e.scale_y(), e.scale_z()}};
    };

    using Presentation = sim::BlipSnapshot::Presentation;
    for (u32 id : nearby) {
        const auto* e = registry.find(id);
        if (!e || !e->is_unit() || e->destroyed() || !near_cursor(*e, e->bone_data()) ||
            !sim.selectable_by(*e, army))
            continue;
        // A contact is where the unit is, as its icon is. A building out of sight is where, and
        // what, it was last seen to be: below.
        const auto* blip = sim.recon_presentation_for(id, army);
        if (blip && blip->presentation() == Presentation::FrozenStructure) continue;
        consider(as_it_is(*e, blip, e->bone_data()));
    }

    if (army >= 0 && sim.fog_presentation_enabled() && sim.visibility_grid()) {
        for (const auto* blip : sim.recon_presentations(static_cast<u32>(army))) {
            const auto* live = registry.find(blip->entity_id);
            if (live && live->destroyed()) live = nullptr;
            // A jammer's false contact is no unit, and is hit as its unit would be.
            const auto* decoy = live && !live->is_unit() ? std::exchange(live, nullptr) : nullptr;
            if (live && blip->presentation() != Presentation::FrozenStructure) continue;
            // What has become of it since is nobody's business here.
            Shown s{blip->entity_id, nullptr, blip,
                    {blip->last_known_position, blip->last_known_orientation}, nullptr,
                    {blip->scale_x, blip->scale_y, blip->scale_z}};
            if (decoy) s.at = drawn_place(transforms, *decoy);
            s.mesh = live ? live->bone_data() : blueprints.mesh(sim, s.blueprint());
            if (ball_near_cursor(s.at.position, s.mesh, s.scale[0], s.scale[1], s.scale[2], 0))
                consider(s);
        }
    }

    // Trees, rocks and wrecks only from nearby (EXE 0x00875334: 150 at 0xea2d24;
    // FAF's own CanIssueReclaimOrders in worldview.lua says the same).
    if (zoom <= 150.0f && !best_is_unit)
        for (u32 id : nearby) {
            const auto* e = registry.find(id);
            if (!e || !e->is_prop() || e->destroyed() ||
                !volume.is_sphere_visible(e->position().x, e->position().y,
                                          e->position().z, reach))
                continue;
            const auto* mesh = e->bone_data();
            if (!mesh || !e->mesh_override().empty())
                if (const auto* own = blueprints.mesh(sim, e->blueprint_id(), e->mesh_override()))
                    mesh = own;
            if (near_cursor(*e, mesh)) consider(as_it_is(*e, nullptr, mesh));
        }
    if (!best_is_unit) return best;

    // Cargo and what a factory builds stand for what holds them, and an upgrade
    // for the building it replaces (EXE 0x0087594b to 0x00875b23).
    const auto* blip = sim.recon_presentation_for(best, army);
    const auto* e = registry.find(best);
    if (!e || !e->is_unit() ||
        (blip && blip->presentation() == Presentation::FrozenStructure))
        return best;
    if (const auto* by = carrier_of(sim, e))
        return by->is_unit() && (by->has_category("TRANSPORTATION") || by->has_category("FACTORY"))
                   ? by->entity_id() : best;
    const auto& unit = static_cast<const sim::Unit&>(*e);
    if (unit.is_being_built())
        for (u32 id : registry.ordered_unit_ids(unit.army())) {
            const auto* old = registry.find(id);
            if (old && !old->destroyed() && !old->is_killed() &&
                upgrades(blueprints.of(unit.blueprint_id()).upgrades_from, unit,
                         static_cast<const sim::Unit&>(*old)))
                return id;
        }
    return best;
}

u32 clicked_unit(const WorldView& view, const sim::SimState& sim, i32 army,
                 f32 mx, f32 my, f32 tolerance_px) {
    const u32 id = entity_under_mouse(view, sim, army, mx, my, tolerance_px);
    const auto* blip = sim.recon_presentation_for(id, army);
    const auto* e = sim.entity_registry().find(id);
    if (blip) return !e || !e->unselectable() ? id : 0;
    return e && e->is_unit() && unit_selectable(static_cast<const sim::Unit&>(*e)) ? id : 0;
}

CommandTargets pick_command_targets(const WorldView& wv,
                                    const sim::SimState& sim, i32 army,
                                    f32 mx, f32 my, f32 tolerance_px,
                                    unsigned want_mask) {
    CommandTargets out;
    const u32 id = entity_under_mouse(wv, sim, army, mx, my, tolerance_px);
    if (id == 0) return out;
    const auto* blip = sim.recon_presentation_for(id, army);
    const auto* e = sim.entity_registry().find(id);
    if (blip || (e && e->is_unit())) {
        const i32 owner = blip ? blip->entity_army : e->army();
        if (owner >= 0 && (want_mask & want_bit(owner == army ? TargetWant::Friendly
                                                              : TargetWant::Enemy)))
            (owner == army ? out.friendly : out.enemy) = id;
    }
    // Of a building out of sight the army goes by what kind it is, gone or not.
    const bool reclaimable = blip ? blip->seen_in_vision() && blip->categories.contains("RECLAIMABLE")
                                  : e && e->reclaimable();
    if (reclaimable && (want_mask & want_bit(TargetWant::Reclaimable))) out.reclaimable = id;
    return out;
}

u32 hovered_unit(const UIControlRegistry& registry, const sim::SimState& sim,
                 i32 army, f32 tolerance_px) {
    const auto& cursor = registry.world_cursor();
    const auto* view = static_cast<const WorldView*>(cursor.view);
    if (!view || view->destroyed() || view->hidden() || !view->camera()) return 0;
    const u32 id = entity_under_mouse(*view, sim, army, cursor.screen_x, cursor.screen_y,
                                      tolerance_px);
    const auto* e = sim.entity_registry().find(id);
    return sim.recon_presentation_for(id, army) || (e && e->is_unit()) ? id : 0;
}

u32 pick_command_target(const WorldView& wv, const sim::SimState& sim,
                        i32 army, f32 mx, f32 my, f32 tolerance_px,
                        TargetWant want) {
    const CommandTargets t = pick_command_targets(wv, sim, army, mx, my,
                                                  tolerance_px,
                                                  want_bit(want));
    switch (want) {
    case TargetWant::Enemy:       return t.enemy;
    case TargetWant::Friendly:    return t.friendly;
    case TargetWant::Reclaimable: return t.reclaimable;
    }
    return 0;
}

} // namespace osc::ui
