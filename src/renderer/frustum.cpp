#include "renderer/frustum.hpp"

#include <cmath>

namespace osc::renderer {

Frustum::Frustum(const std::array<f32, 16>& m) {
    // The six planes from the rows of the matrix (Gribb and Hartmann). The matrix is column by
    // column: m[col*4+row].

    planes_[0] = {m[3] + m[0], m[7] + m[4], m[11] + m[8],  m[15] + m[12]};
    planes_[1] = {m[3] - m[0], m[7] - m[4], m[11] - m[8],  m[15] - m[12]};
    planes_[2] = {m[3] + m[1], m[7] + m[5], m[11] + m[9],  m[15] + m[13]};
    planes_[3] = {m[3] - m[1], m[7] - m[5], m[11] - m[9],  m[15] - m[13]};
    // Row 2 alone, because Vulkan's depth begins at 0.
    planes_[4] = {m[2], m[6], m[10], m[14]};
    planes_[5] = {m[3] - m[2], m[7] - m[6], m[11] - m[10], m[15] - m[14]};
    normalize();
}

Frustum::Frustum(const PlaneEquations& planes) {
    for (size_t i = 0; i < planes.size(); ++i)
        planes_[i] = {planes[i][0], planes[i][1], planes[i][2], planes[i][3]};
    normalize();
}

void Frustum::normalize() {
    for (auto& p : planes_) {
        f32 len = std::sqrt(p.a * p.a + p.b * p.b + p.c * p.c);
        if (len > 1e-8f) {
            f32 inv = 1.0f / len;
            p.a *= inv;
            p.b *= inv;
            p.c *= inv;
            p.d *= inv;
        }
    }
}

bool Frustum::is_sphere_visible(f32 cx, f32 cy, f32 cz, f32 radius) const {
    for (const auto& p : planes_) {
        f32 dist = p.a * cx + p.b * cy + p.c * cz + p.d;
        if (dist < -radius) {
            return false; // entirely outside this plane
        }
    }
    return true;
}

bool Frustum::is_box_visible(f32 min_x, f32 min_y, f32 min_z,
                            f32 max_x, f32 max_y, f32 max_z) const {
    for (const auto& p : planes_) {
        const f32 x = p.a >= 0 ? max_x : min_x;
        const f32 y = p.b >= 0 ? max_y : min_y;
        const f32 z = p.c >= 0 ? max_z : min_z;
        // On the plane is outside, as in retail (Moho 0x1006f000).
        if (!(p.a * x + p.b * y + p.c * z + p.d > 0)) return false;
    }
    return true;
}

Frustum::PlaneEquations Frustum::plane_equations() const {
    PlaneEquations equations{};
    for (size_t i = 0; i < equations.size(); ++i) {
        equations[i] = {planes_[i].a, planes_[i].b,
                        planes_[i].c, planes_[i].d};
    }
    return equations;
}

} // namespace osc::renderer
