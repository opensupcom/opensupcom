#pragma once

#include "sim/entity.hpp"
#include "sim/sim_random.hpp"

#include <functional>

namespace osc::sim {

/// Which way an aircraft with a target wants to go; the ordinary flight integration takes it
/// there. Exe 0x006c3830 for winged aircraft, 0x006c4960 for the others.
struct AirCombatBlueprint {
    f32 max_speed = 0;  ///< MaxAirspeed times the unit's speed multiplier
    f32 min_speed = 0;  ///< MinAirspeed
    f32 elevation = 0;         ///< Physics.Elevation
    f32 attack_elevation = 0;  ///< Physics.AttackElevation, else Elevation
    f32 break_off_trigger = 0;   ///< with the unit's multiplier
    f32 break_off_distance = 0;  ///< with the unit's multiplier
    f32 random_break_off_distance_mult = 1.5f;
    bool break_off_if_near_new_target = false;
    f32 sustained_turn_threshold = 10;
    f32 tight_turn_multiplier = 1;
    f32 random_min_change_combat_state_time = 3;
    f32 random_max_change_combat_state_time = 6;
    f32 predict_ahead_for_bomb_drop = 0;
    bool circling_dir_change = true;
    f32 circling_radius_change_min_ratio = 0.6f;
    f32 circling_radius_change_max_ratio = 0.9f;
    f32 circling_radius_vs_air_mult = 1;
    f32 circling_elevation_change_ratio = 0.25f;
    f32 circling_flight_change_frequency = 2;
};

/// EAirCombatState, CUnitMotion+0xa0.
enum class AirCombatPhase : u8 {
    None,
    Attack,       ///< straight at the target
    Chase,        ///< behind another aircraft
    Turn,         ///< come round; three of them, chosen at random, the
    TurnToo,      ///< first two at the slowest speed
    TurnFast,
    BreakOff,     ///< straight on, over the target and away
    Return,       ///< back from beyond the edge of the map
};

struct AirCombatState {
    AirCombatPhase phase = AirCombatPhase::None;
    u32 until = 0;     ///< +0xa4, the tick the phase may change by itself
    i32 turning = 0;   ///< +0xa8, ticks spent in the three turns
    bool other_way = false;  ///< +0x8f, circling the other way round
    f32 height_change = 0;   ///< +0x94
    f32 radius_ratio = 1;    ///< +0x98
};

struct AirCombatInput {
    u32 tick = 0;
    Vector3 position;
    Vector3 forward{0, 0, 1};
    Vector3 target;
    /// The target as an entity; a place has none of these.
    bool target_in_air = false;
    Vector3 target_velocity;  ///< ogrids per tick
    Vector3 target_forward{0, 0, 1};
    f32 target_elevation = 0;  ///< its Physics.Elevation, if it is a unit in the air
    /// The ground an aircraft keeps its height over: with the water, unless it
    /// can fly low.
    std::function<f32(f32 x, f32 z)> ground;
    /// Is the aircraft within the playable area, that far from its edge?
    std::function<bool(f32 margin)> on_the_map;
    Vector3 map_centre;
};

/// Is this phase one in which retail sets UNITSTATE_MakingAttackRun? Bombs are
/// dropped in no other.
bool making_attack_run(AirCombatPhase phase);

/// Where a target that moves on as it does now will be, `seconds` ahead
/// (Moho 0x10216a90, without its turning).
Vector3 predicted_position(const Vector3& at, const Vector3& velocity, f32 seconds);

/// The way a winged aircraft wants to go this tick, as a displacement: its
/// length is the speed.
Vector3 winged_combat(const AirCombatBlueprint& bp, AirCombatState& state,
                      const AirCombatInput& in, SimRandom& random);

/// The same for one without wings: round `in.target`, `range` times the ratio
/// away from it. `facing` is the way it looks, at the middle.
Vector3 circling_flight(const AirCombatBlueprint& bp, AirCombatState& state,
                        const AirCombatInput& in, f32 range, SimRandom& random,
                        Vector3& facing);

} // namespace osc::sim
