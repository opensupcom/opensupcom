#pragma once

#include "sim/copied_pose.hpp"
#include "sim/entity.hpp"

#include <array>
#include <memory>
#include <optional>
#include <vector>

namespace osc::sim {

class Prop : public Entity {
public:
    bool is_prop() const override { return true; }
    bool at_rest() const override { return !fall_motor_active_ && stands_still(); }

    /// The motor of Entity:FallDown. Kept with the prop, since not every script keeps the
    /// handle.
    void ensure_fall_motor();
    void whack_fall_motor(f32 dx, f32 dz, f32 impulse, bool lock_direction);
    void tick_fall_motor();

    bool has_fall_motor() const { return fall_motor_created_; }
    bool fall_motor_active() const { return fall_motor_active_; }
    f32 fall_angle() const { return fall_angle_; }

    const std::shared_ptr<const CopiedPose>& copied_pose() const { return copied_pose_; }
    void set_copied_pose(std::shared_ptr<const CopiedPose> pose) {
        copied_pose_ = std::move(pose);
        look_changed();
    }

private:
    std::shared_ptr<const CopiedPose> copied_pose_;
    bool fall_motor_created_ = false;
    bool fall_motor_active_ = false;
    bool fall_direction_locked_ = false;
    f32 fall_axis_x_ = 1.0f;
    f32 fall_axis_z_ = 0.0f;
    f32 fall_angle_ = 0.0f;
    f32 fall_velocity_ = 0.0f;
    Quaternion fall_base_orientation_{};
};

} // namespace osc::sim
