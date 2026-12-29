#pragma once

#include "core/types.hpp"

#include <array>

namespace osc::renderer {

/// What a camera sees, to leave out what it does not.
class Frustum {
public:
    using PlaneEquations = std::array<std::array<f32, 4>, 6>;

    /// From view * projection, column by column.
    explicit Frustum(const std::array<f32, 16>& vp);

    /// From planes that face inward, in the order of planes_.
    explicit Frustum(const PlaneEquations& planes);

    /// Is any part of the sphere inside?
    bool is_sphere_visible(f32 cx, f32 cy, f32 cz, f32 radius) const;

    /// Is any part of the box inside?
    bool is_box_visible(f32 min_x, f32 min_y, f32 min_z,
                        f32 max_x, f32 max_y, f32 max_z) const;

    PlaneEquations plane_equations() const;

private:
    void normalize();

    struct Plane {
        f32 a, b, c, d; // normal (a,b,c) + distance d; normalized
    };
    Plane planes_[6]; // left, right, bottom, top, near, far
};

} // namespace osc::renderer
