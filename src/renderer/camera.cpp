#include "renderer/camera.hpp"

#include "map/terrain.hpp"

#include <algorithm>
#include <cmath>

namespace osc::renderer {

void Camera::init(f32 map_width, f32 map_height) {
    map_w_ = map_width;
    map_h_ = map_height;
    part_ = false;
    play_x0_ = play_z0_ = 0;
    play_x1_ = map_width;
    play_z1_ = map_height;
    reset();
    set_distance((std::max(map_width, map_height) + CAM_MAX_ZOOM_PAD) * CAM_MAX_ZOOM_MULT);
}

bool Camera::set_playable_rect(f32 x0, f32 z0, f32 x1, f32 z1) {
    x0 = std::clamp(x0, 0.0f, map_w_);
    x1 = std::clamp(x1, 0.0f, map_w_);
    z0 = std::clamp(z0, 0.0f, map_h_);
    z1 = std::clamp(z1, 0.0f, map_h_);
    if (!(x0 < x1 && z0 < z1)) return false; // nor what is no number
    play_x0_ = x0;
    play_z0_ = z0;
    play_x1_ = x1;
    play_z1_ = z1;
    part_ = true;
    return true;
}

// -- Zoom, pitch and field of view --
// As in retail; the formulas stand at the class.

f32 Camera::max_zoom() const {
    // GetMaxZoom, exe 0x007ae8a0. The depth of the map counts times width / height of the view,
    // so that the whole map fits whichever way it is longer. With a pinned lens it is a
    // distance, see set_fov().
    const f32 mult = fov_pinned_ ? CAM_MAX_ZOOM_MULT : max_zoom_mult_;
    const f32 by_width = (play_x1_ - play_x0_ + CAM_MAX_ZOOM_PAD) * mult;
    const f32 by_depth = (play_z1_ - play_z0_ + CAM_MAX_ZOOM_PAD) * mult * (fov_pinned_ ? 1.0f : aspect_);
    return std::max(std::max(by_width, by_depth), CAM_NEAR_ZOOM * 2.0f);
}

f32 Camera::zoom_fraction() const {
    // For both the pitch (Moho 0x10372b54) and the field of view (Moho 0x10372710).
    const f32 lo = std::log(CAM_NEAR_ZOOM);
    const f32 hi = std::log(max_zoom());
    if (!(hi > lo)) return 0.0f;
    const f32 here = std::log(std::max(distance_, 1e-4f));
    return (std::clamp(here, lo, hi) - lo) / (hi - lo);
}

f32 Camera::zoom_pitch() const {
    constexpr f32 DEG2RAD = 0.01745329252f;  // MohoEngine 0x1071cd24
    const f32 t = zoom_fraction();
    return (CAM_NEAR_PITCH + t * (CAM_FAR_PITCH - CAM_NEAR_PITCH)) * DEG2RAD;
}

f32 Camera::zoom_fov() const {
    constexpr f32 DEG2RAD = 0.01745329252f;
    const f32 t = zoom_fraction();
    return (CAM_NEAR_FOV + t * (CAM_FAR_FOV - CAM_NEAR_FOV)) * DEG2RAD;
}

f32 Camera::fov_y(f32 aspect) const {
    if (fov_pinned_) return fov_;
    // The field of view goes across the wider side (exe 0x004f6904).
    return aspect > 1.0f ? 2.0f * std::atan(std::tan(zoom_fov() * 0.5f) / aspect) : zoom_fov();
}

f32 Camera::eye_distance() const {
    // UpdateCoords, exe 0x007b18e2.
    return fov_pinned_ && !ortho_ ? distance_ : 0.5f * distance_ / std::tan(zoom_fov() * 0.5f);
}

f32 Camera::width_per_depth(f32 aspect) const {
    return 2.0f * std::tan(fov_y(aspect) * 0.5f) * aspect;
}

f32 Camera::wheel_target_zoom(f32 notches, f32 zoom_amount) const {
    // targetZoom *= exp(cam_ZoomAmount * notches * -ln2), held between cam_NearZoom and
    // GetMaxZoom() (Moho 0x103714c0).
    const f32 scaled = target_distance_ *
                       std::exp2(-zoom_amount * notches);
    return std::clamp(scaled, CAM_NEAR_ZOOM, max_zoom());
}

f32 Camera::ease_zoom(f32 zoom, f32 target_zoom, f32 dt) {
    // In log2, like the pitch (Moho 0x103727c0).
    if (!(zoom > 0.0f) || !(target_zoom > 0.0f)) return zoom;
    const f32 u = std::log2(zoom);
    const f32 target = std::log2(target_zoom);
    const f32 delta = target - u;
    const f32 magnitude = std::fabs(delta);
    const f32 rate =
        (magnitude * CAM_ZOOM_SPEED_LARGE + CAM_ZOOM_SPEED_SMALL) * dt;
    const f32 step = std::min(magnitude, rate);
    return std::exp2(u + (delta < 0.0f ? -step : step));
}

void Camera::set_zoom_pivot(f32 px, f32 py, f32 viewport_w, f32 viewport_h) {
    // CameraSetPivot, exe 0x007af7d0.
    zoom_pivot_x_ = px;
    zoom_pivot_y_ = py;
    zoom_viewport_w_ = viewport_w;
    zoom_viewport_h_ = viewport_h;
    zoom_pivot_armed_ = viewport_w > 0.0f && viewport_h > 0.0f;
}

bool Camera::zoom_pivot_surface_point(f32& wx, f32& wy, f32& wz) const {
    if (!zoom_pivot_armed_) return false;

    return surface_under(terrain_, zoom_pivot_x_, zoom_pivot_y_,
                         zoom_viewport_w_, zoom_viewport_h_, wx, wy, wz);
}

bool Camera::surface_under(const map::Terrain* terrain, f32 screen_x,
                           f32 screen_y, f32 window_w, f32 window_h,
                           f32& wx, f32& wy, f32& wz) const {
    if (!(window_w > 0.0f) || !(window_h > 0.0f)) return false;
    if (!terrain) {
        wy = 0.0f;
        return screen_to_world(screen_x, screen_y, window_w, window_h, 0.0f,
                               wx, wz);
    }
    std::array<f32, 3> from, dir, hit;
    if (!screen_ray(screen_x, screen_y, window_w, window_h, from, dir) ||
        !terrain->intersect_surface(from, dir, hit))
        return false; // over the horizon
    wx = hit[0];
    wy = hit[1];
    wz = hit[2];
    return true;
}

void Camera::clamp_target_pos() {
    // ClampTargetPos, Moho 0x103724e0. See the header.
    if (free_) return;
    const f32 mz = max_zoom();
    const f32 t = (mz > 0.0f) ? std::clamp(distance_, 0.0f, mz) / mz : 0.0f;
    const f32 half = 0.5f; // .rdata 0x1076c608
    const f32 margin_x = t * (play_x1_ - play_x0_) * half;
    const f32 margin_z = t * (play_z1_ - play_z0_) * half;
    target_x_ = std::clamp(target_x_, play_x0_ + margin_x, std::max(play_x0_ + margin_x, play_x1_ - margin_x));
    target_z_ = std::clamp(target_z_, play_z0_ + margin_z, std::max(play_z0_ + margin_z, play_z1_ - margin_z));
}

void Camera::step_zoom(f32 dt) {
    // The zoom in CameraImpl::UpdateBasis. See the header.
    const f32 old_d = distance_;
    const f32 new_d = ease_zoom(old_d, target_distance_, dt);

    // Only when it comes closer, as in retail. The place is found with the camera as it was
    // before this step.
    if (new_d < old_d && old_d > 0.0f && followed_.empty()) {
        f32 wx, wy, wz;
        if (zoom_pivot_surface_point(wx, wy, wz)) {
            const f32 ratio = std::clamp(new_d, 0.0f, old_d) / old_d;
            // Not wy: the height of the focus always comes from the ground here, and retail
            // puts it there right afterwards (Moho 0x10372630).
            (void)wy;
            target_x_ = wx + (target_x_ - wx) * ratio;
            target_z_ = wz + (target_z_ - wz) * ratio;
        }
    }
    // The largest zoom may have shrunk under it (SetMaxZoomMult, a resized minimap), so the
    // eased value is held as well (Moho 0x10372897).
    distance_ = std::clamp(new_d, CAM_NEAR_ZOOM, max_zoom());
    // Right after the zoom, as in UpdateBasis.
    clamp_target_pos();
}

void Camera::spin(f32 dx, f32 dy, f32 viewport_w) {
    if (!(viewport_w > 0.0f)) return;
    constexpr f32 DEG2RAD = 0.01745329252f;
    constexpr f32 TURN = 6.28318531f;
    const f32 per_px = CAM_SPIN_SPEED * DEG2RAD / viewport_w;
    pitch_ = std::clamp(pitch() + dy * per_px, CAM_MIN_SPIN_PITCH,
                        CAM_MAX_SPIN_PITCH);
    yaw_ = std::remainder(yaw_ - dx * per_px, TURN);
    spinning_ = true;
    reverting_ = false;
}

void Camera::pan(f32 dx, f32 dy, f32 viewport_w) {
    if (!(viewport_w > 0.0f)) return;
    const f32 per_px = distance_ * CAM_PAN_SPEED / viewport_w;
    const f32 s = std::sin(yaw_), c = std::cos(yaw_);
    shift_target(-per_px * (dx * c + dy * s), -per_px * (dy * c - dx * s));
}

void Camera::shift_target(f32 dx, f32 dz) {
    if (dx == 0 && dz == 0) return;
    follow_nothing(); // CameraPan does before all else (DLL 0x10370301)
    if (move_.seconds > 0) {
        move_.to.x += dx;
        move_.to.z += dz;
        return;
    }
    target_x_ += dx;
    target_z_ += dz;
    clamp_target_pos();
}

void Camera::follow(std::vector<u32> units) {
    move_ = {};
    target_distance_ = distance_;
    followed_ = std::move(units);
}

void Camera::look_at_followed(f32 x, f32 y, f32 z) {
    // What is above the ground is seen in the middle of the screen: the ground looked at is
    // behind it, as seen from the eye (ClampFocusPos, Moho 0x10372630).
    target_x_ = x;
    target_z_ = z;
    for (int i = 0; i < 2; ++i) {
        const f32 back = std::max(0.0f, y - target_y()) / std::tan(pitch());
        target_x_ = x - back * std::sin(yaw_);
        target_z_ = z - back * std::cos(yaw_);
    }
    clamp_target_pos();
}

void Camera::followed_is_gone() {
    if (!followed_.empty()) followed_.erase(followed_.begin());
    if (followed_.empty()) revert_rotation(); // 0x7b0880
}

void Camera::hold_rotation() {
    pitch_ = pitch();
    spinning_ = true;
    reverting_ = false;
}

void Camera::target_box(f32 x0, f32 z0, f32 x1, f32 z1, f32 seconds) {
    go({(x0 + x1) * 0.5f, (z0 + z1) * 0.5f, yaw_, pitch(), std::max(x1 - x0, z1 - z0)}, false, seconds);
}

void Camera::target_manual(f32 x, f32 z, f32 heading, f32 pitch, f32 zoom, f32 seconds) {
    constexpr f32 DEG2RAD = 0.01745329252f, TURN = 6.28318531f;
    // Round the shorter way (Moho 0x10371ab0).
    heading = yaw_ + std::remainder(heading - yaw_, TURN);
    go({x, z, heading, std::clamp(pitch, CAM_MIN_SPIN_PITCH, CAM_FAR_PITCH * DEG2RAD), zoom}, true, seconds);
}

void Camera::zoom_to(f32 zoom, f32 seconds) {
    const bool under_way = move_.seconds > 0;
    target_manual(under_way ? move_.to.x : target_x_, under_way ? move_.to.z : target_z_, yaw_, pitch(), zoom,
                  seconds);
}

void Camera::go(const Pose& to, bool turns, f32 seconds) {
    if (still_ && seconds > 0) return;
    follow_nothing();
    move_ = {seconds, 0, turns, {target_x_, target_z_, yaw_, pitch(), distance_}, to};
    target_distance_ = std::clamp(to.zoom, CAM_NEAR_ZOOM, max_zoom());
    pitch_pinned_ = false;
    if (seconds > 0) return;
    step_move(0);
    clamp_target_pos(); // so do all of the original's (EXE 0x7afae4, 0x7b03e6, 0x7af941)
}

void Camera::step_move(f32 dt) {
    // InterpolateBasis, exe 0x007b1130. The way is even in time, but for the tangents at both
    // ends, which are nought: EnableEaseInOut is what a camera starts with (+0x3cc), and no
    // script of a skirmish turns it off.
    move_.passed += dt;
    const f32 t = move_.passed < move_.seconds ? move_.passed / move_.seconds : 1.0f;
    const f32 part = t * t * (3 - 2 * t);
    const auto between = [&](f32 from, f32 to) { return t < 1 ? from + (to - from) * part : to; };
    target_x_ = between(move_.from.x, move_.to.x);
    target_z_ = between(move_.from.z, move_.to.z);
    distance_ = between(move_.from.zoom, target_distance_);
    if (move_.turns) {
        yaw_ = between(move_.from.heading, move_.to.heading);
        pitch_ = between(move_.from.pitch, move_.to.pitch);
        spinning_ = true;
    } else {
        pitch_ = zoom_pitch();
    }
    if (t >= 1) move_ = {};
}

void Camera::step_rotation() {
    if (!reverting_) return;
    constexpr f32 STEP = 0.1f; // EXE 0xe4cea4, per update whatever its length
    const auto toward = [](f32 from, f32 to) {
        return std::clamp(to, from - STEP, from + STEP);
    };
    const f32 home = zoom_pitch();
    pitch_ = toward(pitch_, home);
    yaw_ = toward(yaw_, 0.0f);
    if (std::fabs(pitch_ - home) < STEP && std::fabs(yaw_) < STEP) {
        yaw_ = 0.0f;
        spinning_ = reverting_ = false;
    }
}

void Camera::set_distance(f32 d) {
    // Held on every way to it, as in retail (Moho 0x103728b3, 0x1037151c). So `--camera-dist
    // 99999` means all the way out.
    d = std::clamp(d, CAM_NEAR_ZOOM, max_zoom());
    move_ = {};
    distance_ = d;
    target_distance_ = d;
    // A zoom ends a manual tilt, because retail works out the pitch from the zoom.
    pitch_pinned_ = false;
}

void Camera::set_target_distance(f32 d) {
    target_distance_ = std::clamp(d, CAM_NEAR_ZOOM, max_zoom());
    pitch_pinned_ = false;
}

void Camera::reset() {
    follow_nothing();
    spinning_ = reverting_ = false;
    yaw_ = 0.0f;
    target_x_ = (play_x0_ + play_x1_) * 0.5f;
    target_z_ = (play_z0_ + play_z1_) * 0.5f;
    set_distance(max_zoom());
}

void Camera::target_location(f32 x, f32 z) {
    set_target(x, z);
    distance_ = target_distance_;
    clamp_target_pos();
}

void Camera::frame(f32 dt) {
    if (move_.seconds > 0) {
        step_move(dt);
    } else {
        clamp_target_pos();
        step_zoom(dt);
        step_rotation();
    }
    if (shake_intensity_ > 0.01f)
        shake_intensity_ *= 0.9f;
    else
        shake_intensity_ = 0;
}

void Camera::apply_shake(f32 intensity) {
    if (!can_shake_) return;
    shake_intensity_ = std::max(shake_intensity_, intensity);
}

f32 Camera::target_y() const {
    return terrain_ ? terrain_->get_surface_height(target_x_, target_z_) : 0.0f;
}

// The height of the eye above the ground that is looked at, and never within a hill below the
// eye.
static f32 eye_height(const map::Terrain* terrain, f32 ground_y, f32 distance,
                      f32 pitch, f32 eye_x, f32 eye_z) {
    constexpr f32 GROUND_CLEARANCE = 2.0f;
    f32 y = ground_y + distance * std::sin(pitch);
    if (terrain) {
        f32 under_eye = terrain->get_surface_height(eye_x, eye_z);
        y = std::max(y, under_eye + GROUND_CLEARANCE);
    }
    return y;
}

std::array<f32, 16> Camera::ortho_view(f32 x, f32 z) const {
    const f32 y = target_y();
    // Down along the world's Y with the north of the map up.
    return math::look_at(x, y + eye_distance(), z, x, y, z, 0.0f, 0.0f, -1.0f);
}

std::array<f32, 16> Camera::projection(f32 aspect, f32 far_plane) const {
    if (ortho_) {
        // Moho 0x10373725. Left out: retail moves the picture half an ogrid left and up, by a
        // half-pixel correction that divides by the zoom instead of the pixels; no pixel of the
        // minimap shows it.
        const f32 half_w = distance_ * 0.5f;
        const f32 half_h = half_w / aspect;
        auto proj = math::ortho(-half_w, half_w, -half_h, half_h, near_plane(), far_plane);
        proj[5] = -proj[5]; // Vulkan's Y, as in perspective()
        proj[13] = -proj[13];
        return proj;
    }
    const f32 near = near_plane();
    return math::perspective(fov_y(aspect), aspect, near, std::max(far_plane, near * 1.01f));
}

f32 Camera::near_plane() const { return std::max(eye_distance() * 0.01f, 0.01f); }
f32 Camera::far_plane() const { return eye_distance() + 17000.0f; }

std::array<f32, 16> Camera::view() const {
    // With the shaking.
    f32 tx = target_x_;
    f32 tz = target_z_;
    if (shake_intensity_ > 0.01f) {
        // Another offset in every frame, because the intensity gets less.
        f32 phase = shake_intensity_ * 137.5f; // irrational-ish multiplier
        tx += std::sin(phase * 3.7f) * shake_intensity_;
        tz += std::cos(phase * 2.3f) * shake_intensity_;
    }

    if (ortho_) return ortho_view(tx, tz);

    // The eye goes round the point on the ground.
    const f32 p = pitch(), away = eye_distance();
    f32 ground_y = target_y();
    f32 eye_x = tx + away * std::sin(yaw_) * std::cos(p);
    f32 eye_z = tz + away * std::cos(yaw_) * std::cos(p);
    f32 eye_y = eye_height(terrain_, ground_y, away, p, eye_x, eye_z);

    return math::look_at(eye_x, eye_y, eye_z,
                         tx, ground_y, tz,
                         0.0f, 1.0f, 0.0f);
}

std::array<f32, 16> Camera::view_proj(f32 aspect, f32 far_plane) const {
    return math::mat4_mul(projection(aspect, far_plane), view());
}

FogRange distance_fog(f32 map_start, f32 map_end, f32 camera_distance,
                      f32 offset_multiplier) {
    const f32 offset = offset_multiplier * camera_distance;
    // A map whose end is not behind its start would divide by zero.
    return {map_start + offset, std::max(map_end, map_start + 0.001f) + offset};
}

Camera::ViewConstants Camera::view_constants(f32 aspect) const {
    ViewConstants out;
    const auto v = view();
    out.view_proj = view_proj(aspect);
    out.right = {v[0], v[4], v[8]};
    out.up = {v[1], v[5], v[9]};
    out.back = {v[2], v[6], v[10]};
    eye_position(out.eye[0], out.eye[1], out.eye[2]);
    return out;
}

Camera::ViewConstants Camera::reflected_view_constants(f32 aspect,
                                                       f32 water_y) const {
    // The world is mirrored and not the camera: look_at() from a mirrored eye would turn one
    // axis of the screen round, and the reflection would move against its ship.
    ViewConstants out;
    const auto v = math::reflect_view_across_y_plane(view(), water_y);
    out.view_proj = reflected_view_proj(aspect, water_y);
    out.right = {v[0], v[4], v[8]};
    out.up = {v[1], v[5], v[9]};
    out.back = {v[2], v[6], v[10]};
    eye_position(out.eye[0], out.eye[1], out.eye[2]);
    out.eye[1] = 2.0f * water_y - out.eye[1];
    return out;
}

std::array<f32, 16> Camera::reflected_view_proj(f32 aspect, f32 water_y) const {
    // With the same projection, as in retail (Moho 0x103a9b71): the same lens, shaking and
    // depth.
    return math::reflect_view_across_y_plane(view_proj(aspect), water_y);
}

void Camera::eye_position(f32& x, f32& y, f32& z) const {
    if (ortho_) {
        x = target_x_;
        z = target_z_;
        y = target_y() + eye_distance();
        return;
    }
    // Without the shaking, for culling and highlights.
    const f32 p = pitch(), away = eye_distance();
    x = target_x_ + away * std::sin(yaw_) * std::cos(p);
    z = target_z_ + away * std::cos(yaw_) * std::cos(p);
    y = eye_height(terrain_, target_y(), away, p, x, z);
}

f32 Camera::view_depth(f32 world_x, f32 world_y, f32 world_z) const {
    // The same eye and target as in view_proj(), with the shaking. Only for what is drawn.
    f32 tx = target_x_;
    f32 tz = target_z_;
    if (shake_intensity_ > 0.01f) {
        const f32 phase = shake_intensity_ * 137.5f;
        tx += std::sin(phase * 3.7f) * shake_intensity_;
        tz += std::cos(phase * 2.3f) * shake_intensity_;
    }

    const f32 away = eye_distance();
    if (ortho_) return target_y() + away - world_y;

    const f32 p = pitch();
    const f32 ty = target_y();
    const f32 ex = tx + away * std::sin(yaw_) * std::cos(p);
    const f32 ez = tz + away * std::cos(yaw_) * std::cos(p);
    const f32 ey = eye_height(terrain_, ty, away, p, ex, ez);

    f32 fx = tx - ex;
    f32 fy = ty - ey;
    f32 fz = tz - ez;
    const f32 length = std::sqrt(fx * fx + fy * fy + fz * fz);
    if (!(length > 0.0f)) return 0.0f;
    fx /= length;
    fy /= length;
    fz /= length;
    return (world_x - ex) * fx + (world_y - ey) * fy +
           (world_z - ez) * fz;
}

std::array<f32, 4> Camera::width_plane(f32 aspect, f32 times) const {
    // The same width at every depth.
    if (ortho_) return {0.0f, 0.0f, 0.0f, distance_ * times};
    const auto v = view();
    const f32 wider = width_per_depth(aspect) * times;
    // The view looks along -Z, so depth is minus the matrix's third row.
    return {-v[2] * wider, -v[6] * wider, -v[10] * wider, -v[14] * wider};
}

namespace math {

std::array<f32, 16> look_at(f32 ex, f32 ey, f32 ez,
                            f32 tx, f32 ty, f32 tz,
                            f32 ux, f32 uy, f32 uz) {
    f32 fx = tx - ex, fy = ty - ey, fz = tz - ez;
    f32 fl = std::sqrt(fx * fx + fy * fy + fz * fz);
    if (fl > 0) { fx /= fl; fy /= fl; fz /= fl; }

    f32 rx = fy * uz - fz * uy;
    f32 ry = fz * ux - fx * uz;
    f32 rz = fx * uy - fy * ux;
    f32 rl = std::sqrt(rx * rx + ry * ry + rz * rz);
    if (rl > 0) { rx /= rl; ry /= rl; rz /= rl; }

    f32 tux = ry * fz - rz * fy;
    f32 tuy = rz * fx - rx * fz;
    f32 tuz = rx * fy - ry * fx;

    // Column by column.
    return {
        rx,  tux, -fx, 0,
        ry,  tuy, -fy, 0,
        rz,  tuz, -fz, 0,
        -(rx * ex + ry * ey + rz * ez),
        -(tux * ex + tuy * ey + tuz * ez),
        (fx * ex + fy * ey + fz * ez),
        1
    };
}

std::array<f32, 16> perspective(f32 fov_rad, f32 aspect, f32 near, f32 far) {
    f32 t = std::tan(fov_rad * 0.5f);
    f32 range = far - near;

    // Vulkan: depth from 0 to 1, and Y turned round.
    return {
        1.0f / (aspect * t), 0,           0,                         0,
        0,                   -1.0f / t,   0,                         0,
        0,                    0,          -far / range,              -1,
        0,                    0,          -(far * near) / range,      0
    };
}

std::array<f32, 16> ortho(f32 l, f32 r, f32 b, f32 t, f32 n, f32 f) {
    // The same without turning Y, for shadow maps.
    return {
        2.0f / (r - l),     0,                  0,                  0,
        0,                  2.0f / (t - b),     0,                  0,
        0,                  0,                 -1.0f / (f - n),     0,
        -(r + l) / (r - l), -(t + b) / (t - b), -n / (f - n),      1
    };
}

std::array<f32, 16> mat4_mul(const std::array<f32, 16>& a,
                             const std::array<f32, 16>& b) {
    std::array<f32, 16> r{};
    for (int col = 0; col < 4; col++) {
        for (int row = 0; row < 4; row++) {
            f32 sum = 0;
            for (int k = 0; k < 4; k++)
                sum += a[k * 4 + row] * b[col * 4 + k];
            r[col * 4 + row] = sum;
        }
    }
    return r;
}

std::array<f32, 16> reflect_view_across_y_plane(
    const std::array<f32, 16>& view, f32 plane_y) {
    // (x,y,z) -> (x, 2h-y, z), column by column. The determinant stays negative. A point on the
    // water is where it was, so the water shader may read the reflection at the scene's own
    // place.
    const std::array<f32, 16> mirror = {
        1.0f,  0.0f, 0.0f, 0.0f,
        0.0f, -1.0f, 0.0f, 0.0f,
        0.0f,  0.0f, 1.0f, 0.0f,
        0.0f,  2.0f * plane_y, 0.0f, 1.0f,
    };
    return mat4_mul(view, mirror);
}

} // namespace math

bool Camera::screen_ray(f32 screen_x, f32 screen_y, f32 window_w, f32 window_h,
                        std::array<f32, 3>& from,
                        std::array<f32, 3>& dir) const {
    // From pixels to -1..1.
    f32 ndc_x = (2.0f * screen_x / window_w) - 1.0f;
    // The projection turns Y round for Vulkan, and the ray below is made without that.
    f32 ndc_y = 1.0f - (2.0f * screen_y / window_h);

    f32 aspect = window_w / window_h;

    f32 ex, ey, ez;
    eye_position(ex, ey, ez);

    if (ortho_) {
        // Straight down, each pixel from its own place.
        const f32 half_w = distance_ * 0.5f;
        from = {ex + ndc_x * half_w, ey, ez - ndc_y * half_w / aspect};
        dir = {0.0f, -1.0f, 0.0f};
        return true;
    }

    // The same view as in view_proj(), with the height of the ground.
    auto view = math::look_at(ex, ey, ez,
                               target_x_, target_y(), target_z_,
                               0.0f, 1.0f, 0.0f);

    // The ray is made from the axes of the camera, which are the rows of the view matrix.
    f32 rx = view[0], ry = view[4], rz = view[8];   // right
    f32 ux = view[1], uy = view[5], uz = view[9];   // up
    f32 fx = -view[2], fy = -view[6], fz = -view[10]; // forward (negated -Z)

    // The field of view that is drawn with.
    f32 tan_half = std::tan(fov_y(aspect) * 0.5f);

    // In the world.
    f32 dx = fx + ndc_x * aspect * tan_half * rx + ndc_y * tan_half * ux;
    f32 dy = fy + ndc_x * aspect * tan_half * ry + ndc_y * tan_half * uy;
    f32 dz = fz + ndc_x * aspect * tan_half * rz + ndc_y * tan_half * uz;

    f32 len = std::sqrt(dx * dx + dy * dy + dz * dz);
    if (len < 1e-6f) return false;
    from = {ex, ey, ez};
    dir = {dx / len, dy / len, dz / len};
    return true;
}

bool Camera::screen_to_world(f32 screen_x, f32 screen_y,
                              f32 window_w, f32 window_h,
                              f32 ground_y,
                              f32& out_x, f32& out_z) const {
    std::array<f32, 3> from, dir;
    if (!screen_ray(screen_x, screen_y, window_w, window_h, from, dir))
        return false;

    // Where it meets y = ground_y.
    if (std::abs(dir[1]) < 1e-6f) return false; // ray parallel to ground
    f32 t = (ground_y - from[1]) / dir[1];
    if (t < 0) return false; // intersection behind camera

    out_x = from[0] + t * dir[0];
    out_z = from[2] + t * dir[2];
    return true;
}

} // namespace osc::renderer
