#pragma once

#include "sim/entity.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <map>
#include <optional>
#include <string>
#include <vector>

struct lua_State;

namespace osc::map { class Terrain; }

namespace osc::sim {

class EntityRegistry;

/// Retail's numbers (Moho 0x1025fab0). The scripts get the names and branch on them.
enum class ImpactType : u8 {
    Terrain = 1,
    Water = 2,
    Air = 3,
    Underwater = 4,
    Projectile = 5,
    ProjectileUnderwater = 6,
    Prop = 7,
    Shield = 8,
    Unit = 9,
    UnitAir = 10,
    UnitUnderwater = 11,
};

const char* impact_type_name(ImpactType t);

/// The rotation that points forward (+Z) along `dir`.
Quaternion orientation_facing(const Vector3& dir);

/// Centre and half-extents, in the axes of the world.
struct CollideBox {
    Vector3 centre;
    Vector3 half;
};

/// Not turned with the entity; for logs and older callers.
CollideBox entity_collide_box(const Entity& e);

/// False without a size or after SetCollisionShape('None'). A projectile that is somebody's
/// target can be met without one.
bool entity_has_collision_volume(const Entity& e);

/// On the surface counts for a box and not for a sphere.
bool point_inside_entity(const Vector3& point, const Entity& e);

/// Does a shot take the first that the grid hands it (vanilla) and not the nearest?
bool shots_ask_the_grid();

/// Where the segment first enters the box: `t_out` from 0 to 1, 0 when it starts inside. False
/// if it never does.
bool segment_enters_box(const Vector3& from, const Vector3& delta,
                        const CollideBox& box, f32& t_out);

/// Without regard to how the box is turned.
bool sphere_hits_collide_box(const Vector3& origin, f32 radius,
                             const CollideBox& box);

// The turned body. At the edge of a sphere `t` can lie outside 0 to 1, as in retail.
bool segment_enters_entity(const Vector3& from, const Vector3& delta,
                           const Entity& entity, f32& t_out);
bool sphere_hits_entity(const Vector3& origin, f32 radius, const Entity& entity);

/// Of the body, not of the mesh.
CollideBox entity_collision_bounds(const Entity& entity);

/// A radius above 3 first takes everything that touches an inner cube of 0.707 of it (FAF
/// 0x00721fb0). DamageRing does not.
bool area_query_hits_entity(const Vector3& origin, f32 radius, const Entity& entity);

/// Asks the script's OnCollisionCheck; without one the answer is no. Not for beams, which have
/// no such fields.
bool lua_collision_allowed(lua_State* L, Entity& other, int self_lua_ref);

class Projectile;
class EntityRegistry;

/// Gives a new projectile what its blueprint says, whoever made it: speed, direction, lifetime
/// and the rest. `launch_direction` is a direction and no velocity; without it the blueprint's
/// direction is drawn. `facing` is how it lies at birth, where that is not along the direction.
void apply_projectile_blueprint_physics(
    lua_State* L, Projectile& proj, const std::string& bp_id,
    EntityRegistry& registry,
    std::optional<Vector3> launch_direction = std::nullopt,
    std::optional<Quaternion> facing = std::nullopt);

/// Where a projectile that a script makes without a place is born, from its maker: the
/// blueprint's PositionX/Y/Z +/- Position*Range, along the axes of the map whichever way the
/// maker looks (exe 0x00690d17, 0x00690fcd). Drawn before its direction.
Vector3 drawn_projectile_place(lua_State* L, const std::string& bp_id,
                               EntityRegistry& registry);

class Projectile : public Entity {
public:
    bool is_projectile() const override { return true; }
    std::string activity() const override;

    Vector3 velocity;
    u32 target_entity_id = 0;
    /// Which of the target's bp AI.TargetBones it flies at: the one its weapon
    /// aimed at (retail copies the weapon's whole target), or one of its own for
    /// a target a script gave it (exe 0x006a339a, Moho 0x10168082).
    i32 aim_bone_index = -1;
    /// bp DesiredShooterCap (exe 0x00518802): a weapon that shoots at missiles
    /// passes this one over once so many units have it as their target.
    i32 desired_shooter_cap = 3;
    /// Units that took it as a target. A unit counts while it still has it.
    std::vector<u32> shooters;
    Vector3 target_position;
    /// `target_position` was given: by a weapon that had an aim, a parent, or
    /// SetNewTargetGround. Without it and without an entity there is no target,
    /// and one that homes gives up (Moho 0x1027db1f).
    bool has_target_position = false;
    /// Its launcher shot on a player's order, so it aims at the blip and not at the unit.
    bool at_blip = false;
    /// The target it was made for was on the ground or on the water: when that is lost it
    /// still turns to where it was, for the one tick in which it hears of it (exe 0x006a2641).
    bool knows_the_place = false;
    /// Is there something for it to fly at (exe 0x005e94e0, FAF 0x005e2a10)? A place always
    /// is, and an entity for as long as it exists, also in the tick in which it is destroyed:
    /// FAF's Loyalist makes the missile it turns round out of one that it has just destroyed.
    /// But a unit that was killed is nothing from that moment, though it still falls. A blip
    /// is there until its unit is gone (0x005c61c0). Whether anybody sees the target, what
    /// carries it and how deep it is, nobody asks.
    bool has_target(const EntityRegistry& registry) const;
    bool may_begin(const EntityRegistry& registry);
    u32 launcher_id = 0;
    /// The weapon of the launcher that wants to hear where it ends (ReTargetOnMiss).
    i32 listening_weapon = -1;

    // Only stored and handed on, as in retail. Damage is done by the scripts, never from these
    // numbers. Both arguments of SetDamage write the amount.
    f32 legacy_damage_amount = 0;
    f32 legacy_damage_radius = 0;
    std::string legacy_damage_type = "Normal";

    /// Its weapon names no ProjectileId, so it hits on the next tick (Moho 0x102b2353).
    bool instant_impact = false;

    /// The tick it ends in if it meets nothing: the one it was told in and its lifetime to the
    /// nearest tick (exe 0x006a1f5f). It still makes its move of that tick.
    u32 last_tick = std::numeric_limits<u32>::max();
    void set_lifetime(f32 seconds, u32 now) {
        const f32 ticks = std::fmin(std::nearbyint(seconds * 10.0f), 1e9f);
        last_tick = now + static_cast<u32>(std::fmax(ticks, 0.0f));
    }

    /// What retail's constructor writes (Moho 0x10109450).
    static constexpr bool kLeadTarget = true, kVelocityAlign = true;

    f32 max_speed = 0;           // 0 = unlimited
    f32 acceleration = 0;        // linear accel per second
    f32 ballistic_accel = 0;     // vertical gravity (negative = down)
    f32 turn_rate = 0;           // degrees/sec
    bool tracking = false;       // TrackTarget(true/false)
    bool lead_target = kLeadTarget; // bp Physics.LeadTarget
    f32 max_zig_zag = 0;         // ChangeMaxZigZag / GetMaxZigZag
    f32 zig_zag_freq = 0;        // ChangeZigZagFrequency / GetZigZagFrequency
    u32 zig_zag_until = 0;       // the tick the next offset is drawn in
    Vector3 zig_zag_offset;      // how far beside its way it steers

    /// Above the ground, 0 for none. Kept apart from the script's own, because -1 there means
    /// the blueprint's.
    f32 bp_detonate_above_height = 0;
    f32 bp_detonate_below_height = 0;
    f32 detonate_above_height = -1;  // -1 = use blueprint
    f32 detonate_below_height = -1;  // -1 = use blueprint
    f32 effective_detonate_above() const {
        return detonate_above_height < 0 ? bp_detonate_above_height
                                         : detonate_above_height;
    }
    f32 effective_detonate_below() const {
        return detonate_below_height < 0 ? bp_detonate_below_height
                                         : detonate_below_height;
    }

    bool destroy_on_water = false;   // SetDestroyOnWater
    bool stay_upright = false;       // SetStayUpright
    bool velocity_align = kVelocityAlign; // SetVelocityAlign
    // In radians a second, in the frame of the body.
    Vector3 angular_velocity;  // in the frame of the body
    Vector3 scale_velocity{};  // of its scale, in a second
    // Retail has two flags, CollideSurface and CollideEntity, and SetCollision writes both.
    // This one is ours; nothing writes it, but the digest holds it.
    bool collision_enabled = true;   // no retail counterpart; never written
    bool collide_surface = true;     // bp Physics.CollideSurface; SetCollideSurface / SetCollision
    bool collide_entity = true;      // bp Physics.CollideEntity; SetCollideEntity / SetCollision
    bool stay_underwater = false;    // StayUnderwater
    bool collide_friendly = false;   // bp Physics.CollideFriendly

    i32 bounces_left = 0;
    f32 bounce_vel_damp = 0.5f;

    /// For OnEnterWater and OnExitWater, and for the name of the impact at the end of its life.
    bool in_water = false;
    /// It was made there, and has not moved yet.
    bool born_in_water = false;

    /// Found, and to be told to the script on the next tick.
    bool impact_pending = false;
    ImpactType pending_type = ImpactType::Terrain;
    u32 pending_target_id = 0;
    Vector3 pending_position;

    void update(f64 dt, EntityRegistry& registry, lua_State* L,
                const map::Terrain* terrain = nullptr);

    /// For the next tick.
    void record_impact(ImpactType type, u32 target_id, const Vector3& at,
                       f32 fraction = 1.0f);

private:
    /// One tick of its flight, and the look for what it meets on the way.
    void fly(f64 dt, EntityRegistry& registry, lua_State* L, const map::Terrain* terrain);
    Vector3 beside_its_way(const Vector3& way, f32 to_target, EntityRegistry& registry,
                           const map::Terrain* terrain);
    void dispatch_impact(lua_State* L, EntityRegistry& registry);
    void unregister(lua_State* L, EntityRegistry& registry);
    /// Calls a method of its script without arguments, if there is one.
    void call_script(lua_State* L, const char* method);
    static constexpr f32 HIT_RADIUS = 1.5f;
};

/// Impacts by blueprint: how many, how many with an OnImpact, and how many of those ran without
/// an error.
struct ImpactCensusRow {
    int events = 0;
    int callable = 0;
    int handled = 0;
};
void set_impact_census(bool on);
void reset_impact_census();
const std::map<std::string, ImpactCensusRow>& impact_census();

} // namespace osc::sim
