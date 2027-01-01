#include "sim/weapon.hpp"

#include "sim/coverage_audit.hpp"
#include "sim/aa_stats.hpp"
#include "sim/combat_tally.hpp"
#include "lua/category_utils.hpp"
#include "lua/moho_bindings.hpp"
#include "core/game_profile.hpp"
#include "core/maths.h"
#include "core/profiler.hpp"
#include "sim/blueprint_bool.hpp"
#include "sim/blueprint_shape.hpp"
#include "sim/bone_data.hpp"
#include "sim/decoy.hpp"
#include "sim/manipulator.hpp"
#include "sim/entity_registry.hpp"
#include "sim/projectile.hpp"
#include "sim/sim_state.hpp"
#include "sim/surface_contact.hpp"
#include "sim/unit.hpp"
#include "map/terrain.hpp"
#include "map/visibility_grid.hpp"

#include <algorithm>
#include <limits>
#include <optional>
#include <set>
#include <string>
#include <unordered_set>
#include <cmath>
#include <cstdlib>
#include <spdlog/spdlog.h>

extern "C" {
#include <lua.h>
#include <lauxlib.h>
}

namespace osc::sim {

bool Weapon::Names::match(const std::unordered_set<std::string>& unit_categories) const {
    return std::any_of(parts.begin(), parts.end(), [&](const auto& all) {
        return std::all_of(all.begin(), all.end(), [&](const auto& name) {
            return name == "ALLUNITS" || unit_categories.contains(name);
        });
    });
}

namespace {

const CategoryName kBenign{"BENIGN"};
constexpr f32 kBallisticGravity = 4.9f;

/// Straight at the target, as a unit vector.
Vector3 straight_at(const Vector3& from, const Vector3& to) {
    const Vector3 way{to.x - from.x, to.y - from.y, to.z - from.z};
    const f32 flat = std::max(0.001f, std::sqrt(way.x * way.x + way.z * way.z));
    const f32 slant = std::sqrt(flat * flat + way.y * way.y);
    const f32 by = slant > 0.001f ? 1.0f / slant : 0.0f;
    return {way.x * by, way.y * by, way.z * by};
}

/// The way a shot leaves the muzzle, as a unit vector (Moho 0x1021b320). `solve_arc`: only for a
/// projectile that falls and does not home (0x1021b7f8). Anything else goes straight at the
/// target. None if no arc of that speed reaches it.
std::optional<Vector3> shot_direction(const Vector3& from, const Vector3& to, f32 speed,
                                      bool solve_arc, bool high_arc) {
    if (!solve_arc || speed <= 0.001f) return straight_at(from, to);
    const f32 dx = to.x - from.x;
    const f32 dy = to.y - from.y;
    const f32 dz = to.z - from.z;
    f32 flat = std::sqrt(dx * dx + dz * dz);
    if (flat < 0.001f) flat = 0.001f;

    // Moho 0x101c3730. With t = tan(pitch) and a = g*d^2/(2v^2) over the ground distance d:
    //   a*t^2 - d*t + (dy + a) = 0
    // The smaller root is the low arc; only RULEUBA_HighArc takes the larger one (0x1021b86c).
    const f32 a = kBallisticGravity * flat * flat / (2.0f * speed * speed);
    const f32 disc = flat * flat - 4.0f * a * (dy + a);
    if (disc < 0) return std::nullopt;
    if (a <= 1e-6f) return straight_at(from, to);
    const f32 root = std::sqrt(disc);
    const f32 t = high_arc ? (flat + root) / (2.0f * a)
                           : (flat - root) / (2.0f * a);
    const f32 pitch = maths::atan(t);
    const auto [sp, cp] = maths::sincos(pitch);
    const f32 inv_flat = 1.0f / flat;
    return Vector3{dx * inv_flat * cp, sp, dz * inv_flat * cp};
}

/// For TargetRestrictOnlyAllow and its like.
std::unordered_set<std::string> projectile_blueprint_categories(
    lua_State* L, const std::string& bp_id) {
    std::unordered_set<std::string> out;
    if (!L || bp_id.empty()) return out;
    lua_pushstring(L, "__blueprints");
    lua_rawget(L, LUA_GLOBALSINDEX);
    if (!lua_istable(L, -1)) { lua_pop(L, 1); return out; }
    lua_pushstring(L, bp_id.c_str());
    lua_rawget(L, -2);
    if (!lua_istable(L, -1)) { lua_pop(L, 2); return out; }
    lua_pushstring(L, "Categories");
    lua_gettable(L, -2);
    if (lua_istable(L, -1)) {
        const int t = lua_gettop(L);
        lua_pushnil(L);
        while (lua_next(L, t) != 0) {
            if (lua_type(L, -1) == LUA_TSTRING) out.insert(lua_tostring(L, -1));
            lua_pop(L, 1);
        }
    }
    lua_pop(L, 3);
    return out;
}

/// The Physics block of a projectile blueprint. The values here are those of retail's
/// constructor (Moho 0x10109450), because a missing field means them: UseGravity is on unless
/// the blueprint says otherwise.
struct ProjectilePhysics {
    bool velocity_align = Projectile::kVelocityAlign;
    bool stay_upright = false;
    bool use_gravity = true;
    bool track_target = false;
    bool lead_target = Projectile::kLeadTarget;
    bool stay_underwater = false;
    bool collide_surface = true;
    bool collide_entity = true;
    bool destroy_on_water = false;
    bool collide_friendly = false;
    f32 acceleration = 0;
    /// Drawn once, when the projectile is made (exe 0x006a1ca0).
    f32 acceleration_range = 0;
    /// In degrees a second, drawn once when it is made (exe 0x005233c0). With
    /// RealisticOrdinance the range is also a spread of the velocity on X and Z, see
    /// apply_realistic_ordnance.
    f32 rotational_velocity = 0;
    f32 rotational_velocity_range = 0;
    /// It starts with its launcher's velocity and not with InitialSpeed (exe 0x006a200a).
    bool realistic_ordnance = false;
    f32 max_speed = 0;
    f32 turn_rate = 0;
    f32 lifetime = 15.0f;
    /// Only counts when the weapon states no MuzzleVelocity.
    f32 initial_speed = 1.0f;
    f32 initial_speed_range = 0;
    Vector3 direction{0, 1, 0};
    Vector3 direction_range{1.5f, 0, 1.5f};
    bool lifetime_stated = false;
    bool initial_speed_stated = false;
    f32 detonate_above_height = 0;
    f32 detonate_below_height = 0;
    f32 max_zig_zag = 0;
    f32 zig_zag_frequency = 0;
    i32 min_bounce_count = 0;
    i32 max_bounce_count = 0;
    f32 bounce_vel_damp = 0.5f;
    /// Top level, not Physics (exe 0x00518802).
    i32 desired_shooter_cap = 3;
    /// A size alone gives no body, it takes CollisionShape as well. The scripts of torpedoes
    /// and missiles set one.
    CollisionShape body;
};

bool bp_bool(lua_State* L, int phys_idx, const char* key, bool dflt) {
    lua_pushstring(L, key);
    lua_gettable(L, phys_idx);
    const bool v = blueprint_bool(L, -1, dflt);
    lua_pop(L, 1);
    return v;
}

f32 bp_num(lua_State* L, int phys_idx, const char* key, f32 dflt) {
    lua_pushstring(L, key);
    lua_gettable(L, phys_idx);
    f32 v = lua_isnumber(L, -1) ? static_cast<f32>(lua_tonumber(L, -1)) : dflt;
    lua_pop(L, 1);
    return v;
}

/// Before the projectile exists, because the arc depends on it.
ProjectilePhysics read_projectile_physics(lua_State* L, const std::string& id) {
    ProjectilePhysics p;
    if (!L || id.empty()) return p;

    lua_pushstring(L, "__blueprints");
    lua_rawget(L, LUA_GLOBALSINDEX);
    if (!lua_istable(L, -1)) { lua_pop(L, 1); return p; }
    lua_pushstring(L, id.c_str());
    lua_rawget(L, -2);
    if (!lua_istable(L, -1)) { lua_pop(L, 2); return p; }

    // Outside of Physics.
    {
        const int bpx = lua_gettop(L);
        p.body = blueprint_shape(L, bpx, CollisionShapeType::NONE);
        p.desired_shooter_cap = static_cast<i32>(
            bp_num(L, bpx, "DesiredShooterCap",
                   static_cast<f32>(p.desired_shooter_cap)));
    }

    lua_pushstring(L, "Physics");
    lua_gettable(L, -2);
    if (!lua_istable(L, -1)) { lua_pop(L, 3); return p; }
    const int px = lua_gettop(L);

    // The default of each field is the struct's.
    p.velocity_align   = bp_bool(L, px, "VelocityAlign", p.velocity_align);
    p.stay_upright     = bp_bool(L, px, "StayUpright", p.stay_upright);
    p.use_gravity      = bp_bool(L, px, "UseGravity", p.use_gravity);
    p.track_target     = bp_bool(L, px, "TrackTarget", p.track_target);
    p.lead_target      = bp_bool(L, px, "LeadTarget", p.lead_target);
    p.stay_underwater  = bp_bool(L, px, "StayUnderwater", p.stay_underwater);
    p.collide_surface  = bp_bool(L, px, "CollideSurface", p.collide_surface);
    p.collide_entity   = bp_bool(L, px, "CollideEntity", p.collide_entity);
    p.destroy_on_water = bp_bool(L, px, "DestroyOnWater", p.destroy_on_water);
    p.collide_friendly = bp_bool(L, px, "CollideFriendly", p.collide_friendly);
    p.acceleration     = bp_num(L, px, "Acceleration", p.acceleration);
    p.acceleration_range = bp_num(L, px, "AccelerationRange",
                                  p.acceleration_range);
    p.rotational_velocity = bp_num(L, px, "RotationalVelocity",
                                   p.rotational_velocity);
    p.rotational_velocity_range = bp_num(L, px, "RotationalVelocityRange",
                                         p.rotational_velocity_range);
    p.realistic_ordnance = bp_bool(L, px, "RealisticOrdinance",
                                   p.realistic_ordnance);
    p.max_speed        = bp_num(L, px, "MaxSpeed", p.max_speed);
    p.turn_rate        = bp_num(L, px, "TurnRate", p.turn_rate);
    p.lifetime         = bp_num(L, px, "Lifetime", p.lifetime);
    p.initial_speed    = bp_num(L, px, "InitialSpeed", p.initial_speed);
    {
        auto stated = [&](const char* k) {
            lua_pushstring(L, k);
            lua_gettable(L, px);
            const bool present = !lua_isnil(L, -1);
            lua_pop(L, 1);
            return present;
        };
        p.lifetime_stated = stated("Lifetime");
        p.initial_speed_stated = stated("InitialSpeed");
    }
    // Either way around InitialSpeed. The distance from which a shot is slower is a field of
    // the weapon only.
    p.initial_speed_range = bp_num(L, px, "InitialSpeedRange",
                                   p.initial_speed_range);
    p.direction.x = bp_num(L, px, "DirectionX", p.direction.x);
    p.direction.y = bp_num(L, px, "DirectionY", p.direction.y);
    p.direction.z = bp_num(L, px, "DirectionZ", p.direction.z);
    p.direction_range.x = bp_num(L, px, "DirectionXRange",
                                 p.direction_range.x);
    p.direction_range.y = bp_num(L, px, "DirectionYRange",
                                 p.direction_range.y);
    p.direction_range.z = bp_num(L, px, "DirectionZRange",
                                 p.direction_range.z);
    p.detonate_above_height = bp_num(L, px, "DetonateAboveHeight",
                                     p.detonate_above_height);
    p.detonate_below_height = bp_num(L, px, "DetonateBelowHeight",
                                     p.detonate_below_height);
    p.max_zig_zag      = bp_num(L, px, "MaxZigZag", p.max_zig_zag);
    p.zig_zag_frequency = bp_num(L, px, "ZigZagFrequency", p.zig_zag_frequency);
    p.min_bounce_count = static_cast<i32>(
        bp_num(L, px, "MinBounceCount", static_cast<f32>(p.min_bounce_count)));
    p.max_bounce_count = static_cast<i32>(
        bp_num(L, px, "MaxBounceCount", static_cast<f32>(p.max_bounce_count)));
    p.bounce_vel_damp  = bp_num(L, px, "BounceVelDamp", p.bounce_vel_damp);

    lua_pop(L, 3); // Physics, bp, __blueprints
    return p;
}

/// For every way of making a projectile. Not the lifetime, which a weapon may override.
static void write_physics(Projectile& proj, const ProjectilePhysics& phys,
                          EntityRegistry& registry) {
    proj.velocity_align = phys.velocity_align;
    proj.desired_shooter_cap = phys.desired_shooter_cap;
    proj.stay_upright = phys.stay_upright;
    proj.ballistic_accel = phys.use_gravity ? -4.9f : 0.0f;
    // A random axis, evenly over the sphere, times the drawn rate (exe 0x005233c0). In the
    // frame of the body. Nothing is drawn for a rate of 0, which comes to the same.
    proj.angular_velocity = {0, 0, 0};
    if (phys.rotational_velocity != 0.0f ||
        phys.rotational_velocity_range != 0.0f) {
        auto& rng = registry.sim_random();
        Vector3 axis{rng.gaussian(), rng.gaussian(), rng.gaussian()};
        const f32 len2 =
            axis.x * axis.x + axis.y * axis.y + axis.z * axis.z;
        if (len2 > 1e-6f) {  // retail's Normalize leaves a degenerate vector
            const f32 inv = 1.0f / std::sqrt(len2);
            axis.x *= inv;
            axis.y *= inv;
            axis.z *= inv;
        }
        const f32 spread = std::abs(phys.rotational_velocity_range);
        constexpr f32 kDegToRad = 3.14159265f / 180.0f;
        const f32 rate =
            (phys.rotational_velocity + rng.range(-spread, spread)) *
            kDegToRad;
        proj.angular_velocity = {axis.x * rate, axis.y * rate,
                                 axis.z * rate};
    }
    // Evenly within AccelerationRange either way, drawn once (exe 0x006a1ca0). Nothing is drawn
    // for a range of 0, which comes to the same.
    proj.acceleration = phys.acceleration;
    if (phys.acceleration_range != 0.0f) {
        const f32 range = std::abs(phys.acceleration_range);
        proj.acceleration += registry.sim_random().range(-range, range);
    }
    proj.max_speed = phys.max_speed;
    proj.tracking = phys.track_target;
    proj.turn_rate = phys.turn_rate;
    proj.stay_underwater = phys.stay_underwater;
    proj.lead_target = phys.lead_target;
    proj.collide_surface = phys.collide_surface;
    proj.collide_entity = phys.collide_entity;
    proj.destroy_on_water = phys.destroy_on_water;
    proj.collide_friendly = phys.collide_friendly;
    proj.bp_detonate_above_height = phys.detonate_above_height;
    proj.bp_detonate_below_height = phys.detonate_below_height;
    proj.max_zig_zag = phys.max_zig_zag;
    proj.zig_zag_freq = phys.zig_zag_frequency;
    if (phys.max_bounce_count > 0) {
        // From Min up to but not including Max, so equal numbers mean no bounce.
        const i32 span = phys.max_bounce_count - phys.min_bounce_count;
        proj.bounces_left =
            span > 0 ? phys.min_bounce_count +
                           static_cast<i32>(registry.sim_random().below(
                               static_cast<u32>(span)))
                     : phys.min_bounce_count;
        proj.bounce_vel_damp = phys.bounce_vel_damp;
    }

    // None unless the blueprint names a shape. A script may give it one later.
    if (phys.body.type != CollisionShapeType::NONE) proj.set_collision_shape(phys.body);
}

/// Exe 0x006a200a. With RealisticOrdinance and a launcher that is alive the projectile starts
/// with the launcher's velocity, and with a target at the same speed level and straight at it,
/// or at where it will be in PredictAheadForBombDrop seconds. RotationalVelocityRange is then
/// also a spread of the velocity on X and Z (0x006a226c). InitialSpeed does not count, but a
/// weapon's MuzzleVelocity still sets the speed (0x006dd342).
/// The velocity of a unit is per tick, hence the 10. Called when the velocity is final. True if
/// it applied.
static bool apply_realistic_ordnance(Projectile& proj,
                                     const ProjectilePhysics& phys,
                                     EntityRegistry& registry,
                                     const Entity* target,
                                     const std::optional<Vector3>& place,
                                     i32 bone = -1) {
    if (!phys.realistic_ordnance) return false;
    Entity* launcher = registry.find(proj.launcher_id);
    if (!launcher || !launcher->is_unit()) return false;  // PATH B exits
    const auto* unit = static_cast<const Unit*>(launcher);
    const Vector3& tv = unit->tick_velocity();
    proj.velocity = {tv.x * 10.0f, tv.y * 10.0f, tv.z * 10.0f};
    if (target || place) {
        Vector3 at = target ? vanilla_bone_aim_point(*target, bone) : *place;
        const f32 ahead = unit->air_combat_blueprint().predict_ahead_for_bomb_drop;
        if (target && target->is_unit() && ahead > 0)
            at = predicted_position(target->position(), Unit::tick_velocity_of(*target), ahead);
        const f32 x = at.x - unit->position().x, z = at.z - unit->position().z;
        const f32 away = maths::length(x, z);
        const f32 speed = maths::length(proj.velocity.x, proj.velocity.y, proj.velocity.z);
        proj.velocity = away > 0 ? Vector3{x / away * speed, 0, z / away * speed}
                                 : Vector3{};
    }
    const f32 spread = phys.rotational_velocity_range;
    if (spread > 0.0f) {  // retail's guard is strictly > 0 (jbe skips)
        auto& rng = registry.sim_random();
        proj.velocity.x += rng.range(-spread, spread);
        proj.velocity.z += rng.range(-spread, spread);
    }
    return true;
}

/// A blueprint's value and its range either way. Nothing is drawn for a range of 0.
f32 drawn_around(EntityRegistry& registry, f32 value, f32 range) {
    return range != 0.0f
               ? value + registry.sim_random().range(-std::abs(range), std::abs(range))
               : value;
}

} // namespace

Vector3 drawn_projectile_place(lua_State* L, const std::string& bp_id,
                               EntityRegistry& registry) {
    Vector3 place;
    const int top = lua_gettop(L);
    lua_pushstring(L, "__blueprints");
    lua_rawget(L, LUA_GLOBALSINDEX);
    for (const char* key : {bp_id.c_str(), "Physics"}) {
        if (!lua_istable(L, -1)) break;
        lua_pushstring(L, key);
        lua_gettable(L, -2);
    }
    if (lua_istable(L, -1)) {
        const int px = lua_gettop(L);
        const auto drawn = [&](const char* at, const char* range) {
            return drawn_around(registry, bp_num(L, px, at, 0), bp_num(L, px, range, 0));
        };
        place = {drawn("PositionX", "PositionXRange"), drawn("PositionY", "PositionYRange"),
                 drawn("PositionZ", "PositionZRange")};
    }
    lua_settop(L, top);
    return place;
}

void apply_projectile_blueprint_physics(
    lua_State* L, Projectile& proj, const std::string& bp_id,
    EntityRegistry& registry, std::optional<Vector3> launch_direction,
    std::optional<Quaternion> facing) {
    if (!L || bp_id.empty()) return;
    const ProjectilePhysics phys = read_projectile_physics(L, bp_id);
    const auto vary = [&](f32 value, f32 range) {
        return drawn_around(registry, value, range);
    };
    const auto length = [](const Vector3& v) { return maths::length(v.x, v.y, v.z); };

    // Without one from the caller the blueprint's is drawn, before anything of its flight
    // is (exe 0x00690e4a, 0x00691366).
    const bool drawn = !launch_direction;
    Vector3 dir = drawn ? Vector3{vary(phys.direction.x, phys.direction_range.x),
                                  vary(phys.direction.y, phys.direction_range.y),
                                  vary(phys.direction.z, phys.direction_range.z)}
                        : *launch_direction;
    // A direction of nothing: the blueprint's.
    if (!drawn && length(dir) < 1e-6f) dir = phys.direction;
    if (length(dir) < 1e-6f) {
        // A blueprint that says (0,0,0): at a bone the bone's own way (0x00691372). The
        // rest, build and teleport effects, face +Z in the original by our reading of
        // 0x00691008; ours lie as their maker does until a film of it settles that.
        const Entity* maker = registry.find(proj.launcher_id);
        dir = quat_rotate(facing ? *facing : maker ? maker->orientation() : Quaternion{},
                          Vector3{0, 0, 1});
    }

    write_physics(proj, phys, registry);
    if (phys.lifetime > 0) proj.set_lifetime(phys.lifetime, registry.current_tick());

    // Down to zero: debris states 6.5 +/- 6.5.
    const f32 speed = std::max(0.0f, vary(phys.initial_speed, phys.initial_speed_range));
    // A direction is turned into a facing and the shot leaves along that at InitialSpeed
    // (0x00691008, 0x006a22ef). At a bone it is the direction as drawn times the speed, so
    // debris thrown wide is faster (0x00691509..0x0069154f).
    const f32 scale = drawn && facing ? speed : speed / length(dir);
    proj.velocity = {dir.x * scale, dir.y * scale, dir.z * scale};

    // RealisticOrdinance: the velocity is the launcher's, the facing stays (exe 0x006a200a).
    const Entity* target = proj.has_target(registry) ? registry.find(proj.target_entity_id) : nullptr;
    apply_realistic_ordnance(
        proj, phys, registry, target,
        proj.has_target_position ? std::optional(proj.target_position) : std::nullopt);
    proj.set_orientation(facing ? *facing : orientation_facing(dir));
    // It lies so from the beginning: what it splits into in this same tick lies as it does.
    proj.snap_sim_position();
}

/// Calls OnGotTarget, OnFire or OnLostTarget of the weapon's script. The engine finds a target
/// and asks for a shot; everything else about shooting is up to defaultweapons.lua.
static bool call_weapon_callback(lua_State* L, int weapon_ref,
                                 const char* name,
                                 const std::string& owner_bp,
                                 const std::string& label,
                                 const char* argument = nullptr) {
    if (!L || weapon_ref < 0) return false;
    lua_rawgeti(L, LUA_REGISTRYINDEX, weapon_ref);
    int tbl = lua_gettop(L);
    if (!lua_istable(L, tbl)) { lua_pop(L, 1); return false; }
    lua_pushstring(L, name);
    lua_gettable(L, tbl);
    if (!lua_isfunction(L, -1)) { lua_pop(L, 2); return false; }
    lua_pushvalue(L, tbl);
    if (argument) lua_pushstring(L, argument);
    PROFILE_ZONE("Lua::weapon_event");
    if (lua_pcall(L, argument ? 2 : 1, 0, 0) != 0) {
        spdlog::warn("{} weapon '{}' {} error: {}", owner_bp, label, name,
                     lua_tostring(L, -1));
        lua_pop(L, 2);
        return false;
    }
    lua_pop(L, 1); // tbl
    return true;
}

// Also for shells in flight.
f32 terrain_hit_distance(const Vector3& from, const Vector3& to,
                         const map::Terrain& terrain) {
    const f32 dx = to.x - from.x, dy = to.y - from.y, dz = to.z - from.z;
    const f32 len = std::sqrt(dx * dx + dy * dy + dz * dz);
    constexpr f32 kInf = std::numeric_limits<f32>::infinity();
    if (len < 1e-4f) return kInf;

    // One ogrid, as fine as the ground itself is.
    constexpr f32 kStep = 1.0f;
    const int steps = std::max(1, static_cast<int>(std::ceil(len / kStep)));

    // Only a way that goes down into the ground is a hit. One that starts below the ground and
    // comes out of it is not: a muzzle may be a little below the slope ahead. One that starts
    // and stays below is caught at once.
    f32 prev_gap = 0;
    bool started_below = false;
    for (int i = 0; i <= steps; ++i) {
        const f32 t = static_cast<f32>(i) / static_cast<f32>(steps);
        const f32 px = from.x + dx * t;
        const f32 py = from.y + dy * t;
        const f32 pz = from.z + dz * t;
        const f32 g = terrain.get_terrain_height(px, pz);
        const f32 gap = py - g;
        if (i == 0) {
            started_below = (gap < 0.0f);
        } else if (prev_gap >= 0.0f && gap < 0.0f) {
            // Within this step.
            const f32 f = prev_gap / (prev_gap - gap);
            const f32 t_hit =
                (static_cast<f32>(i - 1) + f) / static_cast<f32>(steps);
            return t_hit * len;
        }
        prev_gap = gap;
    }
    // It stayed below.
    if (started_below && prev_gap < 0.0f) return 0.0f;
    return kInf;
}

bool terrain_arc_blocked(const Vector3& a, const Vector3& b,
                         BallisticArcRule arc,
                         const map::Terrain& terrain) {
    if (arc == BallisticArcRule::None) {
        // One straight line, blocked when the ground is met no further away than the target
        // (Moho 0x101c3b31).
        const f32 dx = a.x - b.x, dy = a.y - b.y, dz = a.z - b.z;
        const f32 dist = std::sqrt(dx * dx + dy * dy + dz * dz);
        return terrain_hit_distance(a, b, terrain) <= dist;
    }

    // Four pieces along an arch, half as high for LowArc and twice for HighArc (Moho
    // 0x101c3c16).
    const f32 mult = arc == BallisticArcRule::LowArc ? 0.5f : 2.0f;
    const Vector3 step{(b.x - a.x) * 0.25f, (b.y - a.y) * 0.25f,
                       (b.z - a.z) * 0.25f};
    const f32 seg_len = std::sqrt(step.x * step.x + step.y * step.y +
                                  step.z * step.z);
    // The differences of a sine at 45, 90, 135 and 180 degrees (Moho 0x108ae5f8), so the arch
    // ends exactly on the target.
    static constexpr f32 kArch[4] = {0.707f, 0.293f, -0.293f, -0.707f};

    Vector3 cur = a;
    f32 rise = 0;
    for (int i = 0; i < 4; ++i) {
        rise += kArch[i] * seg_len * mult;
        const Vector3 next{a.x + step.x * static_cast<f32>(i + 1),
                           a.y + step.y * static_cast<f32>(i + 1) + rise,
                           a.z + step.z * static_cast<f32>(i + 1)};
        const f32 sx = cur.x - next.x, sy = cur.y - next.y,
                  sz = cur.z - next.z;
        const f32 sub_len = std::sqrt(sx * sx + sy * sy + sz * sz);
        if (terrain_hit_distance(cur, next, terrain) <= sub_len) return true;
        cur = next;
    }
    return false;
}

bool ai_test_for_terrain_blockage(const Unit& shooter, const Vector3& target_pos,
                                  BallisticArcRule arc,
                                  const map::Terrain& terrain) {
    // An aircraft shoots over everything (Moho 0x101c38d0).
    if (layer_to_bit(shooter.layer()) == 0x10) return false;

    // By twice the blueprint's SizeZ, which is not the visible size (Moho 0x101c3965).
    Vector3 a = shooter.position();
    a.y += 2.0f * shooter.blueprint_size_z();
    // Raised by 0.25 over the ground at the target, not over the target's own height: FAF
    // levels the ground under a building by a slanted plane, so the building may stand a little
    // below it.
    Vector3 b = target_pos;
    b.y = std::max(b.y, terrain.get_terrain_height(b.x, b.z)) + 0.25f;

    if (arc == BallisticArcRule::None)
        return terrain_arc_blocked(a, b, arc, terrain);

    // OSC_ARCHTRACE logs where the ground was in the way.
    static const bool arch_trace = std::getenv("OSC_ARCHTRACE") != nullptr;
    // This only repeats it for the log.
    if (!arch_trace) return terrain_arc_blocked(a, b, arc, terrain);

    const f32 mult = arc == BallisticArcRule::LowArc ? 0.5f : 2.0f;
    const Vector3 step{(b.x - a.x) * 0.25f, (b.y - a.y) * 0.25f,
                       (b.z - a.z) * 0.25f};
    const f32 seg_len = std::sqrt(step.x * step.x + step.y * step.y +
                                  step.z * step.z);
    static constexpr f32 kArch[4] = {0.707f, 0.293f, -0.293f, -0.707f};
    Vector3 cur = a;
    f32 rise = 0;
    for (int i = 0; i < 4; ++i) {
        rise += kArch[i] * seg_len * mult;
        const Vector3 next{a.x + step.x * static_cast<f32>(i + 1),
                           a.y + step.y * static_cast<f32>(i + 1) + rise,
                           a.z + step.z * static_cast<f32>(i + 1)};
        const f32 sx = cur.x - next.x, sy = cur.y - next.y, sz = cur.z - next.z;
        const f32 sub_len = std::sqrt(sx * sx + sy * sy + sz * sz);
        const f32 hit = terrain_hit_distance(cur, next, terrain);
        if (arch_trace) {
            std::string prof;
            for (int s = 0; s <= 8; ++s) {
                const f32 t = static_cast<f32>(s) / 8.0f;
                const f32 px = cur.x + (next.x - cur.x) * t;
                const f32 pz = cur.z + (next.z - cur.z) * t;
                prof += fmt::format(" {:.0f}:{:.1f}", px,
                                    terrain.get_terrain_height(px, pz));
            }
            spdlog::info("[archtrace] {} seg{} ({:.1f},{:.2f},{:.1f})->"
                         "({:.1f},{:.2f},{:.1f}) len={:.2f} hit={:.2f} "
                         "sizeZ={:.2f} ground:{}",
                         shooter.blueprint_id(), i, cur.x, cur.y, cur.z, next.x,
                         next.y, next.z, sub_len, hit,
                         shooter.blueprint_size_z(), prof);
        }
        if (hit <= sub_len) return true;
        cur = next;
    }
    return false;
}

Vector3 lead_intercept_closed_form(const Vector3& from, const Vector3& to,
                                   const Vector3& sv, f32 speed) {
    // Nothing moves (Moho 0x1071cd40).
    const f32 sv_len = std::sqrt(sv.x * sv.x + sv.y * sv.y + sv.z * sv.z);
    if (sv_len < 0.001f) return to;

    // From the target to the muzzle, not the other way (Moho 0x1021adc3).
    const Vector3 d{from.x - to.x, from.y - to.y, from.z - to.z};
    const f32 d_len = std::sqrt(d.x * d.x + d.y * d.y + d.z * d.z);
    if (d_len * d_len < 1e-4f) return to;

    const f32 inv_d = 1.0f / d_len, inv_sv = 1.0f / sv_len;
    const f32 dot = (sv.x * inv_sv) * (d.x * inv_d) +
                    (sv.y * inv_sv) * (d.y * inv_d) +
                    (sv.z * inv_sv) * (d.z * inv_d);

    // Pi as retail rounds it (Moho 0x105bd7e0). Its solution is not the textbook's, and is kept
    // as it is.
    constexpr f32 retail_pi = 0x1.921fb6p+1f;
    const f32 c = retail_pi * 0.5f - dot;
    const f32 c2 = c * c;
    const f32 sin_c = ((c2 * 0.00761f - 0.16605f) * c2 + 1.0f) * c;
    const f32 B = sin_c * d_len * sv_len;

    const f32 a = sv_len * sv_len - speed * speed;
    if (a * a < 1e-4f) return to;        // 0x1021af3f: degenerate, no solution
    const f32 disc = B * B - a * d_len * d_len;
    if (disc < 0.0f) return to;          // 0x1021af99: no real root
    const f32 t = (B - std::sqrt(disc)) / a;
    return {to.x + sv.x * t, to.y + sv.y * t, to.z + sv.z * t};
}

Vector3 lead_intercept_ballistic(const Vector3& from, const Vector3& forward,
                                 const Vector3& to, const Vector3& sv,
                                 f32 speed) {
    if (speed == 0.0f) return to;
    const Vector3 v0{forward.x * speed, forward.y * speed, forward.z * speed};
    const auto distance = [&](const Vector3& p) {
        const f32 x = from.x - p.x, y = from.y - p.y, z = from.z - p.z;
        return std::sqrt(x * x + y * y + z * z);
    };
    const auto at = [&](f32 t) {
        return Vector3{to.x + sv.x * t, to.y + sv.y * t, to.z + sv.z * t};
    };
    f32 t = distance(to) / speed;
    for (int i = 0; i < 10; ++i) {
        // Over a flight of t the mean velocity is v0 + g*t/2.
        const f32 y = v0.y - kBallisticGravity * t * 0.5f;
        const f32 mean = std::sqrt(v0.x * v0.x + y * y + v0.z * v0.z);
        if (mean == 0.0f) break;
        const f32 last = t;
        t = distance(at(t)) / mean;
        if (std::fabs(t - last) <= 0.1f) break;
    }
    return at(t);
}

i32 pick_target_point(const Entity* target, SimRandom& random) {
    if (!target || !target->is_unit()) return -1;
    const auto& names = static_cast<const Unit*>(target)->target_bones();
    return names.empty()
               ? -1
               : static_cast<i32>(random.below(static_cast<u32>(names.size())));
}

/// One of the target's AI.TargetBones, or its middle: SizeY/2 up, in FAF with the blueprint's
/// collision offset as well.
Vector3 vanilla_bone_aim_point(const Entity& target, i32 bone_slot) {
    // On a decoy it is the same spot, as far from the unit as the decoy is (exe
    // 0x005c6101).
    if (const Unit* of = target.is_decoy() ? taken_for(target) : nullptr) {
        const Vector3 at = vanilla_bone_aim_point(*of, bone_slot);
        const Vector3& off = static_cast<const Decoy&>(target).offset();
        return {at.x + off.x, at.y + off.y, at.z + off.z};
    }
    if (!target.is_unit()) return entity_collide_box(target).centre;
    const auto& u = static_cast<const Unit&>(target);
    const auto& names = u.target_bones();
    const auto* bd = u.bone_data();
    if (!names.empty() && bd && bone_slot >= 0) {
        // The last one for a number that is too high.
        const auto slot = std::min(static_cast<size_t>(bone_slot), names.size() - 1);
        const i32 bi = bd->find_bone(names[slot]);
        if (bi >= 0) return entity_bone_world_position(u, bi);
    }
    Vector3 local{0, u.blueprint_size().y * 0.5f, 0};
    if (faf_target_point_collision_offset() &&
        (bone_slot < 0 || names.empty())) {
        const auto offset = u.blueprint_collision_offset();
        local = {local.x + offset.x, local.y + offset.y, local.z + offset.z};
    }
    const auto off = quat_rotate(u.orientation(), local);
    const auto p = u.position();
    return {p.x + off.x, p.y + off.y, p.z + off.z};
}

const char* Weapon::refusal_name(FireRefusal r) {
    switch (r) {
        case FireRefusal::Fired:             return "Fired";
        case FireRefusal::Stunned:           return "Stunned";
        case FireRefusal::Disabled:          return "Disabled";
        case FireRefusal::FireOnDeath:       return "FireOnDeath";
        case FireRefusal::ManualFire:        return "ManualFire";
        case FireRefusal::NotAWeapon:        return "NotAWeapon";
        case FireRefusal::UnderConstruction: return "UnderConstruction";
        case FireRefusal::HoldFire:          return "HoldFire";
        case FireRefusal::NoTarget:          return "NoTarget";
        case FireRefusal::TerrainBlocked:    return "TerrainBlocked";
        case FireRefusal::OutOfRange:        return "OutOfRange";
        case FireRefusal::AimNotOnTarget:    return "AimNotOnTarget";
        case FireRefusal::BombWindow:        return "BombWindow";
        case FireRefusal::Busy:              return "Busy";
        case FireRefusal::Packed:            return "Packed";
        case FireRefusal::WrongSideOfWater:  return "WrongSideOfWater";
        case FireRefusal::NotFlying:         return "NotFlying";
        case FireRefusal::NoAmmo:            return "NoAmmo";
        case FireRefusal::Reloading:         return "Reloading";
        case FireRefusal::OnFireNoHandler:   return "OnFireNoHandler";
    }
    return "?";
}

void Weapon::update(f64 dt, Unit& owner, EntityRegistry& registry,
                    lua_State* L,
                    const map::Terrain* terrain, SimState* sim) {
    // OnFire calls, not shots: the script may make several projectiles or none.
    struct FireCheckSample {
        Weapon& weapon;
        Unit& owner;
        bool enabled;
        ~FireCheckSample() {
            if (enabled)
                AaStats::instance().record_fire_check(owner.blueprint_id(),
                    weapon.label, Weapon::refusal_name(weapon.last_refusal));
            if (CombatTally::on()) CombatTally::instance().waited(weapon, owner);
        }
    } sample{*this, owner, AaStats::instance().enabled()};
    // First and on every tick, also for a weapon that is switched off or has no target (Moho
    // 0x102afd26).
    if (fire_cooldown_ticks > 0) --fire_cooldown_ticks;

    // A stunned unit neither looks for a target nor fires (exe 0x006db700, 0x006dcc70,
    // 0x005dead0). Below the countdown, which goes on.
    if (owner.is_stunned()) { last_refusal = FireRefusal::Stunned; return; }

    // First it fires and then it looks (exe 0x006da840, 0x005df7e0), so it fires at what it has
    // found a tick later at the soonest. Looking is a task of its own with a clock of its own,
    // which runs on while the weapon is switched off or its unit is being built. A ManualFire
    // weapon has none (0x005df924).
    fire(owner, registry, L, terrain);
    if (!manual_fire && !fire_on_death && max_range > 0 && !owner.destroyed() && !owner.is_killed())
        look_for_target(owner, registry, L, terrain, sim);
}

void Weapon::fire(Unit& owner, EntityRegistry& registry, lua_State* L, const map::Terrain* terrain) {
    if (!enabled)      { last_refusal = FireRefusal::Disabled;    return; }
    if (fire_on_death) { last_refusal = FireRefusal::FireOnDeath; return; }
    if (manual_fire)   { last_refusal = FireRefusal::ManualFire;  return; }
    // Damage is the script's business: a weapon without any may stun, redirect
    // a missile or launch something that does the damage. Retail only warns of
    // a weapon without a range (0x101c63a6), and such a one reaches nothing.
    if (max_range <= 0) {
        last_refusal = FireRefusal::NotAWeapon;
        return;
    }

    // What is being built does not shoot, and no script sees to that. Its fire state can be set
    // meanwhile.
    if (owner.is_being_built()) {
        last_refusal = FireRefusal::UnderConstruction;
        return;
    }

    // A target that was killed stays in the weapon until the next look; it is
    // not shot at in the meantime. A place has no entity.
    const Entity* const target = live_target(registry);
    if (!target && !target_ground) {
        // So that "the ground is in the way" can be told from "nobody there".
        last_refusal = terrain_blocked_candidates > 0
                           ? FireRefusal::TerrainBlocked
                           : FireRefusal::NoTarget;
        return;
    }

    // OSC_REFUSALS logs how often a weapon does not fire because its barrel is not there yet.
    static const bool refusal_census = std::getenv("OSC_REFUSALS") != nullptr;
    if (refusal_census) {
        static u64 reached = 0, refused = 0;
        ++reached;
        if (aim_manip && !aim_manip->on_target()) ++refused;
        if (reached % 5000 == 0)
            spdlog::info("REFUSALS: {} of {} updates that reached condition 5 "
                         "were refused by it ({:.1f}%)",
                         refused, reached, 100.0 * static_cast<double>(refused) /
                                               static_cast<double>(reached));
    }

    // Holding fire is the shot's business (exe 0x006da885): the weapon has let
    // go of what it found by itself, but it aims at what it is ordered to hit.
    if (owner.fire_state() == 1) {
        last_refusal = FireRefusal::HoldFire;
        return;
    }
    if (const auto held = held_back(owner)) {
        last_refusal = *held;
        return;
    }
    // The target may have changed since it was taken: a submarine has dived.
    if (target ? !is_valid_target(*target, L)
               : !is_valid_ground(target_ground_position, terrain)) {
        last_refusal = FireRefusal::NoTarget;
        return;
    }

    // The turret follows a target from TrackingRadius on; the shot waits for
    // the target to be in range (exe 0x006da8e6).
    const Vector3 there = target ? target->position() : target_ground_position;
    if (range_status(owner, there) != RangeStatus::InRange) {
        last_refusal = FireRefusal::OutOfRange;
        return;
    }

    // Only the fire control has to be on target, not every controller. Outside the loop above,
    // because it may be steered by something else.
    if (aim_manip && !aim_manip->on_target()) {
        last_refusal = FireRefusal::AimNotOnTarget;
        return;
    }

    // A bomb is let go where it will fall onto the target (exe 0x006db8db): within
    // BombDropThreshold of that point, or within twice that when it has just been passed and
    // the target is still ahead, and only on an attack run. A target that drives counts as
    // where it will be in PredictAheadForBombDrop seconds.
    // The shot itself is up to the script, which makes the projectile.
    if (need_compute_bomb_drop) {
        if (!owner.on_attack_run()) {
            last_refusal = FireRefusal::BombWindow;
            return;
        }
        Vector3 at = target ? vanilla_bone_aim_point(*target, aim_bone_index) : there;
        const f32 ahead = owner.air_combat_blueprint().predict_ahead_for_bomb_drop;
        if (target && ahead > 0)
            at = predicted_position(there, Unit::tick_velocity_of(*target), ahead);
        const Vector3 pos = owner.position();
        const auto& v = owner.velocity();
        // The fall to the target's height: pos.y + v.y*t - 4.9/2 * t^2 = at.y
        constexpr f32 g = 4.9f;
        const f32 root = v.y * v.y + 2.0f * g * (pos.y - at.y);
        const f32 fall = root >= 0 ? (v.y + std::sqrt(root)) / g : 0.0f;
        const Vector3 release{at.x - v.x * fall, 0, at.z - v.z * fall};
        const f32 dx = release.x - pos.x, dz = release.z - pos.z;
        const f32 off = maths::length(dx, dz);
        const Vector3 forward = quat_rotate(owner.orientation(), {0, 0, 1});
        const bool passed = off < bomb_drop_threshold * 2.0f &&
                            dx * forward.x + dz * forward.z <= 0 &&
                            (at.x - pos.x) * forward.x + (at.z - pos.z) * forward.z >= 0.866f;
        if (root < 0 || (off >= bomb_drop_threshold && !passed)) {
            last_refusal = FireRefusal::BombWindow;
            return;
        }
    }

    // A silo without a missile does not fire. The scripts only count down.
    if (!has_ammo(owner)) {
        last_refusal = FireRefusal::NoAmmo;
        return;
    }

    if (fire_cooldown_ticks > 0) last_refusal = FireRefusal::Reloading;
    if (fire_cooldown_ticks <= 0) {
        // The countdown begins again whatever the script does with the call (Moho 0x102afe0f).
        // What is noted is whether there was a script to call.
        const CombatTally::Scope scope(CombatTally::on() ? CombatTally::instance().of(*this, owner)
                                                         : CombatTally::Origin{});
        const bool dispatched = call_weapon_callback(
            L, lua_table_ref, "OnFire", owner.blueprint_id(), label);
        last_refusal =
            dispatched ? FireRefusal::Fired : FireRefusal::OnFireNoHandler;
        ++shots_at_target;
        // Also when the script did nothing with it.
        fire_cooldown_ticks = reload_ticks();
    }
}

/// The turret's turn begins (exe 0x00637880): where its barrel is to point. That is reckoned here and
/// nowhere else; the next shot leaves the way that was found, from where the barrel is by then.
void Weapon::aim(const Unit& owner, const EntityRegistry& registry, lua_State* L) {
    if (aim_controllers.empty()) return;
    // One that is stunned stays as it is (0x00637930).
    const bool frozen = owner.is_stunned() || owner.is_being_built();
    const Entity* const target = live_target(registry);
    // Ours: one that is switched off, or fires only on an order, does not follow its target.
    const bool follows = (target || target_ground) && enabled && !fire_on_death && !manual_fire && max_range > 0;
    for (auto& ac : aim_controllers) {
        auto* turret = ac.manip;
        if (!turret) continue;
        turret->set_aims_straight_on_disable(aims_straight_on_disable);
        turret->set_rest_after(std::max(1.0f, std::nearbyint(target_check_interval * 10.0f)) * 0.1f);
        if (!turret->enabled() && !turret->ticks_disabled()) continue;
        if (frozen) {
            turret->hold();
            continue;
        }
        ac.way.reset();
        if (!follows || !turret->enabled()) {
            if (!target && target_entity_id != 0) turret->hold();
            continue;
        }
        turret->set_firing_tolerance(firing_tolerance);
        turret->set_yaw_only(yaw_only_on_target);

        // Every controller aims from its own origin in the frame of its own bones. On a dual
        // mount the arms make up what the torso lacks. The speed comes first, since the lead
        // needs it. It is reduced for a near target by the distance to where that stands (Moho
        // 0x1021b647), and has nothing random in it.
        const i32 bone = turret->origin_bone();
        const Vector3 from = entity_bone_world_position(owner, bone);
        const Vector3 forward = entity_bone_world_axis(owner, bone, 2);
        const f32 speed = reduced_speed(from, target ? compute_aim_point_unled(*target, registry)
                                                     : target_ground_position);
        const Vector3 at = target ? compute_aim_point(*target, registry, from, forward, speed, L)
                                  : target_ground_position; // a place does not move
        ac.way = shot_direction(from, at, speed, solves_ballistic_arc(L), high_ballistic_arc());
        if (ac.way) turret->aim_along(*ac.way);
        else turret->hold(); // and is not on target, so nothing is fired (0x00637aae)
        // Ours: the shot is led by a tick more. In the original it meets a body where that was a tick
        // before, for places are published at the end (0x0067f9a0); here it meets the body itself, and
        // would pass behind what is fast. Vanilla has that tick already for what has moved.
        if (ac.way && target &&
            (faf_aim_velocity_lead_conditional() || target->last_update_tick() != registry.current_tick())) {
            const Vector3 v = Unit::tick_velocity_of(*target);
            ac.way = shot_direction(from, {at.x + v.x, at.y + v.y, at.z + v.z}, speed,
                                    solves_ballistic_arc(L), high_ballistic_arc())
                         .value_or(*ac.way);
        }
        if (turret != aim_manip) continue;
        last_aim_position = at;
        last_aim_tick = registry.current_tick();
        has_aimed = true;
        if (AaStats::instance().enabled() && target && target->is_unit()) {
            const auto& unit = static_cast<const Unit&>(*target);
            observe_traverse(owner, unit, from);
            // Only what a shot may leave by, so not a beam's.
            if (turret->on_target() && fire_cooldown_ticks <= 1 && speed > 0)
                observe_aim(unit, registry, from, forward, speed, L);
        }
    }
}

void Weapon::tell_of_turrets(const Unit& owner, lua_State* L) {
    // FAF leaves a building's gun pointing when it stops. By index: the handler may drop a controller.
    for (size_t i = 0; i < aim_controllers.size(); ++i) {
        auto& ac = aim_controllers[i];
        if (!ac.manip || ac.tracking == ac.manip->tracking()) continue;
        ac.tracking = !ac.tracking;
        const std::string turret = ac.label;
        call_weapon_callback(L, lua_table_ref,
                             ac.tracking ? "OnStartTracking" : "OnStopTracking",
                             owner.blueprint_id(), label, turret.c_str());
    }
}

std::optional<Vector3> Weapon::way_out_of(i32 muzzle, const Unit& owner) const {
    // On a dual mount the arm that carries it, and not the torso that carries both.
    const auto* bones = owner.bone_data();
    for (i32 bone = muzzle; bones && bones->is_valid(bone); bone = bones->bones[static_cast<size_t>(bone)].parent_index)
        for (const auto& ac : aim_controllers)
            if (ac.manip && (ac.manip->muzzle_bone() == bone || ac.manip->pitch_bone() == bone ||
                             ac.manip->yaw_bone() == bone))
                return ac.way;
    for (const auto& ac : aim_controllers)
        if (ac.manip == aim_manip) return ac.way;
    return std::nullopt;
}

f32 Weapon::reduced_speed(const Vector3& from, const Vector3& to) const {
    const f32 x = to.x - from.x, z = to.z - from.z, distance = std::sqrt(x * x + z * z);
    if (muzzle_velocity_reduce_distance <= 0 || distance >= muzzle_velocity_reduce_distance)
        return muzzle_velocity;
    return muzzle_velocity * std::sqrt(distance / muzzle_velocity_reduce_distance);
}

/// For the tests: how fast the target makes the turret turn. Taken on every tick with a target,
/// since a turret that is too slow never fires.
void Weapon::observe_traverse(const Unit& owner, const Unit& target, const Vector3& from) const {
    const auto& tv = target.tick_velocity();
    const f32 dx = target.position().x - from.x;
    const f32 dz = target.position().z - from.z;
    const f32 r = std::sqrt(dx * dx + dz * dz);
    f32 demand = 0.0f, approach_cos = 0.0f;
    if (r > 1e-3f) {
        // From ogrids a tick to a second.
        const f32 vx = tv.x * 10.0f, vz = tv.z * 10.0f;
        const f32 v_perp = std::abs(dx * vz - dz * vx) / r;
        demand = (v_perp / r) * (180.0f / 3.14159265f);
        const f32 vlen = std::sqrt(vx * vx + vz * vz);
        if (vlen > 1e-3f)
            approach_cos = (dx * vx + dz * vz) / (r * vlen);
    }
    const int band = approach_cos < -0.5f ? 0
                     : (approach_cos > 0.5f ? 2 : 1);
    AaStats::instance().record_track(
        owner.blueprint_id(), label, demand, aim_manip->yaw_speed(),
        aim_manip->on_target(), band, target.layer() == "Air");
}

/// For the tests: `last_aim_position` against what it was reckoned from. They do not ask the
/// function that worked it out.
void Weapon::observe_aim(const Unit& target, const EntityRegistry& registry, const Vector3& from,
                         const Vector3& forward, f32 speed, lua_State* L) const {
    const Vector3 bone = vanilla_bone_aim_point(target, aim_bone_index);
    const Vector3& tv = target.tick_velocity();
    const bool tick = !faf_aim_velocity_lead_conditional() ||
                      target.last_update_tick() != registry.current_tick();
    const bool air = target.layer() == "Air";
    if (!lead_target) {
        AaStats::instance().observe_unled_aim(last_aim_position, bone, tv, tick, air);
        return;
    }
    const auto shot = read_projectile_physics(L, projectile_bp_id);
    const bool homes = !projectile_bp_id.empty() && shot.track_target;
    const f32 k = tick ? 1.0f : 0.0f;
    AaStats::instance().observe_led_aim(
        {last_aim_position,
         {bone.x + tv.x * k, bone.y + tv.y * k, bone.z + tv.z * k},
         {tv.x * 10, tv.y * 10, tv.z * 10},
         from,
         forward,
         homes && shot.max_speed > 0 ? shot.max_speed : speed,
         !projectile_bp_id.empty() && !homes && shot.use_gravity},
        air);
}

std::optional<Weapon::FireRefusal> Weapon::held_back(const Unit& owner) const {
    if (owner.busy()) return FireRefusal::Busy;
    if (owner.is_air_unit() && owner.layer() != "Air") return FireRefusal::NotFlying;
    if (owner.need_unpack() && !owner.immobile()) return FireRefusal::Packed;
    if (above_water_fire_only || below_water_fire_only) {
        const i32 bone = aim_bone();
        const f32 y = bone >= 0 ? entity_bone_world_position(owner, bone).y : owner.position().y;
        if (y > water_level ? below_water_fire_only : above_water_fire_only)
            return FireRefusal::WrongSideOfWater;
    }
    // One with wings goes for its target at speed: at a quarter of its best at
    // least (0x006db82f).
    if (owner.is_air_unit() && owner.air_winged() && auto_initiate_attack) {
        const Vector3& v = owner.tick_velocity();
        const f32 speed = std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z) * 10.0f;
        if (speed < owner.max_airspeed() * owner.speed_mult() * 0.25f)
            return FireRefusal::NotFlying;
    }
    return std::nullopt;
}

bool Weapon::has_ammo(const Unit& owner) const {
    // A weapon with CountedProjectile fires from the silo.
    if (!counted_projectile) return true;
    return (nuke_weapon ? owner.nuke_silo_ammo()
                        : owner.tactical_silo_ammo()) > 0;
}

// The same call as in update(), for weapons that only an order fires. Making the projectile
// here would leave out the damage that the script puts in.
bool Weapon::request_fire(Unit& owner, lua_State* L) {
    const CombatTally::Scope scope(CombatTally::on() ? CombatTally::instance().of(*this, owner)
                                                     : CombatTally::Origin{});
    return call_weapon_callback(L, lua_table_ref, "OnFire",
                                owner.blueprint_id(), label);
}

Weapon::RangeStatus Weapon::range_status(const Unit& owner, const Vector3& point,
                                         f32 reach) const {
    const Vector3& at = owner.position();
    const f32 dx = point.x - at.x, dz = point.z - at.z;
    const f32 dist2 = dx * dx + dz * dz;
    if (dist2 > reach * reach) return RangeStatus::TooFar;
    if (min_range > 0 && dist2 <= min_range * min_range)
        return RangeStatus::TooClose;
    if (std::fabs(point.y - at.y) > max_height_diff) return RangeStatus::TooFar;
    if (heading_arc_range < 180.0f && dist2 > 1e-6f) {
        constexpr f32 kRadToDeg = 180.0f / 3.14159265f;
        // Seen from the weapon's own bone (0x006dc6e3).
        const i32 bone = aim_bone();
        const Vector3 from =
            bone >= 0 ? entity_bone_world_position(owner, bone) : at;
        const f32 bearing =
            maths::atan2(point.x - from.x, point.z - from.z) * kRadToDeg;
        const f32 facing = owner.heading() * kRadToDeg + heading_arc_center;
        const f32 delta = std::fmod(bearing - facing + 540.0f, 360.0f) - 180.0f;
        if (std::fabs(delta) > heading_arc_range) return RangeStatus::OutOfArc;
    }
    return RangeStatus::InRange;
}

bool Weapon::is_valid_target(const Entity& target, lua_State* L) const {
    if (ignore_if_disabled && !enabled) return false;
    // A decoy is judged as the unit it is taken for.
    const Unit* const unit = taken_for(target);

    // 1. The kind of thing it shoots at (TargetType): a defence against missiles takes only
    // projectiles.
    switch (target_kind) {
        case TargetKind::Unit:       if (!unit) return false; break;
        case TargetKind::Projectile: if (!target.is_projectile()) return false; break;
        case TargetKind::Prop:       if (!target.is_prop()) return false; break;
    }

    // 2. Layer caps. A projectile is in the Air layer above the water plane and
    //    in the Water layer below it (exe 0x005decc2, Moho 0x101c5476), which is what lets a
    //    torpedo defence, whose caps are Water, pick a torpedo.
    if (fire_target_layer_caps != 0xFF) {
        const uint8_t bit = unit ? layer_to_bit(unit->layer())
                                 : layer_to_bit(target.position().y > water_level ? "Air" : "Water");
        if (!(bit & fire_target_layer_caps)) return false;
    }

    // 3. Above/BelowWaterTargetsOnly speak of a unit on the seabed and of
    //    nothing else (exe 0x006dc048, Moho 0x102b1466): it is a target if one of
    //    its target bones stands on the right side of the water, so a gun can
    //    hit a commander that wades. A submarine is a matter of the layer caps.
    if ((above_water_targets_only || below_water_targets_only) && unit) {
        if (unit->layer() == "Seabed" && target_points(*unit).empty()) return false;
    }

    // 4. TargetRestrictOnlyAllow and TargetRestrictDisallow, category expressions: 'TACTICAL
    // MISSILE' means both.
    if (L && (target_restrict_allow_ref >= 0 || target_restrict_disallow_ref >= 0)) {
        // A projectile's categories are in its blueprint.
        std::unordered_set<std::string> bp_cats;
        if (!unit)
            bp_cats = projectile_blueprint_categories(L, target.blueprint_id());
        const auto match = [&](int category) {
            return unit ? osc::lua::categories_match(L, category, unit->categories())
                        : osc::lua::categories_match(L, category, bp_cats);
        };
        if (target_restrict_allow_ref >= 0) {
            lua_rawgeti(L, LUA_REGISTRYINDEX, target_restrict_allow_ref);
            const bool ok = match(lua_gettop(L));
            lua_pop(L, 1);
            if (!ok) return false;
        }
        if (target_restrict_disallow_ref >= 0) {
            lua_rawgeti(L, LUA_REGISTRYINDEX, target_restrict_disallow_ref);
            const bool bad = match(lua_gettop(L));
            lua_pop(L, 1);
            if (bad) return false;
        }
    }
    return true;
}

std::vector<i32> Weapon::target_points(const Unit& target) const {
    std::vector<i32> points;
    const auto right_side = [&](f32 y) {
        return above_water_targets_only   ? y > water_level
               : below_water_targets_only ? y <= water_level
                                          : true;
    };
    const auto n = static_cast<i32>(target.target_bones().size());
    if (n == 0) {
        if (right_side(target.position().y)) points.push_back(-1);
        return points;
    }
    for (i32 i = 0; i < n; ++i)
        if (right_side(vanilla_bone_aim_point(target, i).y)) points.push_back(i);
    return points;
}

bool Weapon::is_valid_ground(const Vector3& spot,
                             const map::Terrain* terrain) const {
    if (cannot_attack_ground || (ignore_if_disabled && !enabled)) return false;
    if (!terrain) return true;
    const bool dry = !terrain->has_water() ||
                     terrain->get_terrain_height(spot.x, spot.z) >
                         terrain->water_elevation();
    return (fire_target_layer_caps & layer_to_bit(dry ? "Land" : "Water")) != 0;
}

bool Weapon::can_target(const Unit& owner, const Entity& target, lua_State* L,
                        const map::Terrain* terrain) const {
    if (target.destroyed()) return false;
    if (target.entity_id() == owner.entity_id()) return false;
    if (target.do_not_target()) return false;

    // Whose unit it is does not matter here. Retail's validity test has no army
    // in it, so an attack order may name anybody; it is the automatic sweep
    // that takes enemies only (is_automatic_target).
    if (!is_valid_target(target, L)) return false;

    // Last, because it costs the most: is the ground in the way (Moho 0x101c38d0, asked at
    // 0x101c5058)?
    if (terrain && ai_test_for_terrain_blockage(owner, target.position(),
                                                ballistic_arc, *terrain)) {
        return false;
    }

    return true;
}

/// What a weapon may pick BY ITSELF: a member of an army the owner's own row
/// calls an enemy (SupremeCommander.exe 0x005de6eb..0x005de6f9 for units and
/// 0x005deca7 for projectiles, the set IsEnemy(owner, target) reads at
/// 0x00710671). Allies, neutrals, civilians that are either, and things without
/// an army are left alone.
static bool is_automatic_target(const Unit& owner, const Entity& target,
                                const SimState* sim) {
    if (target.army() < 0) return false;
    return sim ? sim->is_enemy(owner.army(), target.army())
               : target.army() != owner.army();
}

/// Has the army looked at this unit at any time? The one question about
/// intelligence that the choice of a target asks (a blip's LOSEver, exe
/// 0x005de9af).
static bool seen_ever(const SimState* sim, i32 army, const Entity& target) {
    if (!sim || !sim->visibility_grid() || army < 0) return true;
    const auto* blip =
        sim->get_blip_snapshot(target.entity_id(), static_cast<u32>(army));
    return blip && blip->seen_in_vision();
}

/// An enemy that is wanted alive: the unit itself has orders to reclaim or to
/// capture it, or an engineer of its army is capturing it (exe 0x005dde10).
static bool is_wanted_alive(const Unit& owner, const Entity& target,
                            const EntityRegistry& registry) {
    for (const auto& order : owner.command_queue())
        if (order.target_id == target.entity_id() &&
            (order.type == CommandType::Reclaim ||
             order.type == CommandType::Capture))
            return true;
    if (!target.is_unit() ||
        !static_cast<const Unit&>(target).is_being_captured())
        return false;
    for (u32 id : registry.ordered_unit_ids(owner.army())) {
        const auto* e = registry.find(id);
        if (!e || !e->is_unit() || e->destroyed() || e->is_killed()) continue;
        if (static_cast<const Unit*>(e)->capture_target_id() ==
                target.entity_id() &&
            e->has_category("ENGINEER"))
            return true;
    }
    return false;
}

i32 Weapon::look_interval() const {
    // The task's answer is one tick more than this, and an answer of n is a
    // wait of n - 1 (0x005df80d, 0x004091f0).
    return std::max(1, static_cast<i32>(std::ceil(target_check_interval * 10.0f)));
}

i32 Weapon::aim_bone() const {
    return aim_controllers.empty() || !aim_controllers.back().manip
               ? -1
               : aim_controllers.back().manip->origin_bone();
}

const Entity* Weapon::live_target(const EntityRegistry& registry) const {
    const auto* t = target_entity_id ? registry.find(target_entity_id) : nullptr;
    return !t || t->destroyed() || (t->is_unit() && t->is_killed()) ||
                   (t->is_decoy() && !taken_for(*t))
               ? nullptr : t;
}

i32 Weapon::priority_place(const Entity& target, lua_State* L) const {
    if (!L || targeting_priorities_ref < 0) return -1;
    // A category is a set of blueprints, so one answer does for all that have the same ones.
    CategoryIndex& index = CategoryIndex::of(Side::Match);
    const u32 set = target.categories().number_in(index, Side::Match);
    if (set < priority_places_.size() && priority_places_[set] != kNotAsked)
        return priority_places_[set];
    i32 place = -1;
    lua_rawgeti(L, LUA_REGISTRYINDEX, targeting_priorities_ref);
    const int list = lua_gettop(L);
    for (int i = 1; place < 0; ++i) {
        lua_rawgeti(L, list, i);
        if (lua_isnil(L, -1)) break;
        if (osc::lua::entity_matches_category(L, -1, target)) place = i - 1;
        lua_pop(L, 1);
    }
    lua_settop(L, list - 1);
    if (set >= priority_places_.size()) priority_places_.resize(set + 1, kNotAsked);
    priority_places_[set] = place;
    return place;
}

void Weapon::set_targeting_priorities(lua_State* L, int list) {
    if (targeting_priorities_ref >= 0)
        luaL_unref(L, LUA_REGISTRYINDEX, targeting_priorities_ref);
    priority_places_.clear();
    // A list of the weapon's own: FAF hands over one table for every weapon and
    // empties it afterwards. Retail copies it as well (Moho 0x102b606e).
    const int n = luaL_getn(L, list);
    lua_newtable(L);
    for (int i = 1; i <= n; ++i) {
        lua_rawgeti(L, list, i);
        lua_rawseti(L, -2, i);
    }
    targeting_priorities_ref = luaL_ref(L, LUA_REGISTRYINDEX);
}

/// Is this unit doing nothing that an attack of its own would interrupt (exe
/// 0x005df710)? An order to attack something that is gone is nothing.
static bool is_idle(const Unit& owner, const EntityRegistry& registry) {
    const auto& orders = owner.command_queue();
    if (orders.empty()) return true;
    const auto& order = orders.front();
    if (orders.size() > 1 || order.type != CommandType::Attack ||
        order.target_id == 0)
        return false;
    const auto* target = registry.find(order.target_id);
    return !target || target->destroyed() || target->is_killed();
}

/// RETAIL'S TARGET TASK, one per weapon (exe 0x005df7e0; Moho 0x101c5e40).
///
/// It runs every TargetCheckInterval, and at once when the unit's order to
/// attack changes. Between two runs a weapon keeps what it has: a target that
/// dies leaves it without one until the next run.
void Weapon::look_for_target(Unit& owner, EntityRegistry& registry,
                             lua_State* L, const map::Terrain* terrain,
                             SimState* sim) {
    // The ordered target. When it changes, every weapon of the unit lets go and looks again
    // (0x005de080, 0x005dfff0). Until the unit has closed in on it, each keeps what it has.
    const auto& orders = owner.command_queue();
    const auto attacked = owner.attacked();
    const bool attacking = attacked.has_value();
    const WeaponTarget ordered =
        attacking && owner.has_closed_in_on(*attacked) ? *attacked : WeaponTarget{};
    if (ordered != command_target) {
        command_target = ordered;
        set_target({}, owner, registry, L);
        if (need_prep && ordered)
            call_weapon_callback(L, lua_table_ref, "OnGotTarget",
                                 owner.blueprint_id(), label);
        target_check_countdown = ordered                  ? 0
                                 : auto_initiate_attack ? 2
                                                          : look_interval();
    }
    if (--target_check_countdown > 0) return;
    target_check_countdown = look_interval();

    // A unit that has to unpack does not look while it is Moving, which it is not on a patrol
    // or an attack-move (exe 0x005df8b2).
    if (owner.need_unpack() &&
        (owner.has_move_task() || owner.has_unit_state("WaitingForTransport") ||
         owner.has_unit_state("TransportLoading")))
        return;
    // From another place it may hit what it has given up (0x005df962).
    if (owner.has_moved()) given_up.clear();
    if (owner.is_being_built() || !enabled) return;

    // Two fields tie a weapon to the unit's first one.
    const Weapon* primary = owner.get_weapon(0);
    if (primary && primary != this) {
        const Entity* theirs =
            primary->live_target(registry);
        if (theirs && stop_on_primary_busy &&
            primary->is_valid_target(*theirs, L)) {
            set_target({}, owner, registry, L);
            return;
        }
        if (theirs && prefers_primary_target && is_valid_target(*theirs, L) &&
            range_status(owner, theirs->position()) == RangeStatus::InRange) {
            set_target(theirs->entity_id(), owner, registry, L);
            return;
        }
    }

    const Entity* order = ordered.entity ? registry.find(ordered.entity) : nullptr;
    if (order && (order->destroyed() || (order->is_unit() && order->is_killed())))
        order = nullptr;
    // A decoy too, and also once it is known to be false: of a blip that is ordered the
    // exe asks for detection of any kind (bits 0x1f, 0x005df701), and the bit for a false
    // one, 0x20, is not among them.
    const bool may_shoot_it = order ? is_valid_target(*order, L)
                                    : ordered.place && is_valid_ground(*ordered.place, terrain);
    // A place has had enough after AttackGroundTries shots, if another order
    // waits; the unit's Attack order ends on the same count (exe 0x005dfb93).
    const bool enough = ordered.place && target() == ordered &&
                        shots_at_target >= attack_ground_tries && orders.size() > 1;
    bool on_order = false;
    if (may_shoot_it && !enough && !(order && is_wanted_alive(owner, *order, registry)) &&
        (owner.is_air_unit() ||
         range_status(owner, order ? order->position() : *ordered.place) ==
             RangeStatus::InRange)) {
        set_target(ordered, owner, registry, L);
        on_order = true;
    }
    // While the unit attacks this is asked every tick.
    if (attacking && ((auto_initiate_attack && !is_idle(owner, registry)) ||
                      owner.need_unpack() || on_order)) {
        target_check_countdown = 1;
        return;
    }

    if (!always_recheck_target) {
        const Entity* t = live_target(registry);
        if (t && range_status(owner, t->position()) == RangeStatus::InRange &&
            is_valid_target(*t, L) && !is_wanted_alive(owner, *t, registry))
            return;
        if (target_ground && is_valid_ground(target_ground_position, terrain) &&
            range_status(owner, target_ground_position) == RangeStatus::InRange)
            return;
    }
    if (owner.fire_state() == 1) {
        set_target({}, owner, registry, L);
        return;
    }

    if (target_kind == TargetKind::Projectile) {
        const u32 id = pick_projectile(owner, registry, L, sim);
        if (id != 0 || !(order || ordered.place)) set_target(id, owner, registry, L);
        return;
    }

    // Cargo shoots at what its transport is ordered to attack (0x005de3b0).
    u32 pick = 0;
    if (const auto* carrier = registry.find(owner.parent_entity_id());
        carrier && carrier->is_unit()) {
        const auto& theirs = static_cast<const Unit*>(carrier)->command_queue();
        if (!theirs.empty() && theirs.front().type == CommandType::Attack) {
            const auto* t = registry.find(theirs.front().target_id);
            if (t && !t->destroyed() && is_valid_target(*t, L) &&
                range_status(owner, t->position()) == RangeStatus::InRange)
                pick = t->entity_id();
        }
    }
    const bool own_choice = pick == 0;
    if (own_choice)
        pick = pick_unit(owner, registry, L, terrain, sim);
    const bool chases =
        own_choice && pick != 0 && auto_initiate_attack && is_idle(owner, registry);
    // With nothing better it follows the ordered target while the unit closes in.
    set_target(pick == 0 && may_shoot_it ? ordered : WeaponTarget(pick), owner,
               registry, L);
    // The unit has nothing to do, and here is an enemy: it is given the order to
    // attack it (0x005dfeb9), and at the enemy itself (0x005dfee5), not at a blip as a
    // player's: it goes on when nobody sees or hears that any more, till it is dead.
    // Nothing calls it back, and it goes home as little as after any other order; only
    // holding fire keeps it from going. In the shipped blueprints it is armed aircraft
    // that do this.
    if (!chases || !sim) return;
    UnitCommand attack;
    attack.type = CommandType::Attack;
    attack.target_id = pick;
    if (const auto* enemy = registry.find(pick)) attack.target_pos = enemy->position();
    attack.command_id = sim->next_command_id();
    attack.source = "chase";
    sim->carry_out({owner.entity_id()}, attack, /*clear_existing=*/true);
}

static bool is_within(const Unit& owner, const Vector3& at, f32 radius) {
    const f32 dx = at.x - owner.position().x, dz = at.z - owner.position().z;
    return dx * dx + dz * dz <= radius * radius;
}

/// Exe 0x005de4e0. The first of the weapon's TargetPriorities that names a target decides, and
/// what none of them names is never taken. Among equals the present target stays; after that a
/// turret or a gun slaved to the body takes what lies nearest to where it points, and any other
/// weapon what is nearest. A target out of range counts four times as far. One of a worse range
/// status than the best so far is passed over, but a better status does not outweigh the
/// priorities, so the order of the candidates matters. A target nobody has looked at comes
/// last.
u32 Weapon::pick_unit(const Unit& owner, const EntityRegistry& registry,
                      lua_State* L, const map::Terrain* terrain,
                      const SimState* sim, const Scan* scan) {
    PROFILE_ZONE("Sim::weapon_search");
    constexpr i32 kNoPlace = 9999;
    terrain_blocked_candidates = 0;
    const Vector3& at = owner.position();
    const i32 bone = aim_bone();
    const Vector3 forward =
        bone >= 0 ? entity_bone_world_axis(owner, bone, 2)
                  : quat_rotate(owner.orientation(), {0.0f, 0.0f, 1.0f});
    const bool by_bearing = !scan && (turreted || slaved_to_body);
    const bool can_turn =
        owner.is_mobile() && (auto_initiate_attack || slaved_to_body);

    u32 best = 0;
    auto best_status = RangeStatus::TooFar;
    i32 best_place = kNoPlace;
    f32 best_score = std::numeric_limits<f32>::infinity();
    // OSC_TARGETSCAN logs each candidate and why it was refused.
    static const bool target_scan = std::getenv("OSC_TARGETSCAN") != nullptr;

    // Not among the units alone: a decoy is none.
    i32 asked_about = -1; // the army, and whether it is an enemy
    bool enemy = false;
    const auto near = registry.find_in_radius(
        at.x, at.z, scan ? scan->radius : sweep_radius(), EntityRegistry::Among::UnitsAndDecoys,
        [&](const Entity& e) {
            if (e.army() != asked_about) {
                asked_about = e.army();
                enemy = is_automatic_target(owner, e, sim);
            }
            if (!enemy) return false;
            const Unit* const of = taken_for(e);
            return of && !of->is_killed() && priority_place(*of, L) >= 0;
        });
    for (const auto& [id, e] : near) {
        const auto& unit = *taken_for(*e);
        const i32 place = priority_place(unit, L);
        if (place > best_place) continue;
        if (std::any_of(given_up.begin(), given_up.end(), // (0x005de774)
                        [&, id = id](const GivenUp& g) { return g.target == id; }))
            continue;

        const Vector3& there = e->position();
        const Vector3 back{at.x - there.x, at.y - there.y, at.z - there.z};
        f32 score = back.x * back.x + back.z * back.z;
        if (by_bearing) {
            const f32 length =
                std::sqrt(back.x * back.x + back.y * back.y + back.z * back.z);
            const f32 inverse = length > 0 ? 1.0f / length : 0.0f;
            score = (back.x * forward.x + back.y * forward.y +
                     back.z * forward.z) * inverse;
        }
        const bool present = id == target_entity_id;
        const auto better = [&](i32 counts, f32 counted) {
            return counts < best_place ||
                   (target_entity_id == 0
                        ? counted < best_score
                        : best != target_entity_id && (counted < best_score || present));
        };
        // What follows only makes a candidate worse, and costs more the further down it stands.
        // Most of those that are near are no better even so.
        if (!target_scan && !better(place, score)) continue;
        const RangeStatus status = range_status(owner, there);
        const f32 counted = status == RangeStatus::InRange || auto_initiate_attack ? score
                            : by_bearing                                           ? score + 4.0f
                                                                                   : score * 4.0f;
        if (!target_scan && !better(place, counted)) continue;
        if (scan && scan->within && !collision_box_in(*e, *scan->within)) continue;
        // Decoys are found with their unit (Moho 0x1028c471).
        if (e->is_decoy() && !is_within(owner, unit.position(), owner.lookout(L))) continue;

        const char* refused = nullptr;
        const bool airborne = unit.layer() == "Air";
        if ((status == RangeStatus::TooClose || status == RangeStatus::OutOfArc) && !can_turn)
            refused = "too close or beside";
        else if (owner.need_unpack() && status != RangeStatus::InRange)
            refused = "would have to unpack";
        else if (best != 0 && status > best_status)
            refused = "out of range";
        // Of the enemy's units it finds only those its army knows of: detected
        // in any way, or a building it has seen (exe 0x005de657). An order is
        // not held to this, nor to the next three (0x005de711, 0x005de71e,
        // 0x005de7be), nor is a shot that is already being fired.
        else if (sim && (owner.army() < 0 ||
                         !sim->knows_of(*e, static_cast<u32>(owner.army()))))
            refused = "not known";
        else if (unit.has_category(kBenign)) refused = "benign";
        else if (airborne && (unit.is_loaded() || unit.parent_entity_id() != 0))
            refused = "cargo";
        else if (unit.do_not_target()) refused = "do not target";
        else if (!airborne && sim && sim->has_playable_rect() &&
                 (there.x < sim->playable_x0() || there.x > sim->playable_x1() ||
                  there.z < sim->playable_z0() || there.z > sim->playable_z1()))
            refused = "outside the map";
        else if (!is_valid_target(*e, L)) refused = "not valid";
        else if (is_wanted_alive(owner, *e, registry)) refused = "wanted alive";
        if (refused && !target_scan) continue;

        const i32 counts = seen_ever(sim, owner.army(), *e) ? place : kNoPlace;
        const bool takes = better(counts, counted);
        // Is the ground in the way? Retail asks before it compares (0x101c5058); a
        // walk over the ground costs more than all the rest here together, and for
        // one that is no better than the best so far the answer changes nothing.
        if (!refused && (takes || target_scan) && terrain &&
            ai_test_for_terrain_blockage(owner, there, ballistic_arc, *terrain)) {
            refused = "terrain";
            if (takes) ++terrain_blocked_candidates;
        }
        if (target_scan)
            spdlog::info("[targetscan] {}/{} -> #{} {} army={} at "
                         "({:.1f},{:.1f},{:.1f}) place={} status={} score={:.2f} {}",
                         owner.blueprint_id(), label, id, e->blueprint_id(),
                         e->army(), there.x, there.y, there.z, place,
                         static_cast<int>(status), score,
                         refused ? refused : "eligible");
        if (refused || !takes) continue;
        best = id;
        best_status = status;
        best_place = counts;
        best_score = counted;
    }
    return best;
}

/// How many units have this missile as their target. The one that asks counts
/// too, as in retail, so only AlwaysRecheckTarget = false keeps a target whose
/// cap is one.
static i32 shooters_of(const Projectile& missile,
                       const EntityRegistry& registry) {
    i32 count = 0;
    for (u32 id : missile.shooters) {
        const auto* e = registry.find(id);
        if (!e || !e->is_unit() || e->destroyed() || e->is_killed()) continue;
        for (const auto& weapon : static_cast<const Unit*>(e)->weapons()) {
            if (weapon->target_entity_id != missile.entity_id()) continue;
            ++count;
            break;
        }
    }
    return count;
}

/// The nearest enemy missile in range that few enough units shoot at (exe
/// 0x005dead0).
u32 Weapon::pick_projectile(const Unit& owner, EntityRegistry& registry,
                            lua_State* L, const SimState* sim) const {
    if (!has_ammo(owner) || owner.busy()) return 0;
    PROFILE_ZONE("Sim::weapon_search");
    const Vector3& at = owner.position();
    u32 best = 0;
    f32 nearest = std::numeric_limits<f32>::infinity();
    const auto near = registry.find_in_radius(
        at.x, at.z, sweep_radius(), EntityRegistry::Among::Others, [&](const Entity& e) {
            return e.is_projectile() && !e.do_not_target() && is_automatic_target(owner, e, sim);
        });
    for (const auto& [id, e] : near) {
        const Vector3& there = e->position();
        const f32 dx = there.x - at.x, dz = there.z - at.z;
        const f32 distance = dx * dx + dz * dz;
        // The kinds that it may shoot at cost the most to ask.
        if (distance >= nearest || range_status(owner, there) != RangeStatus::InRange ||
            !is_valid_target(*e, L))
            continue;
        const auto& missile = static_cast<const Projectile&>(*e);
        if (shooters_of(missile, registry) >= missile.desired_shooter_cap)
            continue; // 0x005ded23
        nearest = distance;
        best = id;
    }
    // From here on the unit counts as one that shoots at it.
    if (auto* chosen = static_cast<Projectile*>(best ? registry.find(best) : nullptr)) {
        auto& shooters = chosen->shooters;
        if (std::find(shooters.begin(), shooters.end(), owner.entity_id()) ==
            shooters.end())
            shooters.push_back(owner.entity_id());
    }
    return best;
}

/// The one way a weapon gets a target or loses it (exe 0x006dc9b0), be it an
/// entity or a place. The scripts hear when it goes from none to some and back; a
/// change of target is silent.
void Weapon::set_target(const WeaponTarget& next, const Unit& owner,
                        EntityRegistry& registry, lua_State* L) {
    if (next == target()) return;
    const bool had = static_cast<bool>(target());
    if (had && !next)
        call_weapon_callback(L, lua_table_ref, "OnLostTarget",
                             owner.blueprint_id(), label);

    // Drawn when it takes the target and not for each shot (Moho 0x1028a5b0), from the
    // simulation's random numbers. A weapon for targets above or below the water draws among
    // the bones on that side (0x102b1d5c).
    target_entity_id = next.entity;
    if (next && CombatTally::on()) CombatTally::instance().got_target(*this, owner);
    pick_aim_bone(registry);
    // What it has given up it looks at again after ten changes (0x006de370).
    if (next)
        std::erase_if(given_up, [&](GivenUp& g) {
            const auto* e = registry.find(g.target);
            return --g.changes <= 0 || !e || e->destroyed() ||
                   (e->is_unit() && static_cast<const Unit*>(e)->has_moved());
        });
    misses = 0;
    target_ground = next.place.has_value();
    target_ground_position = next.place.value_or(Vector3{});
    shots_at_target = 0;

    if (!had && next)
        call_weapon_callback(L, lua_table_ref, "OnGotTarget",
                             owner.blueprint_id(), label);
}

void Weapon::pick_aim_bone(EntityRegistry& registry) {
    aim_bone_index = -1;
    const auto* t = target_entity_id ? registry.find(target_entity_id) : nullptr;
    if (!t || !t->is_unit()) return;
    const auto& unit = static_cast<const Unit&>(*t);
    const auto points = target_points(unit);
    if (!unit.target_bones().empty() && !points.empty())
        aim_bone_index = points[registry.sim_random().below(static_cast<u32>(points.size()))];
}

/// The impact as the weapon hears it (exe 0x006313d0, 0x006a4b14, a beam 0x00679dcf): what
/// hangs on the target counts for the target.
Weapon::ShotEnd Weapon::end_of_shot(u32 target, const Entity* struck) {
    if (!struck) return ShotEnd::Missed;
    if (struck->entity_id() == target || struck->parent_entity_id() == target) return ShotEnd::Hit;
    return struck->is_shield() || struck->is_projectile() ? ShotEnd::Stopped : ShotEnd::Missed;
}

/// While neither side stirs, a miss makes it aim at another spot, and after more than ten in a
/// row it gives the target up (exe 0x005e02c0, 0x005e0100).
void Weapon::hear_of_shot(ShotEnd end, const Unit& owner, EntityRegistry& registry, lua_State* L) {
    if (!retarget_on_miss) return;
    if (end != ShotEnd::Missed) {
        misses = 0;
        return;
    }
    const auto* t = live_target(registry);
    const auto* unit = t && t->is_unit() ? static_cast<const Unit*>(t) : nullptr;
    if (!unit || owner.has_moved() || unit->has_moved() || unit->layer() == "Air") return;
    ++misses;
    // A gun without a turret on what can move is to close in instead (0x005e01b6). Ours
    // does not.
    const bool fixed = !aim_manip && owner.is_mobile();
    if (misses <= (fixed ? 5 : 10)) return pick_aim_bone(registry);
    if (fixed) return;
    const auto known = std::find_if(given_up.begin(), given_up.end(),
                                    [&](const GivenUp& g) { return g.target == t->entity_id(); });
    if (known == given_up.end()) given_up.push_back({t->entity_id(), 10});
    else known->changes = 10;
    set_target({}, owner, registry, L);
}

void Weapon::add_aim_controller(std::string label, AimManipulator* m) {
    if (!m) return;
    aim_controllers.push_back({std::move(label), m});
    if (!aim_manip) {
        aim_manip = m;
        if (fire_control.empty()) fire_control = aim_controllers.back().label;
    }
}

void Weapon::set_fire_control(const std::string& label) {
    for (const auto& ac : aim_controllers) {
        if (ac.label == label) {
            aim_manip = ac.manip;
            fire_control = label;
            return;
        }
    }
    // A name that no controller has: it is kept, but the gate stays with what can be steered.
    fire_control = label;
}

void Weapon::forget_aim_controller(const AimManipulator* m) {
    if (!m) return;
    aim_controllers.erase(
        std::remove_if(aim_controllers.begin(), aim_controllers.end(),
                       [m](const AimController& ac) { return ac.manip == m; }),
        aim_controllers.end());
    if (aim_manip == m) {
        aim_manip = nullptr;
        // Another barrel, if there is one left.
        for (const auto& ac : aim_controllers) {
            if (ac.manip) { aim_manip = ac.manip; fire_control = ac.label; break; }
        }
    }
}

bool Weapon::solves_ballistic_arc(lua_State* L) {
    if (arc_cache_valid && arc_cache_key == projectile_bp_id)
        return arc_cache_value;
    arc_cache_key = projectile_bp_id;
    arc_cache_valid = true;
    if (projectile_bp_id.empty() || !L) {
        arc_cache_value = false;
        return false;
    }
    const ProjectilePhysics phys = read_projectile_physics(L, projectile_bp_id);
    arc_cache_value = !phys.track_target && phys.use_gravity;
    return arc_cache_value;
}

Vector3 Weapon::compute_aim_point_unled(const Entity& target,
                                        const EntityRegistry& registry) const {
    // The bone, or the middle.
    Vector3 aim_at = vanilla_bone_aim_point(target, aim_bone_index);

    // One tick of the target's motion is added, as in retail (exe 0x00638280). In FAF only if
    // the target has not moved yet in this tick (Aim.hook). Velocities are in ogrids a tick.
    const bool stale = target.last_update_tick() != registry.current_tick();
    if (!faf_aim_velocity_lead_conditional() || stale) {
        const Vector3 tv = Unit::tick_velocity_of(target);
        aim_at.x += tv.x;
        aim_at.y += tv.y;
        aim_at.z += tv.z;
    }
    return aim_at;
}

Vector3 Weapon::compute_aim_point(const Entity& target,
                                  const EntityRegistry& registry,
                                  const Vector3& from, const Vector3& forward,
                                  f32 speed, lua_State* L) const {
    Vector3 aim_at = compute_aim_point_unled(target, registry);

    // LeadTarget (Moho 0x1021b692): aim where the target will be. For what homes reckoned with
    // its own MaxSpeed, for what falls by its flight time in rounds, and for the rest at the
    // launch speed. Per second, hence the 10.
    if (lead_target) {
        const Vector3 tv = Unit::tick_velocity_of(target);
        const Vector3 sv{tv.x * 10.0f, tv.y * 10.0f, tv.z * 10.0f};
        const ProjectilePhysics phys = read_projectile_physics(L, projectile_bp_id);
        const Vector3 before = aim_at;
        const char* which = "closed";
        if (!projectile_bp_id.empty() && phys.track_target) {
            aim_at = lead_intercept_closed_form(from, aim_at, sv,
                                                phys.max_speed > 0
                                                    ? phys.max_speed
                                                    : speed);
            which = "closed/track";
        } else if (!projectile_bp_id.empty() && phys.use_gravity) {
            aim_at = lead_intercept_ballistic(from, forward, aim_at, sv, speed);
            which = "ballistic";
        } else {
            aim_at = lead_intercept_closed_form(from, aim_at, sv, speed);
        }
        // OSC_LEAD logs the lead and what it came from.
        static const bool lead_trace = std::getenv("OSC_LEAD") != nullptr;
        if (lead_trace) {
            const f32 dx = before.x - from.x, dy = before.y - from.y,
                      dz = before.z - from.z;
            const f32 dist = std::sqrt(dx * dx + dy * dy + dz * dz);
            const f32 lx = aim_at.x - before.x, lz = aim_at.z - before.z;
            const f32 lead = std::sqrt(lx * lx + lz * lz);
            const f32 svl = std::sqrt(sv.x * sv.x + sv.z * sv.z);
            spdlog::info("LEAD '{}' {} from=({:.2f},{:.2f},{:.2f}) "
                         "to=({:.2f},{:.2f},{:.2f}) dist={:.2f} speed={:.1f} "
                         "|sv|={:.2f} lead={:.3f} (=t {:.3f}s) "
                         "naive_t={:.3f}s", label, which, from.x, from.y, from.z,
                         before.x, before.y, before.z, dist, speed, svl, lead,
                         svl > 1e-3f ? lead / svl : 0.0f,
                         speed > 0 ? dist / speed : 0.0f);
        }
    }
    return aim_at;
}

Projectile* Weapon::spawn_projectile(Unit& owner, EntityRegistry& registry,
                                     lua_State* L,
                                     i32 bone) {
    // This must not refuse: the scripts take a projectile for granted, and the target may have
    // died since OnFire. It is fired at the last place known then.
    auto* target = registry.find(target_entity_id);
    const bool target_live =
        target && !target->destroyed() && !target->do_not_target() &&
        !(fire_target_layer_caps != 0xFF && target->is_unit() &&
          !(layer_to_bit(static_cast<Unit*>(target)->layer()) &
            fire_target_layer_caps));
    // Place and direction of the muzzle come from the same pose, or the shell would leave where
    // the barrel is not pointing. Before the aim point, because the lead is reckoned from the
    // muzzle. The turret aims at the same point.
    i32 muzzle_bone = bone;
    if (muzzle_bone < 0 && !muzzle_bone_name.empty() && owner.bone_data())
        muzzle_bone = owner.bone_data()->find_bone(muzzle_bone_name);
    const bool muzzle_resolved = muzzle_bone >= 0;
    Vector3 spawn_pos = muzzle_resolved
                            ? entity_bone_world_position(owner, muzzle_bone)
                            : owner.position();
    if (!std::isfinite(spawn_pos.x + spawn_pos.y + spawn_pos.z)) {
        // A shot has to begin somewhere. The one case that is refused here.
        static std::set<std::string> told;
        if (told.insert(owner.blueprint_id() + "/" + label).second)
            spdlog::error("[weapon] #{} '{}' of army {} does not fire its '{}': the "
                          "muzzle '{}' (bone {}) is at ({}, {}, {}). {}",
                          owner.entity_id(), owner.blueprint_id(), owner.army(), label,
                          muzzle_bone_name, muzzle_bone, spawn_pos.x, spawn_pos.y,
                          spawn_pos.z, owner.activity());
        return nullptr;
    }
    // OSC_MUZZLE_CLEARANCE logs how high the muzzle is over the ground.
    static const bool muzzle_clearance = std::getenv("OSC_MUZZLE_CLEARANCE") != nullptr;
    if (muzzle_clearance) {
        map::Terrain* terrain = nullptr;
        lua_pushstring(L, "osc_sim_state");
        lua_rawget(L, LUA_REGISTRYINDEX);
        auto* sim = static_cast<SimState*>(lua_touserdata(L, -1));
        lua_pop(L, 1);
        if (sim) terrain = sim->terrain();
        const f32 ground =
            terrain ? terrain->get_terrain_height(spawn_pos.x, spawn_pos.z)
                    : 0.0f;
        spdlog::info("MUZZLECLEAR {} '{}' bone='{}' resolved={} "
                     "ownerY={:.3f} muzzle=({:.3f},{:.3f},{:.3f}) "
                     "groundBeneathMuzzle={:.3f} clearance={:.3f} "
                     "ownerHeading={:.2f}",
                     owner.blueprint_id(), label, muzzle_bone_name,
                     muzzle_resolved ? 1 : 0, owner.position().y, spawn_pos.x,
                     spawn_pos.y, spawn_pos.z, ground,
                     spawn_pos.y - ground, owner.heading());
    }

    // A turret has reckoned where the shot goes (exe 0x006dd090). Without one that is done here, for
    // what leaves along a barrel nobody turns, and for what only an order fires.
    const bool by_turret = turreted && aim_manip && !manual_fire;
    if (!by_turret && target_live) {
        const Vector3 forward = entity_bone_world_axis(owner, muzzle_bone, 2);
        const f32 aim_speed = reduced_speed(spawn_pos, compute_aim_point_unled(*target, registry));
        last_aim_position = compute_aim_point(*target, registry, spawn_pos, forward, aim_speed, L);
        last_aim_tick = registry.current_tick();
        has_aimed = true;
        if (AaStats::instance().enabled() && target->is_unit())
            observe_aim(static_cast<const Unit&>(*target), registry, spawn_pos, forward, aim_speed, L);
    } else if (!by_turret && target_ground) {
        last_aim_position = target_ground_position;
        last_aim_tick = registry.current_tick();
        has_aimed = true;
    }
    const Vector3 aim_at = last_aim_position;
    // OSC_LAUNCHDIR logs the angle between the muzzle bone and the way of the shot.
    static const bool dir_census = std::getenv("OSC_LAUNCHDIR") != nullptr;
    if (dir_census) {
        const i32 bi = muzzle_bone;
        const Vector3 bx = entity_bone_world_axis(owner, bi, 0);
        const Vector3 by = entity_bone_world_axis(owner, bi, 1);
        const Vector3 bz = entity_bone_world_axis(owner, bi, 2);
        const f32 sx = aim_at.x - spawn_pos.x, sy = aim_at.y - spawn_pos.y,
                  sz = aim_at.z - spawn_pos.z;
        const f32 sl = std::sqrt(sx * sx + sy * sy + sz * sz);
        const Vector3 sol = sl > 1e-4f ? Vector3{sx / sl, sy / sl, sz / sl}
                                       : Vector3{0, 0, 1};
        auto ang = [&](const Vector3& v) {
            const f32 d = std::clamp(v.x * sol.x + v.y * sol.y + v.z * sol.z,
                                     -1.0f, 1.0f);
            return maths::acos(d) * 180.0f / 3.14159265f;
        };
        Vector3 bind = owner.position();
        if (bi >= 0 && owner.bone_data()) {
            auto r = quat_rotate(owner.orientation(),
                                 owner.bone_data()->bone_offset(bi));
            bind.x += r.x; bind.y += r.y; bind.z += r.z;
        }
        spdlog::info("LAUNCHDIR {} '{}' bone='{}' idx={} aimManip={} "
                     "turreted={} "
                     "solution=({:.3f},{:.3f},{:.3f}) "
                     "boneX=({:.3f},{:.3f},{:.3f})|{:.1f} "
                     "boneY=({:.3f},{:.3f},{:.3f})|{:.1f} "
                     "boneZ=({:.3f},{:.3f},{:.3f})|{:.1f} "
                     "spawnBind=({:.2f},{:.2f},{:.2f}) "
                     "spawnPosed=({:.2f},{:.2f},{:.2f})",
                     owner.blueprint_id(), label, muzzle_bone_name, bi,
                     aim_manip ? 1 : 0, turreted ? 1 : 0, sol.x, sol.y, sol.z,
                     bx.x, bx.y, bx.z, ang(bx), by.x, by.y, by.z, ang(by),
                     bz.x, bz.y, bz.z, ang(bz), bind.x, bind.y, bind.z,
                     spawn_pos.x, spawn_pos.y, spawn_pos.z);
    }
    static const bool proj_trace = std::getenv("OSC_PROJ_TRACE") != nullptr;
    if (proj_trace) {
        spdlog::info("PROJTGT {} '{}' weaponTarget={} live={} bombDrop={}",
                     owner.blueprint_id(), label, target_entity_id,
                     target_live ? 1 : 0, need_compute_bomb_drop ? 1 : 0);
        spdlog::info("PROJSPAWN {} '{}' muzzle='{}' resolved={} owner=({:.2f},"
                     "{:.2f},{:.2f}) spawn=({:.2f},{:.2f},{:.2f}) aim=({:.2f},"
                     "{:.2f},{:.2f})",
                     owner.blueprint_id(), label, muzzle_bone_name,
                     muzzle_resolved ? 1 : 0, owner.position().x,
                     owner.position().y, owner.position().z, spawn_pos.x,
                     spawn_pos.y, spawn_pos.z, aim_at.x, aim_at.y, aim_at.z);
    }

    // Before the speed, because the arc depends on it.
    // Without a projectile blueprint it hits at once (Moho 0x102b2353): it is still made, since
    // the script puts the damage in, but it does not fly. No shipped weapon comes here by
    // firing.
    const bool instahit = projectile_bp_id.empty();
    if (instahit) {
        static std::set<std::string> warned;
        const std::string key = owner.blueprint_id() + "/" + label;
        if (warned.insert(key).second) {
            spdlog::warn("[weapon] {} '{}' (Damage={}) has no ProjectileId and "
                         "created a projectile: it hits at once.",
                         owner.blueprint_id(), label, damage);
        }
    }

    const ProjectilePhysics phys = read_projectile_physics(L, projectile_bp_id);
    if (proj_trace) {
        spdlog::info("PROJPHYS {} proj={} useGravity={} track={} collideSurf={} "
                     "lifetime={:.1f} maxSpeed={:.1f} accel={:.1f} arc={}",
                     owner.blueprint_id(), projectile_bp_id,
                     phys.use_gravity ? 1 : 0, phys.track_target ? 1 : 0,
                     phys.collide_surface ? 1 : 0, phys.lifetime,
                     phys.max_speed, phys.acceleration,
                     high_ballistic_arc() ? "High" : "None/Low");
        lua_pushstring(L, "__blueprints");
        lua_rawget(L, LUA_GLOBALSINDEX);
        if (lua_istable(L, -1)) {
            lua_pushstring(L, projectile_bp_id.c_str());
            lua_rawget(L, -2);
            if (lua_istable(L, -1)) {
                lua_pushstring(L, "Physics");
                lua_gettable(L, -2);
                if (lua_istable(L, -1)) {
                    std::string keys;
                    const int t = lua_gettop(L);
                    lua_pushnil(L);
                    while (lua_next(L, t) != 0) {
                        if (lua_type(L, -2) == LUA_TSTRING) {
                            keys += lua_tostring(L, -2);
                            keys += "=";
                            keys += lua_tostring(L, -1) ? lua_tostring(L, -1) : "?";
                            keys += " ";
                        }
                        lua_pop(L, 1);
                    }
                    spdlog::info("PROJKEYS {} [{}]", projectile_bp_id, keys);
                }
                lua_pop(L, 1);
            }
            lua_pop(L, 1);
        }
        lua_pop(L, 1);
    }

    // The weapon's speed counts if it has one, else the projectile's (Moho 0x102b26e5). The arc
    // is worked out for the stated speed; what chance adds comes at the end.
    const f32 stated_speed = muzzle_velocity != 0.0f ? muzzle_velocity
                                                     : phys.initial_speed;
    f32 launch_speed = stated_speed > 0 ? stated_speed : 1.0f;

    f32 dx = aim_at.x - spawn_pos.x;
    f32 dz = aim_at.z - spawn_pos.z;
    f32 dist = std::sqrt(dx * dx + dz * dz);
    if (dist < 0.001f) dist = 0.001f;

    // By the distance to where the target stands, not to where it is led (0x006dd30f).
    const f32 reduce_dist = muzzle_velocity_reduce_distance;
    f32 drop_off = 1.0f;
    if (reduce_dist > 0) {
        const Vector3 at = target_live
                               ? vanilla_bone_aim_point(*target, aim_bone_index)
                               : aim_at;
        const f32 x = at.x - spawn_pos.x, y = at.y - spawn_pos.y,
                  z = at.z - spawn_pos.z;
        const f32 range = std::sqrt(x * x + y * y + z * z);
        if (range < reduce_dist) drop_off = std::sqrt(range / reduce_dist);
        launch_speed *= drop_off;
    }

    // Straight means with the height, or a shell without gravity would fly over a target that
    // stands lower.
    const f32 dy_aim = aim_at.y - spawn_pos.y;
    const f32 slant = std::sqrt(dist * dist + dy_aim * dy_aim);
    const f32 inv_slant = slant > 0.001f ? 1.0f / slant : 0.0f;
    Vector3 vel;
    vel.x = dx * inv_slant * launch_speed;
    vel.y = dy_aim * inv_slant * launch_speed;
    vel.z = dz * inv_slant * launch_speed;

    // Along the barrel or along the solution? What homes leaves along the barrel, turret or
    // not, as every shot does in the original unless the blueprint asks for the solution (exe
    // 0x006dd04e, 0x006dd082). So does a weapon without a turret, whose muzzle is fixed to the
    // hull, and one whose turret has found no way to a target. Forward is the bone's +Z; in a
    // silo that points straight up, and the missile's script turns it over.
    // Ours: shells from turrets leave along the solution. In the original they leave along the
    // barrel too, with what is left of the traverse, but with that vanilla's guns hit clearly
    // less often here.
    const auto way = by_turret ? way_out_of(muzzle_bone, owner) : std::nullopt;
    const bool solved = by_turret ? way.has_value() : has_aimed;
    const bool bone_launch = muzzle_resolved &&
        (!turreted || !solved || (phys.track_target && !use_firing_solution));
    if (bone_launch) {
        const Vector3 fwd = entity_bone_world_axis(owner, muzzle_bone, 2);
        vel.x = fwd.x * launch_speed;
        vel.y = fwd.y * launch_speed;
        vel.z = fwd.z * launch_speed;
    }

    const bool solve_arc = !by_turret && !bone_launch && !projectile_bp_id.empty() &&
                           !phys.track_target && phys.use_gravity;
    f32 solve_pitch_deg = 0.0f;
    if (!bone_launch && launch_speed > 0.001f && (solve_arc || way)) {
        const Vector3 dir = way ? *way
                                : shot_direction(spawn_pos, aim_at, launch_speed, true, high_ballistic_arc())
                                      .value_or(straight_at(spawn_pos, aim_at));
        solve_pitch_deg = maths::asin(std::clamp(dir.y, -1.0f, 1.0f)) /
                          3.14159265f * 180.0f;
        vel.x = dir.x * launch_speed;
        vel.y = dir.y * launch_speed;
        vel.z = dir.z * launch_speed;
    }

    // In degrees, two draws of a normal distribution (Moho 0x102b2353).
    if (firing_randomness > 0) {
        auto& rng = registry.sim_random();
        constexpr f32 kDegToRad = 3.14159265f / 180.0f;
        const u64 rng_draws0 = rng.draws();
        const f32 yaw_g = rng.gaussian();
        const u64 rng_draws1 = rng.draws();
        const f32 pitch_g = rng.gaussian();
        const f32 yaw = yaw_g * firing_randomness * kDegToRad;
        const f32 pitch = pitch_g * firing_randomness * kDegToRad;

        // About the world's Y and then about the axis across, so the spread is a cone.
        const auto [sy, cy] = maths::sincos(yaw);
        f32 nx = vel.x * cy - vel.z * sy;
        f32 nz = vel.x * sy + vel.z * cy;
        vel.x = nx;
        vel.z = nz;

        const f32 flat = std::sqrt(vel.x * vel.x + vel.z * vel.z);
        if (flat > 1e-5f) {
            const f32 speed = std::sqrt(flat * flat + vel.y * vel.y);
            const f32 elev = maths::atan2(vel.y, flat) + pitch;
            const auto [se, ce] = maths::sincos(elev);
            vel.x = vel.x / flat * speed * ce;
            vel.z = vel.z / flat * speed * ce;
            vel.y = speed * se;
        }

        // OSC_641_TRACE logs the speed of the solution beside that of the projectile.
        static const bool speed_trace = std::getenv("OSC_641_TRACE") != nullptr;
        if (speed_trace) {
            spdlog::info(
                "SPD641 {} '{}' solverSpeed={:.4f} |vel|={:.4f} "
                "mv={:.3f} MVRD={:.1f} dist={:.2f} dropOff={:.2f} "
                "yawG={:.3f} pitchG={:.3f} yawDeg={:.2f} pitchDeg={:.2f} "
                "solvePitchDeg={:.2f} launchPitchDeg={:.2f} "
                "solveArc={} highArc={} rng0={:016x} rng1={:016x} "
                "rng2={:016x}",
                owner.blueprint_id(), label, launch_speed,
                std::sqrt(vel.x * vel.x + vel.y * vel.y + vel.z * vel.z),
                muzzle_velocity, muzzle_velocity_reduce_distance, dist,
                muzzle_velocity_reduce_distance > 0 && dist < muzzle_velocity_reduce_distance
                    ? std::sqrt(dist / muzzle_velocity_reduce_distance)
                    : 1.0f,
                yaw_g, pitch_g, yaw / kDegToRad, pitch / kDegToRad,
                solve_pitch_deg,
                maths::atan2(vel.y, std::sqrt(vel.x * vel.x + vel.z * vel.z)) /
                    kDegToRad,
                solve_arc ? 1 : 0, high_ballistic_arc() ? 1 : 0,
                rng_draws0, rng_draws1, rng.draws());
        }
    }

    // What chance adds to the speed comes last (exe 0x006dd37f): the arc is for the stated
    // speed, so a quick shell flies too far and a slow one falls short.
    {
        f32 speed = stated_speed;
        auto& rng = registry.sim_random();
        if (muzzle_velocity != 0.0f) {
            if (muzzle_velocity_random != 0.0f)
                speed = std::max(0.1f, speed + rng.gaussian() * muzzle_velocity_random);
        } else if (phys.initial_speed_range > 0) {
            speed = std::max(0.0f, speed + rng.range(-phys.initial_speed_range,
                                                     phys.initial_speed_range));
        }
        speed *= drop_off;
        const f32 by = launch_speed > 0 ? speed / launch_speed : 0.0f;
        vel = {vel.x * by, vel.y * by, vel.z * by};
        launch_speed = speed;
    }

    auto proj = std::make_unique<Projectile>();
    proj->set_position(spawn_pos);
    proj->set_army(owner.army());
    proj->velocity = vel;
    // It takes over the weapon's target as it is, be that dead by now or none at all (exe
    // 0x006dd274): what homes is then gone at once (Projectile::may_begin).
    proj->target_entity_id = target_entity_id;
    proj->target_position = target_ground ? target_ground_position : aim_at;
    proj->has_target_position = target_ground;
    proj->at_blip = target_entity_id != 0 && target_entity_id == command_target.entity &&
                    !owner.command_queue().empty() && owner.command_queue().front().blip != 0;
    proj->launcher_id = owner.entity_id();
    proj->aim_bone_index = proj->target_entity_id != 0 ? aim_bone_index : -1;
    if (retarget_on_miss && target_entity_id != 0) proj->listening_weapon = weapon_index; // (0x006dd455)
    // Only stored. The scripts do the damage.
    proj->legacy_damage_amount = damage;
    proj->legacy_damage_radius = damage_radius;
    proj->legacy_damage_type = damage_type;
    // The weapon's or the blueprint's lifetime counts; the flight time is for blueprints
    // without one.
    if (proj_trace) {
        const f32 vy = vel.y;
        const f32 vh = std::sqrt(vel.x * vel.x + vel.z * vel.z);
        // For the log: does it live long enough to get there?
        const f32 t_arc = phys.use_gravity && vy > 0 ? 2.0f * vy / 4.9f : 0.0f;
        const f32 t_horiz = vh > 0.01f ? dist / vh : 0.0f;
        spdlog::info("PROJFLIGHT {} dist={:.0f} launchSpeed={:.1f} "
                     "vy={:.1f} vh={:.1f} tArc={:.1f}s tHoriz={:.1f}s "
                     "lifetime={:.1f}s(stated={}) speedStated={} -> {}",
                     projectile_bp_id, dist, launch_speed, vy, vh,
                     t_arc, t_horiz, projectile_lifetime > 0 ? projectile_lifetime : phys.lifetime,
                     projectile_lifetime > 0 ? "weapon" : (phys.lifetime_stated ? "yes" : "NO-default"),
                     phys.initial_speed_stated ? "yes" : "no",
                     (std::max(t_arc, t_horiz) > (projectile_lifetime > 0 ? projectile_lifetime : phys.lifetime))
                         ? "EXPIRES IN FLIGHT" : "lands");
    }
    if (projectile_lifetime > 0) {
        // The weapon's own counts first: the projectile's 15 seconds are too short for a long
        // range.
        proj->set_lifetime(projectile_lifetime, registry.current_tick());
    } else if (phys.lifetime > 0) {
        proj->set_lifetime(phys.lifetime, registry.current_tick());
    } else {
        proj->set_lifetime(
            need_compute_bomb_drop ? 10.0f  // generous for high-altitude drops
                                   : (dist / std::max(1.0f, launch_speed)) + 2.0f,
            registry.current_tick());
    }

    if (!projectile_bp_id.empty()) {
        proj->set_blueprint_id(projectile_bp_id);
    }
    proj->instant_impact = instahit;

    // The lifetime was settled above.
    write_physics(*proj, phys, registry);

    // From here on proj->velocity counts, not `vel`.
    const bool inherited =
        apply_realistic_ordnance(*proj, phys, registry,
                                 proj->has_target(registry) ? target : nullptr,
                                 target_ground ? std::optional(target_ground_position)
                                               : std::nullopt,
                                 aim_bone_index);
    if (inherited && muzzle_velocity != 0.0f) {
        // Of a launcher that stands there is nothing to scale (exe 0x00452b92).
        auto& v = proj->velocity;
        const f32 now = std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z);
        const f32 by = now > 1e-6f ? launch_speed / now : 0.0f;
        v = {v.x * by, v.y * by, v.z * by};
    }

    // It lies the way it flies, height included. One that starts without a speed lies as its
    // muzzle does, and so does one that has its launcher's speed (exe 0x006a200a).
    if (vel.x * vel.x + vel.y * vel.y + vel.z * vel.z > 1e-8f) {
        proj->set_orientation(orientation_facing(vel));
    } else if (bone_launch) {
        proj->set_orientation(
            orientation_facing(entity_bone_world_axis(owner, muzzle_bone, 2)));
    } else {
        proj->set_orientation(
            orientation_facing(Vector3{aim_at.x - spawn_pos.x,
                                       aim_at.y - spawn_pos.y,
                                       aim_at.z - spawn_pos.z}));
    }

    u32 proj_id = registry.register_entity(std::move(proj));
    if (CombatTally::on()) CombatTally::instance().shot(proj_id, *this, owner, target);
    auto* proj_ptr = static_cast<Projectile*>(registry.find(proj_id));

    if (L && proj_ptr) {
        lua_newtable(L);
        lua_pushstring(L, "_c_object");
        lua_pushlightuserdata(L, proj_ptr);
        lua_rawset(L, -3);
        lua_pushstring(L, "_entity_id");
        lua_pushnumber(L, proj_id);
        lua_rawset(L, -3);

        // Its script class, as for units: the blueprint's path with _script.lua instead of
        // _proj.bp, where TypeClass names the class.
        bool script_mt = osc::lua::attach_projectile_script_class(
            L, lua_gettop(L), projectile_bp_id);

        lua_pushstring(L, "__osc_proj_mt");
        lua_rawget(L, LUA_REGISTRYINDEX);
        if (script_mt) {
            lua_pop(L, 1);
        } else if (!lua_istable(L, -1)) {
            lua_pop(L, 1);
            lua_newtable(L);
            int mt_idx = lua_gettop(L);
            lua_pushstring(L, "__index");
            lua_pushvalue(L, mt_idx);
            lua_rawset(L, mt_idx);

            lua_pushstring(L, "moho");
            lua_rawget(L, LUA_GLOBALSINDEX);
            if (lua_istable(L, -1)) {
                lua_pushstring(L, "projectile_methods");
                lua_rawget(L, -2);
                if (lua_istable(L, -1)) {
                    int src_idx = lua_gettop(L);
                    lua_pushnil(L);
                    while (lua_next(L, src_idx) != 0) {
                        lua_pushvalue(L, -2);
                        lua_pushvalue(L, -2);
                        lua_rawset(L, mt_idx);
                        lua_pop(L, 1);
                    }
                }
                lua_pop(L, 1); // projectile_methods
            }
            lua_pop(L, 1); // moho

            lua_pushstring(L, "__osc_proj_mt");
            lua_pushvalue(L, mt_idx);
            lua_rawset(L, LUA_REGISTRYINDEX);
            lua_setmetatable(L, -2);
        } else {
            lua_setmetatable(L, -2);
        }

        // What the script finds in self.Data, set before any of its code runs: vision radius
        // and lifetime from the weapon, and the army. The scout shell of UEL0103 reads them
        // without a check, so 0 and not nil.
        lua_pushstring(L, "Data");
        lua_newtable(L);
        lua_pushstring(L, "Radius");
        lua_pushnumber(L, camera_vision_radius);
        lua_rawset(L, -3);
        lua_pushstring(L, "Lifetime");
        lua_pushnumber(L, camera_lifetime);
        lua_rawset(L, -3);
        // 1-based, as everywhere in Lua.
        lua_pushstring(L, "Army");
        lua_pushnumber(L, owner.army() + 1);
        lua_rawset(L, -3);
        lua_rawset(L, -3); // proj_tbl.Data = {...}

        // First, because OnCreate may already ask for it.
        lua_pushvalue(L, -1);
        int ref = luaL_ref(L, LUA_REGISTRYINDEX);
        proj_ptr->set_lua_table_ref(ref);

        if (script_mt)
            osc::lua::run_projectile_class_init(L, lua_gettop(L),
                                                projectile_bp_id);

        lua_pop(L, 1); // the projectile table
    }

    spdlog::debug("Weapon '{}' created projectile #{} at entity #{}",
                  label, proj_id, target_entity_id);
    // The one place where a shot has been made.
    CoverageAudit::instance().record_fire(owner.blueprint_id(), label);
    ++shots_fired;
    // For the statistics of hits: the air or the ground.
    if (AaStats::instance().enabled() && target && !target->destroyed() &&
        target->is_unit()) {
        const auto* tu = static_cast<const Unit*>(target);
        const bool air_target = tu->layer() == "Air";
        const auto& tv = tu->tick_velocity();
        const f32 spd =
            std::sqrt(tv.x * tv.x + tv.y * tv.y + tv.z * tv.z) * 10.0f;
        const Vector3& tp = tu->position();
        f32 dx = tp.x - spawn_pos.x, dz = tp.z - spawn_pos.z;
        const f32 dlen = std::sqrt(dx * dx + dz * dz);
        const f32 vlen = std::sqrt(tv.x * tv.x + tv.z * tv.z);
        f32 approach = 0.0f;
        if (dlen > 1e-3f && vlen > 1e-4f)
            approach = (dx * tv.x + dz * tv.z) / (dlen * vlen);
        // The body that the collision test uses.
        const CollideBox tbox = entity_collide_box(*tu);
        AaStats::instance().record_shot(proj_id, owner.blueprint_id(), label,
                                        spd, dist, approach, spawn_pos, aim_at,
                                        launch_speed, tp, tv,
                                        tu->blueprint_id(), air_target,
                                        std::max(tbox.half.x, tbox.half.z),
                                        phys.use_gravity);
    }
    return proj_ptr;
}

} // namespace osc::sim
