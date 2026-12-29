#pragma once
#include "core/math_types.hpp"
#include <functional>
#include <vector>

namespace osc::sim {
struct SurfaceSplineParameters {
    float max_speed = 0, reverse_speed = 0;
    float acceleration = 0, brake = 0, steer_force = 0;
    float turn_radius = 0, turn_rate_degrees = 0;
    float speed_multiplier = 1, acceleration_multiplier = 1,
          turn_multiplier = 1;
    float speed_limit = 1e30f;
    float rotate_threshold = 0, backup_distance = 0;
    float size_x = 0, size_z = 0;
    float footprint_x = 0, footprint_z = 0;
    bool rotate_on_spot = false;
    unsigned horizon = 20;
};
struct SurfaceSplinePoint {
    Vector3 position{}, forward{0, 0, 1}, velocity{}; // velocity is per tick
    unsigned mode = 7;
};
struct SurfaceSplineEnvironment {
    // Asked for places ahead; the unit is not touched.
    std::function<float(Vector3)> height;
    std::function<bool(Vector3)> blocked;
    std::function<bool(Vector3)> occupied;
    std::function<float(Vector3)> speed_limit_factor;
};
// Moho 0x101a1e80: the last stretch (0), passing through (1), a step aside (2). Its states 3, 4
// and 6 brake, 5 backs, 7 goes forward.
std::vector<SurfaceSplinePoint> generate_surface_spline(
    const SurfaceSplineParameters &params, SurfaceSplinePoint initial,
    Vector3 target, unsigned path_type,
    const SurfaceSplineEnvironment &env = {}, bool fresh = true,
    SurfaceSplinePoint *continuation = nullptr,
    const SurfaceSplinePoint *resume = nullptr);
// Moho 0x101a1760: an ordinary stop (3), or one to let somebody pass (4), which brakes twice as
// hard and gives at least seven samples.
std::vector<SurfaceSplinePoint>
generate_surface_stop_spline(const SurfaceSplineParameters &params,
                             SurfaceSplinePoint initial, unsigned path_type,
                             const SurfaceSplineEnvironment &env = {});
} // namespace osc::sim
