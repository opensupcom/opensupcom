#pragma once

#include "core/types.hpp"
#include "sim/waitable.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <optional>
#include <utility>
#include <vector>

namespace osc::map {
class Terrain;
} // namespace osc::map

namespace osc::renderer {

/// The camera. It goes round a point on the ground in the middle of the screen: the arrow keys
/// and the middle button move it, the wheel zooms, the space bar and the mouse turn it.
/// Zoom, pitch and field of view belong together as in retail (CameraImpl, Moho; the numbers
/// are its console variables, at 0x10899248):
///   maxZoom = max(mapWidth + 5, (mapDepth + 5) * width / height) * cam_MaxZoomMult    0x10370670
///   t       = (clamp(ln zoom, ln NearZoom, ln maxZoom) - ln NearZoom)
///             / (ln maxZoom - ln NearZoom)                                            0x10372710
///   pitch   = lerp(cam_NearPitch, cam_FarPitch, t)                                    0x10372bb6
///   fov     = lerp(cam_NearFOV, cam_FarFOV, t)                                        0x1037277c
/// The zoom is a width: so many ogrids are seen from side to side at the point looked at. The
/// field of view goes across the wider side, and the eye stands 0.5 * zoom / tan(fov / 2) away
/// (exe 0x007b18e2). Pitch is measured down from the horizon, so 89.9 degrees is straight from
/// above.
/// Only the zoom moves smoothly, and the others follow it (0x103727c0): in log2, by (|d| *
/// cam_ZoomSpeedLarge + cam_ZoomSpeedSmall) * dt towards the target and never past it. The
/// wheel moves the target: targetZoom *= 2^(-cam_ZoomAmount * notches).
class Camera {
public:
    /// Retail's cam_* values, in degrees.
    static constexpr f32 CAM_NEAR_ZOOM = 5.0f;        // 0x10899248
    static constexpr f32 CAM_NEAR_FOV = 65.0f;        // 0x1089924c
    static constexpr f32 CAM_FAR_FOV = 60.0f;         // 0x10899250
    static constexpr f32 CAM_NEAR_PITCH = 40.0f;      // 0x10899254
    static constexpr f32 CAM_FAR_PITCH = 89.9f;       // 0x10899258
    static constexpr f32 CAM_ZOOM_AMOUNT = 0.4f;      // 0x1089925c
    static constexpr f32 CAM_ZOOM_SPEED_SMALL = 0.5f; // 0x10899260
    static constexpr f32 CAM_ZOOM_SPEED_LARGE = 5.0f; // 0x10899264
    static constexpr f32 CAM_MAX_ZOOM_MULT = 1.1f;    // 0x10899280
    /// Between which it may be tilted by hand, in radians (exe 0x007ae335, 0x007ae345). Below
    /// the first it would look at the sky.
    static constexpr f32 CAM_MIN_SPIN_PITCH = 0.1f;   // 0x1089927c
    static constexpr f32 CAM_MAX_SPIN_PITCH = 1.56079638f; // EXE 0xea2b74
    /// The degrees the camera turns when the mouse crosses the screen, and how fast it pans
    /// (exe 0x00fb7ebc, 0x00fb7ec0).
    static constexpr f32 CAM_SPIN_SPEED = 360.0f;
    static constexpr f32 CAM_PAN_SPEED = 1.0f;
    /// Added to each side of the map.
    static constexpr f32 CAM_MAX_ZOOM_PAD = 5.0f;
    /// How much farther away a minimap's camera counts as being, for everything that asks for a
    /// level of detail.
    static constexpr f32 CAM_DEFAULT_MINI_LOD = 1.8f;

    /// The camera of a new match: as reset() leaves it, before it is told how large its view is
    /// or how far out it may go (exe 0x007af32f).
    void init(f32 map_width, f32 map_height);

    /// The straight-down parallel view a cartographic WorldView is drawn with (CameraSetOrtho,
    /// exe 0x007adfa0). Its zoom is the width of what is seen, in ogrids, and its height
    /// follows the shape of the viewport.
    void set_ortho(bool on) { ortho_ = on; }
    bool ortho() const { return ortho_; }

    /// The size of the control it is seen in (CameraSetViewport, exe 0x007ae010). The largest
    /// zoom and lod_plane() go by its shape.
    void set_viewport(f32 w, f32 h) { aspect_ = w > 0 && h > 0 ? w / h : 1.0f; }

    /// Camera:SetMaxZoomMult (exe 0x007ae950), one number for each camera.
    void set_max_zoom_mult(f32 mult) { max_zoom_mult_ = mult; }
    f32 max_zoom_mult() const { return max_zoom_mult_; }

    /// SetLODScale (exe 0x007ae880): how much farther away everything counts as being for
    /// lod_plane(). CanShake (exe 0x007ae6b0).
    void set_lod_scale(f32 scale) { lod_scale_ = scale; }
    f32 lod_scale() const { return lod_scale_; }
    void set_can_shake(bool can) { can_shake_ = can; }

    /// CameraReset (exe 0x007af630): the middle of the map, all the way out and not turned, at
    /// once.
    void reset();

    /// TargetLocation with no time to get there (exe 0x007af880): the zoom that was on its way
    /// arrives too.
    void target_location(f32 x, f32 z);

    /// Where the scripts send it, at once or on the way for so many seconds. TargetBox (exe
    /// 0x007af970): the middle of the box, and as wide as its longer side. TargetManual (exe
    /// 0x007b02d0): turned and tilted too, and that stays like after a spin, until
    /// revert_rotation() or reset(). A place above the ground is seen in the middle of the
    /// picture; without a height it is on the ground.
    void target_box(f32 x0, f32 z0, f32 x1, f32 z1, f32 seconds = 0);
    struct Aim {
        f32 x = 0, z = 0;
        std::optional<f32> y;
    };
    void target_manual(const Aim& at, f32 heading, f32 pitch, f32 zoom, f32 seconds = 0);
    void target_manual(f32 x, f32 z, f32 heading, f32 pitch, f32 zoom, f32 seconds = 0) {
        target_manual({x, z, {}}, heading, pitch, zoom, seconds);
    }
    /// SetZoom (Moho 0x103720c0): TargetManual where it is or is going, tilted as it is.
    void zoom_to(f32 zoom, f32 seconds = 0);
    /// TargetEntities (exe 0x007afbd0), UI_TrackUnit: it looks at the first of these units
    /// wherever that goes, and at the next when that is gone. The zoom stays what it is, can be
    /// changed, and does not make for the mouse meanwhile. Whatever else moves the camera ends
    /// it.
    void follow(std::vector<u32> units);
    /// The same for Camera:TrackEntities: the first of them is at `at`, and in so many seconds
    /// the camera is there and has this zoom.
    void follow(std::vector<u32> units, const Aim& at, f32 zoom, f32 seconds);
    void follow_nothing() { followed_.clear(); }
    u32 followed() const { return followed_.empty() ? 0 : followed_.front(); }
    /// The unit followed is here in this frame, or it is gone (exe 0x007b06a0).
    void look_at_followed(f32 x, f32 y, f32 z);
    void followed_is_gone();
    /// Has it begun or stopped to follow since this was last asked?
    bool take_follow_change() {
        const bool now = followed() != 0;
        return std::exchange(follow_told_, now) != now;
    }
    /// CameraHoldRotation: turned and tilted as it is now.
    void hold_rotation();
    /// Camera:Spin (exe 0x007b4ea0): by itself so many times round in a second, as it was last
    /// turned by target_manual(), and so many ogrids farther out. Until something else moves it.
    void turn_by_itself(f32 rounds, f32 zoom);
    /// Camera:UseGameClock and UseSystemClock (exe 0x007b50a0, 0x007b51d0): it goes by the time of
    /// the match, with its speed and its pauses, or by the clock on the wall.
    void use_game_clock(bool on) { game_clock_ = on; }
    /// EnableEaseInOut (0x007b5300), and SetAccMode (0x007ae400): how a move begins and ends.
    enum class Pace { Linear, FastInSlowOut, SlowInOut };
    void set_ease(bool on) { ease_ = on; }
    void set_pace(Pace pace) { pace_ = pace; }

    /// What WaitFor(camera) waits for (CameraImpl +0xc): that the last move with a time has come to
    /// its end. An order without a time takes its place and no end comes, until that of the next
    /// (0x007aea50, 0x007b1130).
    class Arrival final : public sim::Waitable {
    public:
        Arrival() : Waitable(Side::Watcher) {}
        Arrival(const Arrival& other) : Waitable(Side::Watcher), there(other.there) {}
        Arrival& operator=(const Arrival& other) {
            there = other.there;
            return *this;
        }
        bool is_done() const override { return there; }
        bool is_cancelled() const override { return false; }
        bool polled() const override { return true; }
        std::string describe() const override { return "a camera on its way"; }
        bool there = true;
    };
    const Arrival& arrival() const { return arrival_; }
    Arrival& arrival() { return arrival_; }
    /// A capture that says where the camera stands is not taken to the commander by the start
    /// of the match: no move that takes time begins.
    void hold_still() { still_ = true; }

    /// GetMaxZoom.
    f32 max_zoom() const;

    /// The t of the formulas above, 0 to 1.
    f32 zoom_fraction() const;

    /// Pitch and field of view in radians. Public for the tests.
    f32 zoom_pitch() const;
    f32 zoom_fov() const;

    /// The target after so many steps of the wheel (Moho 0x103714c0).
    f32 wheel_target_zoom(f32 notches, f32 zoom_amount = CAM_ZOOM_AMOUNT) const;

    /// One step of the zoom (Moho 0x103727c0).
    static f32 ease_zoom(f32 zoom, f32 target_zoom, f32 dt);

    /// The pixel that stays in its place when the camera comes closer: where the mouse was at
    /// the last step of the wheel (CameraSetPivot, exe 0x007af7d0). With the size of the view
    /// in which it is.
    void set_zoom_pivot(f32 px, f32 py, f32 viewport_w, f32 viewport_h);
    bool zoom_pivot_armed() const { return zoom_pivot_armed_; }

    /// The ground or water under a screen point, whichever the ray meets first:
    /// CameraScreenToSurface (exe 0x007ae140), which the mouse's world position and the zoom
    /// anchor both ask. Without terrain, the plane y=0.
    bool surface_under(const map::Terrain* terrain, f32 screen_x, f32 screen_y,
                       f32 window_w, f32 window_h,
                       f32& wx, f32& wy, f32& wz) const;

    /// The place under that pixel. Public for the tests.
    bool zoom_pivot_surface_point(f32& wx, f32& wy, f32& wz) const;

    /// Keeps the point looked at within the ground in play, less a margin that grows with the
    /// zoom (ClampTargetPos, Moho 0x103724e0): zoom / maxZoom * half the side. All the way out
    /// only the middle is left. Public for the tests.
    void clamp_target_pos();

    /// The part of the map that is played on: the whole of it from init() on, until a scenario
    /// names another. How far out the zoom goes, how far the focus and where reset() puts it
    /// follow it. Each edge is brought into the map first. False when nothing is left then: the
    /// old part stays (exe 0x0057e8c0).
    bool set_playable_rect(f32 x0, f32 z0, f32 x1, f32 z1);
    /// x0, z0, x1, z1 of it, and of the whole map.
    std::array<f32, 4> playable_rect() const { return {play_x0_, play_z0_, play_x1_, play_z1_}; }
    std::array<f32, 4> whole_map() const { return {0, 0, map_w_, map_h_}; }
    /// The longer side of it, in squares.
    f32 ground_in_play() const { return std::max(play_x1_ - play_x0_, play_z1_ - play_z0_); }
    /// Whether a thing at this place is on it. All of them, while none is named.
    bool plays_on(f32 x, f32 z) const {
        return !part_ || (std::trunc(x) >= play_x0_ && std::trunc(x) < play_x1_ &&
                          std::trunc(z) >= play_z0_ && std::trunc(z) < play_z1_);
    }

    /// One frame of the zoom (exe 0x007b0c8e). When it comes closer the point looked at moves
    /// towards the place under the pixel, by newZoom / oldZoom, so that this place stays under
    /// it. The place is found again in every frame. Not on the way out, as in retail. Public
    /// for the tests.
    void step_zoom(f32 dt);

    /// The mouse on the camera. `dx`, `dy` are the pixels it moved (y down) in a view
    /// `viewport_w` pixels wide. Spin (exe 0x007ae270) turns the eye round the point looked at
    /// and keeps the pitch away from the zoom curve until revert_rotation() (0x007ae3d0) has
    /// brought both angles home, a tenth of a radian per step_rotation() (0x007b0f88). Pan
    /// (0x007ae490) slides that point over the ground, by the zoom for each screen width of
    /// travel.
    void spin(f32 dx, f32 dy, f32 viewport_w);
    void pan(f32 dx, f32 dy, f32 viewport_w);
    void revert_rotation();
    /// `Cam_Free`, Ctrl-V: the edge of the map holds it no more (exe 0x007b0dab), and it may be
    /// spun from any height and stays as it was turned (0x00876562, 0x008760e9).
    void set_free(bool on) { free_ = on; }
    bool free() const { return free_; }
    void step_rotation();
    bool spinning() const { return spinning_; }

    /// One frame: the move under way, or the zoom's ease and the way back from a spin. The keys
    /// and the sides of the screen are the world view's (UIDispatch::drive_views). `match_dt` is
    /// what has passed in the match, 0 in a pause.
    void frame(f32 dt, f32 match_dt);
    void frame(f32 dt) { frame(dt, dt); }

    /// World-to-view matrix of the frame, camera shake included. Rows 0 and 1 are the camera's
    /// right and up axes in world space.
    std::array<f32, 16> view() const;

    /// The camera as the shaders see it. Matrix and axes come from one view matrix, as in
    /// retail (Moho 0x1008e737).
    struct ViewConstants {
        std::array<f32, 16> view_proj{};
        std::array<f32, 3> eye{};   ///< without shake; lighting and fog
        std::array<f32, 3> right{}; ///< billboard and beam width axes
        std::array<f32, 3> up{};
        std::array<f32, 3> back{}; ///< from the scene toward the viewer
    };
    ViewConstants view_constants(f32 aspect) const;
    /// The same, seen in the water plane.
    ViewConstants reflected_view_constants(f32 aspect, f32 water_y) const;

    /// Combined view * projection matrix (column-major, Vulkan conventions).
    std::array<f32, 16> view_proj(f32 aspect) const { return view_proj(aspect, far_plane()); }
    /// The same solid cut off nearer: the part of the view that shadows fall in.
    std::array<f32, 16> view_proj(f32 aspect, f32 far_plane) const;
    /// What is drawn is between these, in front of the eye: a hundredth of its distance, and
    /// that distance and 17000 more (exe 0x007b18c0).
    f32 near_plane() const;
    f32 far_plane() const;

    /// The reflection in the water, with the same lens and the same shaking.
    std::array<f32, 16> reflected_view_proj(f32 aspect, f32 water_y) const;

    f32 target_x() const { return target_x_; }
    f32 target_z() const { return target_z_; }
    /// The zoom: the width of the view at the point looked at (CameraImpl +0x354).
    f32 distance() const { return distance_; }
    /// How far the eye stands from there (+0x35c).
    f32 eye_distance() const;
    f32 target_distance() const { return target_distance_; }

    void eye_position(f32& out_x, f32& out_y, f32& out_z) const;

    /// How deep in the picture a place is, along the view, with the shaking. The marks on the
    /// ground go by it.
    f32 view_depth(f32 world_x, f32 world_y, f32 world_z) const;

    /// The engine's LOD metric as a plane: dot with (x, y, z, 1) gives how many ogrids wide the
    /// view is at that point's depth, times the LOD scale, which is the player's option Level
    /// Of Detail. Every LODCutoff, icons, decals and life bars go by it
    /// (GeomCamera3::LODMetric, Moho 0x1002df90). For the size of a pixel there is
    /// pixel_plane().
    std::array<f32, 4> lod_plane(f32 aspect) const { return width_plane(aspect, lod_scale_); }
    /// The same for the view it was last given (set_viewport).
    std::array<f32, 4> lod_plane() const { return lod_plane(aspect_); }

    /// How many ogrids one pixel is at a point's depth, as a plane like that one, in a view
    /// `width` pixels wide. No option changes it (exe 0x00470a9e). The lines of the orders, the
    /// selection's brackets and all that is so many pixels large go by it.
    std::array<f32, 4> pixel_plane(f32 width, f32 aspect) const {
        return width_plane(aspect, 1.0f / width);
    }
    std::array<f32, 4> pixel_plane(f32 width) const { return pixel_plane(width, aspect_); }

    /// Sets the zoom at once, and the pitch goes back to the curve.
    void set_distance(f32 d);
    /// Moves only the target; the zoom follows in update().
    void set_target_distance(f32 d);
    void set_target(f32 x, f32 z) {
        target_x_ = x;
        target_z_ = z;
        move_ = {};
        turning_ = false;
        back_to_the_ground();
        follow_nothing();
    }

    /// The ray through a screen pixel: from the eye, `dir` of length one.
    bool screen_ray(f32 screen_x, f32 screen_y, f32 window_w, f32 window_h,
                    std::array<f32, 3>& from, std::array<f32, 3>& dir) const;

    /// Where the ray through a pixel meets y = ground_y. False if it does not.
    bool screen_to_world(f32 screen_x, f32 screen_y,
                         f32 window_w, f32 window_h,
                         f32 ground_y,
                         f32& out_x, f32& out_z) const;

    f32 yaw() const { return yaw_; }

    /// The pitch that is drawn with: retail's curve, unless it is pinned (`--camera-pitch`, a
    /// test) or the player turns the view.
    f32 pitch() const {
        return pitch_pinned_ || spinning_ ? pitch_ : zoom_pitch();
    }
    bool pitch_pinned() const { return pitch_pinned_; }

    /// The field of view that is drawn with, in radians, from top to bottom of a view of that
    /// shape.
    f32 fov_y(f32 aspect) const;
    bool fov_pinned() const { return fov_pinned_; }

    void set_yaw(f32 y) { yaw_ = y; }
    /// Pins the pitch until the next zoom, within the same limits as by hand: at 0 and below
    /// the camera would look at the sky.
    void set_pitch(f32 p) {
        constexpr f32 kDeg2Rad = 0.01745329252f;
        pitch_ = std::clamp(p, CAM_MIN_SPIN_PITCH,
                            CAM_FAR_PITCH * kDeg2Rad);
        pitch_pinned_ = true;
    }
    /// Back to the curve.
    void clear_pitch_pin() { pitch_pinned_ = false; }

    /// Pins the field of view (radians, top to bottom), for a capture whose analysis depends on
    /// an exact framing. The distance is then just that, how far away the eye is, and at most
    /// 1.1 maps. It stays when the camera zooms. Retail has nothing like it.
    void set_fov(f32 radians) { fov_ = radians; fov_pinned_ = true; }
    void clear_fov_pin() { fov_pinned_ = false; }

    /// Adds to the shaking. Once a frame.
    void apply_shake(f32 intensity);

    /// The ground on which the camera goes. Null is fine, as in the menu: then it is y = 0.
    void set_terrain(const map::Terrain* t) { terrain_ = t; }

    /// The height of the ground at the point looked at, from which everything is measured.
    f32 target_y() const;

private:
    std::array<f32, 4> width_plane(f32 aspect, f32 times) const;

    using Place = std::array<f32, 3>;
    /// A move under way (TimedMoveInit, exe 0x007aea50), and from where. It goes to aim_,
    /// target_distance_, goal_heading_ and goal_pitch_, all of which can still change.
    struct Move {
        f32 seconds = 0, passed = 0; ///< none with 0 seconds
        Place from{};
        f32 heading = 0, pitch = 0, zoom = 0;
    } move_;
    bool go(const Aim& to, f32 zoom, f32 seconds);
    void step_move(f32 dt);
    /// This place in the middle of the picture: the ground on the line of sight through it is
    /// looked at (ClampFocusPos, exe 0x007b0a00). On its way the camera looks at a place under the
    /// ground itself (0x007b184c).
    void look_at(const Place& place, bool on_its_way);
    void look_at_aim();
    f32 ground_at(f32 x, f32 z) const;
    /// What it was sent to or follows (+0x380), as long as that need not be on the ground.
    std::optional<Aim> aim_;
    /// The height of what is looked at, when that is under the ground: a move is a straight line
    /// and goes through hills.
    std::optional<f32> under_ground_;
    void back_to_the_ground() {
        aim_.reset();
        under_ground_.reset();
    }
    /// Turned by the scripts (+0x37c is 4), and how: heading and pitch go to these (+0x350, +0x348),
    /// and by so much on in each second (+0x374, +0x378).
    bool turning_ = false;
    f32 goal_heading_ = 0, goal_pitch_ = 0;
    f32 rounds_per_second_ = 0, zoom_per_second_ = 0;
    bool game_clock_ = false; // +0x3bc
    bool ease_ = true;        // +0x3cc
    Pace pace_ = Pace::Linear; // +0x450
    Arrival arrival_;
    bool still_ = false;
    /// Pan: a move under way ends beside its goal.
    void shift_target(f32 dx, f32 dz);

    std::vector<u32> followed_;
    bool follow_told_ = false;

    f32 target_x_ = 0;
    f32 target_z_ = 0;
    const map::Terrain* terrain_ = nullptr;

    // The zoom, and the turn and tilt of the eye round the target
    f32 distance_ = 300.0f;
    f32 target_distance_ = 300.0f;  // retail CameraImpl +0x358
    f32 yaw_ = 0.0f;        // radians, 0 = looking along +Z
    // Only while they are pinned.
    f32 pitch_ = 0.87f;
    bool pitch_pinned_ = false;
    f32 fov_ = 0.785f;
    bool fov_pinned_ = false;

    f32 map_w_ = 1024;
    f32 map_h_ = 1024;
    f32 play_x0_ = 0, play_z0_ = 0, play_x1_ = 1024, play_z1_ = 1024;
    bool part_ = false; ///< a scenario has named a part

    bool ortho_ = false;      // CameraImpl +0x33c
    f32 aspect_ = 1.0f;       // +0x338
    f32 max_zoom_mult_ = CAM_MAX_ZOOM_MULT; // +0x850
    f32 lod_scale_ = 1.0f;    // GeomCamera3 +0x280
    bool can_shake_ = true;

    /// Eye and look-at point of the parallel view, `x`, `z` its middle.
    std::array<f32, 16> ortho_view(f32 x, f32 z) const;
    std::array<f32, 16> projection(f32 aspect, f32 far_plane) const;
    /// How much wider the view gets with each ogrid of depth.
    f32 width_per_depth(f32 aspect) const;

    // Spun by hand (retail CameraImpl +0x33d), and on the way back (+0x33e).
    bool spinning_ = false;
    bool reverting_ = false;
    bool free_ = false;

    // The pixel of set_zoom_pivot() and the view it is in. Before the first step of the wheel
    // there is none, and the middle stays in its place; in retail it would be the upper left
    // corner.
    f32 zoom_pivot_x_ = 0;
    f32 zoom_pivot_y_ = 0;
    f32 zoom_viewport_w_ = 0;
    f32 zoom_viewport_h_ = 0;
    bool zoom_pivot_armed_ = false;

    f32 shake_intensity_ = 0;
};

/// Camera::lod_plane() or Camera::pixel_plane() at a point.
inline f32 lod_metric(const std::array<f32, 4>& plane, f32 x, f32 y, f32 z) {
    return plane[0] * x + plane[1] * y + plane[2] * z + plane[3];
}
/// Camera::lod_plane() at the point the camera looks at.
inline f32 target_width(const Camera& camera) {
    return lod_metric(camera.lod_plane(), camera.target_x(), camera.target_y(), camera.target_z());
}

struct FogRange {
    f32 start = 0.0f, end = 0.0f;
};
/// The view depths between which the map's distance fog grows from nothing to everything.
/// Retail adds the camera's distance from its focus, times fog_OffsetMultiplier, to both of the
/// map's numbers.
FogRange distance_fog(f32 map_start, f32 map_end, f32 camera_distance,
                      f32 offset_multiplier);

// -- Matrices --
namespace math {

std::array<f32, 16> look_at(f32 ex, f32 ey, f32 ez,
                            f32 tx, f32 ty, f32 tz,
                            f32 ux, f32 uy, f32 uz);

/// Perspective, for Vulkan: depth from 0 to 1, and Y turned round.
std::array<f32, 16> perspective(f32 fov_rad, f32 aspect, f32 near, f32 far);

/// Parallel, for shadow maps: depth from 0 to 1, and Y not turned.
std::array<f32, 16> ortho(f32 left, f32 right, f32 bottom, f32 top, f32 near, f32 far);

/// a * b, column by column.
std::array<f32, 16> mat4_mul(const std::array<f32, 16>& a,
                             const std::array<f32, 16>& b);

/// The view mirrored at the plane y = plane_y. Not by look_at() from a mirrored eye, see
/// reflected_view_constants().
std::array<f32, 16> reflect_view_across_y_plane(
    const std::array<f32, 16>& view, f32 plane_y);

} // namespace math

} // namespace osc::renderer
