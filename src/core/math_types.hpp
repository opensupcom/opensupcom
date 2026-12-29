#pragma once
/// A place or a direction, for all parts of the program. `osc::sim::Vector3` is the same.
#include "core/types.hpp"

namespace osc {

/// In ogrids.
struct Vector3 {
    f32 x = 0, y = 0, z = 0;
    bool operator==(const Vector3&) const = default;
};

} // namespace osc
