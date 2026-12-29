#pragma once

#include "sim/entity.hpp"

namespace osc::sim {

struct AirDestinationParameters {
    f32 move = 1, move_damping = 1, lift = 1, lift_damping = 1;
    f32 turn = 3, turn_damping = 3, roll = 3, roll_damping = 3;
    f32 start_turn_distance = 3, lift_factor = 5;
    // Inertia divided by mass, as the blueprint gives it.
    Vector3 inertia{1, 1, 1};
    Vector3 centre_of_mass{};
    bool bank_forward = false;
};

struct AirDestinationState {
    Vector3 angular_momentum{};
    Vector3 previous_velocity{};
    bool initialized = false;
};

struct AirDestinationInput {
    Vector3 position, velocity, target, target_forward{0, 0, 1};
    Quaternion orientation;
    f32 max_speed = 1, turn_speed = 1, bank_factor = .5f;
    f32 altitude = 0, elevation = 1, mass = 1, load = 1;
    bool winged = true, landing = false, transportation = false;
    // EAirCombatState (air_combat's AirCombatPhase): it changes how a winged body
    // turns (Moho 0x1029c070). 0 outside combat.
    u8 combat = 0;
    f32 combat_turn_speed = 1, tight_turn = 1;
};

struct AirDestinationResult {
    Vector3 position, velocity;
    Quaternion orientation;
    bool landed = false;
};

// Moho 0x1029b3b0. The distance is that of the whole displacement, height included.
f32 air_destination_damping(const AirDestinationParameters&, f32 distance,
                            f32 max_speed);

} // namespace osc::sim
