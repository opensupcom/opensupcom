#pragma once

#include "picture/picture.hpp"
#include "sim/army_brain.hpp"
#include "sim/sim_state.hpp"

#include <array>

namespace osc::renderer {

/// What an army is painted with, in 0..1; `nobodys` on all three for what has no army.
inline std::array<f32, 3> army_color(const picture::Picture& picture, i32 army, f32 nobodys) {
    if (army < 0 || static_cast<size_t>(army) >= picture.armies.size()) return {nobodys, nobodys, nobodys};
    const auto& c = picture.armies[static_cast<size_t>(army)].color;
    return {c[0] / 255.0f, c[1] / 255.0f, c[2] / 255.0f};
}

inline std::array<f32, 3> army_color(const sim::SimState& sim, i32 army, f32 nobodys) {
    const auto* brain = army >= 0 && army < static_cast<i32>(sim.army_count())
                            ? sim.army_at(static_cast<size_t>(army)) : nullptr;
    if (!brain) return {nobodys, nobodys, nobodys};
    const auto& c = brain->color();
    return {c[0] / 255.0f, c[1] / 255.0f, c[2] / 255.0f};
}

} // namespace osc::renderer
