#pragma once

#include "core/math_types.hpp"
#include "sim/surface_spline.hpp"

namespace osc::sim {
// Moho 0x1027ad00. Turns the vector by at most `radians` in the plane and keeps its length.
Vector3 surface_turn_vector(Vector3 from, Vector3 toward, float radians);
// Moho 0x1027b0e0. For one tick, not one second. A TurnRadius of 0 has become infinity before.
float surface_turn_speed(float max_step, float turn_step, float turn_radius,
                         Vector3 to_goal, Vector3 forward, bool rotate_on_spot,
                         float rotate_threshold, float speed_fraction);

// Moho 0x101a277e. Everything for one tick.
Vector3 surface_step_velocity(Vector3 velocity, Vector3 direction,
                              float target_step, float maximum_step,
                              float acceleration_step, float brake_step,
                              float steer_step, bool stop_blend = false);

struct SurfacePredictionBody {
    Vector3 position{}, tick_velocity{};
    Vector3 right{1, 0, 0}, forward{0, 0, 1};
    float size_x = 0, size_z = 0, acceleration = 0;
};

// Moho 0x10186430. The footprints, made longer by the way to stop; not the shapes of contacts.
bool surface_prediction_overlap(const SurfacePredictionBody &a,
                                const SurfacePredictionBody &b,
                                bool omit_stopping_distance = false);

// Moho 0x10186900: not when they are as fast as each other or moving apart.
bool surface_prediction_closing(const SurfacePredictionBody &a,
                                const SurfacePredictionBody &b,
                                bool omit_stopping_distance = false);

struct SurfaceYieldResponse {
    // 0 nothing, 2 a step aside, 4 stop and let pass.
    unsigned event = 0;
    Vector3 target{};
    bool stop_partner = false; // event 5; BOTH 4 and 5 generate path type 4
};

// Moho 0x10186a30, once they are closing in. `receiver` is the one asked to give way. The
// partner brakes whether or not the receiver can get there.
SurfaceYieldResponse surface_yield_response(
    const SurfacePredictionBody &receiver, const SurfacePredictionBody &partner,
    bool same_formation, bool partner_has_steering,
    bool receiver_naval, bool partner_naval,
    unsigned receiver_footprint_flags, unsigned partner_footprint_flags);

struct SurfacePredictionState {
    u32 partner = 0, due_tick = 0;
    Vector3 partner_position{};
    bool pending = false;
};
// Null is a unit without a way; one that has run out ends the search.
struct SurfaceTrajectoryView {
    const SurfaceSplinePoint *points = nullptr;
    size_t count = 0, index = 0;
};
// Moho 0x10187310. Every third sample; the velocity is the difference between two of them, not
// divided by three.
void consider_surface_prediction(
    SurfacePredictionState &state, u32 now, u32 partner_id,
    SurfacePredictionBody receiver, SurfacePredictionBody partner,
    SurfaceTrajectoryView own_path, SurfaceTrajectoryView partner_path,
    bool same_formation, bool previous_partner_alive);

struct SurfacePriorityBody {
    u32 id = 0, guarded_unit = 0, formation = 0, leader = 0;
    bool immobile = false, upgrading = false, naval = false;
    bool can_fly = false, air_layer = false, waiting = false, moving = false;
    unsigned footprint_flags = 0;
    int formation_row = 0;
    float formation_distance = 0, footprint = 0;
    Vector3 position{}, forward{0, 0, 1};
};
// Moho 0x10288390, 0x10218710. Not an ordering: two units of a formation's row can be equal.
bool surface_has_priority(const SurfacePriorityBody& self,
                          const SurfacePriorityBody& other);
} // namespace osc::sim
