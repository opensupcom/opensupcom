#include "sim/collision_beam.hpp"
#include "sim/combat_tally.hpp"

#include "sim/bone_data.hpp"
#include "sim/entity_registry.hpp"
#include "sim/projectile.hpp"
#include "sim/sim_state.hpp"
#include "sim/unit.hpp"
#include "map/terrain.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <spdlog/spdlog.h>

extern "C" {
#include <lua.h>
}

namespace osc::sim {

namespace { u64 g_casts = 0; BeamCastSummary g_summary; }
u64 collision_beam_casts() { return g_casts; }
BeamCastSummary collision_beam_cast_summary() { return g_summary; }

bool beam_render_segment(const Entity& beam, Vector3& out_muzzle,
                         Vector3& out_strike) {
    if (!beam.is_collision_beam() || beam.destroyed() || !beam.beam_enabled())
        return false;
    const Vector3& o = beam.beam_origin();
    const Vector3& e = beam.beam_endpoint();
    const f32 dx = e.x - o.x, dy = e.y - o.y, dz = e.z - o.z;
    // Too short to have a direction; tick_collision_beam uses the same limit.
    if (dx * dx + dy * dy + dz * dz < 1e-8f) return false;
    out_muzzle = o;
    out_strike = e;
    return true;
}

namespace {

void dispatch_on_impact(lua_State* L, Entity& beam, const char* impact_type,
                        Entity* target) {
    if (!L || beam.lua_table_ref() < 0) return;
    lua_rawgeti(L, LUA_REGISTRYINDEX, beam.lua_table_ref());
    const int self_tbl = lua_gettop(L);
    lua_pushstring(L, "OnImpact");
    lua_gettable(L, self_tbl);
    if (!lua_isfunction(L, -1)) { lua_pop(L, 2); return; }
    ++g_casts;
    if (CombatTally::on()) CombatTally::instance().cast(impact_type);
    lua_pushvalue(L, self_tbl);
    lua_pushstring(L, impact_type);
    if (target && !target->destroyed() && target->lua_table_ref() >= 0)
        lua_rawgeti(L, LUA_REGISTRYINDEX, target->lua_table_ref());
    else
        lua_pushnil(L);
    if (lua_pcall(L, 3, 0, 0) != 0) {
        spdlog::warn("CollisionBeam OnImpact error: {}", lua_tostring(L, -1));
        lua_pop(L, 1);
    }

    static bool reported = false;
    if (!reported) {
        reported = true;
        auto field_num = [&](const char* tbl, const char* key) {
            lua_pushstring(L, tbl);
            lua_gettable(L, self_tbl);
            if (!lua_istable(L, -1)) { lua_pop(L, 1); return -1.0; }
            lua_pushstring(L, key);
            lua_gettable(L, -2);
            const double v = lua_isnumber(L, -1) ? lua_tonumber(L, -1) : -1.0;
            lua_pop(L, 2);
            return v;
        };
        lua_pushstring(L, "DamageTable");
        lua_gettable(L, self_tbl);
        const bool has_dt = lua_istable(L, -1);
        lua_pop(L, 1);
        lua_pushstring(L, "Weapon");
        lua_gettable(L, self_tbl);
        const bool has_weapon = lua_istable(L, -1);
        lua_pop(L, 1);
        spdlog::info("[beam-diag] type={} hasWeapon={} hasDamageTable={} "
                     "DamageAmount={} DamageRadius={} DoTTime={}",
                     impact_type, has_weapon, has_dt,
                     field_num("DamageTable", "DamageAmount"),
                     field_num("DamageTable", "DamageRadius"),
                     field_num("DamageTable", "DoTTime"));
    }

    lua_pop(L, 1); // self_tbl
}

/// Ask an entity whether a beam from `weapon` may strike it: its script's
/// OnCollisionCheckWeapon(self, firingWeapon), and without one it may not
/// (exe 0x006e4050, called for every candidate at 0x006dd4b7).
///
/// The shipped scripts are where friend and foe are told apart. Units and
/// shields refuse a friendly weapon whose blueprint says CollideFriendly =
/// false. Projectiles refuse their own army's, and let a 'Defense' weapon hit
/// only TACTICAL and STRATEGIC ones, so a Zapper leaves shells alone.
bool beam_may_strike(lua_State* L, Entity& target, int weapon_ref) {
    if (!L || target.lua_table_ref() < 0 || weapon_ref < 0) return false;
    lua_rawgeti(L, LUA_REGISTRYINDEX, target.lua_table_ref());
    if (!lua_istable(L, -1)) { lua_pop(L, 1); return false; }
    lua_pushstring(L, "OnCollisionCheckWeapon");
    lua_gettable(L, -2);
    if (!lua_isfunction(L, -1)) {
        lua_pop(L, 2);
        return false;
    }
    lua_pushvalue(L, -2);                            // self
    lua_rawgeti(L, LUA_REGISTRYINDEX, weapon_ref);   // firingWeapon
    if (lua_pcall(L, 2, 1, 0) != 0) {
        spdlog::warn("OnCollisionCheckWeapon error: {}", lua_tostring(L, -1));
        lua_pop(L, 2);
        return false;
    }
    const bool ok = lua_toboolean(L, -1) != 0;
    lua_pop(L, 2);
    return ok;
}

/// CollisionBeam.lua has a branch for each of these.
const char* unit_impact_type(const Entity& e, const map::Terrain* terrain) {
    if (e.is_prop()) return "Prop";
    if (e.is_shield()) return "Shield";
    // Never 'ProjectileUnderwater': CollisionBeam.lua has no branch for that.
    if (e.is_projectile()) return "Projectile";
    if (!e.is_unit()) return "Unit";
    const auto& u = static_cast<const Unit&>(e);
    const std::string& layer = u.layer();
    if (layer == "Air") return "UnitAir";
    if (layer == "Sub" || layer == "Seabed") return "UnitUnderwater";
    if (terrain && e.position().y < terrain->water_elevation() - 0.25f)
        return "UnitUnderwater";
    return "Unit";
}

/// Bone 0 is the entity itself on the muzzle, bone 1 is `length` ahead of it (Moho 0x102584d0).
/// A beam is cast anew and not moved, so the picture must not blend one cast into the next.
void place_beam(Entity& beam, const Vector3& origin, const Vector3& dir,
                f32 length) {
    beam.set_beam_origin(origin);
    beam.set_beam_endpoint({origin.x + dir.x * length, origin.y + dir.y * length,
                            origin.z + dir.z * length});
    beam.set_position(origin);
    beam.set_orientation(orientation_facing(dir));
    give_beam_bones(beam, length);
    beam.snap_presentation_transform();
}

/// Out of the barrel as it is posed now, wherever that points (exe 0x006dd580). The target has
/// no say, so a beam misses while its turret turns.
struct Barrel { Vector3 origin, dir; };
Barrel beam_barrel(const Entity& beam, const Unit& launcher,
                   const Weapon& weapon) {
    const std::string& muzzle = !beam.beam_muzzle_bone().empty()
                                    ? beam.beam_muzzle_bone()
                                    : weapon.muzzle_bone_name;
    const i32 bone = !muzzle.empty() && launcher.bone_data()
                         ? launcher.bone_data()->find_bone(muzzle)
                         : -1;
    return {entity_bone_world_position(launcher, bone),
            entity_bone_world_axis(launcher, bone, 2)};
}

/// The emitter SetBeamFx handed over is as long as the beam (Moho 0x10258925,
/// and its help text says so).
void set_emitter_length(lua_State* L, const Entity& beam, SimState* sim,
                        f32 length) {
    if (!L || !sim || beam.beam_fx_ref() < 0) return;
    lua_rawgeti(L, LUA_REGISTRYINDEX, beam.beam_fx_ref());
    if (lua_istable(L, -1)) {
        lua_pushstring(L, "_c_id");
        lua_rawget(L, -2);
        if (auto* fx = sim->effect_registry().find(
                static_cast<u32>(lua_tonumber(L, -1))))
            fx->set_param("LENGTH", length);
        lua_pop(L, 1);
    }
    lua_pop(L, 1);
}

Unit* beam_owner(const Entity& beam, EntityRegistry& registry, Weapon*& weapon) {
    auto* launcher = registry.find(beam.beam_launcher_id());
    if (!launcher || launcher->destroyed() || !launcher->is_unit()) return nullptr;
    auto* unit = static_cast<Unit*>(launcher);
    const i32 index = beam.beam_weapon_index();
    if (index < 0 || index >= unit->weapon_count()) return nullptr;
    weapon = unit->get_weapon(index);
    return weapon ? unit : nullptr;
}

} // namespace

void give_beam_bones(Entity& beam, f32 length) {
    auto bones = std::make_shared<BoneData>();
    bones->bones.resize(2);
    bones->bones[1].parent_index = 0;
    bones->bones[1].local_position = {0, 0, length};
    bones->bones[1].world_position = {0, 0, length};
    beam.set_own_bone_data(std::move(bones));
}

void tick_collision_beam(Entity& beam, EntityRegistry& registry, lua_State* L,
                         const map::Terrain* terrain, SimState* sim) {
    if (beam.destroyed() || !beam.is_collision_beam()) return;
    if (!beam.beam_enabled()) {
        // Retail re-arms on Enable, so a beam that was off fires at once.
        beam.set_beam_check_countdown(0);
        return;
    }

    Weapon* weapon = nullptr;
    const Unit* launcher = beam_owner(beam, registry, weapon);
    if (!launcher) return;

    // Ticks between two casts, which are therefore interval + 1 apart (Moho 0x10258a3d). This
    // is the beam's rate of damage.
    if (beam.beam_check_countdown() > 0) {
        beam.set_beam_check_countdown(beam.beam_check_countdown() - 1);
        // It is attached to the barrel and swings with it, as long as the last
        // cast found it.
        const auto [origin, dir] = beam_barrel(beam, *launcher, *weapon);
        const Vector3 &from = beam.beam_origin(), &to = beam.beam_endpoint();
        const f32 dx = to.x - from.x, dy = to.y - from.y, dz = to.z - from.z;
        place_beam(beam, origin, dir, std::sqrt(dx * dx + dy * dy + dz * dz));
        return;
    }
    const i32 interval =
        beam.beam_check_interval() >= 0
            ? beam.beam_check_interval()
            : static_cast<i32>(std::lround(weapon->beam_collision_delay * 10.0f));
    beam.set_beam_check_countdown(std::max(interval, 0));

    cast_collision_beam(beam, registry, L, terrain, sim);
}

void cast_collision_beam(Entity& beam, EntityRegistry& registry, lua_State* L,
                         const map::Terrain* terrain, SimState* sim) {
    Weapon* weapon = nullptr;
    Unit* owner = beam_owner(beam, registry, weapon);
    if (!owner) return;
    Unit& launcher = *owner;
    const CombatTally::Scope scope(CombatTally::on() ? CombatTally::instance().of(*weapon, launcher)
                                                     : CombatTally::Origin{});

    const auto [origin, dir] = beam_barrel(beam, launcher, *weapon);

    // MaximumBeamLength or the weapon's range, over the ground: a beam that points up or down
    // is up to five times longer (0x006dd79f).
    const f32 reach = weapon->maximum_beam_length > 0
                          ? weapon->maximum_beam_length
                          : weapon->max_range;
    if (reach <= 0) return;
    const f32 flat = std::sqrt(dir.x * dir.x + dir.z * dir.z) * reach;
    const f32 full = reach * (flat > 0 ? std::min(reach / flat, 5.0f) : 1.0f);
    const Vector3 delta{dir.x * full, dir.y * full, dir.z * full};

    // The nearest hit wins. Candidates come by ascending id, which decides between equals on
    // every machine.
    const auto candidates = registry.collect_shot_obstacles_in_rect( // EXE 0x6dd8d6
        origin.x, origin.z, origin.x + delta.x, origin.z + delta.z);

    f32 best_t = 2.0f;
    Entity* best = nullptr;
    for (const u32 id : candidates) {
        auto* other = registry.find(id);
        if (!other || other == &beam || other->destroyed()) continue;
        if (id == launcher.entity_id()) continue;
        // Beams never strike beams. The Cybran Zappers shoot missiles down with one.
        if (other->is_collision_beam()) continue;
        // Something without a body cannot be hit.
        if (!entity_has_collision_volume(*other)) continue;
        // A beam goes through aircraft that are not the enemy's, whatever their
        // script says (weapon bp IgnoresAlly, default true and never stated;
        // exe 0x006dd4e6..0x006dd517).
        if (sim && other->is_unit() &&
            static_cast<const Unit*>(other)->layer() == "Air" &&
            !sim->is_enemy(launcher.army(), other->army()))
            continue;
        f32 t = 0;
        if (!segment_enters_entity(origin, delta, *other, t) || t >= best_t)
            continue;
        // Asked last: only of what the beam reaches, and only while it would
        // be the nearest.
        if (!beam_may_strike(L, *other, weapon->lua_table_ref)) continue;
        best_t = t;
        best = other;
    }

    // How far the beam gets: to the entity's own position, or to where it
    // enters a shield, whose position is the middle of the dome (0x102b2c81).
    f32 length = reach;
    if (best) {
        const Vector3 at = best->is_shield()
                               ? Vector3{origin.x + delta.x * best_t,
                                         origin.y + delta.y * best_t,
                                         origin.z + delta.z * best_t}
                               : best->position();
        const f32 ex = at.x - origin.x, ey = at.y - origin.y,
                  ez = at.z - origin.z;
        length = std::sqrt(ex * ex + ey * ey + ez * ez);
    }

    // The ground and the water stop it, whichever it meets first
    // (STIMap::SurfaceIntersection, called at 0x006ddb15).
    std::array<f32, 3> surface{};
    if (terrain && terrain->intersect_surface({origin.x, origin.y, origin.z},
                                              {dir.x, dir.y, dir.z}, surface)) {
        const f32 sx = surface[0] - origin.x, sy = surface[1] - origin.y,
                  sz = surface[2] - origin.z;
        const f32 dist = std::sqrt(sx * sx + sy * sy + sz * sz);
        if (dist < length) {
            const bool water =
                terrain->has_water() &&
                terrain->get_terrain_height(surface[0], surface[2]) <
                    terrain->water_elevation();
            place_beam(beam, origin, dir, dist);
            set_emitter_length(L, beam, sim, dist);
            ++g_summary.terrain;
            weapon->hear_of_shot(weapon->end_of_shot(nullptr), launcher, registry, L);
            dispatch_on_impact(L, beam, water ? "Water" : "Terrain", nullptr);
            return;
        }
    }

    place_beam(beam, origin, dir, length);
    set_emitter_length(L, beam, sim, length);
    // Before its script (0x00679d60).
    weapon->hear_of_shot(weapon->end_of_shot(best), launcher, registry, L);
    if (best) {
        ++g_summary.unit;
        dispatch_on_impact(L, beam, unit_impact_type(*best, terrain), best);
        return;
    }
    // Nothing in the way is 'Air' (0x006ddc03). It is reported all the same:
    // the script puts the beam's end effect there.
    ++g_summary.none;
    dispatch_on_impact(L, beam, "Air", nullptr);
}

} // namespace osc::sim
