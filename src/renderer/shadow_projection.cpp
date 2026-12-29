#include "renderer/shadow_projection.hpp"
#include "renderer/camera.hpp"

#include <algorithm>
#include <cmath>
#include <limits>

namespace osc::renderer {
namespace {
using Vec = std::array<f32, 3>;
f32 dot(const Vec& a, const Vec& b) {
    return a[0]*b[0] + a[1]*b[1] + a[2]*b[2];
}
Vec cross(const Vec& a, const Vec& b) {
    return {a[1]*b[2]-a[2]*b[1], a[2]*b[0]-a[0]*b[2],
            a[0]*b[1]-a[1]*b[0]};
}
Vec normalized(Vec a) {
    const f32 length = std::sqrt(dot(a, a));
    if (length > 0.0f) for (auto& v : a) v /= length;
    return a;
}
}

Vec shadow_light_direction(const Vec& map_sun, bool present,
                           const Vec& fallback) {
    // A map without a light, or with a broken one, gets the ordinary one.
    return present && dot(map_sun, map_sun) > 0.01f
        ? map_sun : fallback;
}

ShadowProjection fit_shadow_projection(const Vec& lo, const Vec& hi,
                                      const Vec& sun, const Vec& camera) {
    // The way the light travels, which is away from the sun (Moho 0x103c939d). Without the
    // minus the eye would be below the ground and near and far would change places. It is not
    // brought to the length one here.
    const Vec travel{-sun[0], -sun[1], -sun[2]};
    const Vec center{(lo[0]+hi[0])*0.5f, (lo[1]+hi[1])*0.5f,
                     (lo[2]+hi[2])*0.5f};
    ShadowProjection result{};
    for (int i = 0; i < 3; ++i)
        result.eye[i] = center[i] - travel[i]*10000.0f;

    // Up is where the camera looks, square to the light, or (0,0,-1) if the two are nearly the
    // same (Moho 0x103c9358).
    result.up = {0.0f, 0.0f, -1.0f};
    if (dot(camera, travel) < 0.99f) {
        Vec right = normalized(cross(travel, camera));
        Vec up = normalized(cross(right, travel));
        // So that a broken light still gives a matrix.
        if (dot(up, up) > 0.0f) result.up = up;
    }
    const auto view = math::look_at(
        result.eye[0], result.eye[1], result.eye[2],
        center[0], center[1], center[2],
        result.up[0], result.up[1], result.up[2]);
    result.light_lo.fill(std::numeric_limits<f32>::max());
    result.light_hi.fill(std::numeric_limits<f32>::lowest());
    for (int corner = 0; corner < 8; ++corner) {
        Vec p{(corner&1) ? hi[0] : lo[0], (corner&2) ? hi[1] : lo[1],
              (corner&4) ? hi[2] : lo[2]};
        for (int row = 0; row < 3; ++row) {
            const f32 q = view[row]*p[0] + view[row+4]*p[1] +
                          view[row+8]*p[2] + view[row+12];
            result.light_lo[row] = std::min(result.light_lo[row], q);
            result.light_hi[row] = std::max(result.light_hi[row], q);
        }
    }
    for (int row = 0; row < 2; ++row) {
        if (result.light_hi[row] - result.light_lo[row] < 1.0f) {
            result.light_lo[row] -= 0.5f;
            result.light_hi[row] += 0.5f;
        }
    }
    const f32 near_z = std::max(0.1f,
        std::min(std::abs(result.light_lo[2]), std::abs(result.light_hi[2])) - 25.0f);
    const f32 far_z = std::max(near_z + 1.0f,
        std::max(std::abs(result.light_lo[2]), std::abs(result.light_hi[2])));
    const auto projection = math::ortho(
        result.light_lo[0], result.light_hi[0],
        result.light_lo[1], result.light_hi[1], near_z, far_z);
    // All who read the shadows go from place to texel in the same way as it is drawn. Turning Y
    // in one of them only would spoil it.
    result.matrix = math::mat4_mul(projection, view);
    return result;
}
} // namespace osc::renderer
