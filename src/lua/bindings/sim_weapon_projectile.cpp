/// Projectiles, weapons and props. All of them inherit Entity.
#include "lua/bindings/moho_internal.hpp"

#include "sim/bone_data.hpp"
#include "sim/combat_tally.hpp"
#include "sim/projectile.hpp"
#include "sim/weapon.hpp"
#include "sim/manipulator.hpp"
#include "sim/unit.hpp"
#include "sim/sim_state.hpp"
#include "sim/entity_registry.hpp"
#include "blueprints/blueprint_store.hpp"
#include "audio/sound_manager.hpp"
#include "lua/moho_bindings.hpp"
#include "lua/lua_state.hpp"
#include "vfs/virtual_file_system.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <set>
#include <string>

namespace osc::lua {

static int proj_GetLauncher(lua_State* L) {
    auto* p = check_projectile(L);
    if (!p || p->launcher_id == 0) { lua_pushnil(L); return 1; }
    auto* sim = get_sim(L);
    if (!sim) { lua_pushnil(L); return 1; }
    auto* launcher = sim->entity_registry().find(p->launcher_id);
    if (!launcher || launcher->lua_table_ref() < 0) {
        lua_pushnil(L);
        return 1;
    }
    lua_rawgeti(L, LUA_REGISTRYINDEX, launcher->lua_table_ref());
    return 1;
}

static int proj_GetCurrentSpeed(lua_State* L) {
    auto* p = check_projectile(L);
    if (!p) { lua_pushnumber(L, 0); return 1; }
    // In ogrids a tick; the scripts multiply by 10.
    f32 speed = std::sqrt(p->velocity.x * p->velocity.x +
                          p->velocity.y * p->velocity.y +
                          p->velocity.z * p->velocity.z);
    lua_pushnumber(L, speed / 10.0f);
    return 1;
}

static int proj_GetVelocity(lua_State* L) {
    auto* p = check_projectile(L);
    if (!p) {
        lua_pushnumber(L, 0);
        lua_pushnumber(L, 0);
        lua_pushnumber(L, 0);
        return 3;
    }
    // In ogrids a tick; the scripts multiply by 10.
    lua_pushnumber(L, p->velocity.x / 10.0f);
    lua_pushnumber(L, p->velocity.y / 10.0f);
    lua_pushnumber(L, p->velocity.z / 10.0f);
    return 3;
}

static int proj_SetVelocity(lua_State* L) {
    auto* p = check_projectile(L);
    if (!p) { lua_pushvalue(L, 1); return 1; }
    const int argc = lua_gettop(L);
    if (argc >= 4 && lua_isnumber(L, 2) && lua_isnumber(L, 3) &&
        lua_isnumber(L, 4)) {
        // With three numbers they are the velocity (exe 0x006a94a0).
        p->velocity.x = static_cast<f32>(lua_tonumber(L, 2));
        p->velocity.y = static_cast<f32>(lua_tonumber(L, 3));
        p->velocity.z = static_cast<f32>(lua_tonumber(L, 4));
    } else if (argc == 2 && lua_isnumber(L, 2)) {
        // With one number: the same direction, at this speed (exe 0x006a94a0). One at rest
        // stays at rest.
        const f32 speed = static_cast<f32>(lua_tonumber(L, 2));
        const f32 len = std::sqrt(p->velocity.x * p->velocity.x +
                                  p->velocity.y * p->velocity.y +
                                  p->velocity.z * p->velocity.z);
        if (len > 1e-6f) {
            const f32 scale = speed / len;
            p->velocity.x *= scale;
            p->velocity.y *= scale;
            p->velocity.z *= scale;
        } else {
            p->velocity = {};
        }
    } else {
        // One speed or three components, as retail has it; the count includes self.
        return luaL_error(L, "SetVelocity takes 1 or 3 numbers, not %d", argc - 1);
    }
    lua_pushvalue(L, 1);
    return 1;
}

static int proj_SetLifetime(lua_State* L) {
    auto* p = check_projectile(L);
    const auto* sim = get_sim(L);
    if (p && sim) p->set_lifetime(static_cast<f32>(luaL_checknumber(L, 2)), sim->tick_count());
    lua_pushvalue(L, 1);
    return 1;
}

// Projectile:SetDamage(amount, radius): both arguments write the same field, a quirk of
// retail's (exe 0x006a8840). Damage is done by the scripts from their own table.
static int proj_SetDamage(lua_State* L) {
    auto* p = check_projectile(L);
    if (!p) return 0;
    if (!lua_isnoneornil(L, 2))
        p->legacy_damage_amount = static_cast<f32>(luaL_checknumber(L, 2));
    if (!lua_isnoneornil(L, 3))
        p->legacy_damage_amount = static_cast<f32>(luaL_checknumber(L, 3));
    return 0;
}

// Projectile:SetVelocityRandomUpVector(): x and z from 0 to 1, y from 0.05 to 1, at the
// blueprint's MaxSpeed (exe 0x006aa800). No shipped script calls it.
static int proj_SetVelocityRandomUpVector(lua_State* L) {
    auto* p = check_projectile(L);
    auto* sim = get_sim(L);
    if (!p || !sim) return 0;

    constexpr f64 kU32Unit = 1.0 / 4294967296.0;
    auto& rng = sim->entity_registry().sim_random();
    Vector3 v{
        static_cast<f32>(static_cast<f64>(rng.next_u32()) * kU32Unit),
        static_cast<f32>(0.05 + static_cast<f64>(rng.next_u32()) *
                                    (0.95 * kU32Unit)),
        static_cast<f32>(static_cast<f64>(rng.next_u32()) * kU32Unit)};
    const f32 len = std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z);
    if (len > 0.0f) {
        const f32 scale = p->max_speed / len;
        p->velocity = {v.x * scale, v.y * scale, v.z * scale};
    } else {
        p->velocity = {};
    }
    return 0;
}

static int proj_SetNewTarget(lua_State* L) {
    auto* p = check_projectile(L);
    if (!p) return 0;
    auto* target = check_entity(L, 2);
    if (target) {
        p->target_entity_id = target->entity_id();
        p->target_position = target->position();
        p->has_target_position = true;
        p->at_blip = false;
        if (auto* sim = get_sim(L))
            p->aim_bone_index = sim::pick_target_point(
                target, sim->entity_registry().sim_random());
    }
    return 0;
}

static int proj_SetNewTargetGround(lua_State* L) {
    auto* p = check_projectile(L);
    if (!p) return 0;
    if (lua_istable(L, 2)) {
        lua_rawgeti(L, 2, 1);
        p->target_position.x = static_cast<f32>(lua_tonumber(L, -1));
        lua_pop(L, 1);
        lua_rawgeti(L, 2, 2);
        p->target_position.y = static_cast<f32>(lua_tonumber(L, -1));
        lua_pop(L, 1);
        lua_rawgeti(L, 2, 3);
        p->target_position.z = static_cast<f32>(lua_tonumber(L, -1));
        p->has_target_position = true;
        lua_pop(L, 1);
        p->target_entity_id = 0; // ground target
    }
    return 0;
}

// SetNewTargetGround with three numbers. Only FAF's patched program has it, and only its
// scripts call it.
static int proj_SetNewTargetGroundXYZ(lua_State* L) {
    auto* p = check_projectile(L);
    if (!p) return 0;
    p->target_position.x = static_cast<f32>(luaL_checknumber(L, 2));
    p->target_position.y = static_cast<f32>(luaL_checknumber(L, 3));
    p->target_position.z = static_cast<f32>(luaL_checknumber(L, 4));
    p->has_target_position = true;
    p->target_entity_id = 0; // ground target
    return 0;
}

static int proj_SetMaxSpeed(lua_State* L) {
    auto* p = check_projectile(L);
    if (p) p->max_speed = static_cast<f32>(luaL_checknumber(L, 2));
    lua_pushvalue(L, 1);
    return 1;
}

static int proj_SetAcceleration(lua_State* L) {
    auto* p = check_projectile(L);
    if (p) p->acceleration = static_cast<f32>(luaL_checknumber(L, 2));
    lua_pushvalue(L, 1);
    return 1;
}

// proj:SetBallisticAcceleration() for gravity (0, -4.9, 0), (y) for (0, y, 0), or (x, y, z).
// Only y is used here, and all shipped scripts pass 0 for the others; anything else is logged.
static int proj_SetBallisticAcceleration(lua_State* L) {
    auto* p = check_projectile(L);
    if (p) {
        const int argc = lua_gettop(L);
        if (argc >= 4 && lua_isnumber(L, 2) && lua_isnumber(L, 3) &&
            lua_isnumber(L, 4)) {
            const f32 ax = static_cast<f32>(lua_tonumber(L, 2));
            const f32 ay = static_cast<f32>(lua_tonumber(L, 3));
            const f32 az = static_cast<f32>(lua_tonumber(L, 4));
            if (ax != 0.0f || az != 0.0f) {
                static bool warned = false;
                if (!warned) {
                    warned = true;
                    spdlog::warn("SetBallisticAcceleration({}, {}, {}): the "
                                 "engine integrates only the Y component; the "
                                 "horizontal acceleration is DROPPED",
                                 ax, ay, az);
                }
            }
            p->ballistic_accel = ay;
        } else {
            p->ballistic_accel = lua_isnumber(L, 2)
                                     ? static_cast<f32>(lua_tonumber(L, 2))
                                     : -4.9f;
        }
    }
    lua_pushvalue(L, 1);
    return 1;
}

// In degrees a second.
static int proj_SetTurnRate(lua_State* L) {
    auto* p = check_projectile(L);
    if (p) p->turn_rate = static_cast<f32>(luaL_checknumber(L, 2));
    lua_pushvalue(L, 1);
    return 1;
}

static int proj_GetCurrentTargetPosition(lua_State* L) {
    auto* p = check_projectile(L);
    if (!p) { lua_pushnil(L); return 1; }
    lua_newtable(L);
    lua_pushnumber(L, 1); lua_pushnumber(L, p->target_position.x); lua_rawset(L, -3);
    lua_pushnumber(L, 2); lua_pushnumber(L, p->target_position.y); lua_rawset(L, -3);
    lua_pushnumber(L, 3); lua_pushnumber(L, p->target_position.z); lua_rawset(L, -3);
    return 1;
}

static int proj_GetCurrentTargetPositionXYZ(lua_State* L) {
    auto* p = check_projectile(L);
    if (!p) { lua_pushnumber(L, 0); lua_pushnumber(L, 0); lua_pushnumber(L, 0); return 3; }
    lua_pushnumber(L, p->target_position.x);
    lua_pushnumber(L, p->target_position.y);
    lua_pushnumber(L, p->target_position.z);
    return 3;
}

/// What it homes on, if it does and that is still a target (exe 0x006a80a9, 0x006a80b8).
static int proj_GetTrackingTarget(lua_State* L) {
    auto* p = check_projectile(L);
    auto* sim = get_sim(L);
    if (!p || !sim || p->target_entity_id == 0 || !p->tracking ||
        !p->has_target(sim->entity_registry())) {
        lua_pushnil(L);
        return 1;
    }
    auto* target = sim->entity_registry().find(p->target_entity_id);
    if (!target || target->lua_table_ref() < 0) { lua_pushnil(L); return 1; }
    lua_rawgeti(L, LUA_REGISTRYINDEX, target->lua_table_ref());
    return 1;
}

/// It gives the projectile back (exe 0x006aa1e0): vanilla's torpedoes go on with it,
/// self:TrackTarget(true):StayUnderwater(true).
static int proj_TrackTarget(lua_State* L) {
    auto* p = check_projectile(L);
    if (p) p->tracking = (lua_toboolean(L, 2) != 0);
    lua_pushvalue(L, 1);
    return 1;
}

static int proj_ChangeMaxZigZag(lua_State* L) {
    auto* p = check_projectile(L);
    if (p) p->max_zig_zag = static_cast<f32>(luaL_checknumber(L, 2));
    return 0;
}

static int proj_ChangeZigZagFrequency(lua_State* L) {
    auto* p = check_projectile(L);
    if (p) p->zig_zag_freq = static_cast<f32>(luaL_checknumber(L, 2));
    return 0;
}

static int proj_GetMaxZigZag(lua_State* L) {
    auto* p = check_projectile(L);
    lua_pushnumber(L, p ? p->max_zig_zag : 0);
    return 1;
}

static int proj_GetZigZagFrequency(lua_State* L) {
    auto* p = check_projectile(L);
    lua_pushnumber(L, p ? p->zig_zag_freq : 0);
    return 1;
}

// A negative height means the blueprint's again.
static int proj_ChangeDetonateAboveHeight(lua_State* L) {
    auto* p = check_projectile(L);
    if (p) p->detonate_above_height = static_cast<f32>(luaL_checknumber(L, 2));
    return 0;
}

static int proj_ChangeDetonateBelowHeight(lua_State* L) {
    auto* p = check_projectile(L);
    if (p) p->detonate_below_height = static_cast<f32>(luaL_checknumber(L, 2));
    return 0;
}

static int proj_SetDestroyOnWater(lua_State* L) {
    auto* p = check_projectile(L);
    if (p) p->destroy_on_water = (lua_toboolean(L, 2) != 0);
    return 0;
}

static int proj_SetStayUpright(lua_State* L) {
    auto* p = check_projectile(L);
    if (p) p->stay_upright = (lua_toboolean(L, 2) != 0);
    return 0;
}

static int proj_SetVelocityAlign(lua_State* L) {
    auto* p = check_projectile(L);
    if (p) p->velocity_align = (lua_toboolean(L, 2) != 0);
    return 0;
}

// proj:SetScaleVelocity(v) or (vx, vy, vz): how much its scale grows in a second. The clouds of nukes do.
static int proj_SetScaleVelocity(lua_State* L) {
    auto* p = check_projectile(L);
    if (p) {
        const f32 sx = static_cast<f32>(luaL_checknumber(L, 2));
        const bool per_axis = lua_isnumber(L, 3) && lua_isnumber(L, 4);
        const f32 sy = per_axis ? static_cast<f32>(lua_tonumber(L, 3)) : sx;
        const f32 sz = per_axis ? static_cast<f32>(lua_tonumber(L, 4)) : sx;
        const f32 own = blueprint_scale(L, *p);
        p->scale_velocity = {sx / own, sy / own, sz / own};
    }
    lua_pushvalue(L, 1); // return self for chaining
    return 1;
}

static int proj_SetLocalAngularVelocity(lua_State* L) {
    auto* p = check_projectile(L);
    if (p) {
        p->angular_velocity.x = static_cast<f32>(luaL_checknumber(L, 2));
        p->angular_velocity.y = static_cast<f32>(luaL_checknumber(L, 3));
        p->angular_velocity.z = static_cast<f32>(luaL_checknumber(L, 4));
    }
    lua_pushvalue(L, 1); // return self for chaining
    return 1;
}

static int proj_SetCollision(lua_State* L) {
    // Sets both flags, that for the surface and that for entities, whatever the blueprint says
    // (FAF 0x006a31f0). A nuke switches itself on this way after its climb.
    auto* p = check_projectile(L);
    if (p) {
        const bool on = (lua_toboolean(L, 2) != 0);
        p->collide_surface = on;
        p->collide_entity = on;
    }
    lua_pushvalue(L, 1); return 1; // return self for chaining
}

static int proj_SetCollideEntity(lua_State* L) {
    // Only the flag for entities (FAF 0x006a34b0).
    auto* p = check_projectile(L);
    if (p) p->collide_entity = (lua_toboolean(L, 2) != 0);
    lua_pushvalue(L, 1); return 1;
}

static int proj_SetCollideSurface(lua_State* L) {
    auto* p = check_projectile(L);
    if (p) p->collide_surface = (lua_toboolean(L, 2) != 0);
    lua_pushvalue(L, 1); return 1;
}

static int proj_StayUnderwater(lua_State* L) {
    auto* p = check_projectile(L);
    if (p) p->stay_underwater = (lua_toboolean(L, 2) != 0);
    lua_pushvalue(L, 1); // return self for chaining
    return 1;
}

static int proj_CreateChildProjectile(lua_State* L) {
    auto* parent = check_projectile(L);
    // A parent that is destroyed in this tick still counts.
    if (!parent) { lua_pushnil(L); return 1; }

    auto* sim = get_sim(L);
    if (!sim) { lua_pushnil(L); return 1; }

    auto child = std::make_unique<sim::Projectile>();
    // Where the parent was when this tick began (its transform at +0x9c, exe
    // 0x006aa739), not where its step takes it. A torpedo that splits on entering
    // the water leaves halves that are still above it and enter by themselves;
    // FAF's Solace torpedoes begin to home there.
    child->set_position(parent->published_position());
    child->set_army(parent->army());
    child->launcher_id = parent->launcher_id;
    child->velocity = parent->velocity;
    child->set_lifetime(10.0f, sim->tick_count());
    // The child goes on to the parent's target (exe 0x006aa703). Without one a
    // homing child steers for the corner of the map.
    child->target_entity_id = parent->target_entity_id;
    child->aim_bone_index = parent->aim_bone_index;
    child->target_position = parent->target_position;
    child->has_target_position = parent->has_target_position;
    child->at_blip = parent->at_blip;

    // The child's own blueprint decides its script class.
    std::string child_bp;
    if (lua_type(L, 2) == LUA_TSTRING) child_bp = lua_tostring(L, 2);
    std::transform(child_bp.begin(), child_bp.end(), child_bp.begin(),
                   [](unsigned char c) { return std::tolower(c); });
    if (!child_bp.empty()) child->set_blueprint_id(child_bp);

    // Stored only, as in retail. The damage is in the script's table.
    child->legacy_damage_amount = parent->legacy_damage_amount;
    child->legacy_damage_radius = parent->legacy_damage_radius;
    child->legacy_damage_type = parent->legacy_damage_type;

    u32 child_id = sim->entity_registry().register_entity(std::move(child));
    if (sim::CombatTally::on()) sim::CombatTally::instance().made(child_id, *parent);
    auto* child_ptr = static_cast<sim::Projectile*>(
        sim->entity_registry().find(child_id));

    // It lies as its parent does and leaves along that, not along the parent's velocity
    // (exe 0x006aa739, 0x006a22ef). The child's own blueprint supplies InitialSpeed and
    // every other Physics field. Do this before its script initialisers so OnCreate can
    // override the blueprint.
    const sim::Quaternion& facing = parent->published_orientation();
    sim::apply_projectile_blueprint_physics(
        L, *child_ptr, child_bp, sim->entity_registry(),
        sim::quat_rotate(facing, {0, 0, 1}), facing);

    lua_newtable(L);
    int child_tbl = lua_gettop(L);
    lua_pushstring(L, "_c_object");
    lua_pushlightuserdata(L, child_ptr);
    lua_rawset(L, child_tbl);

    lua_pushstring(L, "_entity_id");
    lua_pushnumber(L, child_id);
    lua_rawset(L, child_tbl);

    // Its own script class: the script puts the damage in with a method of that.
    if (!osc::lua::attach_projectile_script_class(L, child_tbl, child_bp))
        osc::lua::set_instance_metatable(L, child_tbl, "projectile_methods",
                                         nullptr);

    lua_pushvalue(L, child_tbl);
    int ref = luaL_ref(L, LUA_REGISTRYINDEX);
    child_ptr->set_lua_table_ref(ref);
    // After the reference is stored, because OnCreate may ask for this projectile.
    osc::lua::run_projectile_class_init(L, child_tbl, child_bp);
    lua_pop(L, 1); // child_tbl
    lua_rawgeti(L, LUA_REGISTRYINDEX, ref);
    return 1;
}

// 1-based as everywhere, and -1 for one that is gone. The instigator of a kill is often a
// projectile, and the scripts look up the army with it.
static int proj_GetArmy(lua_State* L) {
    auto* proj = check_projectile(L);
    lua_pushnumber(L, proj ? proj->army() + 1 : -1);
    return 1;
}

constexpr u64 lua_stack_count(int n) { return u64{1} << n; }

const MethodEntry projectile_methods[] = {
    // Not among retail's.
    {"GetArmy",                     proj_GetArmy},
    {"GetCurrentTargetPositionXYZ", proj_GetCurrentTargetPositionXYZ},
    {"GetMaxZigZag",                proj_GetMaxZigZag},
    {"GetZigZagFrequency",          proj_GetZigZagFrequency},
    {"SetNewTargetGroundXYZ",       proj_SetNewTargetGroundXYZ},  // FAF

    // All of retail's methods, with order, units and special values.
    {"ChangeDetonateAboveHeight", proj_ChangeDetonateAboveHeight,
     lua_stack_count(2), "(height ogrids); negative reverts to blueprint; returns nothing"},
    {"ChangeDetonateBelowHeight", proj_ChangeDetonateBelowHeight,
     lua_stack_count(2), "(height ogrids); negative reverts to blueprint; returns nothing"},
    {"ChangeMaxZigZag", proj_ChangeMaxZigZag, lua_stack_count(2),
     "(max angular offset); stores scalar; returns nothing"},
    {"ChangeZigZagFrequency", proj_ChangeZigZagFrequency, lua_stack_count(2),
     "(seconds); stores resample period; returns nothing"},
    {"CreateChildProjectile", proj_CreateChildProjectile, lua_stack_count(2),
     "(blueprint id); child inherits parent direction and legacy metadata"},
    {"GetCurrentSpeed", proj_GetCurrentSpeed, lua_stack_count(1),
     "(); magnitude in ogrids/tick; zero for invalid self"},
    {"GetCurrentTargetPosition", proj_GetCurrentTargetPosition, lua_stack_count(1),
     "(); returns {x,y,z} target position"},
    {"GetLauncher", proj_GetLauncher, lua_stack_count(1),
     "(); returns live launcher object or nil"},
    {"GetTrackingTarget", proj_GetTrackingTarget, lua_stack_count(1),
     "(); returns live tracked object or nil"},
    {"GetVelocity", proj_GetVelocity, lua_stack_count(1),
     "(); returns x,y,z in ogrids/tick"},
    {"SetAcceleration", proj_SetAcceleration, lua_stack_count(2),
     "(acceleration ogrids/second^2); returns self"},
    {"SetBallisticAcceleration", proj_SetBallisticAcceleration,
     lua_stack_count(1) | lua_stack_count(2) | lua_stack_count(4),
     "()=-4.9 or (y) or (x,y,z), ogrids/second^2; returns self"},
    {"SetCollideEntity", proj_SetCollideEntity, lua_stack_count(2),
     "(boolean); replaces entity collision flag; returns self"},
    {"SetCollideSurface", proj_SetCollideSurface, lua_stack_count(2),
     "(boolean); replaces surface collision flag; returns self"},
    {"SetCollision", proj_SetCollision, lua_stack_count(2),
     "(boolean); replaces both collision flags; returns self"},
    {"SetDamage", proj_SetDamage, lua_stack_count(2) | lua_stack_count(3),
     "(amount|nil, radius|nil); each writes same legacy amount field; returns nothing"},
    {"SetDestroyOnWater", proj_SetDestroyOnWater, lua_stack_count(2),
     "(boolean); returns nothing"},
    {"SetLifetime", proj_SetLifetime, lua_stack_count(2),
     "(seconds); truncates seconds*10 to ticks; returns self"},
    {"SetLocalAngularVelocity", proj_SetLocalAngularVelocity, lua_stack_count(4),
     "(x,y,z angular velocity in local axes); returns self"},
    {"SetMaxSpeed", proj_SetMaxSpeed, lua_stack_count(2),
     "(ogrids/second); zero means unclamped; returns self"},
    {"SetNewTarget", proj_SetNewTarget, lua_stack_count(2),
     "(entity); stores live entity target; returns nothing"},
    {"SetNewTargetGround", proj_SetNewTargetGround, lua_stack_count(2),
     "({x,y,z}); clears entity target; returns nothing"},
    {"SetScaleVelocity", proj_SetScaleVelocity,
     lua_stack_count(2) | lua_stack_count(4),
     "(uniform scale) or (x,y,z scales); returns self"},
    {"SetStayUpright", proj_SetStayUpright, lua_stack_count(2),
     "(boolean); returns nothing"},
    {"SetTurnRate", proj_SetTurnRate, lua_stack_count(2),
     "(degrees/second; LUADOC radians label is wrong); returns self"},
    {"SetVelocity", proj_SetVelocity, lua_stack_count(2) | lua_stack_count(4),
     "(speed) normalizes current direction or (x,y,z) stores raw ogrids/second; zero direction stays zero; returns self"},
    {"SetVelocityAlign", proj_SetVelocityAlign, lua_stack_count(2),
     "(boolean); returns nothing"},
    {"SetVelocityRandomUpVector", proj_SetVelocityRandomUpVector,
     lua_stack_count(1),
     "(); three sim RNG draws, positive-up unit vector times MaxSpeed; returns nothing"},
    {"StayUnderwater", proj_StayUnderwater, lua_stack_count(2),
     "(boolean); returns self"},
    {"TrackTarget", proj_TrackTarget, lua_stack_count(2),
     "(boolean); false preserves current velocity; returns nothing"},
    {nullptr, nullptr},
};

static int weapon_GetBlueprint(lua_State* L) {
    auto* w = check_weapon(L);
    if (!w || w->blueprint_ref < 0) { lua_pushnil(L); return 1; }
    lua_rawgeti(L, LUA_REGISTRYINDEX, w->blueprint_ref);
    return 1;
}

static int weapon_GetCurrentTarget(lua_State* L) {
    auto* w = check_weapon(L);
    if (!w || w->target_entity_id == 0) { lua_pushnil(L); return 1; }
    auto* sim = get_sim(L);
    if (!sim) { lua_pushnil(L); return 1; }
    auto* target = sim->entity_registry().find(w->target_entity_id);
    if (!target || target->lua_table_ref() < 0) {
        lua_pushnil(L);
        return 1;
    }
    lua_rawgeti(L, LUA_REGISTRYINDEX, target->lua_table_ref());
    return 1;
}

// The spot on its target that the weapon aims at, not where the target stands (exe 0x006e001f,
// FAF 0x006d959f: GetTargetPos without its flag for the bare position, 0x005e9560). The scripts
// let flak burst at this height (DetonatesAtTargetHeight): at the height of the target's feet a
// shell that rises gently bursts short of it.
static int weapon_GetCurrentTargetPos(lua_State* L) {
    auto* w = check_weapon(L);
    if (!w) { lua_pushnil(L); return 1; }
    if (w->target_ground) {
        push_vector3(L, w->target_ground_position);
        return 1;
    }
    if (w->target_entity_id == 0) { lua_pushnil(L); return 1; }
    auto* sim = get_sim(L);
    if (!sim) { lua_pushnil(L); return 1; }
    auto* target = sim->entity_registry().find(w->target_entity_id);
    if (!target) { lua_pushnil(L); return 1; }
    push_vector3(L, sim::vanilla_bone_aim_point(*target, w->aim_bone_index));
    return 1;
}

// A target that was killed is none, though the weapon holds on to it until it
// looks again (exe 0x005e94e0).
static int weapon_WeaponHasTarget(lua_State* L) {
    auto* w = check_weapon(L);
    auto* sim = get_sim(L);
    lua_pushboolean(L, w && (w->target_ground ||
                             (sim && w->live_target(sim->entity_registry()))));
    return 1;
}

// weapon:CanFire(), by the engine's own conditions: ready, switched on, with a missile if it
// takes one from a silo, and a unit that is neither busy nor stunned. The scripts ask it before
// a silo fires.
static int weapon_CanFire(lua_State* L) {
    auto* w = check_weapon(L);
    auto* unit = check_owner_unit(L);
    lua_pushboolean(L, w && w->fire_cooldown_ticks <= 0 && w->enabled &&
                           (!unit || (w->has_ammo(*unit) && !unit->is_stunned() &&
                                      !w->held_back(*unit))));
    return 1;
}

static int weapon_SetEnabled(lua_State* L) {
    auto* w = check_weapon(L);
    if (w) w->enabled = lua_toboolean(L, 2) != 0;
    return 0;
}

// All four go the way every other change of target goes (exe 0x006deaf5,
// 0x006deecc), so the scripts hear of it.
static void set_weapon_target(lua_State* L, sim::Weapon* w,
                              const sim::WeaponTarget& target) {
    auto* sim = get_sim(L);
    auto* owner = w && sim ? sim->entity_registry().find(w->owner_entity_id) : nullptr;
    if (owner && owner->is_unit())
        w->set_target(target, static_cast<sim::Unit&>(*owner),
                      sim->entity_registry(), L);
}

static int weapon_SetTargetEntity(lua_State* L) {
    auto* target = check_entity(L, 2);
    set_weapon_target(L, check_weapon(L),
                      target && !target->destroyed() ? target->entity_id() : 0);
    return 0;
}

static int weapon_ResetTarget(lua_State* L) {
    set_weapon_target(L, check_weapon(L), {});
    return 0;
}

static int weapon_GetFireClockPct(lua_State* L) {
    auto* w = check_weapon(L);
    if (!w) { lua_pushnumber(L, 1); return 1; }
    // By the ticks that the reload itself counts in.
    const i32 period = w->reload_ticks();
    if (period <= 0) { lua_pushnumber(L, 1); return 1; }
    f32 pct = 1.0f - static_cast<f32>(w->fire_cooldown_ticks) /
                         static_cast<f32>(period);
    if (pct < 0) pct = 0;
    if (pct > 1) pct = 1;
    lua_pushnumber(L, pct);
    return 1;
}

static int weapon_ChangeMaxRadius(lua_State* L) {
    auto* w = check_weapon(L);
    if (w) w->max_range = static_cast<f32>(luaL_checknumber(L, 2));
    return 0;
}

static int weapon_ChangeMinRadius(lua_State* L) {
    auto* w = check_weapon(L);
    if (w) w->min_range = static_cast<f32>(luaL_checknumber(L, 2));
    return 0;
}

static int weapon_ChangeDamage(lua_State* L) {
    auto* w = check_weapon(L);
    if (w) w->damage = static_cast<f32>(luaL_checknumber(L, 2));
    return 0;
}

static int weapon_ChangeRateOfFire(lua_State* L) {
    auto* w = check_weapon(L);
    if (w) w->rate_of_fire = static_cast<f32>(luaL_checknumber(L, 2));
    return 0;
}

// weapon:CreateProjectile(bone). The script puts the damage in afterwards.
static int weapon_CreateProjectile(lua_State* L) {
    auto* w = check_weapon(L);
    auto* unit = check_owner_unit(L);
    // A dying unit still fires: the script waits between OnFire and the shot. Without a
    // projectile the script fails in the next line, so the log says why there is none.
    const auto bail = [&](const char* why) {
        spdlog::error("CreateProjectile gives no projectile: {} (table {}, weapon {}, unit {})", why,
                      lua_istable(L, 1), w != nullptr, unit ? unit->unit_id() : "none");
        lua_pushnil(L);
        return 1;
    };
    if (!unit) return bail("its table names no unit");
    if (!w) return bail("its unit has no such weapon");

    auto* sim = get_sim(L);
    if (!sim) return bail("no sim");

    // The muzzle the script names, by name or number (0x102b42ca): every barrel
    // of a rack and every rack of a salvo has its own.
    i32 bone = -1;
    if (const auto* bones = unit->bone_data()) {
        if (lua_type(L, 2) == LUA_TSTRING) {
            bone = bones->find_bone(lua_tostring(L, 2));
        } else if (lua_type(L, 2) == LUA_TNUMBER) {
            const i32 index = static_cast<i32>(lua_tonumber(L, 2));
            if (bones->is_valid(index)) bone = index;
        }
    }
    auto* proj = w->spawn_projectile(*unit, sim->entity_registry(), L,
                                     bone);
    if (!proj) return bail("the weapon made none");
    if (proj->lua_table_ref() < 0) return bail("it has no script");
    lua_rawgeti(L, LUA_REGISTRYINDEX, proj->lua_table_ref());
    return 1;
}

static int weapon_SetFiringRandomness(lua_State* L) {
    auto* w = check_weapon(L);
    if (w) w->firing_randomness = static_cast<f32>(lua_tonumber(L, 2));
    return 0;
}

static int weapon_GetFiringRandomness(lua_State* L) {
    auto* w = check_weapon(L);
    lua_pushnumber(L, w ? w->firing_randomness : 0);
    return 1;
}

static int weapon_SetFireTargetLayerCaps(lua_State* L) {
    auto* w = check_weapon(L);
    if (!w) return 0;
    if (lua_type(L, 2) != LUA_TSTRING) {
        w->fire_target_layer_caps = 0xFF; // no string → reset to all layers
        return 0;
    }
    w->fire_target_layer_caps = sim::parse_layer_caps(lua_tostring(L, 2));
    return 0;
}

static int weapon_ChangeDamageRadius(lua_State* L) {
    auto* w = check_weapon(L);
    if (w) w->damage_radius = static_cast<f32>(luaL_checknumber(L, 2));
    return 0;
}

static int weapon_ChangeDamageType(lua_State* L) {
    auto* w = check_weapon(L);
    if (!w) return 0;
    if (lua_type(L, 2) == LUA_TSTRING)
        w->damage_type = lua_tostring(L, 2);
    return 0;
}

static int weapon_ChangeMaxHeightDiff(lua_State* L) {
    auto* w = check_weapon(L);
    if (w) w->max_height_diff = static_cast<f32>(luaL_checknumber(L, 2));
    return 0;
}

static int weapon_ChangeFiringTolerance(lua_State* L) {
    auto* w = check_weapon(L);
    if (w) w->firing_tolerance = static_cast<f32>(luaL_checknumber(L, 2));
    return 0;
}

static int weapon_ChangeProjectileBlueprint(lua_State* L) {
    auto* w = check_weapon(L);
    if (!w) return 0;
    if (lua_type(L, 2) == LUA_TSTRING)
        w->projectile_bp_id = lua_tostring(L, 2);
    return 0;
}

static int weapon_GetProjectileBlueprint(lua_State* L) {
    auto* w = check_weapon(L);
    if (!w || w->projectile_bp_id.empty()) { lua_pushnil(L); return 1; }

    // The blueprint's table and not its id (exe 0x006df710).
    lua_getglobal(L, "__blueprints");
    if (!lua_istable(L, -1)) { lua_pop(L, 1); lua_pushnil(L); return 1; }
    lua_pushstring(L, w->projectile_bp_id.c_str());
    lua_rawget(L, -2);
    lua_remove(L, -2); // __blueprints
    if (!lua_istable(L, -1)) { lua_pop(L, 1); lua_pushnil(L); }
    return 1;
}

// weapon:SetTargetGround(position). Takes the place of an entity as the target.
static int weapon_SetTargetGround(lua_State* L) {
    auto* w = check_weapon(L);
    if (!w) return 0;
    if (lua_istable(L, 2)) {
        lua_rawgeti(L, 2, 1);
        lua_rawgeti(L, 2, 2);
        lua_rawgeti(L, 2, 3);
        const sim::Vector3 spot{static_cast<f32>(lua_tonumber(L, -3)),
                                static_cast<f32>(lua_tonumber(L, -2)),
                                static_cast<f32>(lua_tonumber(L, -1))};
        lua_pop(L, 3);
        set_weapon_target(L, w, spot);
    } else if (lua_isnil(L, 2) || lua_isnone(L, 2)) {
        // nil takes the target away.
        set_weapon_target(L, w, {});
    }
    return 0;
}

// weapon:SetFireControl(label): which of its aim manipulators has to be on target before it
// fires. On a dual mount that is an arm and not the torso.
static int weapon_SetFireControl(lua_State* L) {
    auto* w = check_weapon(L);
    if (!w) return 0;
    if (lua_type(L, 2) == LUA_TSTRING)
        w->set_fire_control(lua_tostring(L, 2));
    else if (lua_isnil(L, 2) || lua_isnone(L, 2))
        w->fire_control.clear();
    return 0;
}

// weapon:IsFireControl(label) -> boolean. Without SetFireControl it is the first controller.
static int weapon_IsFireControl(lua_State* L) {
    auto* w = check_weapon(L);
    if (!w || w->fire_control.empty()) {
        lua_pushboolean(L, 0);
        return 1;
    }
    const char* label = lua_tostring(L, 2);
    lua_pushboolean(L, (label && w->fire_control == label) ? 1 : 0);
    return 1;
}

static int weapon_TransferTarget(lua_State* L) {
    auto* source = check_weapon(L);
    auto* destination = check_weapon(L, 2);
    if (source && destination) {
        // The target goes from this weapon to the other one (exe 0x006e1780).
        set_weapon_target(L, destination, source->target());
    }
    return 0;
}

static int weapon_SetTargetingPriorities(lua_State* L) {
    auto* w = check_weapon(L);
    if (!w) return 0;
    if (!lua_istable(L, 2))
        return luaL_error(L, "SetTargetingPriorities needs a table of categories");
    w->set_targeting_priorities(L, 2);
    return 0;
}

// weapon:FireWeapon()
static int weapon_FireWeapon(lua_State* L) {
    auto* w = check_weapon(L);
    if (!w) return 0;
    auto* sim = get_sim(L);
    if (!sim) return 0;
    auto* owner = sim->entity_registry().find(w->owner_entity_id);
    if (!owner || !owner->is_unit()) {
        return 0;
    }
    auto& unit = static_cast<sim::Unit&>(*owner);
    // Calls the script's OnFire and makes no projectile itself (exe 0x006df9b0).
    if (!unit.is_stunned()) (void)w->request_fire(unit, L);

    // No return value, though the function list says bool.
    return 0;
}

/// UnitWeapon:DoInstaHit(bone, r, g, b, glow, width, texture, lifetime): a line of light and no
/// damage (exe 0x006df090). No shipped script calls it, and it does nothing here.
static int weapon_DoInstaHit(lua_State* L) {
    check_weapon(L);
    return 0;
}

// True once the weapon's unit is gone.
static int weapon_BeenDestroyed(lua_State* L) {
    lua_pushboolean(L, check_weapon(L) == nullptr); // exe 0x006e18f0: there, or not
    return 1;
}

/// For weapons whose table has only the engine's methods.
static int weapon_motion_event_noop(lua_State* L) {
    return 0;
}

const MethodEntry weapon_methods[] = {
    // Ours, not retail's.
    {"OnMotionVertEventChange",     weapon_motion_event_noop},

    {"BeenDestroyed", weapon_BeenDestroyed, lua_stack_count(1),
     "(); returns whether owner/weapon is destroyed"},
    {"CanFire", weapon_CanFire, lua_stack_count(1),
     "(); returns retail fire eligibility"},
    {"ChangeDamage", weapon_ChangeDamage, lua_stack_count(2),
     "(amount); changes weapon damage metadata; returns nothing"},
    {"ChangeDamageRadius", weapon_ChangeDamageRadius, lua_stack_count(2),
     "(radius ogrids); returns nothing"},
    {"ChangeDamageType", weapon_ChangeDamageType, lua_stack_count(2),
     "(damage type string); returns nothing"},
    {"ChangeFiringTolerance", weapon_ChangeFiringTolerance, lua_stack_count(2),
     "(degrees); returns nothing"},
    {"ChangeMaxHeightDiff", weapon_ChangeMaxHeightDiff, lua_stack_count(2),
     "(ogrids); returns nothing"},
    {"ChangeMaxRadius", weapon_ChangeMaxRadius, lua_stack_count(2),
     "(ogrids); returns nothing"},
    {"ChangeMinRadius", weapon_ChangeMinRadius, lua_stack_count(2),
     "(ogrids); returns nothing"},
    {"ChangeProjectileBlueprint", weapon_ChangeProjectileBlueprint,
     lua_stack_count(2), "(blueprint id string); returns nothing"},
    {"ChangeRateOfFire", weapon_ChangeRateOfFire, lua_stack_count(2),
     "(shots/second); returns nothing"},
    {"CreateProjectile", weapon_CreateProjectile, lua_stack_count(2),
     "(muzzle bone); returns projectile object; never a raw damage application"},
    {"DoInstaHit", weapon_DoInstaHit, lua_stack_count(9),
     "(bone,r,g,b,glow,width,texture,lifetime); visual tracer, returns nothing"},
    {"FireWeapon", weapon_FireWeapon, lua_stack_count(1),
     "(); dispatches OnFire manual path; retail wrapper returns zero values"},
    {"GetBlueprint", weapon_GetBlueprint, lua_stack_count(1),
     "(); returns weapon blueprint table or nil"},
    {"GetCurrentTarget", weapon_GetCurrentTarget, lua_stack_count(1),
     "(); returns live target object or nil"},
    {"GetCurrentTargetPos", weapon_GetCurrentTargetPos, lua_stack_count(1),
     "(); returns current aim/ground position vector or nil"},
    {"GetFireClockPct", weapon_GetFireClockPct, lua_stack_count(1),
     "(); returns clamped reload progress [0,1]"},
    {"GetFiringRandomness", weapon_GetFiringRandomness, lua_stack_count(1),
     "(); returns scalar firing randomness"},
    {"GetProjectileBlueprint", weapon_GetProjectileBlueprint,
     lua_stack_count(1), "(); returns projectile blueprint table, never its id string"},
    {"IsFireControl", weapon_IsFireControl, lua_stack_count(2),
     "(aim manipulator label string); returns exact-label match"},
    {"PlaySound", weapon_PlaySound, lua_stack_count(2),
     "(parameter table); plays one-shot and returns nothing"},
    {"ResetTarget", weapon_ResetTarget, lua_stack_count(1),
     "(); clears current target; returns nothing"},
    {"SetEnabled", weapon_SetEnabled, lua_stack_count(2),
     "(boolean); returns nothing"},
    {"SetFireControl", weapon_SetFireControl, lua_stack_count(2),
     "(aim manipulator label string); returns nothing"},
    {"SetFireTargetLayerCaps", weapon_SetFireTargetLayerCaps, lua_stack_count(2),
     "(layer-cap mask string); returns nothing"},
    {"SetFiringRandomness", weapon_SetFiringRandomness, lua_stack_count(2),
     "(scalar); returns nothing"},
    {"SetTargetEntity", weapon_SetTargetEntity, lua_stack_count(2),
     "(entity or nil); stores/clears entity target; returns nothing"},
    {"SetTargetGround", weapon_SetTargetGround, lua_stack_count(2),
     "({x,y,z} or nil); stores/clears ground target; returns nothing"},
    {"SetTargetingPriorities", weapon_SetTargetingPriorities, lua_stack_count(2),
     "(category list); preserves list order; returns nothing"},
    {"TransferTarget", weapon_TransferTarget, lua_stack_count(2),
     "(destination weapon); copies self target to destination; returns nothing"},
    {"WeaponHasTarget", weapon_WeaponHasTarget, lua_stack_count(1),
     "(); returns whether a target record exists"},
    {nullptr, nullptr},
};

/// prop:AddBoundedProp(priority): a wreck, by the mass in it (vanilla's Unit.lua).
/// The exe rounds it up (0x00703b13).
static int prop_AddBoundedProp(lua_State* L) {
    auto* prop = check_entity(L);
    auto* sim = get_sim(L);
    const auto priority = std::ceil(luaL_checknumber(L, 2));
    if (prop && prop->is_prop() && sim) sim->add_bounded_prop(*prop, static_cast<i32>(priority));
    return 0;
}

const MethodEntry prop_methods[] = {
    {"GetMaxHealth",                entity_GetMaxHealth},
    {"SetMaxHealth",                entity_SetMaxHealth},
    {"GetHealth",                   entity_GetHealth},
    {"SetHealth",                   entity_SetHealth},
    {"AdjustHealth",                entity_AdjustHealth},
    {"GetBlueprint",                entity_GetBlueprint},
    {"GetEntityId",                 entity_GetEntityId},
    {"GetArmy",                     entity_GetArmy},
    {"GetPosition",                 entity_GetPosition},
    {"SetPosition",                 entity_SetPosition},
    {"GetOrientation",              entity_GetOrientation},
    {"SetOrientation",              entity_SetOrientation},
    {"Destroy",                     entity_Destroy},
    {"BeenDestroyed",               entity_BeenDestroyed},
    {"AddBoundedProp",              prop_AddBoundedProp},
    {"SetCollisionShape",           entity_SetCollisionShape},
    {"SetMesh",                     entity_SetMesh},
    {"SetScale",                    entity_SetScale},
    {"SetDrawScale",                entity_SetScale},
    {"SetVizToAllies",              entity_SetVizToAllies},
    {"SetVizToEnemies",             entity_SetVizToEnemies},
    {"SetVizToFocusPlayer",         entity_SetVizToFocusPlayer},
    {"SetVizToNeutrals",            entity_SetVizToNeutrals},
    {"GetHeading",                   entity_GetHeading},
    {nullptr, nullptr},
};

} // namespace osc::lua

namespace osc::lua {

// Gives the table at `tbl` the projectile's own script class: the blueprint's path with
// _script.lua instead of _proj.bp, where TypeClass names the class. False if there is none; the
// caller then uses the engine's methods.
namespace {
/// For the log: how many projectiles have no script of their own.
ProjScriptCensus g_proj_census;

/// The base class of /lua/sim/Projectile.lua, which can still do damage. For a weapon that
/// names no projectile, for instance.
bool attach_base_projectile_class(lua_State* L, int tbl) {
    lua_getglobal(L, "import");
    if (!lua_isfunction(L, -1)) { lua_pop(L, 1); return false; }
    lua_pushstring(L, "/lua/sim/Projectile.lua");
    if (lua_pcall(L, 1, 1, 0) != 0 || !lua_istable(L, -1)) {
        lua_pop(L, 1);
        return false;
    }
    // A raw read, because a name that a module lacks raises an error.
    lua_pushstring(L, "Projectile");
    lua_rawget(L, -2);
    if (!lua_istable(L, -1)) { lua_pop(L, 2); return false; }
    lua_setmetatable(L, tbl); // pops the class
    lua_pop(L, 1);            // module
    g_proj_census.base_class_fallback++;
    return true;
}
} // namespace

ProjScriptCensus projectile_script_census() { return g_proj_census; }

bool attach_projectile_script_class(lua_State* L, int tbl,
                                    const std::string& bp_path) {
    if (bp_path.empty()) {
        g_proj_census.no_blueprint++;
        return attach_base_projectile_class(L, tbl);
    }
    auto pos = bp_path.rfind("_proj.bp");
    if (pos == std::string::npos) {
        g_proj_census.not_proj_bp++;
        return attach_base_projectile_class(L, tbl);
    }
    const std::string script = bp_path.substr(0, pos) + "_script.lua";

    auto* vfs = LuaState::get_vfs(L);
    if (!vfs || !vfs->file_exists(script)) {
        g_proj_census.no_script_file++;
        return attach_base_projectile_class(L, tbl);
    }

    lua_getglobal(L, "import");
    if (!lua_isfunction(L, -1)) { lua_pop(L, 1); return false; }
    lua_pushstring(L, script.c_str());
    if (lua_pcall(L, 1, 1, 0) != 0 || !lua_istable(L, -1)) {
        g_proj_census.import_failed++;
        static std::set<std::string> warned;
        if (warned.insert(script).second)
            spdlog::warn("[proj-script] import('{}') failed — base class",
                         script);
        lua_pop(L, 1);
        return attach_base_projectile_class(L, tbl);
    }
    // A raw read, because a name that a module lacks raises an error.
    lua_pushstring(L, "TypeClass");
    lua_rawget(L, -2);
    if (!lua_istable(L, -1)) {
        lua_pop(L, 2);
        g_proj_census.no_typeclass++;
        static std::set<std::string> warned;
        if (warned.insert(script).second)
            spdlog::warn("[proj-script] {} defines no TypeClass — base class",
                         script);
        return attach_base_projectile_class(L, tbl);
    }
    lua_setmetatable(L, tbl); // pops the class
    lua_pop(L, 1);            // module
    g_proj_census.attached++;
    return true;
}

// As a class does when it is called: __init, __post_init, OnCreate.
void run_projectile_class_init(lua_State* L, int tbl,
                               const std::string& bp_path) {
    call_class_initialisers(L, tbl);
    // OnCreate(self, inWater): where it is made decides, and one made below the
    // plane never hears OnEnterWater (Moho 0x1027cefa, 0x1027cf6e). The torpedo
    // scripts set up either way.
    bool in_water = false;
    lua_pushstring(L, "osc_sim_state");
    lua_rawget(L, LUA_REGISTRYINDEX);
    auto* sim = static_cast<sim::SimState*>(lua_touserdata(L, -1));
    lua_pop(L, 1);
    lua_pushstring(L, "_c_object");
    lua_rawget(L, tbl);
    auto* made = static_cast<sim::Entity*>(lua_touserdata(L, -1));
    lua_pop(L, 1);
    if (made && made->is_projectile() && sim &&
        made->position().y < sim->water_level()) {
        in_water = true;
        auto* projectile = static_cast<sim::Projectile*>(made);
        projectile->in_water = projectile->born_in_water = true;
    }
    if (made && made->is_projectile() && sim &&
        !static_cast<sim::Projectile*>(made)->may_begin(sim->entity_registry())) {
        sim->queue_destroy(*made);
        return;
    }
    lua_pushstring(L, "OnCreate");
    lua_gettable(L, tbl);
    if (lua_isfunction(L, -1)) {
        lua_pushvalue(L, tbl);
        lua_pushboolean(L, in_water);
        if (lua_pcall(L, 2, 0, 0) != 0) {
            spdlog::warn("Projectile OnCreate error ({}): {}", bp_path,
                         lua_tostring(L, -1));
            lua_pop(L, 1);
        }
    } else {
        lua_pop(L, 1);
    }
}

} // namespace osc::lua
