#pragma once

#include "core/types.hpp"
#include "sim/vectors.hpp"

#include <array>
#include <optional>
#include <vector>

namespace osc::sim {

/// How a wreck lies: the pose its unit died in (TryCopyPose). For the picture alone.
struct CopiedPose {
    struct Place {
        Vector3 position;
        Quaternion orientation;
    };
    std::vector<std::array<f32, 16>> palette;
    std::optional<Place> unit_place; ///< where the unit was, if that was copied too
    Place prop_place;                ///< where the prop was: once it moves, it is there
    f32 reach = 0;                   ///< of the unit's mesh from its foot, in ogrids
};

} // namespace osc::sim
