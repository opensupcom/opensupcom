#pragma once

#include "ui/ui_control.hpp"

#include <array>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

struct lua_State;

namespace osc::blueprints {
class BlueprintStore;
}

namespace osc::renderer {
class Camera;
class Renderer;
class RenderTransformInterpolator;
} // namespace osc::renderer

namespace osc::map {
class Terrain;
} // namespace osc::map

namespace osc::picture {
struct Picture;
} // namespace osc::picture

namespace osc::sim {
class Entity;
class SimState;
class Unit;
} // namespace osc::sim

namespace osc::ui {

class WorldView;

/// What the mouse is on: a unit, a blip of one, a tree or a wreck, or 0 (exe 0x00875100). Asked
/// when the mouse moves and once a frame; clicks, the highlight, the cursor and the orders all
/// go by the answer.
/// A square of ui_SelectTolerance pixels to each side of the cursor counts, and whatever
/// reaches into the view through it: the upright box around the turned mesh, of which
/// SelectionYOffset takes away the upper part (half of it unless the blueprint says otherwise)
/// and SelectionMeshScaleX and Z the sides. SelectionMeshUseTopAmount keeps so much of the top
/// instead, for naval factories, whose legs stand deep in the water. Aircraft with
/// UseOOBTestZoom are tested by the turned box when the camera is nearer than that.
/// Of those it is the one whose origin is nearest to the cursor on the screen, not to the
/// camera. A unit comes before any prop, and props count only up to zoom 150.
/// Never the dead; UNTARGETABLE without SELECTABLE or FERRYBEACON; what is in a CARRIER; a
/// jammer's echo that is known to be one; of other armies what is off the playable ground or
/// busy, and what `army` knows nothing of. Cargo stands for its transport, a unit in a factory
/// for the factory, and an unfinished upgrade for the building it replaces.
u32 entity_under_mouse(const WorldView& view, const sim::SimState& sim, i32 army,
                       f32 mx, f32 my, f32 tolerance_px);

/// The unit a click takes: the one under the mouse if it can be selected at all (exe
/// 0x0086b410), else 0. Retail wants it to be one's own; here others can be selected and looked
/// at.
u32 clicked_unit(const WorldView& view, const sim::SimState& sim, i32 army,
                 f32 mx, f32 my, f32 tolerance_px);

/// The army's units of the same blueprint. A double-click takes those in view that are not
/// being upgraded, a Ctrl-click those on the whole map that are not being built.
std::vector<u32> same_type_selection(const WorldView& wv,
                                     const sim::SimState& sim, i32 army,
                                     u32 anchor, bool in_frustum);

/// Retail's UserUnit::IsSelectable (exe 0x008c62a0; slot 0x30 of the UserUnit
/// vtable at 0x00e9cac4), which every way of selecting several units asks. A
/// unit is refused while it is busy and mobile (an ACU still warping in; a POD
/// is exempt), marked unselectable, dead, or under construction (a FACTORY is
/// exempt, so its queue can be filled early; on FAF a CQUEMOV unit too), and
/// always without SELECTABLE.
bool unit_selectable(const sim::Unit& unit);

// -- What an order is aimed at --
// From WorldViewParams of /lua/ui/controls/worldview.lua, in pixels.
inline constexpr f32 UI_SELECT_TOLERANCE_DEFAULT = 7.0f;

/// What a command wants: Attack and Capture an enemy, Guard a friend, Reclaim whatever can be
/// reclaimed, Repair a friend or a wreck.
enum class TargetWant { Enemy, Friendly, Reclaimable };

constexpr unsigned want_bit(TargetWant w) {
    return 1u << static_cast<unsigned>(w);
}

/// entity_under_mouse, if the order can have it, else 0. There is no second choice: a friend
/// nearer to the cursor leaves an attack without the enemy there.
u32 pick_command_target(const WorldView& wv, const sim::SimState& sim,
                        i32 army, f32 mx, f32 my, f32 tolerance_px,
                        TargetWant want);

/// The same sorted by what it could be to an order; one entity can be two of them.
struct CommandTargets {
    u32 enemy = 0;
    u32 friendly = 0;
    u32 reclaimable = 0;
};
/// `want_mask` is an OR of `want_bit(...)`; the others stay 0.
CommandTargets pick_command_targets(const WorldView& wv,
                                    const sim::SimState& sim, i32 army,
                                    f32 mx, f32 my, f32 tolerance_px,
                                    unsigned want_mask);

/// The unit under the mouse in whichever view it is, whoever owns it, or 0 (EXE
/// 0x875100, 0x8751b8). SetHighlightEnabled(false) keeps it empty (0x875b2e).
u32 hovered_unit(const UIControlRegistry& registry, const sim::SimState& sim,
                 i32 army, f32 tolerance_px);

/// What is seen at a point of the screen: the ground, or the water over it. The click and the
/// preview of a building both ask this.
bool pick_terrain_point(const renderer::Camera& cam, const map::Terrain* terrain,
                        f32 sx, f32 sy, f32 vw, f32 vh,
                        f32& wx, f32& wy, f32& wz);

/// How many ogrids wide a pixel is at a place, in a view of this size
/// (GeomCamera3::PixelLODMetric, exe 0x004717c0).
f32 pixel_size(const renderer::Camera& camera, f32 vw, f32 vh, f32 x, f32 y, f32 z);

/// While a building is to be placed that needs a deposit: on to the nearest one, if it is
/// near enough to the point of the ground that the mouse is on, whether something stands
/// on it or not (exe 0x00875bd6..0x00875dbb).
void draw_to_deposit(lua_State* L, const sim::SimState& sim, const renderer::Camera& camera,
                     f32 vw, f32 vh, f32& wx, f32& wy, f32& wz);

/// Where the mouse is in the world, as the original keeps it (session +0x4c4): the point
/// of the ground, or the deposit it is drawn to. The preview, a click, the beginning of a
/// row, the range ring of the building and GetMouseWorldPos all go by it.
bool place_under_mouse(lua_State* L, const sim::SimState& sim, const WorldView& view, f32 sx,
                       f32 sy, f32& wx, f32& wy, f32& wz);

/// A footprint of odd size has its middle in the middle of a cell (x.5), an even one on the
/// edge of one. For the preview and the order.
void snap_build_site(f32 foot_x, f32 foot_z, f32& wx, f32& wz);

/// One place in a row of buildings.
struct BuildLineSite {
    f32 x = 0.0f;
    f32 z = 0.0f;
};

/// The places of a press at (ax, az) and a drag to (bx, bz): one where the press was and
/// one more after every whole step, straight towards the end, the steps counted along the
/// longer side of the drag (exe 0x0040dad0; both ends in whole cells, 0x0057fdd0). A step
/// is `step_x` when that side is x, else `step_z`; with one of 0 there is no row. What is
/// left over at the end gets nothing. Nothing here knows of water, slopes or neighbours.
std::vector<BuildLineSite> build_line_sites(f32 ax, f32 az, f32 bx, f32 bz,
                                            f32 foot_x, f32 foot_z,
                                            f32 step_x, f32 step_z);

/// The control that shows the world, with its camera.
class WorldView : public UIControl {
public:
    explicit WorldView();
    ~WorldView() override;

    void register_camera(const std::string& name, renderer::Camera* cam);
    /// Give the view a camera of its own over a map of this size, as every
    /// view has in retail (the constructor creates it by name, EXE 0x874380,
    /// and the destructor deletes it). Its viewport is the control, not the
    /// window.
    void create_camera(const std::string& name, const map::Terrain* terrain,
                       f32 map_width, f32 map_height);
    bool has_own_camera() const { return own_camera_ != nullptr; }
    renderer::Camera* camera() const { return camera_; }
    /// From now on a point on the screen means what it did through this camera and with these places:
    /// those of the picture that somebody clicked into. Null for what is so now. Only for looking
    /// things up; what moves the view takes camera().
    void look_through(const renderer::Camera* seen, const renderer::RenderTransformInterpolator* places) {
        seen_ = seen;
        seen_places_ = places;
    }
    const renderer::Camera& seen_camera() const { return *(seen_ ? seen_ : camera_); }
    const std::string& camera_name() const { return camera_name_; }

    void set_terrain(const map::Terrain* t) { terrain_ = t; }
    const map::Terrain* terrain() const { return terrain_; }

    void set_renderer(renderer::Renderer* r);
    renderer::Renderer* renderer() const { return renderer_; }
    /// Where things are shown between two ticks: the renderer's. Null: where they are.
    void set_transforms(const renderer::RenderTransformInterpolator* t) { transforms_ = t; }
    const renderer::RenderTransformInterpolator* transforms() const { return seen_places_ ? seen_places_ : transforms_; }

    // -- Size --
    // The window's. A view with a camera of its own is as large as its control and stands where
    // that does: see place().
    void set_viewport(u32 w, u32 h) {
        if (own_camera_) return;
        viewport_w_ = w;
        viewport_h_ = h;
    }
    /// Where the control of a view with its own camera is, in the space the UI
    /// is laid out in (CMauiControl::DoRender to CameraSetViewport, EXE
    /// 0x874b20). Screen points below, in and out, are in that space too.
    void place(f32 left, f32 top, f32 width, f32 height);
    f32 left() const { return left_; }
    f32 top() const { return top_; }
    bool contains(f32 sx, f32 sy) const {
        return sx >= left_ && sy >= top_ &&
               sx < left_ + static_cast<f32>(viewport_w_) &&
               sy < top_ + static_cast<f32>(viewport_h_);
    }
    u32 viewport_width() const { return viewport_w_; }
    u32 viewport_height() const { return viewport_h_; }

    // -- Projection --
    // From the world to the screen. True if the point is in front of the camera.
    bool project(f32 wx, f32 wy, f32 wz, f32& sx, f32& sy) const;

    /// `project` without its behind-the-camera test and from the corner of the
    /// view: what the script-facing Project returns (EXE 0x878a80 divides by w
    /// whatever its sign; the callers add self.Left() and self.Top()). Leaves
    /// sx/sy alone without a camera or viewport.
    void project_unclipped(f32 wx, f32 wy, f32 wz, f32& sx, f32& sy) const;

    /// How far away a point is, as the camera looks; -1 behind it.
    f32 camera_depth(f32 wx, f32 wy, f32 wz) const;

    /// For many points: the matrix once, and then the two functions that take it, because
    /// making it costs a good deal. All noughts without a camera, which those two refuse.
    std::array<f32, 16> view_proj_matrix() const;
    bool project_with(const std::array<f32, 16>& vp, f32 wx, f32 wy, f32 wz,
                      f32& sx, f32& sy) const;
    f32 camera_depth_with(const std::array<f32, 16>& vp,
                          f32 wx, f32 wy, f32 wz) const;

    /// With the height of the ground.
    bool get_mouse_world_pos(f32 sx, f32 sy, f32& wx, f32& wy, f32& wz) const;

    void zoom_scale(f32 x, f32 y, f32 rotation, f32 delta);

    // -- Selecting with a rectangle --
    // In pixels and in order (x0 <= x1, y0 <= y1). The view draws it over the world and under
    // every panel, as in retail (exe 0x00874c27).
    struct SelectionBox {
        f32 x0 = 0, y0 = 0, x1 = 0, y1 = 0;
    };
    const std::optional<SelectionBox>& selection_box() const {
        return selection_box_;
    }
    void set_selection_box(std::optional<SelectionBox> box) {
        selection_box_ = box;
    }

    /// The units a rectangle is about: `army`'s own that may be selected and
    /// whose bounds reach into the part of the view inside it (EXE 0x869af0,
    /// 0x869a00). These are shown as selected while it is dragged.
    std::vector<u32> units_in_box(const sim::SimState& sim, i32 army,
                                  const SelectionBox& box) const;
    /// The closer look a release without Shift takes at one of them: its mesh's
    /// own box, turned as the unit is and with its half sizes times `scale`
    /// (SelectionMeshScale), against the same volume (EXE 0x869758).
    bool mesh_in_box(const sim::Entity& entity, const SelectionBox& box,
                     const std::array<f32, 3>& scale) const;

    bool is_cartographic() const { return cartographic_; }
    /// The drawn map, seen straight down: its camera becomes a parallel one
    /// and no longer shakes (EXE 0x8737e0).
    void set_cartographic(bool c);

    /// EnableResourceRendering: mass and hydrocarbon markers in this view. On
    /// from the constructor (EXE 0x874125).
    bool resources_shown() const { return resources_shown_; }
    void set_resources_shown(bool on) { resources_shown_ = on; }

    /// The camera a left click moves (the constructor's trackCamera).
    const std::string& tracked_camera() const { return tracked_camera_; }
    void set_tracked_camera(std::string name) { tracked_camera_ = std::move(name); }

    /// LockInput and UnlockInput count (EXE 0x877ee8, 0x877dc7): who locks twice has to unlock
    /// twice. A locked view is not moved by the keys or the sides of the screen.
    bool is_input_locked() const { return input_locks_ > 0; }
    void lock_input() { ++input_locks_; }
    void unlock_input() { --input_locks_; }

    bool highlight_enabled() const { return highlight_enabled_; }
    void set_highlight_enabled(bool e) { highlight_enabled_ = e; }

    /// Whether the arrow keys and the sides of the screen move this one.
    bool gets_global_camera_commands() const { return global_cam_cmds_; }
    void set_global_camera_commands(bool g) { global_cam_cmds_ = g; }

    /// The interface's Lua state, where the blueprints say how they are to be hit, and
    /// its own store of them.
    void set_lua(lua_State* L, blueprints::BlueprintStore* store);
    struct Blueprints;
    Blueprints& blueprints() const { return *blueprints_; }

    bool is_minimap() const { return is_minimap_; }
    void set_minimap(bool m) { is_minimap_ = m; }

    /// FAF's SetCustomRender: calls the scripts' OnRenderWorld(delta) once a frame. The
    /// UI_Draw* functions work only then.
    bool custom_render_enabled() const { return custom_render_enabled_; }
    void set_custom_render_enabled(bool enabled) {
        custom_render_enabled_ = enabled;
    }

private:
    renderer::Camera* camera_ = nullptr;
    const renderer::Camera* seen_ = nullptr; ///< see look_through()
    const renderer::RenderTransformInterpolator* seen_places_ = nullptr;
    std::unique_ptr<renderer::Camera> own_camera_;
    const map::Terrain* terrain_ = nullptr;
    renderer::Renderer* renderer_ = nullptr;
    const renderer::RenderTransformInterpolator* transforms_ = nullptr;
    std::string camera_name_;
    u32 viewport_w_ = 0;
    u32 viewport_h_ = 0;
    f32 left_ = 0, top_ = 0;
    std::string tracked_camera_;
    bool resources_shown_ = true;
    bool cartographic_ = false;
    i32 input_locks_ = 0;
    bool highlight_enabled_ = true;
    bool global_cam_cmds_ = false;
    bool is_minimap_ = false;
    bool custom_render_enabled_ = false;
    std::optional<SelectionBox> selection_box_;
    std::unique_ptr<Blueprints> blueprints_;
};

/// The view whose camera goes by this name (RCamManager::GetCamera, EXE
/// 0x7b2080), or null.
WorldView* find_world_view(const UIControlRegistry& registry,
                           std::string_view camera_name);

/// Each camera that follows a unit looks at where it is drawn in this frame.
void follow_units(const UIControlRegistry& registry, const picture::Picture& picture,
                  const renderer::RenderTransformInterpolator& drawn);

/// `cam_SetLOD camera scale` (EXE 0x7b5550), and `SC_CameraScaleLOD` with an option's
/// 0, 1 or 2 (0x912500): that much for the cameras there are and those to come.
void set_camera_lod(const UIControlRegistry& registry, std::string_view camera_name, f32 scale);
void scale_camera_lod(const UIControlRegistry& registry, i32 detail);

/// Tell every camera there is of the part of the map that is played on. False
/// when it holds nothing of the map; the cameras keep to the old one then.
bool show_playable_rect(const UIControlRegistry& registry);

/// Put every view that has a camera of its own where its control is now, and
/// let that camera have its frame. Once a frame, before the first event.
void frame_world_views(lua_State* L, blueprints::BlueprintStore* store,
                       const UIControlRegistry& registry, f32 dt);

} // namespace osc::ui
