#pragma once

#include "map/visibility_grid.hpp"
#include "sim/entity.hpp"
#include "sim/ieffect.hpp"
#include "sim/sim_state.hpp"

namespace osc::renderer {

/// Does the player see the effects of this entity?
inline bool effect_entity_visible(const sim::SimState& sim,
                                  const map::VisibilityGrid* vis,
                                  i32 player_army,
                                  const sim::Entity* entity) {
    if (!entity || entity->destroyed()) return false;
    vis = map::fog_of(vis, player_army);
    if (!vis) return true;
    const i32 owner = entity->army();
    if (owner == player_army ||
        (owner >= 0 && sim.is_ally(owner, player_army)))
        return true;
    return sim.has_visual_intel(entity, static_cast<u32>(player_army));
}

/// One's own and an ally's are always seen. All others only where the player's army sees now,
/// also if nobody knows whose it is.
inline bool effect_position_visible(const sim::SimState& sim,
                                    const map::VisibilityGrid* vis,
                                    i32 player_army, f32 wx, f32 wz,
                                    i32 owner_army) {
    vis = map::fog_of(vis, player_army);
    if (!vis) return true;
    if (owner_army == player_army ||
        (owner_army >= 0 && sim.is_ally(owner_army, player_army)))
        return true;
    return vis->has_vision(wx, wz, static_cast<u32>(player_army));
}

/// Lua counts armies from one. 0 and below is nobody.
inline i32 effect_lua_army_to_sim(i32 lua_army) {
    return lua_army > 0 ? lua_army - 1 : -1;
}

/// An effect between two things is only shown if both may be seen, or it would give away the
/// other. The thing it hangs on counts more than the army that the script has given.
inline bool effect_attachment_visible(const sim::SimState& sim,
                                      const map::VisibilityGrid* vis,
                                      i32 player_army, u32 entity_id,
                                      u32 target_entity_id, i32 lua_army,
                                      f32 world_x, f32 world_z) {
    const auto& registry = sim.entity_registry();
    if (entity_id != 0) {
        if (!effect_entity_visible(sim, vis, player_army,
                                   registry.find(entity_id)))
            return false;
    } else if (!effect_position_visible(sim, vis, player_army,
                                        world_x, world_z,
                                        effect_lua_army_to_sim(lua_army))) {
        return false;
    }

    return target_entity_id == 0 ||
           effect_entity_visible(sim, vis, player_army,
                                 registry.find(target_entity_id));
}

inline bool effect_visible(const sim::SimState& sim,
                           const map::VisibilityGrid* vis,
                           i32 player_army, const sim::IEffect& effect,
                           f32 world_x, f32 world_z) {
    return effect_attachment_visible(
        sim, vis, player_army, effect.entity_id(), effect.target_entity_id(),
        effect.army(), world_x, world_z);
}

} // namespace osc::renderer
