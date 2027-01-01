#pragma once

#include "core/types.hpp"
#include "sim/entity.hpp" // Vector3

#include <algorithm>
#include <cmath>
#include <limits>
#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

struct lua_State;

namespace osc::map {
class VisibilityGrid;
class Terrain;
}

namespace osc::sim {

class EntityRegistry;
class Projectile;
class SimRandom;
class SimState;
class Unit;

/// The blueprint's BallisticArc, with retail's numbers. The firing solution only asks for
/// HighArc (Moho 0x1021b86c); the test for ground in the way has a curve for each (0x101c3be0).
enum class BallisticArcRule : u8 { None = 0, LowArc = 1, HighArc = 2 };

/// How far along the way from `from` to `to` the ground first stands in the way, or infinity. A
/// way that starts and stays below the ground gives 0. Looked at once an ogrid.
f32 terrain_hit_distance(const Vector3& from, const Vector3& to,
                         const map::Terrain& terrain);

/// The same test between two given points, for CheckBlockingTerrain of the scripts too.
bool terrain_arc_blocked(const Vector3& from, const Vector3& to,
                         BallisticArcRule arc,
                         const map::Terrain& terrain);

/// Moho 0x101c38d0: does the ground stand in the way of this shot? Never for an aircraft. From
/// the unit's position, twice its SizeZ up, to 0.25 above the target: along one straight line,
/// or for LowArc and HighArc along an arch of four pieces, half as high and twice as high.
bool ai_test_for_terrain_blockage(const Unit& shooter, const Vector3& target_pos,
                                  BallisticArcRule arc,
                                  const map::Terrain& terrain);

/// For a shot that does not fall (Moho 0x1021ad40). `sv` is the target's velocity in ogrids a
/// second. Returns `to` when there is nothing to solve.
Vector3 lead_intercept_closed_form(const Vector3& from, const Vector3& to,
                                   const Vector3& sv, f32 speed);

/// For a shot that falls (exe 0x00638050): guess the flight time, move the target that far, and
/// again, at most 10 times, until it changes by less than 0.1 s. The time is the distance over
/// the mean speed of a shell fired along `forward`, the way the barrel points now, which is
/// right for a high arc as well.
Vector3 lead_intercept_ballistic(const Vector3& from, const Vector3& forward,
                                 const Vector3& to, const Vector3& sv,
                                 f32 speed);

/// One of the target's bones, or the middle that the present game has for it.
Vector3 vanilla_bone_aim_point(const Entity& target, i32 bone_slot);

/// What a weapon is after (retail's CAiTarget, weapon+0xcc): nothing, an entity
/// or a place.
struct WeaponTarget {
    u32 entity = 0;
    std::optional<Vector3> place;

    WeaponTarget() = default;
    WeaponTarget(u32 id) : entity(id) {}
    WeaponTarget(const Vector3& spot) : place(spot) {}
    explicit operator bool() const { return entity != 0 || place.has_value(); }
    bool operator==(const WeaponTarget&) const = default;
};
/// Retail's PickTargetPoint (Moho 0x1028a5b0) for a shot that a script gives a
/// target of its own: one of the target's AI.TargetBones by a draw of the sim's
/// own, -1 for a target that names none. Weapon::set_target draws the same way.
i32 pick_target_point(const Entity* target, SimRandom& random);

struct ContactBox;

class Weapon {
public:
    /// Where a unit on guard or on patrol looks for an enemy: as far as this,
    /// and only in this box.
    struct Scan { f32 radius; const ContactBox* within; };
    /// The enemy this weapon would choose, or 0; with a scan, for its unit to go
    /// for (exe 0x005de4e0).
    u32 pick_unit(const Unit& owner, const EntityRegistry& registry, lua_State* L,
                  const map::Terrain* terrain, const SimState* sim, const Scan* scan = nullptr);
    std::string label;
    f32 max_range = 0;
    f32 min_range = 0;
    f32 rate_of_fire = 1;       // shots per second
    f32 damage = 0;
    f32 damage_radius = 0;
    std::string damage_type = "Normal";
    /// bp MuzzleVelocity, 0 when the blueprint states none (exe 0x005260a2, FAF
    /// 0x0051f5a2). Most beams state none, and a target is led only at a speed:
    /// at 0 the intercept has no solution and the weapon aims at the target.
    f32 muzzle_velocity = 0;
    /// bp MuzzleVelocityReduceDistance. Below it the launch speed is scaled by
    /// sqrt(dist/MVRD) — the short-range mortar/artillery drop-off. 0 = off.
    f32 muzzle_velocity_reduce_distance = 0;
    /// MuzzleVelocityRandom: MuzzleVelocity + gaussian * this, before the reduction for a near
    /// target.
    f32 muzzle_velocity_random = 0;
    /// In seconds. Counts before the projectile's own lifetime, which is too short for
    /// long-range artillery. 0 = not stated. With ProjectileLifetimeUsesMultiplier it is that
    /// times MaxRadius / MuzzleVelocity.
    f32 projectile_lifetime = 0;
    /// MaximumBeamLength; 0 = as far as MaxRadius.
    f32 maximum_beam_length = 0;
    /// BeamCollisionDelay in seconds. 0 is every tick. The damage a second is Damage / (this +
    /// 0.1).
    f32 beam_collision_delay = 0;
    /// CameraVisionRadius, for the projectile's Data.Radius. The scout shell of UEL0103 reads
    /// it.
    f32 camera_vision_radius = 0;
    /// CameraLifetime, for the projectile's Data.Lifetime.
    f32 camera_lifetime = 0;
    bool fire_on_death = false;
    bool manual_fire = false;
    std::string muzzle_bone_name; // from RackBones[1].MuzzleBones[1]
    /// In degrees.
    f32 firing_randomness = 0;
    uint8_t fire_target_layer_caps = 0xFF; // bitmask: default = all layers
    /// bp MaxHeightDiff / ChangeMaxHeightDiff. Retail's default is infinity
    /// (weapon +0x68, exe 0x00526042 from 0x00c0beec).
    f32 max_height_diff = std::numeric_limits<f32>::infinity();
    /// In degrees: how far off the barrel may be and fire.
    f32 firing_tolerance = 0.01f;   // bp FiringTolerance / ChangeFiringTolerance (Moho 0x1010dff7)
    bool yaw_only_on_target = false; // bp YawOnlyOnTarget

    /// HeadingArcCenter ± HeadingArcRange, in degrees, relative to the unit's
    /// facing. The default is the full circle (exe 0x00526046), and
    /// for a range of 180 or more retail skips the test.
    f32 heading_arc_center = 0;
    f32 heading_arc_range = 180;

    /// Where a point lies for this weapon (exe 0x006dc5c0, Moho 0x102b19a0).
    enum class RangeStatus : u8 { InRange, TooClose, OutOfArc, TooFar };

    /// Retail's range test: a ring in the XZ plane, `reach` out and MinRadius
    /// in, then MaxHeightDiff up or down, then the heading arc. Weapons are
    /// cylinders, so height never costs range.
    RangeStatus range_status(const Unit& owner, const Vector3& point,
                             f32 reach) const;
    RangeStatus range_status(const Unit& owner, const Vector3& point) const {
        return range_status(owner, point, max_range);
    }

    bool above_water_targets_only = false;
    bool below_water_targets_only = false;
    /// The map's water plane (STIMap, -10000 on a map without water), set where
    /// the weapon is made. A projectile is a target by its height over it.
    f32 water_level = -10000.0f;
    /// The target bones of a unit that stand on this weapon's side of the water
    /// (Unit::PickTargetPointAboveWater, Moho 0x1028a620; -BelowWater), as
    /// indices into its AI.TargetBones; -1 stands for the unit itself.
    std::vector<i32> target_points(const Unit& target) const;

    /// TargetType: units, or for defences against missiles and torpedoes projectiles.
    enum class TargetKind : u8 { Unit, Projectile, Prop };
    TargetKind target_kind = TargetKind::Unit;

    /// Category expressions, held in the Lua registry: 'TACTICAL MISSILE' means both.
    int target_restrict_allow_ref = -2;    // LUA_NOREF
    int target_restrict_disallow_ref = -2; // LUA_NOREF
    /// The same without Lua, for the interface: were it to ask the sim's, when that
    /// collects its garbage would go by the mouse. Any of the parts, each with all of
    /// its names; empty: no such rule.
    struct Names {
        std::vector<std::vector<std::string>> parts;
        bool match(const std::unordered_set<std::string>& unit_categories) const;
    };
    std::optional<Names> only_allowed, disallowed;

    /// CountedProjectile fires from the silo, and NukeWeapon says from which of the two
    /// magazines.
    bool counted_projectile = false;
    bool nuke_weapon = false;

    /// OverChargeWeapon: the weapon that an overcharge order is for. On some commanders the
    /// first weapon is only a dummy.
    bool overcharge_weapon = false;

    /// Projectiles this weapon has made. For the tests.
    u32 shots_fired = 0;

    /// MaxProjectileStorage: how many missiles the silo holds. None if it is not stated (exe
    /// 0x0052616c).
    i32 max_projectile_storage = 0;

    /// Every aim controller that the script made for this weapon, with its label. A dual mount
    /// has three: 'Torso' turns the body, 'Right' and 'Left' pitch the barrels. All of them are
    /// aimed; only the fire control holds the shot back.
    struct AimController {
        std::string label;
        class AimManipulator* manip = nullptr;
        bool tracking = false; ///< the script has heard OnStartTracking
        /// What it found in its last turn: the way a shot out of its barrel takes. None without a
        /// target that it can reach (exe weapon +0x178).
        std::optional<Vector3> way;
    };
    std::vector<AimController> aim_controllers;

    /// The turret that has to be on target before the weapon fires: the first one it got, or
    /// what SetFireControl names. Null for a weapon without a turret, which never waits.
    class AimManipulator* aim_manip = nullptr;

    void add_aim_controller(std::string label, class AimManipulator* m);
    /// A name that no controller has changes nothing, as in retail.
    void set_fire_control(const std::string& label);
    /// Called before a manipulator is freed.
    void forget_aim_controller(const class AimManipulator* m);

    /// Where this weapon aims, for the turret and for the shot alike. `from` is the muzzle,
    /// `forward` the way it points, `speed` the speed at launch: the lead is reckoned from
    /// them. `L` is for the projectile's blueprint.
    Vector3 compute_aim_point(const Entity& target,
                              const EntityRegistry& registry,
                              const Vector3& from, const Vector3& forward,
                              f32 speed, lua_State* L) const;

    /// Without the lead. The speed for a near target is reduced by this distance (Moho
    /// 0x1021b647), and only then comes the lead.
    Vector3 compute_aim_point_unled(const Entity& target,
                                    const EntityRegistry& registry) const;

    /// For a projectile that falls and does not home (Moho 0x1021b7f8). Kept by blueprint id,
    /// since it is asked on every tick.
    bool solves_ballistic_arc(lua_State* L);
    std::string projectile_bp_id;   // ChangeProjectileBlueprint

    /// SetTargetGround(location): the target is a place and no entity.
    bool target_ground = false;
    Vector3 target_ground_position{};
    WeaponTarget target() const {
        return target_ground ? WeaponTarget(target_ground_position)
                             : WeaponTarget(target_entity_id);
    }
    /// OnFire calls at the present target (weapon+0x184). An attack on the ground ends after
    /// AttackGroundTries of them, 3 unless stated, if another order waits (exe 0x005261c7).
    i32 shots_at_target = 0;
    i32 attack_ground_tries = 3;
    // The target of the attack order. When it changes, the weapons let go and look again.
    WeaponTarget command_target;

    /// The name given with SetFireControl. Empty = never set.
    std::string fire_control;
    bool need_compute_bomb_drop = false; // NeedToComputeBombDrop
    /// UseFiringSolutionInsteadOfAimBone: the shot leaves along the solution and not
    /// along the barrel (exe 0x006dd082).
    bool use_firing_solution = false;
    f32 bomb_drop_threshold = 1.5f; // BombDropThreshold (exe 0x005261d1); every shipped bomb states it
    /// Kept as it is because the test for ground in the way needs all three values. For the
    /// solution only HighArc counts.
    BallisticArcRule ballistic_arc = BallisticArcRule::None;
    bool high_ballistic_arc() const {
        return ballistic_arc == BallisticArcRule::HighArc;
    }

    /// LeadTarget of the weapon, on unless the blueprint says otherwise (exe 0x005260ba).
    /// Another thing than the projectile's Physics.LeadTarget, which steers it in flight.
    bool lead_target = true;
    /// The script makes aim controllers for a weapon with this and for no other, so without it
    /// the muzzle is fixed to the hull.
    bool turreted = false;
    /// SetTargetingPriorities: a list of categories, the first the dearest. A
    /// weapon without one takes nothing by itself (exe 0x005de9dc).
    int targeting_priorities_ref = -2; // LUA_NOREF
    void set_targeting_priorities(lua_State* L, int list);
    /// The place of the first of them that names this target, from 0; -1 for none.
    i32 priority_place(const Entity& target, lua_State* L) const;
    int weapon_priorities_ref = -2;    // LUA_NOREF: SetWeaponPriorities Lua table ref
    int blueprint_ref = -2;     // LUA_NOREF = Lua registry ref to weapon bp table
    /// The place that was aimed at last, for a shot whose target has died since OnFire.
    Vector3 last_aim_position;
    u32 last_aim_tick = 0;
    /// There has been one. A weapon that never had a target shoots along its
    /// barrel, not at the corner of the map.
    bool has_aimed = false;

    /// The blueprint for which `solves_ballistic_arc` has its answer.
    std::string arc_cache_key;
    bool arc_cache_value = false;
    bool arc_cache_valid = false;

    int lua_table_ref = -2;     // LUA_NOREF = Lua ref to weapon Lua table
    i32 weapon_index = 0;       // 0-based index within unit
    u32 owner_entity_id = 0;    // back-pointer to owning unit

    // Why it did not fire on its last tick. For the tests.
    enum class FireRefusal : u8 {
        Fired,              ///< dispatched OnFire this tick
        Stunned,  // the owner is stunned
        Disabled,           ///< not enabled
        FireOnDeath,        ///< death weapon: fires only from OnKilled
        ManualFire,         ///< ManualFire: nukes/OC, Lua-driven
        NotAWeapon,         ///< no range
        UnderConstruction,  ///< half-built units do not shoot
        HoldFire,           ///< fire state = hold
        NoTarget,           ///< nothing passed can_target
        TerrainBlocked,  // the ground was in the way of every candidate
        OutOfRange,         ///< tracked, but not in firing range yet
        AimNotOnTarget,     ///< turret has not traversed yet
        BombWindow,         ///< predicted impact outside the ring
        Busy,               ///< the unit is Busy (exe 0x006db729)
        Packed,             ///< NeedUnpack, and not Immobile (exe 0x006db76b)
        WrongSideOfWater,   ///< Above-, BelowWaterFireOnly (exe 0x006db78e)
        NotFlying,          ///< an aircraft that has landed, or is too slow
        NoAmmo,             ///< CountedProjectile, empty silo
        Reloading,          ///< countdown has not reached 0
        OnFireNoHandler,    ///< dispatched, but the Lua state has no OnFire
                            ///< so the shot is lost
    };
    FireRefusal last_refusal = FireRefusal::Disabled;
    static const char* refusal_name(FireRefusal r);
    i32 tally_row = -1; ///< CombatTally's, looked up once

    /// bp TargetCheckInterval, in SECONDS (Moho 0x1010df9e): how often the
    /// weapon looks for a target (exe 0x005df80d).
    f32 target_check_interval = 3.0f;
    /// bp AlwaysRecheckTarget: a look compares the present target with the
    /// others, instead of keeping it while it is in range (exe 0x005dfc8f).
    bool always_recheck_target = true;
    /// bp AutoInitiateAttackCommand, PrefersPrimaryWeaponTarget,
    /// StopOnPrimaryWeaponBusy, NeedPrep, SlavedToBody (exe weapon bp +0x4c,
    /// +0x45, +0x46, +0x123, +0x47).
    bool auto_initiate_attack = false;
    bool prefers_primary_target = false;
    bool stop_on_primary_busy = false;
    bool need_prep = false;
    bool slaved_to_body = false;
    /// bp SlavedToBodyArcRange, degrees (Moho 0x1010df8c): the target may lie
    /// this far off the bow before the body turns.
    f32 slaved_to_body_arc = 1.0f;
    /// bp TrackingRadius: a MULTIPLIER of MaxRadius (exe 0x005debe2), default 1
    /// (weapon +0x6c, exe 0x00526024). A target is taken and kept out to here;
    /// firing asks for MaxRadius (exe 0x006da8e6).
    f32 tracking_radius = 1.0f;
    f32 sweep_radius() const {
        return max_range * std::max(1.0f, tracking_radius);
    }
    /// Ticks until the next look.
    i32 target_check_countdown = 0;
    i32 look_interval() const;

    /// The bone this weapon looks along (weapon +0xa8, which CreateAimController
    /// sets): that of its last aim controller, or -1 for the unit itself.
    i32 aim_bone() const;

    /// What the weapon has, unless it has been killed or is gone (exe
    /// 0x005e94e0).
    const Entity* live_target(const EntityRegistry& registry) const;
    /// Give the weapon a target, or none. Tells the scripts.
    void set_target(const WeaponTarget& next, const Unit& owner,
                    EntityRegistry& registry, lua_State* L);

    /// bp ReTargetOnMiss (exe +0x13f): the weapon hears what became of its shots. One in
    /// a shield or in another shot does not count for a miss.
    enum class ShotEnd : u8 { Hit, Missed, Stopped };
    bool retarget_on_miss = false;
    bool aims_straight_on_disable = false; ///< see AimManipulator
    i32 misses = 0; // in a row, at the present target (+0x170)
    /// Targets it has given up, each for so many changes of target (+0x160).
    struct GivenUp { u32 target; i32 changes; };
    std::vector<GivenUp> given_up;
    ShotEnd end_of_shot(const Entity* struck) const { return end_of_shot(target_entity_id, struck); }
    static ShotEnd end_of_shot(u32 target, const Entity* struck);
    void hear_of_shot(ShotEnd end, const Unit& owner, EntityRegistry& registry, lua_State* L);
    /// Which of the target's bones it aims at, drawn anew.
    void pick_aim_bone(EntityRegistry& registry);

    /// Which of the target's bones it aims at, drawn when it takes the target; -1 for the
    /// middle. Vanilla only.
    i32 aim_bone_index = -1;

    u32 target_entity_id = 0;   // 0 = no target
    bool enabled = true;
    /// In whole ticks, as in retail. Seconds would have to be rounded up and make it slower.
    i32 fire_cooldown_ticks = 0;

    /// The reload period this weapon's rate of fire implies, in ticks.
    /// Rounded to the nearest, a half to the even one: the quotient goes through
    /// `fistp` (exe 0x006da940, FAF 0x006d3ec0, DLL 0x102afe07).
    i32 reload_ticks() const {
        // Ten over nothing is as many ticks as there are: a weapon of rate 0
        // fires once (exe 0x006da932, a cast of infinity). The targeting stub
        // of FAF's strategic bombers relies on it.
        if (rate_of_fire <= 0) return std::numeric_limits<i32>::max();
        return static_cast<i32>(std::nearbyint(10.0f / rate_of_fire));
    }

    /// Its turn in a tick, before the orders. `terrain` is for ground in the way. `sim` answers who
    /// is an enemy of whom; without one every other army is.
    void update(f64 dt, Unit& owner, EntityRegistry& registry,
                lua_State* L,
                const map::Terrain* terrain = nullptr,
                SimState* sim = nullptr);

    /// Before the turret's turn, when its unit has moved: tells it where to point.
    void aim(const Unit& owner, const EntityRegistry& registry, lua_State* L);
    /// And after it: the script hears when one begins to turn and when it is there (exe 0x0063744f,
    /// 0x00637494).
    void tell_of_turrets(const Unit& owner, lua_State* L);

    /// Makes one projectile, as `weapon:CreateProjectile(bone)`; null if it could not. The
    /// damage is put in by the script. `bone` is the muzzle, -1 for the first one.
    Projectile* spawn_projectile(Unit& owner, EntityRegistry& registry,
                                 lua_State* L, i32 bone = -1);

    /// Calls the script's OnFire, for a weapon that only an order fires. Never make the
    /// projectile directly for that: it would do no damage. True if there was a script to call.
    bool request_fire(Unit& owner, lua_State* L);

    /// What about its unit keeps the weapon from firing, whatever it aims at
    /// (the first half of exe 0x006db700; CanFire asks it as well).
    std::optional<FireRefusal> held_back(const Unit& owner) const;

    /// bp AboveWaterFireOnly / BelowWaterFireOnly: where the weapon itself is
    /// (exe weapon bp +0x13b, +0x13c).
    bool above_water_fire_only = false;
    bool below_water_fire_only = false;

    /// bp IgnoreIfDisabled / CannotAttackGround (exe weapon bp +0x149, +0x14a).
    bool ignore_if_disabled = false;
    bool cannot_attack_ground = false;

    /// Is this the kind of thing the weapon can hit at all: the layer caps, the
    /// water rules, the categories (exe 0x006dc010)? Nothing about whose it is,
    /// where it stands or whether it can be seen.
    bool is_valid_target(const Entity& target, lua_State* L) const;
    /// The same for a spot on the ground (exe 0x006dc1a0): dry ground needs the
    /// Land cap, ground under water the Water cap.
    bool is_valid_ground(const Vector3& spot, const map::Terrain* terrain) const;

    /// Everything that is asked of a target: its kind, layer, side of the water, categories,
    /// and with `terrain` whether the ground is in the way. The same for a new target and for
    /// the present one. Not whose it is, since an order may name anybody, and not its range.
    bool can_target(const Unit& owner, const Entity& target, lua_State* L,
                    const map::Terrain* terrain = nullptr) const;

    /// Weapons with CountedProjectile fire from the silo.
    bool has_ammo(const Unit& owner) const;

    /// How many candidates of the last look had the ground in the way.
    u32 terrain_blocked_candidates = 0;

private:
    void fire(Unit& owner, EntityRegistry& registry, lua_State* L, const map::Terrain* terrain);
    /// The speed at which it is fired at something so near.
    f32 reduced_speed(const Vector3& from, const Vector3& to) const;
    /// The way that was found for the barrel this bone is on.
    std::optional<Vector3> way_out_of(i32 muzzle, const Unit& owner) const;
    void observe_traverse(const Unit& owner, const Unit& target, const Vector3& from) const;
    void observe_aim(const Unit& target, const EntityRegistry& registry, const Vector3& from,
                     const Vector3& forward, f32 speed, lua_State* L) const;
    void look_for_target(Unit& owner, EntityRegistry& registry, lua_State* L,
                         const map::Terrain* terrain, SimState* sim);
    u32 pick_projectile(const Unit& owner, EntityRegistry& registry,
                        lua_State* L, const SimState* sim) const;

    static constexpr i32 kNotAsked = -2;
    mutable std::vector<i32> priority_places_; ///< by the number of a set of categories
};

/// "Land|Water|Air"
inline uint8_t parse_layer_caps(const std::string& caps) {
    if (caps == "None" || caps.empty()) return 0x00;
    uint8_t mask = 0;
    size_t start = 0;
    while (start < caps.size()) {
        size_t end = caps.find('|', start);
        if (end == std::string::npos) end = caps.size();
        auto token = caps.substr(start, end - start);
        // The same values as in layer_to_bit.
        if (token == "Land")        mask |= 0x01;
        else if (token == "Seabed") mask |= 0x02;
        else if (token == "Sub")    mask |= 0x04;
        else if (token == "Water")  mask |= 0x08;
        else if (token == "Air")    mask |= 0x10;
        else if (token == "Orbit")  mask |= 0x20;
        start = end + 1;
    }
    return mask;
}

/// Retail's ELayer. The numbers matter, because scripts may pass a mask.
inline uint8_t layer_to_bit(const std::string& layer) {
    if (layer == "Land")   return 0x01;
    if (layer == "Seabed") return 0x02;
    if (layer == "Sub")    return 0x04;
    if (layer == "Water")  return 0x08;
    if (layer == "Air")    return 0x10;
    if (layer == "Orbit")  return 0x20;
    return 0x00;
}

} // namespace osc::sim
