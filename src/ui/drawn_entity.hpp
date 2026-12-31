#pragma once
/// Where the picture has a thing of the match, for the mouse and the scripts, which still have the
/// thing itself.

#include "renderer/render_transform.hpp"
#include "sim/projectile.hpp"

namespace osc::ui {

inline renderer::RenderTransform drawn_place(const renderer::RenderTransformInterpolator& drawn, const sim::Entity& e) {
    renderer::RenderTransform now{e.position(), e.orientation()};
    if (e.is_prop()) return now; // drawn where it stands
    // A shot that is about to hit is drawn where it hits.
    if (e.is_projectile())
        if (const auto& shot = static_cast<const sim::Projectile&>(e); shot.impact_pending)
            now.position = shot.pending_position;
    return drawn.transform(e.entity_id(), now);
}

inline std::array<Vector3, 2> drawn_bounds(const renderer::RenderTransformInterpolator& drawn, const sim::Entity& e,
                                           Vector3 lo, Vector3 hi, f32 model_scale) {
    return drawn.spatial_bounds(e.entity_id(), {e.position(), e.orientation()}, {e.scale_x(), e.scale_y(), e.scale_z()},
                                lo, hi, model_scale);
}

} // namespace osc::ui
