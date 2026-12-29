#pragma once

#include "sim/air_destination.hpp"
#include <optional>
#include <span>

namespace osc::sim {

// Belongs to the body and not to an order, so it is kept from one waypoint to the next.
struct AirFlightState {
    AirDestinationState body;
    f32 filtered_ground = 0;
};

struct AirFlightInput : AirDestinationInput {
    // Samples of the ground, taken by the caller.
    f32 ground = 0, lookahead_ground = 0, half_lookahead_ground = 0;
    f32 lookahead_distance = 0;
    bool speed_through = false;
    bool moving_down = false; // previous UNITSTATE_MovingDown, not requested layer
    bool landing_mode = false; // motion+0x88 == 2, independent of desired layer
    bool target_chaser_damping = false; // FAF 6bca10 category override
    /// Coming down, it stays this high instead of touching the ground: a transport
    /// with something aboard or to take aboard (Moho 0x1029b210, 0x1029dfb0).
    f32 hover_height = 0;
    /// It comes down to this height, a place on a pad, and not to the ground
    /// (CUnitMotion+0x64, Moho 0x1029df59).
    std::optional<f32> place_height;
    /// It has come down already: its layer is the one it was sent to.
    bool is_down = false;
    // In combat the way comes from air_combat instead (Moho 0x1029e579), and an
    // aircraft without wings looks where that says.
    bool pattern = false;
    Vector3 pattern_way{}, pattern_facing{};
};

// `delta` is the bounded displacement this tick, with the error in height, not the way to the
// destination.
AirDestinationResult step_air_control(const AirDestinationParameters&,
    AirDestinationState&, const AirDestinationInput&, Vector3 delta,
    Vector3 desired_direction, Vector3 horizontal_forward, f32 dt,
    bool target_chaser_damping = false);

// Free flight without a load: no ground contact, no combat pattern.
AirDestinationResult step_air_flight(const AirDestinationParameters&,
    AirFlightState&, const AirFlightInput&, f32 dt);

struct AirGroundContact {
    Vector3 point; // transformed collision corner/centre, world space
    f32 floor;    // raw terrain height; radius affects admission, NOT response
};

// The body's answer to the ground (Moho 0x10279d80); the caller has found the contact. FAF's
// AirNoneCollisionFix leaves this out, so do not call it there.
void resolve_air_ground_contact(const AirDestinationParameters&, AirFlightState&,
    f32 mass, AirDestinationResult&, std::span<const AirGroundContact>);

} // namespace osc::sim
