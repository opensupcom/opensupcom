#pragma once

#include "sim/entity.hpp"

#include <array>
#include <memory>
#include <optional>
#include <vector>

namespace osc::sim {

/// How a wreck lies: the pose its unit died in (TryCopyPose). For the picture alone.
struct CopiedPose {
    struct Place {
        Vector3 position;
        Quaternion orientation;
    };
    std::vector<std::array<f32, 16>> palette;
    std::optional<Place> unit_place; ///< where the unit was, if that was copied too
    Place prop_place;                ///< where the prop was: once it moves, it is there
    f32 reach = 0;                   ///< of the unit's mesh from its foot, in ogrids
};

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
