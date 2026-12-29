#pragma once

#include "core/math_types.hpp"
#include "core/types.hpp"

struct lua_State;

namespace osc::map { class Terrain; }

namespace osc::sim {

class Entity;
class EntityRegistry;
class SimState;

/// Casts the beam out of its muzzle bone if this is a tick for it, and tells its script's
/// OnImpact what it struck first; the script does the damage. The interval is therefore the
/// rate of damage. `sim` says whose aircraft the beam may touch; without it, anybody's.
void tick_collision_beam(Entity& beam, EntityRegistry& registry, lua_State* L,
                         const map::Terrain* terrain,
                         SimState* sim = nullptr);

/// A beam's two bones: its muzzle, and where it strikes `length` ahead along z
/// (GetBoneLocalTransform, Moho 0x102585c0). Its effects are attached to them by
/// number (CollisionBeam.lua, CreateBeamEffects).
void give_beam_bones(Entity& beam, f32 length);

/// One cast, now, whatever the interval says: SetBeamFx(emitter, true) asks for
/// it when the beam starts (Moho 0x10259355).
void cast_collision_beam(Entity& beam, EntityRegistry& registry, lua_State* L,
                         const map::Terrain* terrain,
                         SimState* sim = nullptr);

u64 collision_beam_casts();

/// Casts by what they reported. Damage only follows one that names an entity.
struct BeamCastSummary {
    u64 unit = 0;      ///< Unit / UnitAir / UnitUnderwater / Prop / Shield
    u64 terrain = 0;   ///< Terrain / Water
    u64 none = 0;      ///< reached its full length without striking anything
};
BeamCastSummary collision_beam_cast_summary();

/// The two ends between which a beam is drawn: bone 0 is the muzzle, bone 1 where it strikes,
/// as CollisionBeam.lua has it. False when there is nothing to draw: the beam is destroyed,
/// disabled, not yet cast, or struck at the muzzle.
bool beam_render_segment(const Entity& beam, Vector3& out_muzzle,
                         Vector3& out_strike);

} // namespace osc::sim
