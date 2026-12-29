#pragma once

#include "sim/entity.hpp"

namespace osc::renderer {

// Is it to be seen by nobody? FAF's ShieldCollider is such a one, a box that is only there to
// be hit. That has nothing to do with the fog. The other modes of SetVizTo... are not looked at
// here.
inline bool entity_presentation_hidden(const sim::Entity& entity) {
    return entity.viz_focus_player() == sim::VizMode::NEVER &&
           entity.viz_allies() == sim::VizMode::NEVER &&
           entity.viz_enemies() == sim::VizMode::NEVER &&
           entity.viz_neutrals() == sim::VizMode::NEVER;
}

} // namespace osc::renderer
