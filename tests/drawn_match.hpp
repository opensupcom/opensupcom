#pragma once
/// How a match is drawn between two ticks, by pictures of its own.

#include "picture/picture_maker.hpp"
#include "renderer/render_transform.hpp"
#include "sim/entity.hpp"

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
    using RenderTransformInterpolator::bone_matrices;
    const std::vector<picture::Matrix>& bone_matrices(const sim::Entity& unit) const {
        return bone_matrices(static_cast<const picture::Unit&>(thing(unit)));
    }

    i32 viewer;
    picture::PictureMaker maker;
    std::shared_ptr<const picture::Picture> picture;

private:
    const std::vector<picture::Prop> none_;
};

} // namespace osc::test
