#include "sim/manipulator.hpp"
#include "core/maths.h"
#include "sim/anim_cache.hpp"
#include "sim/bone_data.hpp"
#include "sim/mat4.hpp"
#include "sim/sca_parser.hpp"
#include "sim/sim_state.hpp"
#include "sim/unit.hpp"

#include "map/terrain.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>

extern "C" {
#include <lua.h>
}

namespace osc::sim {

void RotateManipulator::set_goal(f32 angle) {
    goal_angle_ = angle;
    has_goal_ = true;
}

void RotateManipulator::clear_goal() {
    has_goal_ = false;
}

void RotateManipulator::tick(f32 dt) {
    if (has_goal_) {
        if (speed_ <= 0) return;
        f32 diff = goal_angle_ - current_angle_;
        while (diff > 180.0f)  diff -= 360.0f;
        while (diff < -180.0f) diff += 360.0f;
        if (std::abs(diff) < 0.01f) {
            current_angle_ = goal_angle_;
            return;
        }
        f32 step = speed_ * dt;
        if (std::abs(diff) <= step) {
            current_angle_ = goal_angle_;
        } else {
            current_angle_ += (diff > 0 ? step : -step);
        }
    } else {
        if (accel_ > 0 && current_speed_ != target_speed_) {
            f32 diff = target_speed_ - current_speed_;
            f32 step = accel_ * dt;
            if (std::abs(diff) <= step) {
                current_speed_ = target_speed_;
            } else {
                current_speed_ += (diff > 0 ? step : -step);
            }
        } else if (accel_ <= 0) {
            // Without acceleration it is there at once.
            current_speed_ = target_speed_;
        }
        current_angle_ += current_speed_ * dt;
        if (current_angle_ > 36000.0f || current_angle_ < -36000.0f) {
            current_angle_ = std::fmod(current_angle_, 360.0f);
        }
    }
}

bool RotateManipulator::is_at_goal() const {
    if (has_goal_) {
        return std::abs(current_angle_ - goal_angle_) < 0.01f;
    }
    if (spin_down_ && target_speed_ == 0 && std::abs(current_speed_) < 0.01f) {
        return true;
    }
    return false;
}

void RotateManipulator::apply_pose() {
    if (!owner_) return;
    auto& pose = owner_->pose_local();
    if (bone_index_ < 0 || static_cast<size_t>(bone_index_) >= pose.size()) return;
    // About its own axis, on top of the pose it has.
    constexpr f32 kDegToRad = 3.14159265f / 180.0f;
    f32 delta[16];
    mat4_axis_angle(delta, axis_, current_angle_ * kDegToRad);
    f32 result[16];
    mat4_mul(result, pose[static_cast<size_t>(bone_index_)].data(), delta);
    std::memcpy(pose[static_cast<size_t>(bone_index_)].data(), result, sizeof(f32) * 16);
}

namespace {

Vector3 lerp_vec3(const Vector3& a, const Vector3& b, f32 t) {
    return {a.x + t * (b.x - a.x),
            a.y + t * (b.y - a.y),
            a.z + t * (b.z - a.z)};
}

/// Good enough for the short time of a blend.
void mat4_lerp(f32* out, const f32* a, const f32* b, f32 t) {
    for (int i = 0; i < 16; i++) {
        out[i] = a[i] + t * (b[i] - a[i]);
    }
}

} // anonymous namespace

void AnimManipulator::play_anim(const std::string& anim, bool loop,
                                 AnimCache* cache) {
    // Local transforms, because those are what is blended.
    if (owner_ && !current_anim_.empty() && sca_data_ && blend_time_ > 0.0f) {
        blend_from_matrices_ = owner_->pose_local();
        blend_remaining_ = blend_time_;
    } else {
        blend_from_matrices_.clear();
        blend_remaining_ = 0.0f;
    }

    current_anim_ = anim;
    looping_ = loop;
    fraction_ = 0.0f;
    sca_data_ = nullptr;
    sca_to_scm_map_.clear();

    if (cache && !anim.empty()) {
        sca_data_ = cache->get(anim);
        if (sca_data_) {
            duration_ = sca_data_->duration;
            if (duration_ <= 0) duration_ = 1.0f;

            auto* bd = owner_ ? owner_->bone_data() : nullptr;
            if (bd) {
                sca_to_scm_map_.resize(sca_data_->num_bones, -1);
                for (u32 i = 0; i < sca_data_->num_bones; i++) {
                    sca_to_scm_map_[i] =
                        bd->find_bone(sca_data_->bone_names[i]);
                }
            }
        }
    }
}

void AnimManipulator::set_animation_time(f32 time) {
    if (duration_ > 0) {
        fraction_ = time / duration_;
        if (fraction_ < 0) fraction_ = 0;
        if (fraction_ > 1.0f && !looping_) fraction_ = 1.0f;
    }
}

void AnimManipulator::tick(f32 dt) {
    if (is_at_goal()) return;

    f32 playback_rate = rate_;
    if (directional_ && owner_) {
        const auto forward = quat_rotate(owner_->orientation(), {0, 0, 1});
        const auto& velocity = owner_->tick_velocity();
        if (forward.x * velocity.x + forward.y * velocity.y +
            forward.z * velocity.z < 0)
            playback_rate = -playback_rate;
    }
    fraction_ += (playback_rate * dt) / duration_;

    if (playback_rate > 0) {
        if (fraction_ >= 1.0f) {
            if (looping_) {
                fraction_ = std::fmod(fraction_, 1.0f);
            } else {
                fraction_ = 1.0f;
            }
        }
    } else {
        if (fraction_ <= 0.0f) {
            if (looping_) {
                fraction_ = std::fmod(fraction_, 1.0f);
                if (fraction_ < 0.0f) fraction_ += 1.0f;
            } else {
                fraction_ = 0.0f;
            }
        }
    }

    // So that the first pose already moves away from the old one.
    if (blend_remaining_ > 0.0f) {
        blend_remaining_ -= dt;
        if (blend_remaining_ < 0.0f) blend_remaining_ = 0.0f;
    }
    // apply_pose() writes the pose; the owner puts the bones together.
}

bool AnimManipulator::is_at_goal() const {
    // DLL 0x10228c30, asked anew whenever the rate or the time changes: one
    // that stands still is done, and so is one at the end it plays towards. An
    // animation played out and then given a negative rate plays back.
    if (current_anim_.empty() || rate_ == 0) return true;
    if (looping_) return false;
    return rate_ < 0 ? fraction_ <= 0.0f : fraction_ >= 1.0f;
}

std::string AnimManipulator::describe() const {
    // With rate 0 the animation never ends, and whatever waits for it waits for ever.
    return "anim '" + current_anim_ + "' rate=" + std::to_string(rate_) +
           " frac=" + std::to_string(fraction_) +
           " dur=" + std::to_string(duration_) +
           (is_at_goal() ? " FINISHED" : " running");
}

void AnimManipulator::set_bone_enabled(i32 scm_idx, bool enabled) {
    if (enabled)
        disabled_bones_.erase(scm_idx);
    else
        disabled_bones_.insert(scm_idx);
}

bool AnimManipulator::is_bone_enabled(i32 scm_idx) const {
    return disabled_bones_.find(scm_idx) == disabled_bones_.end();
}

void AnimManipulator::apply_pose() {
    if (!sca_data_ || !owner_ || sca_data_->frames.empty()) return;

    auto* bd = owner_->bone_data();
    if (!bd) return;
    auto& pose = owner_->pose_local();
    if (pose.empty()) return;

    u32 num_sca_bones = sca_data_->num_bones;
    u32 num_frames = sca_data_->num_frames;

    f32 frac = std::clamp(fraction_, 0.0f, 1.0f);
    f32 frame_float = frac * static_cast<f32>(num_frames - 1);
    u32 frame_a = static_cast<u32>(frame_float);
    u32 frame_b = frame_a + 1;
    if (frame_b >= num_frames) frame_b = num_frames - 1;
    f32 t = frame_float - static_cast<f32>(frame_a);

    const auto& fa = sca_data_->frames[frame_a];
    const auto& fb = sca_data_->frames[frame_b];

    // Transforms relative to the parent. A bone that the file does not move keeps its own.
    bool blending = (blend_remaining_ > 0.0f && blend_time_ > 0.0f &&
                     !blend_from_matrices_.empty());
    f32 weight = blending ? (blend_remaining_ / blend_time_) : 0.0f; // 1→0

    for (u32 i = 0; i < num_sca_bones; i++) {
        i32 scm_idx = (i < sca_to_scm_map_.size()) ? sca_to_scm_map_[i] : -1;
        if (scm_idx < 0 || scm_idx >= static_cast<i32>(pose.size()) ||
            scm_idx >= bd->bone_count() ||
            disabled_bones_.find(scm_idx) != disabled_bones_.end()) {
            continue;
        }
        Vector3 local_pos = lerp_vec3(fa.bones[i].position, fb.bones[i].position, t);
        Quaternion local_rot = quat_nlerp(fa.bones[i].rotation, fb.bones[i].rotation, t);
        f32 local_mat[16];
        mat4_from_quat_pos(local_mat, local_rot, local_pos);
        if (blending && scm_idx < static_cast<i32>(blend_from_matrices_.size())) {
            f32 blended[16];
            mat4_lerp(blended, local_mat,
                      blend_from_matrices_[scm_idx].data(), weight);
            std::memcpy(pose[scm_idx].data(), blended, sizeof(f32) * 16);
        } else {
            std::memcpy(pose[scm_idx].data(), local_mat, sizeof(f32) * 16);
        }
    }
}

f32 SlideManipulator::model_scale() const {
    const auto* bones = owner_ ? owner_->bone_data() : nullptr;
    return bones && bones->model_scale > 0 ? bones->model_scale : 1.0f;
}

void SlideManipulator::set_goal(f32 x, f32 y, f32 z) {
    const f32 k = world_units_ ? 1.0f : model_scale();
    goal_ = {x * k, y * k, z * k};
}

void SlideManipulator::set_speed(f32 speed) {
    if (speed > 0) {
        speed_ = world_units_ ? speed : speed * model_scale();
    } else {
        speed_ = -1;
        now_ = 0;
    }
}

void SlideManipulator::tick(f32 dt) {
    const Vector3 d{goal_.x - current_.x, goal_.y - current_.y, goal_.z - current_.z};
    const f32 dist = std::sqrt(d.x * d.x + d.y * d.y + d.z * d.z);
    if (speed_ > 0) {
        if (decel_ > 0 && now_ * now_ / (2 * decel_) > dist)
            now_ -= decel_ * dt;
        else if (accel_ > 0)
            now_ += accel_ * dt;
        else
            now_ = speed_;
        now_ = std::clamp(now_, 0.0f, speed_);
        if (const f32 step = now_ * dt; dist > step) {
            const f32 k = step / dist;
            current_ = {current_.x + d.x * k, current_.y + d.y * k, current_.z + d.z * k};
            return;
        }
    }
    now_ = 0;
    current_ = goal_;
}

bool SlideManipulator::is_at_goal() const {
    return current_.x == goal_.x && current_.y == goal_.y && current_.z == goal_.z;
}

void SlideManipulator::apply_pose() {
    if (!owner_) return;
    auto& pose = owner_->pose_local();
    if (bone_index_ < 0 || static_cast<size_t>(bone_index_) >= pose.size()) return;
    // Translate the bone in its own frame (post-multiply); the pose is in the
    // model's units.
    const f32 k = 1.0f / model_scale();
    f32 delta[16];
    mat4_translation(delta, current_.x * k, current_.y * k, current_.z * k);
    f32 result[16];
    mat4_mul(result, pose[static_cast<size_t>(bone_index_)].data(), delta);
    std::memcpy(pose[static_cast<size_t>(bone_index_)].data(), result, sizeof(f32) * 16);
    if (speed_ <= 0) owner_->pose_jumps_at(bone_index_);
}

void AimManipulator::set_firing_arc(f32 yaw_min, f32 yaw_max, f32 yaw_speed,
                                     f32 pitch_min, f32 pitch_max, f32 pitch_speed) {
    yaw_min_ = yaw_min;
    yaw_max_ = yaw_max;
    pitch_min_ = pitch_min;
    pitch_max_ = pitch_max;

    // A speed of zero is a mount that does not move (exe 0x00637669: the step is
    // cut to the speed, whatever that is). One unit ships it, XSB2205's pitch.
    yaw_speed_ = yaw_speed > 0 ? yaw_speed : 0;
    pitch_speed_ = pitch_speed > 0 ? pitch_speed : 0;
}

namespace {
constexpr f32 kDegPerRad = 180.0f / 3.14159265f;

f32 wrap_degrees(f32 a) {
    a = std::fmod(a, 360.0f);
    if (a < -180.0f) return a + 360.0f;
    return a > 180.0f ? a - 360.0f : a;
}

/// One axis of the servo (exe 0x006374b0, Moho 0x1021a420). Moves `angle`
/// toward `want` by at most `step` and answers how far that leaves it from WANT.
/// The arc stops the barrel and not the question: one held at its limit is not on
/// target. `to_go` is what it had to turn before this step.
f32 turn_axis(f32& angle, f32& goal, f32 want, f32 lo, f32 hi, f32 speed,
              f32 dt, f32& to_go) {
    const f32 centre = wrap_degrees((lo + hi) * 0.5f);
    const f32 range = std::abs(hi - lo) * 0.5f;
    f32 delta;
    if (range / kDegPerRad < 3.14059281f) {
        // An arc is a wall: from one side to the other the barrel goes through
        // the middle of it, never round the back.
        const f32 off = wrap_degrees(want - centre);
        goal = std::abs(off) <= range ? want
                                      : centre + std::clamp(off, -range, range);
        delta = std::clamp(off, -range, range) + centre - angle;
    } else {
        goal = want;
        delta = wrap_degrees(want - angle);
    }
    to_go = delta;
    const f32 step = speed * dt;
    if (std::abs(delta) <= step) angle = wrap_degrees(goal);
    else angle = wrap_degrees(angle + std::copysign(step, delta));
    return std::abs(wrap_degrees(angle - want));
}

/// The angle to a sine as the original has it for the pitch of a barrel (exe 0x00512210). It is a
/// short sum made for sines from 0 on. Below, where the target is lower than the middle of the arc,
/// it gives too little: 0.9 degrees at 30, 3 at 45, and 28 straight down.
f32 angle_of_barrel(f32 sine) {
    constexpr f32 pi = 0x1.921fb6p+1f;
    const f32 sum = ((sine * -0.0187293f + 0.074261f) * sine - 0.2121144f) * sine + 1.5707288f;
    return pi * 0.5f - std::sqrt(1.0f - sine) * sum;
}
} // namespace

bool AimManipulator::turn_yaw(f32 dt, bool rest) {
    if (yaw_bone_ < 0) return true;
    const Vector3 d = rest ? Vector3{0, 0, 1}
                           : owner_->direction_in_bone(dir_, yaw_bone_);
    f32 to_go = 0;
    const f32 off = turn_axis(heading_, goal_heading_,
                              maths::atan2(d.x, d.z) * kDegPerRad +
                                  aim_heading_offset_,
                              yaw_min_, yaw_max_, yaw_speed_, dt, to_go);
    // (a builder's arm 0x00ea2c64)
    tracking_ = std::abs(to_go) > (builder_arm_ ? 0.00001f : 0.001f) * kDegPerRad;
    rotate_bone(yaw_bone_, 'y', heading_);
    return off <= firing_tolerance_;
}

bool AimManipulator::turn_pitch(f32 dt, bool rest) {
    if (pitch_bone_ < 0) return true;
    const Vector3 d = rest ? Vector3{0, 0, 1}
                           : owner_->direction_in_bone(dir_, pitch_bone_);
    // Measured from the middle of the arc, so a mount whose arc reaches past straight up or
    // down (XSA0104, -210 to 30) can use all of it. Positive pitch is up. Turning a bone about
    // its X by a positive angle points its forward down, so the pose takes the angle negated
    // (Moho 0x1021acf9).
    const f32 centre = wrap_degrees((pitch_min_ + pitch_max_) * 0.5f);
    const f32 c = centre / kDegPerRad;
    const f32 len = std::sqrt(d.x * d.x + d.y * d.y + d.z * d.z);
    const f32 y = len > 0 ? (d.y * maths::cos(c) - d.z * maths::sin(c)) / len : 0;
    f32 to_go = 0;
    const f32 off = turn_axis(pitch_, goal_pitch_,
                              angle_of_barrel(std::clamp(y, -1.0f, 1.0f)) * kDegPerRad +
                                  centre,
                              pitch_min_, pitch_max_, pitch_speed_, dt, to_go);
    rotate_bone(pitch_bone_, 'x', -pitch_);
    return yaw_only_ || off <= firing_tolerance_;
}

void AimManipulator::rotate_bone(i32 bone, char axis, f32 deg) {
    auto& pose = owner_->pose_local();
    if (bone < 0 || static_cast<size_t>(bone) >= pose.size()) return;
    auto& local = pose[static_cast<size_t>(bone)];
    f32 delta[16], result[16];
    mat4_axis_angle(delta, axis, deg / kDegPerRad);
    mat4_mul(result, local.data(), delta);
    std::memcpy(local.data(), result, sizeof(result));
}

/// Exe 0x00637220. The angles are in the bones' own frames, read when its turn comes, so the
/// tilt of the unit and the bones below are in them.
void AimManipulator::tick(f32 dt) {
    on_target_ = false;
    if (!owner_) return;
    if (builder_arm_) return tick_builder_arm(dt);
    // One aim holds for one tick. Without one the barrel stays where it is for a
    // while and then goes back to rest.
    const bool rest = !aiming_ || !enabled();
    idle_time_ = rest ? idle_time_ + dt : 0;
    aiming_ = false;
    const f32 wait = reset_pose_time_ > 0 ? reset_pose_time_ : rest_after_;
    if (rest && idle_time_ < wait + dt * 0.5f) {
        rotate_bone(yaw_bone_, 'y', heading_);
        rotate_bone(pitch_bone_, 'x', -pitch_);
        return;
    }
    bool there;
    if (yaw_bone_ == pitch_bone_ && owner_->bone_points_up_or_down(yaw_bone_)) {
        // Yaw means nothing for a bone that points up until it is pitched over.
        there = turn_pitch(dt, rest);
        there = turn_yaw(dt, rest) && there;
    } else {
        there = turn_yaw(dt, rest);
        there = turn_pitch(dt, rest) && there;
    }
    on_target_ = there && !rest;
}

/// CBuilderArmManipulator's update (exe 0x0063d060, 0x0063cab0). It goes home at once and
/// at a quarter of its speed. The yaw alone says whether it points at the work and whether
/// it moves; the pitch is not asked (0x0063cef5).
void AimManipulator::tick_builder_arm(f32 dt) {
    const bool work = aiming_, home = goes_home_ && !work;
    aiming_ = goes_home_ = false;
    if (!work && !home) {
        rotate_bone(yaw_bone_, 'y', heading_);
        rotate_bone(pitch_bone_, 'x', -pitch_);
        return;
    }
    if (home) dt *= 0.25f;
    const bool there = turn_yaw(dt, home);
    turn_pitch(dt, home);
    on_target_ = work && there;
}

void AimManipulator::tick_lua(f32 /*dt*/, lua_State* L) {
    if (!builder_arm_ || !owner_ || owner_->is_killed()) return;
    owner_->set_builder_ready(on_target_); // (0x0063d13c, 0x0063d1a1)
    if (tracking_ == said_tracking_) return;
    said_tracking_ = tracking_;
    owner_->call_lua_method(L, tracking_ ? "OnStartBuilderTracking" : "OnStopBuilderTracking");
}

// Moho 0x10221380 to 0x1022166c, in its order.

namespace {
/// Below this height in the owner's own frame a foot touches the ground (Moho 0x102215de).
constexpr osc::f32 kAnimCollisionLocalY = 0.1f;

osc::sim::CollisionDetectorManipulator::Stats g_collider_stats;
} // namespace

const CollisionDetectorManipulator::Stats&
CollisionDetectorManipulator::stats() {
    return g_collider_stats;
}

void CollisionDetectorManipulator::reset_stats() {
    g_collider_stats = Stats{};
}

void CollisionDetectorManipulator::tick_lua(f32 /*dt*/, lua_State* L) {
    // Moho 0x1022138f, 0x102213a2.
    if (!enabled_ || !L || watched_.empty()) return;
    Unit* u = owner_;
    if (!u) return;
    const BoneData* bd = u->bone_data();
    if (!bd) return;

    // From the SimState in the Lua registry.
    map::Terrain* terrain = nullptr;
    if (terrain_check_) {
        lua_pushstring(L, "osc_sim_state");
        lua_rawget(L, LUA_REGISTRYINDEX);
        auto* sim = static_cast<SimState*>(lua_touserdata(L, -1));
        lua_pop(L, 1);
        if (!sim || !sim->terrain()) return;
        terrain = sim->terrain();
    }

    for (auto& w : watched_) {
        if (!(w.flags & kActive)) continue; // 0x102213c4
        if (!bd->is_valid(w.bone)) {
            // Retail does not check this. Counted, so that a test can tell it from nothing
            // happening.
            g_collider_stats.skipped_bad_bone++;
            continue;
        }
        g_collider_stats.samples++;
        const std::string& bone_name =
            bd->bones[static_cast<size_t>(w.bone)].name;

        const Vector3 bp = entity_bone_world_position(*u, w.bone);

        if (terrain_check_) {
            // The height of the water counts only on a map that has water (Moho 0x1022144c);
            // get_surface_height() does not ask.
            f32 surface = terrain->get_terrain_height(bp.x, bp.z);
            if (terrain->has_water() && terrain->water_elevation() > surface)
                surface = terrain->water_elevation();

            // Strictly greater (0x1022146f).
            const bool below = surface > bp.y;
            if (below) g_collider_stats.terrain_below_samples++;

            if (w.state & kTerrainLatch) {
                if (below) continue;              // 0x10221489, still inside
                w.state = static_cast<u16>(w.state & ~kTerrainLatch);
                g_collider_stats.terrain_exits++;
                u->call_lua_method_bone_xyz(L, "OnNotAnimTerrainCollision",
                                            bone_name, bp.x, bp.y, bp.z);
            } else {
                if (!below) continue;             // 0x102214ea, still outside
                w.state = static_cast<u16>(w.state | kTerrainLatch);
                g_collider_stats.terrain_enters++;
                u->call_lua_method_bone_xyz(L, "OnAnimTerrainCollision",
                                            bone_name, bp.x, bp.y, bp.z);
            }
            continue;
        }

        // Without the terrain check it is about footfalls: the bone in the owner's own frame
        // (0x1022154b).
        const Vector3& op = u->position();
        const Vector3 d{bp.x - op.x, bp.y - op.y, bp.z - op.z};
        const Quaternion& q = u->orientation();
        const Quaternion inv{-q.x, -q.y, -q.z, q.w};
        const Vector3 local = quat_rotate(inv, d);

        const bool inside = local.y < kAnimCollisionLocalY; // 0x102215e6
        if (inside) g_collider_stats.anim_inside_samples++;

        if (inside) {
            if (w.state & kAnimLatch) continue;   // 0x102215ed, already latched
            w.state = static_cast<u16>(w.state | kAnimLatch);
            g_collider_stats.anim_enters++;
            // Here the arguments are the local coordinates (0x1022161e).
            u->call_lua_method_bone_xyz(L, "OnAnimCollision", bone_name,
                                        local.x, local.y, local.z);
        } else if (w.state & kAnimLatch) {
            // Leaving the ground calls nothing (0x1022164a).
            w.state = static_cast<u16>(w.state & ~kAnimLatch);
        }
    }
}

} // namespace osc::sim
