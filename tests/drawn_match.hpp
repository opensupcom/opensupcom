#pragma once
/// How a match is drawn between two ticks, by pictures of its own.

#include "map/visibility_grid.hpp"
#include "picture/picture_maker.hpp"
#include "picture/sight.hpp"
#include "renderer/beam_renderer.hpp"
#include "renderer/particle_system.hpp"
#include "renderer/render_transform.hpp"
#include "sim/entity.hpp"
#include "sim/sim_state.hpp"

#include <memory>
#include <stdexcept>
#include <vector>

namespace osc::test {

struct DrawnMatch : renderer::RenderTransformInterpolator {
    explicit DrawnMatch(i32 viewer = -1) : viewer(viewer) {}

    void capture_sim_tick(const sim::SimState& sim) {
        picture = maker.make(sim, viewer);
        take(*picture);
    }
    /// It looks at the match again, for what a test has changed since the tick.
    void begin_frame(const sim::SimState& sim, f32 blend) {
        capture_sim_tick(sim);
        RenderTransformInterpolator::begin_frame(blend);
    }

    /// The thing in the last picture; it has to be there.
    const picture::Thing& thing(const sim::Entity& entity) const {
        const u32 id = entity.entity_id();
        if (const auto* found = picture->find(id)) return *found;
        for (const auto& cell : picture->props->cells)
            for (const auto& prop : cell ? cell->props : none_)
                if (prop.id == id) return prop;
        throw std::out_of_range("not in the picture");
    }
    // For the thing itself, by what the picture says of it.
    using RenderTransformInterpolator::bone_matrices;
    const std::vector<picture::Matrix>& bone_matrices(const sim::Entity& unit) const {
        return bone_matrices(static_cast<const picture::Unit&>(thing(unit)));
    }
    using RenderTransformInterpolator::transform;
    renderer::RenderTransform transform(const sim::Entity& e) const { return transform(thing(e)); }
    using RenderTransformInterpolator::position;
    Vector3 position(const sim::Entity& e) const { return position(thing(e)); }
    using RenderTransformInterpolator::bone_position;
    Vector3 bone_position(const sim::Entity& e, i32 bone) const { return bone_position(thing(e), bone); }
    Vector3 bone_axis(const sim::Entity& e, i32 bone, size_t axis) const { return bone_frame(thing(e), bone).axes[axis]; }
    using RenderTransformInterpolator::spatial_bounds;
    std::array<Vector3, 2> spatial_bounds(const sim::Entity& e, Vector3 lo, Vector3 hi, f32 model_scale) const {
        return spatial_bounds(thing(e), lo, hi, model_scale);
    }

    i32 viewer;
    picture::PictureMaker maker;
    std::shared_ptr<const picture::Picture> picture;

private:
    const std::vector<picture::Prop> none_;
};

/// What `viewer` sees in that grid; nothing without one, or without an army.
inline std::shared_ptr<const picture::Sight> sight_in(const map::VisibilityGrid* grid, i32 viewer) {
    return grid && viewer >= 0 ? picture::SightMaker{}.make(*grid, static_cast<u32>(viewer)) : nullptr;
}

/// The effects of a match as it is now.
struct DrawnEffects : renderer::ParticleSystem {
    void sync_effects(const sim::SimState& sim, renderer::EmitterBlueprintCache& blueprints, lua_State* L,
                      const renderer::RenderTransformInterpolator* transforms = nullptr, f32 tick = 0,
                      const map::VisibilityGrid* fog = nullptr, i32 viewer = -1) {
        const auto picture = maker.make(sim, viewer);
        set_ground(sim.terrain());
        ParticleSystem::sync_effects(*picture, blueprints, L, transforms ? *transforms : still_, tick,
                                     sight_in(fog, viewer).get());
    }
    picture::PictureMaker maker;

private:
    const renderer::RenderTransformInterpolator still_;
};

inline std::vector<renderer::BeamDraw> collect_beams(const sim::SimState& sim, renderer::EmitterBlueprintCache& blueprints,
                                                     lua_State* L, const map::VisibilityGrid* fog, i32 viewer,
                                                     renderer::BeamStats& stats,
                                                     const renderer::EmitterView* view = nullptr) {
    return renderer::collect_beams(*picture::picture_of(sim, viewer), blueprints, L, {}, sight_in(fog, viewer).get(),
                                   stats, view);
}

} // namespace osc::test
