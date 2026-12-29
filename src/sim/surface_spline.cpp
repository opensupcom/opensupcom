#include "sim/surface_spline.hpp"
#include "sim/surface_steering.hpp"
#include <algorithm>
#include <cmath>
#include <limits>

namespace osc::sim {
namespace {
double extended_length(Vector3 v) {
    return std::sqrt(static_cast<double>(v.x * v.x + v.z * v.z + v.y * v.y));
}
float length(Vector3 v) { return static_cast<float>(extended_length(v)); }
Vector3 normalize_forward(Vector3 v) {
    // Rounded where retail rounds (Moho 0x1027b350).
    const float n = static_cast<float>(std::sqrt(
        static_cast<double>(v.x) * v.x + static_cast<double>(v.z) * v.z));
    if (n == 0)
        return {};
    const float inv = 1.f / n;
    return {v.x * inv, 0, v.z * inv};
}
Vector3 normalize(Vector3 v) {
    const float n = length(v);
    if (n == 0)
        return {};
    const float inv = 1.f / n;
    return {v.x * inv, v.y * inv, v.z * inv};
}
float dot(Vector3 a, Vector3 b) { return a.z * b.z + a.y * b.y + a.x * b.x; }
Vector3 goal_vector(Vector3 goal, Vector3 position) {
    return {goal.x - position.x, 0, goal.z - position.z};
}
} // namespace

std::vector<SurfaceSplinePoint> generate_surface_spline(
    const SurfaceSplineParameters &p, SurfaceSplinePoint state, Vector3 target,
    unsigned path_type, const SurfaceSplineEnvironment &env, bool fresh,
    SurfaceSplinePoint *continuation, const SurfaceSplinePoint *resume) {
    std::vector<SurfaceSplinePoint> points;
    // By where the unit is now, not by the samples ahead (Moho 0x101a30b5).
    const bool on_target_cell =
        std::nearbyint(state.position.x - p.footprint_x * .5f) ==
            std::nearbyint(target.x - p.footprint_x * .5f) &&
        std::nearbyint(state.position.z - p.footprint_z * .5f) ==
            std::nearbyint(target.z - p.footprint_z * .5f);
    auto delta = goal_vector(target, state.position);
    float distance = length(delta);
    if (distance < .001f || p.max_speed <= 0)
        return points;
    if (std::abs(state.forward.y) > .99f)
        state.forward = {0, 0, 1};
    float alignment = dot(normalize(delta), state.forward);
    float fraction =
        static_cast<float>(extended_length(state.velocity) * 10. / p.max_speed);
    // Direction and speed come from the unit, then the saved sample takes over; its forward may
    // differ in the last bits.
    if (!fresh && resume)
        state = *resume;
    const bool tight_radius = p.turn_radius > p.turn_rate_degrees;
    const bool reverse_enabled = p.reverse_speed > 0 && !p.rotate_on_spot;
    const bool negative_velocity = dot(state.velocity, state.forward) < 0;
    if (fresh || state.mode == 0) {
        state.mode = 7;
        if (fresh && reverse_enabled) {
            if (alignment < 0 && (fraction < .5f || tight_radius)) {
                state.mode = fraction > .01f && !negative_velocity ? 4 : 5;
            } else if (negative_velocity) {
                state.mode = alignment >= 0 ? 6 : 5;
            }
        }
    }
    const bool backup =
        state.mode == 5 && distance < p.backup_distance && alignment < -.5f;
    const unsigned horizon = p.horizon * (tight_radius ? 3 : 1);
    points.reserve(horizon);
    const float acceleration =
        p.acceleration * p.acceleration_multiplier * .01f;
    const float brake = (p.brake != 0 ? p.brake : p.acceleration) *
                        p.acceleration_multiplier * .01f;
    const float steer = (p.steer_force != 0 ? p.steer_force : p.acceleration) *
                        p.acceleration_multiplier * .01f;
    const float radius = p.turn_radius != 0
                             ? p.turn_radius / p.turn_multiplier
                             : std::numeric_limits<float>::infinity();
    const float turn =
        p.turn_rate_degrees * p.turn_multiplier * .001745329238474369f;
    for (unsigned i = 0; i < horizon; ++i) {
        // The last point was not used for moving, so the next piece begins at the one before it
        // (Moho 0x101a2417).
        if (continuation) {
            *continuation = state;
            continuation->mode = 0;
        }
        const float limit =
            p.speed_limit * (env.speed_limit_factor
                                 ? env.speed_limit_factor(state.position)
                                 : 1.f);
        const float maximum =
            std::min(p.max_speed, limit) * p.speed_multiplier * .1f;
        const float reverse =
            std::min(p.reverse_speed, limit) * p.speed_multiplier * .1f;
        delta = goal_vector(target, state.position);
        distance = length(delta);
        const auto old_forward = normalize_forward(state.forward);
        float bound = std::max(
            length({state.velocity.x, 0, state.velocity.z}) / radius, turn);
        const float response = path_type == 2 ? 2.f : 1.f;
        bound *= response;
        if (backup) {
            const auto rotated = surface_turn_vector(
                {-old_forward.x, 0, -old_forward.z}, delta, bound);
            state.forward = {-rotated.x, 0, -rotated.z};
        } else
            state.forward = surface_turn_vector(old_forward, delta, bound);
        const bool reversing =
            state.mode == 2 || state.mode == 5 || state.mode == 6;
        const Vector3 travel =
            reversing ? Vector3{-state.forward.x, 0, -state.forward.z}
                      : state.forward;
        const float speed_cap = reversing ? reverse : maximum;
        const bool stopping = state.mode == 1 || state.mode == 3 ||
                              state.mode == 4 || state.mode == 6;
        float wanted = 0;
        if (!stopping) {
            wanted = std::min(speed_cap,
                              surface_turn_speed(maximum, turn, radius, delta,
                                                 old_forward, p.rotate_on_spot,
                                                 p.rotate_threshold, fraction));
            if (path_type == 0) {
                const float deceleration = brake * response;
                const float arrival_cap =
                    distance > deceleration
                        ? std::sqrt(distance * deceleration * 2.f)
                        : distance;
                wanted = std::min(wanted, arrival_cap);
            }
            if (tight_radius)
                wanted *=
                    (std::max(-.5f, backup ? -alignment : alignment) + 1.f) *
                    .5f;
        }
        state.velocity = surface_step_velocity(
            state.velocity, travel, wanted, speed_cap, acceleration * response,
            brake * response, steer, stopping);
        state.position.x += state.velocity.x;
        state.position.z += state.velocity.z;
        if (env.height)
            state.position.y = env.height(state.position);
        points.push_back(state);
        const float speed = length(state.velocity);
        fraction =
            static_cast<float>(extended_length(state.velocity) / maximum);
        delta = goal_vector(target, state.position);
        distance = length(delta);
        alignment = dot(state.forward, normalize(delta));
        if (distance < .001f || i + 1 == horizon) {
            if (continuation)
                continuation->mode = state.mode;
            break;
        }
        if (on_target_cell)
            break;
        const float decel = std::max(p.acceleration, p.brake);
        const float stopping_distance =
            decel > 0 ? (speed * 10.f) * (speed * 10.f) / (decel * 2.f) : 0;
        const auto probe = [&]() {
            const auto direction = normalize(state.velocity);
            const float reach =
                stopping_distance + std::max(p.size_x, p.size_z);
            return Vector3{state.position.x + direction.x * reach,
                           state.position.y + direction.y * reach,
                           state.position.z + direction.z * reach};
        };
        if (state.mode == 3 && fraction <= .01f)
            break;
        if (state.mode == 4 && fraction <= .01f)
            state.mode = reverse_enabled ? 5 : 7;
        else if (state.mode == 5) {
            if ((env.blocked && env.blocked(probe())) ||
                (!backup && alignment > .15000000596046448f) ||
                (backup && distance < stopping_distance))
                state.mode = 6;
        } else if (state.mode == 6 && fraction <= .01f) {
            if (backup)
                break;
            state.mode = 7;
        } else if (state.mode == 7) {
            if (path_type == 0 && distance < stopping_distance)
                state.mode = 3;
            if (alignment < .8659999966621399f &&
                ((env.blocked && env.blocked(probe())) ||
                 (tight_radius && env.occupied && env.occupied(probe()))))
                state.mode = 4;
        }
    }
    return points;
}
std::vector<SurfaceSplinePoint>
generate_surface_stop_spline(const SurfaceSplineParameters &p,
                             SurfaceSplinePoint state, unsigned path_type,
                             const SurfaceSplineEnvironment &env) {
    std::vector<SurfaceSplinePoint> points;
    if (path_type != 3 && path_type != 4)
        return points;
    const float old_speed = length(state.velocity);
    const double forward_length = extended_length(state.forward);
    const bool reverse = dot(state.velocity, state.forward) < 0;
    const double scale = forward_length > 0 ? old_speed / forward_length : 0;
    state.velocity = {static_cast<float>(state.forward.x * scale),
                      static_cast<float>(state.forward.y * scale),
                      static_cast<float>(state.forward.z * scale)};
    state.mode = reverse ? 2 : 1;
    if (reverse)
        state.velocity = {-state.velocity.x, -state.velocity.y,
                          -state.velocity.z};
    const float brake = (p.brake != 0 ? p.brake : p.acceleration) *
                        p.acceleration_multiplier * .01f *
                        (path_type == 4 ? 2.f : 1.f);
    const float maximum =
        std::min(p.max_speed, p.speed_limit) * p.speed_multiplier * .1f;
    // Without a brake it would never stop, and this would loop for ever.
    if (brake <= 0 && old_speed > .001f)
        return points;
    const auto limit = [](Vector3 v, float cap) {
        const float n2 = v.x * v.x + v.z * v.z;
        if (n2 > cap * cap) {
            const double factor = cap / std::sqrt(static_cast<double>(n2));
            v.x = static_cast<float>(v.x * factor);
            v.z = static_cast<float>(v.z * factor);
        }
        return v;
    };
    do {
        const float n2 = state.velocity.x * state.velocity.x +
                         state.velocity.z * state.velocity.z;
        bool stopped = n2 <= 1e-6f;
        if (n2 > 0) {
            const auto change =
                limit({-state.velocity.x, 0, -state.velocity.z}, brake);
            state.velocity = limit(
                {state.velocity.x + change.x, 0, state.velocity.z + change.z},
                maximum);
            if (state.velocity.x * state.velocity.x +
                    state.velocity.z * state.velocity.z <=
                1e-6f) {
                state.velocity = {};
                stopped = true;
            } else {
                state.position.x += state.velocity.x;
                state.position.z += state.velocity.z;
            }
        }
        if (stopped && (path_type == 3 || points.size() > 5))
            state.mode = 8;
        if (env.height)
            state.position.y = env.height(state.position);
        points.push_back(state);
    } while (state.mode != 8);
    return points;
}
} // namespace osc::sim
