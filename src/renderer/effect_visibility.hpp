#pragma once

#include "picture/picture.hpp"

namespace osc::renderer {

// `sight` is what the player's army sees, null where no fog hides anything.

/// Does the player see the effects of this thing?
inline bool effect_entity_visible(const picture::Picture& picture, const picture::Sight* sight,
                                  const picture::Thing* thing) {
    if (!thing || thing->destroyed) return false;
    return !sight || picture.friendly(thing->army) || thing->in_sight;
}

/// One's own and an ally's are always seen. All others only where the player's army sees now,
/// also if nobody knows whose it is.
inline bool effect_position_visible(const picture::Picture& picture, const picture::Sight* sight, f32 x, f32 z,
                                    i32 owner) {
    return !sight || picture.friendly(owner) || sight->has_vision(x, z);
}

/// An effect between two things is only shown if both may be seen, or it would give away the
/// other. The thing it hangs on counts more than the army that the script has given.
inline bool effect_attachment_visible(const picture::Picture& picture, const picture::Sight* sight, u32 on, u32 to,
                                      i32 army, f32 x, f32 z) {
    if (on != 0 ? !effect_entity_visible(picture, sight, picture.find(on))
                : !effect_position_visible(picture, sight, x, z, army))
        return false;
    return to == 0 || effect_entity_visible(picture, sight, picture.find(to));
}

inline bool effect_visible(const picture::Picture& picture, const picture::Sight* sight,
                           const picture::Effect& effect, f32 x, f32 z) {
    return effect_attachment_visible(picture, sight, effect.on, effect.to, effect.army, x, z);
}

} // namespace osc::renderer
