#include "sim/prop.hpp"
#include "core/maths.h"

#include <algorithm>
#include <cmath>

namespace osc::sim {

void Prop::ensure_fall_motor() {
    if (fall_motor_created_) return;
    fall_motor_created_ = true;
    fall_base_orientation_ = orientation();
}

void Prop::whack_fall_motor(f32 dx, f32 dz, f32 impulse,
                            bool lock_direction) {
    ensure_fall_motor();

    // Retail works the direction out only until a call with true has fixed it. After that, hits
    // only add to the speed.
    if (!fall_direction_locked_) {
        const f32 length = std::sqrt(dx * dx + dz * dz);
        if (length > 0.0001f) {
            // About this axis it falls towards (dx, dz).
            fall_axis_x_ = dz / length;
            fall_axis_z_ = -dx / length;
        }
        fall_direction_locked_ = lock_direction;
    }

    // Always added, even when the direction is fixed.
    fall_velocity_ += impulse;
    fall_motor_active_ = true;
    stir();
}

void Prop::tick_fall_motor() {
    if (!fall_motor_active_) return;

    constexpr f32 kHalfPi = 1.57079632679f;
    constexpr f32 kAccelFactor = 0.1f;
    constexpr f32 kSpringFactor = 0.5f;
    constexpr f32 kDampFactor = 0.5f;
    if (fall_angle_ >= kHalfPi) {
        fall_motor_active_ = false;
        return;
    }

    // Two equations, by the flag of Whack (exe 0x0069bc10). The numbers are the defaults of
    // tree_AccelFactor, tree_SpringFactor and tree_DampFactor.
    if (fall_direction_locked_) {
        fall_velocity_ += fall_angle_ * kAccelFactor;
        fall_angle_ += fall_velocity_;
    } else {
        fall_velocity_ -= fall_angle_ * kSpringFactor;
        fall_angle_ += fall_velocity_;
        fall_velocity_ *= (1.0f - kDampFactor);
    }

    // Past upright it falls the other way; turning the axis round does what retail does with
    // the heading.
    if (fall_angle_ < 0.0f) {
        fall_angle_ = -fall_angle_;
        fall_velocity_ = -fall_velocity_;
        fall_axis_x_ = -fall_axis_x_;
        fall_axis_z_ = -fall_axis_z_;
    }

    if (fall_angle_ >= kHalfPi) {
        fall_angle_ = kHalfPi;
        fall_velocity_ = 0.0f;
        fall_motor_active_ = false;
    }

    const f32 half = fall_angle_ * 0.5f;
    const auto [sine, cosine] = maths::sincos(half);
    const Quaternion fall_rotation{fall_axis_x_ * sine, 0.0f, fall_axis_z_ * sine, cosine};
    set_orientation(quat_multiply(fall_rotation, fall_base_orientation_));
}

} // namespace osc::sim
