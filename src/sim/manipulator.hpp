#pragma once

#include "core/types.hpp"
#include "sim/entity.hpp" // Vector3, Quaternion
#include "sim/waitable.hpp"

#include <array>
#include <limits>
#include <memory>
#include <string>
#include <unordered_set>
#include <vector>

struct lua_State;

namespace osc::sim {

class AnimCache;
class Unit;
struct SCAData;

/// What moves the bones of a unit. Not an entity: the unit owns it, and Lua holds its address.
class Manipulator : public Waitable {
public:
    Manipulator() : Waitable(Side::Match) {}
    ~Manipulator() override = default;

    Unit* owner() const { return owner_; }
    void set_owner(Unit* u) { owner_ = u; }

    i32 bone_index() const { return bone_index_; }
    void set_bone_index(i32 b) { bone_index_ = b; }

    i32 precedence() const { return precedence_; }
    /// Unit::set_manipulator_precedence keeps the unit's list in order; a
    /// manipulator without a unit only remembers it.
    void set_precedence(i32 p) { precedence_ = p; }

    bool enabled() const { return enabled_; }
    void set_enabled(bool e) { enabled_ = e; }
    /// It goes on while it is disabled.
    virtual bool ticks_disabled() const { return false; }

    bool is_destroyed() const { return destroyed_; }
    void mark_destroyed() { destroyed_ = true; }

    /// The Lua table of this manipulator. Its pointer is cleared before the object is freed,
    /// because scripts keep such handles.
    int lua_wrapper_ref() const { return lua_wrapper_ref_; }
    void set_lua_wrapper_ref(int ref) { lua_wrapper_ref_ = ref; }

    virtual void tick(f32 dt) = 0;

    /// For a manipulator whose job is to call the script (Moho 0x10221380). Called right after
    /// tick(), under the same conditions.
    virtual void tick_lua(f32 /*dt*/, lua_State* /*L*/) {}

    /// Writes the changed local bone transforms into the owner's pose_local(), after tick().
    /// The owner then puts the bones together.
    virtual void apply_pose() {}

    /// For WaitFor.
    virtual bool is_at_goal() const = 0;

    bool is_done() const override { return is_at_goal(); }
    bool is_cancelled() const override { return destroyed_; }

protected:
    Unit* owner_ = nullptr;
    i32 bone_index_ = 0;
    i32 precedence_ = 0;
    bool enabled_ = true;
    bool destroyed_ = false;
    int lua_wrapper_ref_ = -2; // LUA_NOREF
};

class RotateManipulator : public Manipulator {
public:
    void tick(f32 dt) override;
    void apply_pose() override;
    bool is_at_goal() const override;

    void set_axis(char a) { axis_ = a; }
    char axis() const { return axis_; }

    void set_goal(f32 angle);
    void clear_goal();
    void set_speed(f32 speed) { speed_ = speed; }
    void set_target_speed(f32 speed) { target_speed_ = speed; }
    void set_accel(f32 accel) { accel_ = accel; }
    void set_current_angle(f32 angle) { current_angle_ = angle; }
    f32 current_angle() const { return current_angle_; }
    void set_spin_down(bool sd) { spin_down_ = sd; }
    bool has_goal() const { return has_goal_; }

private:
    char axis_ = 'y';
    f32 current_angle_ = 0;
    f32 goal_angle_ = 0;
    f32 speed_ = 0;           // max degrees/sec (for goal mode)
    f32 target_speed_ = 0;    // continuous rotation target speed
    f32 accel_ = 0;           // degrees/sec^2
    f32 current_speed_ = 0;   // actual current speed (continuous mode)
    bool has_goal_ = false;
    bool spin_down_ = false;
};

class AnimManipulator : public Manipulator {
public:
    void tick(f32 dt) override;
    void apply_pose() override;
    bool is_at_goal() const override;
    std::string describe() const override;

    void play_anim(const std::string& anim, bool loop,
                   AnimCache* cache = nullptr);
    void set_rate(f32 rate) { rate_ = rate; }
    f32 rate() const { return rate_; }
    void set_directional_anim(bool enabled) { directional_ = enabled; }
    bool directional_anim() const { return directional_; }
    void set_animation_fraction(f32 frac) { fraction_ = frac; }
    f32 animation_fraction() const { return fraction_; }
    f32 animation_duration() const { return duration_; }
    void set_animation_time(f32 time);
    f32 animation_time() const { return fraction_ * duration_; }
    const std::string& current_anim() const { return current_anim_; }

    const SCAData* sca_data() const { return sca_data_; }

    void set_bone_enabled(i32 scm_idx, bool enabled);
    bool is_bone_enabled(i32 scm_idx) const;

    void set_blend_time(f32 seconds) { blend_time_ = seconds; }
    f32 blend_time() const { return blend_time_; }

private:
    std::string current_anim_;
    f32 rate_ = 1.0f;         // FA default: full speed until SetRate called
    f32 fraction_ = 0.0f;     // 0.0-1.0
    f32 duration_ = 1.0f;     // default (no .sca parsing yet)
    bool looping_ = false;
    bool directional_ = false;

    const SCAData* sca_data_ = nullptr;
    std::vector<i32> sca_to_scm_map_;  // SCA bone → SCM bone index
    std::unordered_set<i32> disabled_bones_;  // SCM bone indices to skip

    f32 blend_time_ = 0.2f;        // default cross-fade duration (seconds)
    f32 blend_remaining_ = 0.0f;   // time left in current cross-fade (0 = no blend)
    std::vector<std::array<f32, 16>> blend_from_matrices_; // snapshot of "from" LOCAL pose
};

class SlideManipulator : public Manipulator {
public:
    /// Vanilla 0x0064ddd0, FAF 0x00647300.
    void tick(f32 dt) override;
    void apply_pose() override;
    bool is_at_goal() const override;

    /// In the model's units, or in ogrids from set_world_units(true) on. Goals and
    /// speeds given before that stay what they were.
    void set_goal(f32 x, f32 y, f32 z);
    /// 0 or less: it is at its goal at once, and nobody sees it on the way.
    void set_speed(f32 speed);
    void set_accel(f32 accel) { accel_ = accel > 0 ? accel : 0; }
    void set_decel(f32 decel) { decel_ = decel > 0 ? decel : 0; }
    void set_world_units(bool wu) { world_units_ = wu; }

    /// In ogrids.
    const Vector3& current() const { return current_; }
    const Vector3& goal() const { return goal_; }

private:
    f32 model_scale() const;

    Vector3 current_ = {0, 0, 0};
    Vector3 goal_ = {0, 0, 0};
    f32 speed_ = std::numeric_limits<f32>::infinity(); // a second, as the others
    f32 now_ = 0;                                      // its speed at present
    f32 accel_ = 0;
    f32 decel_ = 0;
    bool world_units_ = false;
};

// A turret, or a builder's arm.
class AimManipulator : public Manipulator {
public:
    /// Writes the pose too: the pitch is measured with the yaw already turned.
    void tick(f32 dt) override;
    bool is_at_goal() const override { return on_target_; }

    void set_firing_arc(f32 yaw_min, f32 yaw_max, f32 yaw_speed,
                        f32 pitch_min, f32 pitch_max, f32 pitch_speed);

    /// For one tick, a direction in the world. tick() turns it into angles in the frame of the
    /// bones as they are posed then.
    void aim_along(const Vector3& world_dir) { dir_ = world_dir; aiming_ = true; }
    /// A builder's arm, for one tick: back to rest. Told nothing it stays as it is.
    void go_home() { goes_home_ = true; }

    /// At once (exe 0x006394e6), as when an arm is swapped for a gun on the same bones.
    void set_heading_pitch(f32 h, f32 p) { heading_ = h; pitch_ = p; idle_time_ = 0; }

    /// The angles of the barrel now.
    f32 heading() const { return heading_; }
    f32 pitch() const { return pitch_; }
    f32 goal_heading() const { return goal_heading_; }
    f32 goal_pitch() const { return goal_pitch_; }

    /// Within FiringTolerance of the goal: what retail's fire check asks.
    bool on_target() const { return on_target_; }
    /// Zero is a tolerance: the barrel has to be exactly there.
    void set_firing_tolerance(f32 deg) { firing_tolerance_ = deg; }
    /// bp YawOnlyOnTarget: the pitch is not asked about (exe 0x00637705).
    void set_yaw_only(bool y) { yaw_only_ = y; }

    /// In degrees a second, as the blueprint gives it; 0 is a mount that does not turn.
    f32 yaw_speed() const { return yaw_speed_; }
    f32 pitch_speed() const { return pitch_speed_; }

    /// The limits of the pitch, from the blueprint.
    f32 pitch_min() const { return pitch_min_; }
    f32 pitch_max() const { return pitch_max_; }

    /// Where a shot aimed by this one starts: its muzzle bone, else its pitch
    /// bone, else its yaw bone (Moho 0x10219f4f). A dual mount's torso has no
    /// muzzle and aims from its own middle; its arms correct from there.
    i32 origin_bone() const {
        return muzzle_bone_ >= 0 ? muzzle_bone_
                                 : pitch_bone_ >= 0 ? pitch_bone_ : yaw_bone_;
    }

    void set_reset_pose_time(f32 t) { reset_pose_time_ = t; }
    /// How long it waits where a script has set no time: a weapon's turret, the
    /// weapon's TargetCheckInterval (Moho 0x1021a9c4).
    void set_rest_after(f32 seconds) { rest_after_ = seconds; }
    /// bp AimsStraightOnDisable: switched off, it turns back to rest (exe 0x006378db). Any
    /// other lets go of its bones, which are at rest at once.
    void set_aims_straight_on_disable(bool on) { aims_straight_on_disable_ = on; }
    bool ticks_disabled() const override { return aims_straight_on_disable_; }
    /// Stay as it is, and do not count the time: the weapon's target is dead and
    /// it has not looked for another yet (Moho 0x1021a96e).
    void hold() { idle_time_ = 0; }
    /// The yaw had some way to go in the last tick (exe 0x006376d9).
    bool tracking() const { return tracking_; }
    void set_aim_heading_offset(f32 o) { aim_heading_offset_ = o; }

    void set_yaw_bone(i32 b) { yaw_bone_ = b; }
    void set_pitch_bone(i32 b) { pitch_bone_ = b; }
    void set_muzzle_bone(i32 b) { muzzle_bone_ = b; }
    i32 yaw_bone() const { return yaw_bone_; }
    i32 pitch_bone() const { return pitch_bone_; }
    i32 muzzle_bone() const { return muzzle_bone_; }

    /// This one came from CreateBuilderArmController, the original's CBuilderArmManipulator:
    /// Unit::drive_builder_arm sends it to the work and home again, and it tells the unit
    /// whether it is there. That is so within 0.2618 (exe 0x00ea2c60), 15 degrees.
    void set_builder_arm() {
        builder_arm_ = true;
        firing_tolerance_ = 15.0f;
    }
    bool is_builder_arm() const { return builder_arm_; }
    void tick_lua(f32 dt, lua_State* L) override;

private:
    /// -1: this controller has no such bone. The script leaves the pitch bone out for a torso,
    /// and 0 would be the root bone.
    i32 yaw_bone_ = -1;
    i32 pitch_bone_ = -1;
    i32 muzzle_bone_ = -1;
    f32 heading_ = 0;
    f32 pitch_ = 0;
    f32 goal_heading_ = 0;
    f32 goal_pitch_ = 0;
    Vector3 dir_{0, 0, 1};
    f32 yaw_min_ = -180, yaw_max_ = 180, yaw_speed_ = 90;
    f32 pitch_min_ = -90, pitch_max_ = 90, pitch_speed_ = 90;
    f32 reset_pose_time_ = 0; ///< SetResetPoseTime; 0 = rest_after_
    f32 rest_after_ = 2.0f;
    bool tracking_ = false;
    f32 aim_heading_offset_ = 0;
    f32 firing_tolerance_ = 1.0f;
    f32 idle_time_ = 0;
    bool aiming_ = false;
    bool aims_straight_on_disable_ = false;
    bool on_target_ = false;
    bool yaw_only_ = false;
    bool builder_arm_ = false;
    bool goes_home_ = false;
    bool said_tracking_ = false; // what the script has heard

    void tick_builder_arm(f32 dt);
    /// Turn one axis toward the aim, or toward rest; true once it is there.
    bool turn_yaw(f32 dt, bool rest);
    bool turn_pitch(f32 dt, bool rest);
    void rotate_bone(i32 bone, char axis, f32 deg);
};

class SlaverManipulator : public Manipulator {
public:
    void tick(f32 /*dt*/) override {} // slaving is resolved at render time
    bool is_at_goal() const override { return true; }

    void set_slave_bone(i32 b) { slave_bone_ = b; }
    void set_master_bone(i32 b) { master_bone_ = b; }
    i32 slave_bone() const { return slave_bone_; }
    i32 master_bone() const { return master_bone_; }

private:
    i32 slave_bone_ = 0;
    i32 master_bone_ = 0;
};

// Watches bones for contact with the ground (Moho CCollisionManipulator, 0x10221380 to
// 0x1022166c). With the terrain check on it tells the script when a bone goes under the ground
// or the water and when it comes out (OnAnimTerrainCollision, OnNotAnimTerrainCollision); with
// it off, when a foot comes down (OnAnimCollision). Each once per contact, not once a tick.
class CollisionDetectorManipulator : public Manipulator {
public:
    /// Made switched off, as in retail (0x102212ca); the script enables it while the unit
    /// moves.
    CollisionDetectorManipulator() { enabled_ = false; precedence_ = 99; }

    void tick(f32 /*dt*/) override {} // no pose contribution; see tick_lua
    void tick_lua(f32 dt, lua_State* L) override;
    bool is_at_goal() const override { return true; }

    void watch_bone(i32 bone_idx) {
        watched_.push_back(Watched{bone_idx, kActive, 0});
    }
    size_t watched_count() const { return watched_.size(); }
    i32 watched_bone(size_t i) const { return watched_[i].bone; }

    /// Whether the bones are held against the ground.
    void set_terrain_check(bool on) { terrain_check_ = on; }
    bool terrain_check() const { return terrain_check_; }

    /// For the tests. `samples` counts every bone in every tick, `terrain_below_samples` those
    /// that were under the surface.
    struct Stats {
        u64 samples = 0;                ///< (tick, bone) pairs evaluated
        u64 terrain_below_samples = 0;  ///< ... of which the bone was submerged
        u64 anim_inside_samples = 0;    ///< ... of which inside the anim volume
        u64 terrain_enters = 0;         ///< OnAnimTerrainCollision dispatches
        u64 terrain_exits = 0;          ///< OnNotAnimTerrainCollision
        u64 anim_enters = 0;            ///< OnAnimCollision dispatches
        u64 skipped_bad_bone = 0;       ///< watched index not in the skeleton
    };
    static const Stats& stats();
    static void reset_stats();

private:
    /// Retail's element (0x102249b0). Without the flag 0x8000 it is skipped.
    struct Watched {
        i32 bone = 0;
        u16 flags = 0;
        u16 state = 0;
    };
    static constexpr u16 kActive       = 0x8000; ///< flags: entry is live
    static constexpr u16 kAnimLatch    = 0x0001; ///< state: inside anim volume
    static constexpr u16 kTerrainLatch = 0x0002; ///< state: below the surface

    std::vector<Watched> watched_;
    bool terrain_check_ = false;
};

class FootPlantManipulator : public Manipulator {
public:
    void tick(f32 /*dt*/) override {} // IK deferred
    bool is_at_goal() const override { return true; }

    void set_foot_bone(i32 b) { foot_bone_ = b; }
    void set_knee_bone(i32 b) { knee_bone_ = b; }
    void set_hip_bone(i32 b) { hip_bone_ = b; }
    void set_straight_legs(bool s) { straight_legs_ = s; }
    void set_max_foot_fall(f32 m) { max_foot_fall_ = m; }

private:
    i32 foot_bone_ = 0;
    i32 knee_bone_ = 0;
    i32 hip_bone_ = 0;
    bool straight_legs_ = true;
    f32 max_foot_fall_ = 0;
};

class StorageManipulator : public Manipulator {
public:
    void tick(f32 /*dt*/) override {} // visual only
    bool is_at_goal() const override { return true; }
};

class ThrustManipulator : public Manipulator {
public:
    void tick(f32 /*dt*/) override {} // visual only
    bool is_at_goal() const override { return true; }
};

} // namespace osc::sim
