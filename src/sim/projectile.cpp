#include "sim/projectile.hpp"
#include "core/game_profile.hpp"
#include "core/maths.h"
#include "sim/coverage_audit.hpp"
#include "sim/aa_stats.hpp"
#include "sim/combat_tally.hpp"
#include "sim/decoy.hpp"
#include "sim/entity_registry.hpp"
#include "sim/shield.hpp"
#include "sim/surface_contact.hpp"
#include "sim/unit.hpp"
#include "sim/weapon.hpp"
#include "map/terrain.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <limits>
#include <set>
#include <string>
#include <vector>
#include <spdlog/spdlog.h>

extern "C" {
#include <lua.h>
#include <lauxlib.h>
}

namespace osc::sim {

bool Projectile::has_target(const EntityRegistry& registry) const {
    if (target_entity_id == 0) return has_target_position;
    const Entity* target = registry.find(target_entity_id);
    return target && (!target->is_unit() || !target->is_killed() || at_blip);
}

bool Projectile::may_begin(const EntityRegistry& registry) {
    if (!tracking) return true;
    if (!has_target(registry)) return false;
    if (const Entity* target = registry.find(target_entity_id)) {
        const Unit* unit = taken_for(*target);
        knows_the_place = unit ? unit->layer() != "Air" && unit->layer() != "Sub"
                               : !target->is_projectile() ||
                                     static_cast<const Projectile*>(target)->in_water;
    }
    return true;
}

std::string Projectile::activity() const {
    return fmt::format("It flies at ({}, {}, {}) from #{} to #{} at ({:.1f}, {:.1f}, "
                       "{:.1f}).",
                       velocity.x, velocity.y, velocity.z, launcher_id, target_entity_id,
                       target_position.x, target_position.y, target_position.z);
}

/// Counts impacts by blueprint, for a test that switches it on.
namespace {
struct ImpactCensusState {
    bool enabled = false;
    std::map<std::string, ImpactCensusRow> rows;
} g_impact_census;
} // namespace

void set_impact_census(bool on) {
    g_impact_census.enabled = on;
    if (!on) g_impact_census.rows.clear();
}
void reset_impact_census() { g_impact_census.rows.clear(); }
const std::map<std::string, ImpactCensusRow>& impact_census() {
    return g_impact_census.rows;
}

const char* impact_type_name(ImpactType t) {    switch (t) {
        case ImpactType::Terrain:              return "Terrain";
        case ImpactType::Water:                return "Water";
        case ImpactType::Air:                  return "Air";
        case ImpactType::Underwater:           return "Underwater";
        case ImpactType::Projectile:           return "Projectile";
        case ImpactType::ProjectileUnderwater: return "ProjectileUnderwater";
        case ImpactType::Prop:                 return "Prop";
        case ImpactType::Shield:               return "Shield";
        case ImpactType::Unit:                 return "Unit";
        case ImpactType::UnitAir:              return "UnitAir";
        case ImpactType::UnitUnderwater:       return "UnitUnderwater";
    }
    return "Terrain";
}

Quaternion orientation_facing(const Vector3& dir) {
    const f32 flat = std::sqrt(dir.x * dir.x + dir.z * dir.z);
    if (flat < 1e-6f && std::abs(dir.y) < 1e-6f) return Quaternion{};
    const f32 heading = maths::atan2(dir.x, dir.z);
    // Nose down is positive, as euler_to_quat wants it.
    const f32 pitch = maths::atan2(-dir.y, flat);
    return euler_to_quat(heading, pitch, 0.0f);
}

namespace {

/// The word that the script's OnImpact gets. The three for units go by the layer of the unit,
/// and the scripts branch on them.
ImpactType entity_impact_type(const Entity& e, bool in_water) {
    if (e.is_shield()) return ImpactType::Shield;
    if (e.is_projectile())
        return in_water ? ImpactType::ProjectileUnderwater
                        : ImpactType::Projectile;
    if (e.is_prop()) return ImpactType::Prop;
    if (e.is_unit()) {
        const std::string& layer = static_cast<const Unit&>(e).layer();
        if (layer == "Air") return ImpactType::UnitAir;
        if (layer == "Sub" || layer == "Seabed")
            return ImpactType::UnitUnderwater;
    }
    return ImpactType::Unit;
}

f32 length(const Vector3& v) {
    return std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z);
}

/// `turn` brought towards `to` by `limit` radians at most and with no roll about the nose
/// (exe 0x006a14e0, FAF 0x0069aa50). What lies exactly behind has no side to turn to: the
/// facing stays (0x0044f970).
Quaternion turned_towards(const Quaternion& turn, const Vector3& to, f32 limit) {
    const f32 far = length(to);
    if (far < 1e-6f) return turn;
    const Vector3 from = quat_rotate(turn, Vector3{0, 0, 1});
    const Vector3 d{to.x / far, to.y / far, to.z / far};
    const Vector3 axis{from.y * d.z - from.z * d.y, from.z * d.x - from.x * d.z,
                       from.x * d.y - from.y * d.x};
    const f32 side = length(axis);
    if (side < 1e-6f) return turn;
    const f32 angle = maths::atan2(side, from.x * d.x + from.y * d.y + from.z * d.z);
    const f32 half = std::min(std::abs(limit), angle) * 0.5f;
    const auto [s, c] = maths::sincos(half);
    const f32 k = s / side;
    return quat_multiply(Quaternion{axis.x * k, axis.y * k, axis.z * k, c}, turn);
}

/// The body that a shot may hit; the projectile itself is a point.
} // namespace

CollideBox entity_collide_box(const Entity& e) {
    const auto& p = e.position();
    const auto& cs = e.collision_shape();
    if (cs.type == CollisionShapeType::SPHERE) {
        return {{p.x + cs.cx, p.y + cs.cy, p.z + cs.cz},
                {cs.sx, cs.sx, cs.sx}};
    }
    if (cs.type == CollisionShapeType::BOX) {
        return {{p.x + cs.cx, p.y + cs.cy, p.z + cs.cz},
                {cs.sx, cs.sy, cs.sz}};
    }
    if (e.is_shield()) {
        const f32 r = static_cast<const Shield&>(e).radius();
        return {p, {r, r, r}};
    }
    if (e.is_unit()) {
        // The origin of a unit is at its base, so its body reaches up from there.
        const auto& u = static_cast<const Unit&>(e);
        f32 hx = 0.5f * (u.mesh_extent_x() > 0 ? u.mesh_extent_x()
                                               : u.footprint_size_x());
        f32 hz = 0.5f * (u.mesh_extent_z() > 0 ? u.mesh_extent_z()
                                               : u.footprint_size_z());
        f32 hy = 0.5f * u.mesh_extent_y();
        if (hx <= 0) hx = 0.5f;
        if (hz <= 0) hz = 0.5f;
        if (hy <= 0) hy = 0.5f;
        return {{p.x, p.y + hy, p.z}, {hx, hy, hz}};
    }
    // Without a size in its blueprint a projectile has no body, which is why shells do not
    // shoot each other down. Only anti-missile shots state one, and missiles and torpedoes call
    // SetCollisionShape.
    if (e.is_projectile()) return {p, {0, 0, 0}};

    // Props have no geometry here, so this is a nominal body.
    if (e.is_prop()) return {p, {0.5f, 0.5f, 0.5f}};

    // A bare Entity has no body either: scripts attach such entities to units for sounds and
    // effects, and those that want one call SetCollisionShape.
    return {p, {0, 0, 0}};
}

/// A box without a size could still be hit by a segment that goes exactly through the point.
bool entity_has_collision_volume(const Entity& e) {
    // SetCollisionShape('None') takes the body away, whatever size the unit has (FAF
    // 0x0067ae00).
    return e.collision_shape().type != CollisionShapeType::NONE;
}

namespace {

/// A projectile bounces about this.
Vector3 terrain_normal(const map::Terrain& t, f32 x, f32 z) {
    const f32 h = 1.0f;
    f32 dx = t.get_terrain_height(x + h, z) - t.get_terrain_height(x - h, z);
    f32 dz = t.get_terrain_height(x, z + h) - t.get_terrain_height(x, z - h);
    Vector3 n{-dx, 2.0f * h, -dz};
    f32 len = std::sqrt(n.x * n.x + n.y * n.y + n.z * n.z);
    if (len > 1e-6f) { n.x /= len; n.y /= len; n.z /= len; }
    else { n = Vector3{0, 1, 0}; }
    return n;
}

}
bool shots_ask_the_grid() { return !faf_shot_hits_the_nearest(); }

/// Where the segment first enters the box, as a parameter from 0 to 1. The entry and not the
/// closest approach, or a shell that ends just short of a building would hit the ground
/// instead.
bool segment_enters_box(const Vector3& from, const Vector3& delta,
                        const CollideBox& box, f32& t_out) {
    f32 t_enter = 0.0f, t_exit = 1.0f;
    const f32 o[3] = {from.x, from.y, from.z};
    const f32 d[3] = {delta.x, delta.y, delta.z};
    const f32 c[3] = {box.centre.x, box.centre.y, box.centre.z};
    const f32 h[3] = {box.half.x, box.half.y, box.half.z};
    for (int i = 0; i < 3; i++) {
        const f32 lo = c[i] - h[i], hi = c[i] + h[i];
        if (std::abs(d[i]) < 1e-9f) {
            if (o[i] < lo || o[i] > hi) return false; // parallel and outside
            continue;
        }
        f32 t1 = (lo - o[i]) / d[i];
        f32 t2 = (hi - o[i]) / d[i];
        if (t1 > t2) std::swap(t1, t2);
        t_enter = std::max(t_enter, t1);
        t_exit = std::min(t_exit, t2);
        if (t_enter > t_exit) return false;
    }
    t_out = t_enter;
    return true;
}

// Geometry only; whether the script agrees is asked elsewhere.
bool segment_enters_entity(const Vector3& from, const Vector3& delta,
                           const Entity& e, f32& t_out) {
    const auto& shape = e.collision_shape();
    if (shape.type == CollisionShapeType::NONE)
        return false;
    const auto box = world_collision_box(e);
    const Vector3 offset{from.x-box.center.x, from.y-box.center.y, from.z-box.center.z};
    const auto dot3 = [](const Vector3& a, const Vector3& b) {
        return a.x*b.x+a.y*b.y+a.z*b.z;
    };
    if (shape.type == CollisionShapeType::SPHERE) {
        // Not an ordinary bounded solution (Moho 0x1049d1d0): from exactly on the surface,
        // going inward, the answer can lie beyond the end. Kept as it is in retail.
        const f32 len = std::sqrt(dot3(delta, delta));
        if (len == 0) return false;
        const f32 extent = len*.5f;
        const Vector3 dir{delta.x/len,delta.y/len,delta.z/len};
        const Vector3 mid{offset.x+delta.x*.5f,offset.y+delta.y*.5f,offset.z+delta.z*.5f};
        const f32 a0 = dot3(mid,mid)-shape.sx*shape.sx;
        const f32 a1 = dot3(mid,dir);
        const f32 disc = a1*a1-a0;
        if (disc < 0) return false;
        const f32 sum = extent*extent+a0, twice = 2*extent*a1;
        const f32 qm = sum-twice, qp = sum+twice;
        f32 distance;
        if (qm*qp <= 0) {
            const f32 root=std::sqrt(disc);
            distance=qm > 0 ? -a1-root : -a1+root;
        } else {
            if (qm <= 0 || std::abs(a1) >= extent) return false;
            distance=disc >= 1e-6f ? -a1-std::sqrt(disc) : -a1;
        }
        t_out = (distance+extent)/len;
        return true;
    }
    f32 lo = 0, hi = 1;
    for (int i=0; i<3; ++i) {
        const f32 p = dot3(offset, box.axis[i]), d = dot3(delta, box.axis[i]);
        if (d == 0) {
            if (p < -box.extent[i] || p > box.extent[i]) return false;
            continue;
        }
        f32 a = (-box.extent[i]-p)/d, b = (box.extent[i]-p)/d;
        if (a > b) std::swap(a,b);
        lo = std::max(lo,a); hi = std::min(hi,b);
        if (lo > hi) return false;
    }
    // A segment that lies wholly inside does not count; otherwise the first crossing does.
    if (lo == 0 && hi == 1) return false;
    t_out = lo;
    return true;
}

CollideBox entity_collision_bounds(const Entity& e) {
    const auto& shape = e.collision_shape();
    if (shape.type == CollisionShapeType::NONE)
        return {e.position(), {0, 0, 0}};
    const auto box = world_collision_box(e);
    if (shape.type == CollisionShapeType::SPHERE)
        return {box.center, {shape.sx, shape.sx, shape.sx}};
    Vector3 half{};
    for (int i = 0; i < 3; ++i) {
        half.x += std::abs(box.axis[i].x) * box.extent[i];
        half.y += std::abs(box.axis[i].y) * box.extent[i];
        half.z += std::abs(box.axis[i].z) * box.extent[i];
    }
    return {box.center, half};
}

bool area_query_hits_entity(const Vector3& origin, f32 radius, const Entity& e) {
    // Only for a radius above 3 (FAF 0x007220c8). 0.707 is retail's own number, and an exact
    // test here would let others in.
    if (e.collision_shape().type != CollisionShapeType::NONE && radius > 3.f) {
        const auto box = entity_collision_bounds(e);
        const f32 inner = .707f * radius;
        if (std::abs(origin.x - box.centre.x) <= inner + box.half.x &&
            std::abs(origin.y - box.centre.y) <= inner + box.half.y &&
            std::abs(origin.z - box.centre.z) <= inner + box.half.z)
            return true;
    }
    return sphere_hits_entity(origin, radius, e);
}

bool point_inside_entity(const Vector3& point, const Entity& e) {
    const auto& shape = e.collision_shape();
    if (shape.type == CollisionShapeType::NONE) return false;
    const auto box = world_collision_box(e);
    const Vector3 offset{point.x-box.center.x, point.y-box.center.y, point.z-box.center.z};
    // FAF 0x004feb60, 0x004ff450.
    if (shape.type == CollisionShapeType::SPHERE)
        return offset.x*offset.x+offset.z*offset.z+offset.y*offset.y < shape.sx*shape.sx;
    for (int i = 0; i < 3; ++i) {
        const auto& a = box.axis[i];
        if (std::abs(offset.x*a.x+offset.y*a.y+offset.z*a.z) > box.extent[i])
            return false;
    }
    return true;
}

bool sphere_hits_entity(const Vector3& origin, f32 radius, const Entity& e) {
    const auto& shape = e.collision_shape();
    if (shape.type == CollisionShapeType::NONE)
        return false;
    const auto box = world_collision_box(e);
    const Vector3 offset{origin.x-box.center.x, origin.y-box.center.y, origin.z-box.center.z};
    if (shape.type == CollisionShapeType::SPHERE) {
        const f32 r = radius+shape.sx;
        return offset.x*offset.x+offset.y*offset.y+offset.z*offset.z < r*r;
    }
    f32 distance2 = 0;
    for (int i=0; i<3; ++i) {
        const auto& a = box.axis[i];
        const f32 d = std::max(0.f, std::abs(offset.x*a.x+offset.y*a.y+offset.z*a.z)-box.extent[i]);
        distance2 += d*d;
    }
    // Strictly less (Moho 0x100eb0f3).
    return distance2 < radius*radius;
}

bool sphere_hits_collide_box(const Vector3& origin, f32 radius,
                             const CollideBox& box) {
    // The closest point of the box to the middle of the sphere.
    const f32 dx = std::max(0.0f, std::abs(origin.x - box.centre.x) - box.half.x);
    const f32 dy = std::max(0.0f, std::abs(origin.y - box.centre.y) - box.half.y);
    const f32 dz = std::max(0.0f, std::abs(origin.z - box.centre.z) - box.half.z);
    return dx * dx + dy * dy + dz * dz <= radius * radius;
}

bool lua_collision_allowed(lua_State* L, Entity& other, int proj_ref) {
    // Without OnCollisionCheck the answer is no (FAF 0x0069f6b0).
    if (!L || other.lua_table_ref() < 0) return false;
    lua_rawgeti(L, LUA_REGISTRYINDEX, other.lua_table_ref());
    if (!lua_istable(L, -1)) { lua_pop(L, 1); return false; }
    lua_pushstring(L, "OnCollisionCheck");
    lua_gettable(L, -2);
    // Any true value counts, not only a function.
    if (!lua_toboolean(L, -1)) { lua_pop(L, 2); return false; }
    lua_pushvalue(L, -2);                              // self
    if (proj_ref >= 0) lua_rawgeti(L, LUA_REGISTRYINDEX, proj_ref);
    else lua_pushnil(L); // native 69fe38..4c also permits a null argument
    if (lua_pcall(L, 2, 1, 0) != 0) {
        // Names the object: an error here means that a shot goes through a unit.
        static std::set<std::string> warned;
        const std::string bp = other.blueprint_id();
        if (warned.insert(bp).second) {
            spdlog::warn("OnCollisionCheck error (hit entity bp='{}', "
                         "isUnit={} isProj={} isBeam={}): {} — the collision is "
                         "REFUSED, so this shot deals no damage",
                         bp.empty() ? "(none)" : bp, other.is_unit() ? 1 : 0,
                         other.is_projectile() ? 1 : 0,
                         other.is_collision_beam() ? 1 : 0,
                         lua_tostring(L, -1));
        }
        lua_pop(L, 2);
        return false;
    }
    bool allowed = lua_toboolean(L, -1) != 0;
    lua_pop(L, 2); // result + entity table
    return allowed;
}

namespace {

} // namespace

void Projectile::record_impact(ImpactType type, u32 target_id,
                               const Vector3& at, f32 fraction) {
    if (impact_pending) return; // first hit wins, as in retail
    impact_pending = true;
    pending_type = type;
    pending_target_id = target_id;
    pending_position = at;
    // The position is published with all others at the end of the beat, so another projectile
    // still sees the old one.
    set_position(at);
    set_staged_motion_scale(fraction > .001f ? 1.0f / fraction : 1000.0f);

    // An impact without a target is a miss.
    if (AaStats::instance().enabled())
        AaStats::instance().record_impact(entity_id(), target_id != 0,
                                          static_cast<int>(type));
    if (CombatTally::on()) CombatTally::instance().ended(entity_id(), static_cast<int>(type));

    // OSC_PROJ_TRACE=1 names what stopped each projectile.
    static const bool trace = std::getenv("OSC_PROJ_TRACE") != nullptr;
    if (trace) {
        spdlog::info("PROJTRACE #{} bp={} impact={} target={} at=({:.2f},"
                     "{:.2f},{:.2f}) vel=({:.2f},{:.2f},{:.2f}) lastTick={} "
                     "tracking={} trackTgt={} turnRate={:.1f}",
                     entity_id(), blueprint_id(), impact_type_name(type),
                     target_id, at.x, at.y, at.z, velocity.x, velocity.y,
                     velocity.z, last_tick, tracking ? 1 : 0,
                     target_entity_id, turn_rate);
    }
}

void Projectile::call_script(lua_State* L, const char* method) {
    if (!L || lua_table_ref() < 0) return;
    lua_rawgeti(L, LUA_REGISTRYINDEX, lua_table_ref());
    if (!lua_istable(L, -1)) { lua_pop(L, 1); return; }
    lua_pushstring(L, method);
    lua_gettable(L, -2);
    if (!lua_isfunction(L, -1)) { lua_pop(L, 2); return; }
    lua_pushvalue(L, -2); // self
    if (lua_pcall(L, 1, 0, 0) != 0) {
        spdlog::warn("Projectile {} error: {}", method, lua_tostring(L, -1));
        lua_pop(L, 1);
    }
    lua_pop(L, 1); // projectile table
}

void Projectile::unregister(lua_State* L, EntityRegistry& registry) {
    mark_destroyed();
    // Without an impact it counts as a miss of its own kind.
    if (AaStats::instance().enabled())
        AaStats::instance().finalize(entity_id());
    // The script may have asked for its end, which comes when the tick is over.
    if (destroy_queued()) return;
    if (lua_table_ref() >= 0 && L) {
        // Cleared first, since scripts may still hold the table.
        lua_rawgeti(L, LUA_REGISTRYINDEX, lua_table_ref());
        if (lua_istable(L, -1)) {
            lua_pushstring(L, "_c_object");
            lua_pushlightuserdata(L, nullptr);
            lua_rawset(L, -3);
        }
        lua_pop(L, 1);
        luaL_unref(L, LUA_REGISTRYINDEX, lua_table_ref());
        set_lua_table_ref(-2); // LUA_NOREF
    }
    registry.unregister_entity(entity_id());
}

void Projectile::update(f64 dt, EntityRegistry& registry, lua_State* L,
                         const map::Terrain* terrain) {
    if (destroyed()) return;
    // An aim that asks "has this moved yet this tick" asks it of missiles too.
    set_last_update_tick(registry.current_tick());

    // An impact is told to the script one tick after it was found, as in retail (Moho
    // 0x1027e430, 0x1027cfe0). FAF's Projectile.lua reckons with it when it corrects for the
    // target's motion.
    if (impact_pending) {
        dispatch_impact(L, registry);
        return;
    }

    // Made below the plane it is to be destroyed by: gone, without an impact
    // (Moho 0x1027cf37).
    if (born_in_water && destroy_on_water) {
        call_script(L, "Destroy");
        return;
    }
    born_in_water = false;

    // A weapon without a ProjectileId hits at once (Moho 0x102b2353). The damage still comes
    // from the script; retail uses the blueprint's number there.
    if (instant_impact) {
        Entity* tgt = target_entity_id ? registry.find(target_entity_id)
                                       : nullptr;
        if (tgt && !tgt->destroyed()) {
            set_position(tgt->position());
            record_impact(entity_impact_type(*tgt, in_water),
                          tgt->entity_id(), tgt->position());
        } else {
            // No target entity: the ground, or the target has died since the shot.
            set_position(target_position);
            record_impact(ImpactType::Terrain, 0, target_position);
        }
        // It does not fly there, so nothing must be drawn between.
        snap_presentation_transform();
        snap_sim_position();
        return;
    }

    fly(dt, registry, L, terrain);
    if (scale_velocity.x != 0 || scale_velocity.y != 0 || scale_velocity.z != 0) // exe 0x006a2973
        set_scale(scale_x() + 0.1f * scale_velocity.x, scale_y() + 0.1f * scale_velocity.y, scale_z() + 0.1f * scale_velocity.z);

    // Its life ends after its last move: only when it met nothing is the tick compared with its
    // last one (exe 0x006a2f93).
    if (!destroyed() && !impact_pending && registry.current_tick() >= last_tick)
        record_impact(in_water ? ImpactType::Underwater : ImpactType::Air, 0,
                      position());
}

/// Where a missile that zigzags steers (exe 0x006a36e6 to 0x006a39f5, FAF 0x0069cc56): not
/// for its target but for a place beside its way to it, which lies one second of flight at
/// MaxSpeed ahead. How far beside is drawn anew every ZigZagFrequency seconds, up to
/// MaxZigZag on each axis, and gets less within MaxZigZag of the target. It is the turn rate
/// that takes it there: one that cannot turn flies straight on, whatever its MaxZigZag.
Vector3 Projectile::beside_its_way(const Vector3& way, f32 to_target,
                                   EntityRegistry& registry, const map::Terrain* terrain) {
    if (max_zig_zag <= 0 || zig_zag_freq <= 0) return way;
    const u32 now = registry.current_tick();
    if (now >= zig_zag_until) {
        auto& rng = registry.sim_random();
        zig_zag_offset.x = rng.range(-max_zig_zag, max_zig_zag);
        zig_zag_offset.y = rng.range(-max_zig_zag, max_zig_zag);
        zig_zag_offset.z = rng.range(-max_zig_zag, max_zig_zag);
        zig_zag_until = now + static_cast<u32>(std::floor(zig_zag_freq * 10.0f)); // 0x00673c60
    }
    const Vector3 from = position();
    const f32 far = length(way), on = far > 0 ? max_speed / far : 0;
    const f32 aside = std::min(1.0f, to_target / max_zig_zag);
    const f32 straight = from.y + way.y * on; // how high its own way is there
    Vector3 place{from.x + way.x * on + zig_zag_offset.x * aside,
                  straight + zig_zag_offset.y * aside,
                  from.z + way.z * on + zig_zag_offset.z * aside};
    // Half an ogrid over the ground, and over the water unless it stays under it, is as low
    // as the draw takes it. Where its own way is lower than that, it may be as low.
    if (terrain) {
        const auto no_lower = [&](f32 height) {
            place.y = std::max(place.y, std::min(straight, height + 0.5f));
        };
        no_lower(terrain->get_terrain_height(place.x, place.z));
        if (!stay_underwater && terrain->has_water()) no_lower(terrain->water_elevation());
    }
    return {place.x - from.x, place.y - from.y, place.z - from.z};
}

void Projectile::fly(f64 dt, EntityRegistry& registry, lua_State* L,
                     const map::Terrain* terrain) {
    // The position goes by the mean of the old and the new velocity (Moho 0x1027d44d). With the
    // new one alone ballistic shells would fall short.
    const Vector3 previous_velocity = velocity;

    // The facing after this tick. TurnRate limits how fast it comes round. SetTurnRate is in
    // degrees a second.
    Quaternion turn = orientation();
    const f32 max_turn = turn_rate * 3.14159265f / 180.0f * static_cast<f32>(dt);

    // Acceleration pushes along the facing, not the velocity: strategic missiles start without
    // a speed. A negative one brakes, as for vanilla's torpedoes in the water.
    const auto accelerate = [&] {
        if (acceleration == 0) return;
        const Vector3 facing = quat_rotate(turn, Vector3{0, 0, 1});
        velocity.x += facing.x * acceleration * static_cast<f32>(dt);
        velocity.y += facing.y * acceleration * static_cast<f32>(dt);
        velocity.z += facing.z * acceleration * static_cast<f32>(dt);
    };

    // One that homes is not ballistic (exe 0x006a29ee): gravity does not touch it.
    const bool homes = tracking;
    if (!homes) {
        velocity.y += ballistic_accel * static_cast<f32>(dt);
        accelerate();
        if (velocity_align) turn = turned_towards(turn, velocity, max_turn);
    }

    // The facing is steered, and the velocity follows it. Under VelocityAlign only its part
    // along the new facing is left (exe 0x006a3c34), so a turn costs speed.

    // Without a target entity it homes on the place. Every missile with TrackTargetGround does,
    // since its script calls SetNewTargetGround.
    if (tracking) {
        const bool lost = !has_target(registry);
        if (lost) {
            // Its target is gone. The script hears of it, and then it homes no more, whatever
            // OnLostTarget says about TrackTarget (exe 0x006a33d3). FAF's flies on and asks its
            // weapon a tick later for its target; without one it ends after
            // OnLostTargetLifetime.
            call_script(L, "OnLostTarget");
            tracking = false;
        }
        if (!lost || knows_the_place) {
            // Without an entity the stored place is the target. On an entity it is the point
            // its weapon aimed at (0x006a339a).
            const Entity* target =
                lost || target_entity_id == 0 ? nullptr : registry.find(target_entity_id);
            if (target) target_position = vanilla_bone_aim_point(*target, aim_bone_index);
            Vector3 aim = target_position;
            // Aims where the target will be: the time to get there at MaxSpeed, reckoned twice.
            // Without a MaxSpeed there is no lead (0x006a3436).
            if (lead_target && target && max_speed > 0) {
                const Vector3 v = Unit::tick_velocity_of(*target);
                const Vector3 now = aim;
                const Vector3 from = position();
                for (int step = 0; step < 2; ++step) {
                    const f32 dx = aim.x - from.x, dy = aim.y - from.y,
                              dz = aim.z - from.z;
                    const f32 ticks = std::sqrt(dx * dx + dy * dy + dz * dz) /
                                      (max_speed * 0.1f);
                    aim = {now.x + v.x * ticks, now.y + v.y * ticks,
                           now.z + v.z * ticks};
                }
            }
            // StayUnderwater forbids aiming above the plane while submerged.
            if (stay_underwater && terrain && terrain->has_water()) {
                aim.y = std::min(aim.y, terrain->water_elevation() - 0.25f);
            }

            f32 tx = aim.x - position().x;
            f32 ty = aim.y - position().y;
            f32 tz = aim.z - position().z;
            const f32 to_target = std::sqrt(tx * tx + ty * ty + tz * tz);
            // In the water, what it has behind it is not looked for above or below: it
            // comes round level (exe 0x006a364e..0x006a36e0).
            const bool under = stay_underwater && in_water && terrain && terrain->has_water();
            if (under) {
                const Vector3 ahead = quat_rotate(orientation(), Vector3{0, 0, 1});
                if (ahead.x * tx + ahead.y * ty + ahead.z * tz < 0) ty = 0;
            }
            turn = turned_towards(
                turn, beside_its_way(Vector3{tx, ty, tz}, to_target, registry, terrain), max_turn);
            // And it does not point out of the water: its nose, one ogrid ahead, rises
            // to the surface at most (exe 0x006a3a27..0x006a3b9a).
            Vector3 way = quat_rotate(turn, Vector3{0, 0, 1});
            if (under && way.y > 0) {
                const f32 room = (terrain->water_elevation() - position().y) / way.y;
                if (room < 1) {
                    way.y *= room;
                    if (way.x * way.x + way.y * way.y + way.z * way.z < 1e-6f)
                        way = quat_rotate(turn, Vector3{0, 1, 0});
                    turn = orientation_facing(way);
                    way = quat_rotate(turn, Vector3{0, 0, 1});
                }
            }
            if (velocity_align) {
                const f32 along = velocity.x * way.x + velocity.y * way.y + velocity.z * way.z;
                velocity = {way.x * along, way.y * along, way.z * along};
            }
        }
    }
    if (homes) accelerate();

    // Holds whenever there is a MaxSpeed, with or without an acceleration (Moho 0x1027d344).
    // There is no drag.
    if (max_speed > 0) {
        f32 spd = length(velocity);
        if (spd > max_speed && spd > 0.001f) {
            f32 scale = max_speed / spd;
            velocity.x *= scale;
            velocity.y *= scale;
            velocity.z *= scale;
        }
    }

    // StayUpright takes the roll out and leaves the nose where it is (exe 0x006a2c3a).
    if (const Vector3 nose = quat_rotate(turn, Vector3{0, 0, 1});
        stay_upright && nose.x * nose.x + nose.z * nose.z > 1e-6f)
        turn = orientation_facing(nose);

    const Vector3 from = position();
    const f32 half_dt = static_cast<f32>(dt) * 0.5f;
    Vector3 delta{(previous_velocity.x + velocity.x) * half_dt,
                  (previous_velocity.y + velocity.y) * half_dt,
                  (previous_velocity.z + velocity.z) * half_dt};

    Vector3 pos{from.x + delta.x, from.y + delta.y, from.z + delta.z};

    // What stays under water is held down once it is in it (exe 0x006a2f31..0x006a2f79:
    // both flags, and the height only). A torpedo made above the water falls there first.
    if (stay_underwater && in_water && terrain && terrain->has_water())
        pos.y = std::min(pos.y, terrain->water_elevation() - 0.01f);

    if (!set_position(pos)) {
        velocity = {}; // it falls from where it is, or its time runs out
        return;
    }

    // OSC_PROJ_PATH=1 logs the path of what homes, OSC_PROJ_PATH=all of every projectile.
    static const char* path_env = std::getenv("OSC_PROJ_PATH");
    static const bool path_trace = path_env != nullptr;
    static const bool path_all =
        path_env != nullptr && std::string(path_env) == "all";
    if (path_trace && (tracking || path_all)) {
        spdlog::info("PROJPATH #{} {} pos=({:.9g},{:.9g},{:.9g}) "
                     "vel=({:.9g},{:.9g},{:.9g}) tgt=({:.9g},{:.9g},{:.9g}) "
                     "turn={:.0f} ground={:.2f}",
                     entity_id(), blueprint_id(), pos.x, pos.y, pos.z,
                     velocity.x, velocity.y, velocity.z, target_position.x,
                     target_position.y, target_position.z, turn_rate,
                     terrain ? terrain->get_surface_height(pos.x, pos.z) : 0.0f);
    }

    const f32 rot_rate2 = angular_velocity.x * angular_velocity.x +
                          angular_velocity.y * angular_velocity.y +
                          angular_velocity.z * angular_velocity.z;
    // RotationalVelocity (exe 0x006a2d94). About the nose under VelocityAlign or TrackTarget,
    // about its own up under StayUpright, else about the axis it was given, always at the same
    // rate. The axis is in the frame of the body and the rate in radians a second.
    if (rot_rate2 > 0.0f) {
        const f32 rate = std::sqrt(rot_rate2);
        Vector3 axis;
        if (velocity_align || tracking) {
            axis = {0, 0, 1};  // roll about the nose
        } else if (stay_upright) {
            axis = {0, 1, 0};  // yaw about own up
        } else {
            axis = {angular_velocity.x / rate, angular_velocity.y / rate,
                    angular_velocity.z / rate};  // free tumble
        }
        const f32 half = rate * static_cast<f32>(dt) * 0.5f;
        const auto [s, c] = maths::sincos(half);
        const Quaternion delta{axis.x * s, axis.y * s, axis.z * s, c};
        turn = quat_multiply(turn, delta);
    }
    set_orientation(turn);

    if (!collision_enabled) return;

    // The ground is asked before the water, because in FAF it decides about it: a torpedo that
    // reaches the seabed in the same step hits that and not the surface, and a shell that
    // buries itself in the bank never entered the water.
    bool terrain_hit = false;
    f32 terrain_t = 2.0f;
    Vector3 terrain_at = pos;
    if (collide_surface && terrain) {
        // Finds a crossing in either direction. One that starts and stays below the ground is
        // caught at once; one that comes out of it is not.
        const f32 step_len = std::sqrt(
            delta.x * delta.x + delta.y * delta.y + delta.z * delta.z);
        const f32 hit_dist = terrain_hit_distance(from, pos, *terrain);
        if (hit_dist <= step_len) {
            const f32 t = step_len > 1e-4f ? std::clamp(hit_dist / step_len, 0.0f, 1.0f) : 0.0f;
            const Vector3 at{from.x + delta.x * t, from.y + delta.y * t, from.z + delta.z * t};
            if (faf_ground_beyond_the_map() ||
                (at.x >= 0 && at.z >= 0 && at.x <= static_cast<f32>(terrain->map_width()) &&
                 at.z <= static_cast<f32>(terrain->map_height()))) {
                terrain_hit = true;
                terrain_t = t;
                terrain_at = at;
            }
        }
    }

    // Without CollideSurface nothing is asked at all, and in_water stays as it was (exe
    // 0x006a3d21).
    bool water_hit = false;
    if (collide_surface && terrain && terrain->has_water()) {
        const f32 water = terrain->water_elevation();
        const bool now_in_water = pos.y < water;
        if (now_in_water != in_water) {
            // Where along the way it crossed the surface.
            f32 water_t = 1.0f;
            if (std::abs(delta.y) > 1e-5f)
                water_t = std::clamp((water - from.y) / delta.y, 0.0f, 1.0f);
            const bool ground_first = terrain_hit && terrain_t <= water_t;
            // The original tells the script before it looks at the ground. FAF
            // leaves a shell that is buried in a bank out of the water.
            if (!ground_first || !faf_ground_before_water()) {
                in_water = now_in_water;
                call_script(L, now_in_water ? "OnEnterWater" : "OnExitWater");
                if (destroyed()) return;
            }
            // DestroyOnWater makes the plane a surface to hit, like the ground
            // and instead of it: whichever comes first. So a torpedo passes the
            // plane and strikes the seabed.
            if (now_in_water && destroy_on_water && !ground_first) {
                water_hit = true;
                terrain_hit = true;
                terrain_t = water_t;
                terrain_at = pos;
                if (std::abs(delta.y) > 1e-5f)
                    terrain_at = Vector3{from.x + delta.x * water_t, water,
                                         from.z + delta.z * water_t};
            }
        }
    }

    // The ground and the bodies are compared by how far along the way they are met. The origin
    // of a unit is on the ground, so the order of the tests must not decide.

    // A crossing, not "at or below": otherwise what runs along the ground or the seabed would
    // hit it at once.
    // Every unit, shield and projectile on the way is a candidate, not only the target; the
    // script of each decides whether it is hit.
    u32 best_id = 0;
    f32 best_t = 0.0f;
    Vector3 best_at = pos;
    std::vector<u32> rejected;
    bool assigned_unshaped_projectile = false;
    if (collide_entity) {
        auto* target = registry.find(target_entity_id);
        assigned_unshaped_projectile = target && !target->destroyed() &&
            target->is_projectile() &&
            target->collision_shape().type == CollisionShapeType::NONE;
        if (assigned_unshaped_projectile) {
            // A target projectile without a body is met by nearness (FAF 0x0069d634), and
            // nothing else is looked for.
            const auto p = target->published_position();
            const auto movement = target->published_movement();
            const f32 step2 = delta.x*delta.x + delta.y*delta.y + delta.z*delta.z;
            const f32 fraction = step2 > 0 ? std::clamp(
                ((p.x-from.x)*delta.x + (p.y-from.y)*delta.y + (p.z-from.z)*delta.z) / step2,
                0.0f, 1.0f) : 1.0f;
            // With no distance to go retail's comparison takes the end.
            const Vector3 gap{p.x-from.x-delta.x*fraction,
                              p.y-from.y-delta.y*fraction,
                              p.z-from.z-delta.z*fraction};
            const f32 gap2 = gap.x*gap.x + gap.y*gap.y + gap.z*gap.z;
            const f32 radius2 = movement.x*movement.x + movement.y*movement.y +
                                movement.z*movement.z + .5f;
            const u32 id = target->entity_id();
            if (gap2 <= radius2 && lua_collision_allowed(L, *target, lua_table_ref())) {
                // The impact is at the end of the step, not at the nearest point.
                record_impact(ImpactType::Projectile, id, pos, fraction);
                return;
            }
        }
    }
    if (collide_entity && !assigned_unshaped_projectile) {
        const f32 step = length(delta);
        // With hardly any travel retail looks for overlaps within 1 ogrid instead (FAF
        // 0x0069d831).
        const bool overlap_query = step < 0.01f;
        // The way is made longer at both ends, by a tenth in vanilla and a hundredth in FAF, so
        // that a contact exactly at the end counts.
        const f32 margin = step > 1e-4f ? step *
            (faf_narrow_projectile_collision_margin() ? 0.01f : 0.1f) : 0.0f;
        const f32 ext_len = step + 2.0f * margin;
        const f32 inv_step = step > 1e-4f ? 1.0f / step : 0.0f;
        const Vector3 dir{delta.x * inv_step, delta.y * inv_step,
                          delta.z * inv_step};
        const Vector3 ext_from{from.x - dir.x * margin, from.y - dir.y * margin,
                               from.z - dir.z * margin};
        const Vector3 ext_delta{delta.x + dir.x * 2.0f * margin,
                                delta.y + dir.y * 2.0f * margin,
                                delta.z + dir.z * 2.0f * margin};
        // By the bounds of each body along the whole longer way.
        const auto candidates = overlap_query
            ? (terrain_hit ? std::vector<u32>{} : registry.collect_shot_obstacles_in_rect(
                from.x-1, from.z-1, from.x+1, from.z+1))
            : registry.collect_shot_obstacles_in_rect(
                std::min(ext_from.x, ext_from.x+ext_delta.x),
                std::min(ext_from.z, ext_from.z+ext_delta.z),
                std::max(ext_from.x, ext_from.x+ext_delta.x),
                std::max(ext_from.z, ext_from.z+ext_delta.z));

        // Whether the way meets it, and where. How far that is counts from the start
        // of the LENGTHENED way (EXE 0x505e9a: from the start it was given), and the
        // ground's from the start of the tick's: so a body is a tenth of the way
        // further off than it is, in FAF a hundredth, and what stands on the ground
        // just behind where a shot comes down is not hit.
        const auto meets = [&](u32 eid, f32& t, Vector3& at) {
            if (eid == entity_id()) return false;
            auto* e = registry.find(eid);
            if (!e || e->destroyed()) return false;
            if (e->entity_id() == launcher_id) return false;
            if (e->is_collision_beam()) return false;
            // Without a body it cannot be hit, or units would stop each other's shells.
            if (!entity_has_collision_volume(*e)) return false;
            f32 t_ext = 0;
            const bool enters = overlap_query ? sphere_hits_entity(from, 1.0f, *e)
                : segment_enters_entity(ext_from, ext_delta, *e, t_ext);
            // For the log: the numbers of every candidate.
            static const bool query_trace = std::getenv("OSC_COLLISION_QUERY_TRACE") != nullptr;
            static const bool prop_query_trace = query_trace &&
                std::string(std::getenv("OSC_COLLISION_QUERY_TRACE")) == "props";
            if (prop_query_trace && !overlap_query && e->is_prop() &&
                e->collision_shape().type == CollisionShapeType::BOX) {
                const auto b = world_collision_box(*e);
                spdlog::info("PROJBOXQUERY proj={} other={} from=({:.9g},{:.9g},{:.9g}) "
                    "delta=({:.9g},{:.9g},{:.9g}) "
                    "box=({:.9g},{:.9g},{:.9g},{:.9g},{:.9g},{:.9g},"
                    "{:.9g},{:.9g},{:.9g},{:.9g},{:.9g},{:.9g},{:.9g},{:.9g},{:.9g}) enters={}",
                    entity_id(), eid, ext_from.x,ext_from.y,ext_from.z,
                    ext_delta.x,ext_delta.y,ext_delta.z,
                    b.center.x,b.center.y,b.center.z,
                    b.axis[0].x,b.axis[0].y,b.axis[0].z,
                    b.axis[1].x,b.axis[1].y,b.axis[1].z,
                    b.axis[2].x,b.axis[2].y,b.axis[2].z,
                    b.extent[0],b.extent[1],b.extent[2], enters ? 1 : 0);
            }
            if (query_trace && !overlap_query && !e->is_unit() && !e->is_prop() &&
                !e->is_projectile() && !e->is_shield() &&
                e->collision_shape().type == CollisionShapeType::SPHERE) {
                const auto bounds = entity_collision_bounds(*e);
                spdlog::info("PROJQUERY proj={} other={} from=({:.9g},{:.9g},{:.9g}) "
                    "delta=({:.9g},{:.9g},{:.9g}) sphere=({:.9g},{:.9g},{:.9g},{:.9g}) enters={}",
                    entity_id(), eid, ext_from.x,ext_from.y,ext_from.z,
                    ext_delta.x,ext_delta.y,ext_delta.z,
                    bounds.centre.x,bounds.centre.y,bounds.centre.z,
                    e->collision_shape().sx, enters ? 1 : 0);
            }
            if (!enters)
                return false;
            t = overlap_query ? 0.0f : t_ext * ext_len * inv_step;
            at = overlap_query ? from : Vector3{ext_from.x + ext_delta.x * t_ext,
                                                ext_from.y + ext_delta.y * t_ext,
                                                ext_from.z + ext_delta.z * t_ext};
            return true;
        };
        // Only what is nearer than the ground is asked whether it is hit.
        const f32 ground_t = terrain_hit ? terrain_t : std::numeric_limits<f32>::max();
        best_t = ground_t;
        if (!shots_ask_the_grid()) {
            const auto pick_nearest = [&] {
                best_id = 0;
                best_t = ground_t;
                for (u32 eid : candidates) {
                    f32 t = 0;
                    Vector3 at;
                    if (std::find(rejected.begin(), rejected.end(), eid) != rejected.end() ||
                        !meets(eid, t, at) || t >= best_t)
                        continue;
                    best_id = eid;
                    best_t = t;
                    best_at = at;
                }
            };
            pick_nearest();
            // The nearest whose script agrees. One that refuses must not hide those behind it:
            // a nuke goes through a shield, and then hits the base.
            while (best_id != 0) {
                auto* e = registry.find(best_id);
                if (e && lua_collision_allowed(L, *e, lua_table_ref())) break;
                rejected.push_back(best_id);
                pick_nearest();
            }
        } else {
            // Vanilla takes the first that agrees. After it only the shield of the
            // very unit it took is looked at (EXE 0x6a45ce..0x6a4635).
            const Vector3 ext_to{ext_from.x + ext_delta.x, ext_from.y + ext_delta.y,
                                 ext_from.z + ext_delta.z};
            for (const u32 eid : overlap_query ? candidates
                                               : registry.in_grid_order(candidates, ext_from, ext_to)) {
                auto* e = registry.find(eid);
                const auto* taken = best_id ? registry.find(best_id) : nullptr;
                if (!e || (best_id && !(taken && taken->is_unit() && e->is_shield() &&
                                        static_cast<const Shield*>(e)->owner_id == best_id)))
                    continue;
                f32 t = 0;
                Vector3 at;
                if (!meets(eid, t, at) || t >= best_t ||
                    !lua_collision_allowed(L, *e, lua_table_ref()))
                    continue;
                best_id = eid;
                best_t = t;
                best_at = at;
            }
        }
        if (overlap_query && best_id) {
            // An overlap comes before the detonation height.
            record_impact(entity_impact_type(*registry.find(best_id), in_water),
                          best_id, from, 0);
            return;
        }
    }

    // The detonation height comes last and overrides a hit (Moho 0x1027ef42). It triggers by
    // the surface, but its place is worked out from the ground, even over water.
    if (terrain && !assigned_unshaped_projectile) {
        const f32 height = pos.y - terrain->get_surface_height(pos.x, pos.z);
        const f32 above = effective_detonate_above(), below = effective_detonate_below();
        const f32 plane = below > 0 && height < below && delta.y < 0 ? below :
                          above > 0 && height > above && delta.y > 0 ? above : 0;
        if (plane > 0) {
            const f32 terrain_y = terrain->get_terrain_height(pos.x, pos.z);
            const f32 t = std::clamp((plane + terrain_y - from.y) / delta.y, .1f, 1.f);
            // The entity that was hit stays recorded.
            record_impact(ImpactType::Air, best_id,
                          {from.x + delta.x*t, from.y + delta.y*t, from.z + delta.z*t}, t);
            return;
        }
    }

    // What is met is nearer than the ground, or it would not have been taken.
    if (best_id != 0) {
        // Names the class and the body: "Unit" is also said of an entity that is nothing else.
        static const bool hit_trace = std::getenv("OSC_PROJ_TRACE") != nullptr;
        if (hit_trace) {
            auto* he = registry.find(best_id);
            const auto hb = entity_collide_box(*he);
            spdlog::info("PROJHIT proj#{} hit#{} bp='{}' isUnit={} isProp={} "
                         "isShield={} isProj={} box=({:.2f},{:.2f},{:.2f})@"
                         "({:.2f},{:.2f},{:.2f}) pos=({:.2f},{:.2f},{:.2f})",
                         entity_id(), best_id, he->blueprint_id(),
                         he->is_unit() ? 1 : 0, he->is_prop() ? 1 : 0,
                         he->is_shield() ? 1 : 0, he->is_projectile() ? 1 : 0,
                         hb.half.x, hb.half.y, hb.half.z,
                         hb.centre.x, hb.centre.y, hb.centre.z,
                         he->position().x, he->position().y,
                         he->position().z);
        }
        record_impact(entity_impact_type(*registry.find(best_id), in_water),
                      best_id, best_at, best_t);
        return;
    }

    if (terrain_hit) {
        // A bounce: about the normal of the ground, slowed by BounceVelDamp, and no impact.
        if (!water_hit && bounces_left > 0 && terrain) {
            --bounces_left;
            Vector3 n = terrain_normal(*terrain, terrain_at.x, terrain_at.z);
            f32 vn = velocity.x * n.x + velocity.y * n.y + velocity.z * n.z;
            velocity.x = (velocity.x - 2 * vn * n.x) * bounce_vel_damp;
            velocity.y = (velocity.y - 2 * vn * n.y) * bounce_vel_damp;
            velocity.z = (velocity.z - 2 * vn * n.z) * bounce_vel_damp;
            set_position(Vector3{terrain_at.x + n.x * 0.05f,
                                 terrain_at.y + n.y * 0.05f,
                                 terrain_at.z + n.z * 0.05f});
            const f32 fraction = terrain_t * .95f;
            set_staged_motion_scale(fraction > .001f ? 1.0f / fraction : 1000.0f);
            return;
        }
        record_impact(water_hit ? ImpactType::Water : ImpactType::Terrain, 0,
                      terrain_at, terrain_t);
    }
}

void Projectile::dispatch_impact(lua_State* L, EntityRegistry& registry) {
    impact_pending = false;

    Entity* target = pending_target_id
                         ? registry.find(pending_target_id)
                         : nullptr;
    if (target && target->destroyed()) target = nullptr;
    const auto end = Weapon::end_of_shot(target_entity_id, target);

    if (!L) {
        unregister(L, registry);
        return;
    }

    // The engine only tells the script; the damage is the script's.
    bool lua_handled = false;
    bool onimpact_errored = false;
    if (g_impact_census.enabled)
        g_impact_census.rows[blueprint_id()].events++;
    if (lua_table_ref() >= 0) {
        lua_rawgeti(L, LUA_REGISTRYINDEX, lua_table_ref());
        int ptbl = lua_gettop(L);

        // Read before OnImpact, which often ends in Destroy.
        int dd_state = CoverageAudit::DD_NIL;
        lua_pushstring(L, "DamageData");
        lua_gettable(L, ptbl);
        CoverageAudit::instance().record_damagedata_type(
            lua_typename(L, lua_type(L, -1)));
        if (lua_istable(L, -1)) {
            lua_pushstring(L, "DamageAmount");
            lua_gettable(L, -2);
            dd_state = lua_isnumber(L, -1) ? CoverageAudit::DD_TABLE
                                           : CoverageAudit::DD_EMPTY;
            lua_pop(L, 1);
        }
        lua_pop(L, 1); // DamageData

        lua_pushstring(L, "OnImpact");
        lua_gettable(L, ptbl);
        CoverageAudit::instance().record_impact(blueprint_id(), true,
                                                lua_isfunction(L, -1) != 0,
                                                dd_state);
        if (lua_isfunction(L, -1)) {
            if (g_impact_census.enabled)
                g_impact_census.rows[blueprint_id()].callable++;
            {
                lua_Debug ar;
                lua_pushvalue(L, -1);
                if (lua_getinfo(L, ">S", &ar))
                    CoverageAudit::instance().record_impact_source(
                        ar.source ? ar.source : "?", ar.linedefined);
            }
            lua_pushvalue(L, ptbl);
            // The scripts branch on this word.
            lua_pushstring(L, impact_type_name(pending_type));
            if (target && target->lua_table_ref() >= 0)
                lua_rawgeti(L, LUA_REGISTRYINDEX, target->lua_table_ref());
            else
                lua_pushnil(L);
            // The scripts name the launcher, so this scope says which projectile does the
            // damage.
            if (AaStats::instance().enabled())
                AaStats::instance().begin_impact_scope(entity_id());
            const CombatTally::Scope scope(CombatTally::on() ? CombatTally::instance().of_projectile(entity_id())
                                                             : CombatTally::Origin{});
            if (lua_pcall(L, 3, 0, 0) != 0) {
                spdlog::warn("Projectile OnImpact error: {}",
                             lua_tostring(L, -1));
                lua_pop(L, 1);
                onimpact_errored = true;
            } else {
                lua_handled = true;
                if (g_impact_census.enabled)
                    g_impact_census.rows[blueprint_id()].handled++;
                lua_pushstring(L, "Impacts");
                lua_gettable(L, ptbl);
                CoverageAudit::instance().record_impacts_field(
                    lua_isnumber(L, -1)
                        ? static_cast<int>(lua_tonumber(L, -1))
                        : -1);
                lua_pop(L, 1);
            }
            if (AaStats::instance().enabled())
                AaStats::instance().end_impact_scope();
        } else {
            lua_pop(L, 1);
        }
        lua_pop(L, 1); // ptbl
    } else {
        CoverageAudit::instance().record_impact(blueprint_id(), false, false,
                                                CoverageAudit::DD_NIL);
    }
    CoverageAudit::instance().record_impact_outcome(onimpact_errored,
                                                    !lua_handled);

    // A shot that no script handled did no damage. Logged once for each blueprint.
    if (!lua_handled) {
        static std::set<std::string> warned;
        const std::string& bp = blueprint_id();
        if (warned.insert(bp).second) {
            spdlog::warn("[projectile] {} impacted but no Lua handled it "
                         "({}) — the shot deals NO damage. Retail's damage is "
                         "entirely in DamageData/OnImpact; the engine has no "
                         "damage-application rule to substitute.",
                         bp.empty() ? "<no blueprint>" : bp,
                         lua_table_ref() < 0 ? "no Lua table"
                         : onimpact_errored ? "OnImpact raised"
                                            : "no callable OnImpact");
        }
    }

    // The script takes the projectile away, not the engine (exe 0x006a4950): one that it leaves
    // flies on. That one goes which no script answered is ours.
    pending_target_id = 0;
    // The weapon hears of it after the script, if the target is still there (0x006a4a0a).
    if (listening_weapon >= 0) {
        const auto* aimed = registry.find(target_entity_id);
        auto* from = registry.find(launcher_id);
        if (aimed && !aimed->destroyed() && from && from->is_unit() && !from->destroyed())
            if (auto* w = static_cast<Unit*>(from)->get_weapon(listening_weapon))
                w->hear_of_shot(end, static_cast<Unit&>(*from), registry, L);
    }
    if (lua_handled && !destroy_queued() && !destroyed()) return;
    unregister(L, registry);
}

} // namespace osc::sim
