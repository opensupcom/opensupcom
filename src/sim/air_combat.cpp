#include "sim/air_combat.hpp"
#include "core/maths.h"

#include <algorithm>
#include <cmath>

namespace osc::sim {

namespace {
f32 dot(const Vector3& a, const Vector3& b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
f32 length(const Vector3& v) { return std::sqrt(dot(v, v)); }

/// VEC3_SetLength (Moho 0x101a0f20): nothing stays nothing.
void set_length(Vector3& v, f32 to) {
    const f32 now = length(v);
    if (now <= 0) return;
    v = {v.x * to / now, v.y * to / now, v.z * to / now};
}

i32 ticks(f32 seconds) { return static_cast<i32>(std::floor(seconds * 10.0f)); }

f32 ground_at(const AirCombatInput& in, f32 x, f32 z) {
    return in.ground ? in.ground(std::trunc(x), std::trunc(z)) : 0.0f;
}

/// CalcDesiredTargetElevation (Moho 0x1029b490): how far up or down from here.
f32 climb(const AirCombatBlueprint& bp, const AirCombatInput& in, AirCombatPhase phase,
          const Vector3& way) {
    const f32 ground = ground_at(in, in.position.x + way.x, in.position.z + way.z);
    if (in.target_in_air)
        return std::max(in.target_elevation + ground, bp.elevation * 0.5f + ground) -
               in.position.y;
    return (phase == AirCombatPhase::Attack ? bp.attack_elevation : bp.elevation) + ground -
           in.position.y;
}
} // namespace

bool making_attack_run(AirCombatPhase phase) {
    return phase == AirCombatPhase::Attack || phase == AirCombatPhase::Chase ||
           phase == AirCombatPhase::BreakOff;
}

Vector3 predicted_position(const Vector3& at, const Vector3& velocity, f32 seconds) {
    const f32 n = seconds * 10.0f;
    return {at.x + velocity.x * n, at.y, at.z + velocity.z * n};
}

Vector3 winged_combat(const AirCombatBlueprint& bp, AirCombatState& s,
                      const AirCombatInput& in, SimRandom& random) {
    using P = AirCombatPhase;
    const Vector3 to{in.target.x - in.position.x, in.target.y - in.position.y,
                     in.target.z - in.position.z};
    const f32 away = length(to), across = maths::length(to.x, to.z);
    const Vector3 dir = away > 0 ? Vector3{to.x / away, to.y / away, to.z / away} : Vector3{};
    const f32 speed = bp.max_speed;
    const bool target_moves = length(in.target_velocity) > 0;
    const auto on_the_map = [&](f32 margin) { return !in.on_the_map || in.on_the_map(margin); };

    const auto come_round = [&] {
        s.phase = static_cast<P>(3 + random.below(3));
        const i32 least = ticks(bp.random_min_change_combat_state_time);
        const i32 most = ticks(bp.random_max_change_combat_state_time);
        s.until = in.tick + least + random.below(static_cast<u32>(std::max(0, most - least)));
    };
    const auto break_off = [&] {
        s.phase = P::BreakOff;
        const i32 least = static_cast<i32>(std::ceil(bp.break_off_distance / speed * 10.0f));
        const i32 most = static_cast<i32>(static_cast<f32>(least) * bp.random_break_off_distance_mult);
        s.until = in.tick + least + random.below(static_cast<u32>(std::max(0, most - least)));
    };

    if (s.phase != P::Return || on_the_map(5)) {
        const f32 ahead =
            across > 0 ? dot({to.x / across, 0, to.z / across}, in.forward) : 0.0f;
        const bool facing = ahead > (s.phase == P::Turn ? 0.0f : 0.866f);
        const bool time_is_up = s.until < in.tick;
        if (in.target_in_air && !on_the_map(0)) {
            s.phase = P::Return;
        } else if ((s.phase == P::Attack && bp.break_off_trigger > away) ||
                   (s.phase == P::None && bp.break_off_if_near_new_target &&
                    bp.break_off_distance > across) ||
                   (s.phase == P::Chase && ahead < 0) ||
                   s.turning > ticks(bp.sustained_turn_threshold)) {
            break_off();
        } else if (!time_is_up && (!facing || s.phase == P::BreakOff)) {
            // on with it
        } else if (facing) {
            s.phase = in.target_in_air && target_moves && dot(in.target_forward, in.forward) > 0
                          ? P::Chase
                          : P::Attack;
        } else if ((time_is_up && s.phase != P::Chase) ||
                   (dot(dir, in.forward) < 0 && s.phase >= P::Chase && s.phase <= P::TurnFast)) {
            come_round();
        }
    }

    Vector3 way = to;
    f32 wanted = speed;
    switch (s.phase) {
        case P::None:
            return way;
        case P::Attack:
        case P::Chase: {
            const f32 ahead = bp.predict_ahead_for_bomb_drop > 0 && !in.target_in_air
                                  ? bp.predict_ahead_for_bomb_drop
                                  : 1.0f;
            const Vector3 at = predicted_position(in.target, in.target_velocity, ahead);
            way = {at.x - in.position.x, 0, at.z - in.position.z};
            if (s.phase == P::Chase && in.target_in_air && target_moves)
                wanted = std::max(away, bp.min_speed);
            break;
        }
        case P::Turn:
        case P::TurnToo:
            ++s.turning;
            wanted = bp.min_speed;
            break;
        case P::TurnFast:
            ++s.turning;
            break;
        case P::BreakOff:
            s.turning = 0;
            way = {in.forward.x * speed, 0, in.forward.z * speed};
            way.y = climb(bp, in, s.phase, way);
            return way;
        case P::Return:
            s.turning = 0;
            way = {in.map_centre.x - in.position.x, 0, in.map_centre.z - in.position.z};
            break;
    }
    way.y = climb(bp, in, s.phase, way);
    set_length(way, wanted);
    return way;
}

Vector3 circling_flight(const AirCombatBlueprint& bp, AirCombatState& s,
                        const AirCombatInput& in, f32 range, SimRandom& random,
                        Vector3& facing) {
    if (in.tick > s.until) {
        if (bp.circling_dir_change) s.other_way = random.below(100) > 50;
        const f32 reach = bp.circling_elevation_change_ratio * bp.attack_elevation;
        s.height_change = random.range(-reach, reach);
        s.radius_ratio = random.range(bp.circling_radius_change_min_ratio,
                                      bp.circling_radius_change_max_ratio);
        const i32 least = ticks(bp.circling_flight_change_frequency);
        const i32 most = ticks(bp.circling_flight_change_frequency * 2.0f);
        s.until = in.tick + least + random.below(static_cast<u32>(std::max(0, most - least)));
    }
    f32 radius = range * s.radius_ratio;
    if (in.target_in_air) radius *= bp.circling_radius_vs_air_mult;

    facing = {in.target.x - in.position.x, 0, in.target.z - in.position.z};
    if (dot(facing, facing) < 1e-6f) facing = {1, 0, 0};
    set_length(facing, 1.0f);
    // A quarter turn either way (0x011172d0, 0x011172f0): along the circle.
    const Vector3 along = s.other_way ? Vector3{-facing.z, 0, facing.x}
                                      : Vector3{facing.z, 0, -facing.x};
    Vector3 on{in.position.x + along.x * bp.min_speed - in.target.x, 0,
               in.position.z + along.z * bp.min_speed - in.target.z};
    set_length(on, radius);
    Vector3 way{on.x + in.target.x - in.position.x, 0, on.z + in.target.z - in.position.z};
    way.y = bp.attack_elevation + s.height_change +
            ground_at(in, on.x + in.target.x, on.z + in.target.z) - in.position.y;
    set_length(way, std::min(length(way), bp.max_speed));
    return way;
}

} // namespace osc::sim
