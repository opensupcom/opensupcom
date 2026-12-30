#include "renderer/sky_dome.hpp"

#include <algorithm>
#include <cmath>

namespace osc::renderer {
namespace {

using Vec = std::array<f32, 3>;
Vec minus(const Vec& a, const Vec& b) { return {a[0] - b[0], a[1] - b[1], a[2] - b[2]}; }
Vec cross(const Vec& a, const Vec& b) {
    return {a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]};
}
f32 dot(const Vec& a, const Vec& b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }

/// Does the ground hide all that is behind it? No ground is lower than 0. If the rays through
/// the four corners of the picture come down to that height on the map, and the eye is above the
/// map as well, then so does every ray between them, and on its way it meets the ground.
bool only_ground(const Frustum& view, const Vec& eye, f32 map_width, f32 map_height) {
    const auto on_map = [&](f32 x, f32 z) { return x >= 0 && z >= 0 && x <= map_width && z <= map_height; };
    if (!(eye[1] > 0) || !on_map(eye[0], eye[2])) return false;
    const auto planes = view.plane_equations(); // left, right, bottom, top
    const auto normal = [&](size_t i) { return Vec{planes[i][0], planes[i][1], planes[i][2]}; };
    for (const size_t side : {0, 1})
        for (const size_t end : {2, 3}) {
            Vec ray = cross(normal(side), normal(end));
            // Of the two ways along the edge the one that is inside the other two sides.
            if (dot(ray, normal(1 - side)) < 0) ray = {-ray[0], -ray[1], -ray[2]};
            if (!(ray[1] < 0)) return false;
            const f32 far = eye[1] / -ray[1];
            if (!on_map(eye[0] + ray[0] * far, eye[2] + ray[2] * far)) return false;
        }
    return true;
}

} // namespace

std::vector<SkyPoint> sky_dome(const map::Sky& sky) {
    constexpr f32 TAU = 6.28318530717958647692f;
    const f32 ball = sky.radius / std::cos(sky.angle);
    if (!std::isfinite(ball) || !(ball > 0) || !std::isfinite(sky.base) ||
        !std::all_of(sky.center.begin(), sky.center.end(), [](f32 f) { return std::isfinite(f); }))
        return {};
    const i32 columns = std::clamp(sky.columns, 3, 256), rows = std::clamp(sky.rows, 1, 64);
    const f32 below = std::sin(sky.angle) * ball;
    const auto point = [&](i32 row, i32 column) {
        const f32 up = sky.angle + (TAU / 4 - sky.angle) * static_cast<f32>(row) / static_cast<f32>(rows);
        const f32 turn = static_cast<f32>(column) / static_cast<f32>(columns);
        const f32 ring = std::cos(up) * ball;
        return SkyPoint{sky.center[0] + std::cos(turn * TAU) * ring,
                        sky.center[1] + sky.base + std::sin(up) * ball - below,
                        sky.center[2] + std::sin(turn * TAU) * ring, turn};
    };
    const SkyPoint top{sky.center[0], sky.center[1] + sky.base + ball - below, sky.center[2], 0};
    std::vector<SkyPoint> out;
    for (i32 row = 0; row < rows; ++row)
        for (i32 column = 0; column < columns; ++column) {
            const SkyPoint a = point(row, column), b = point(row, column + 1);
            if (row + 1 == rows) {
                out.insert(out.end(), {a, b, top});
                continue;
            }
            const SkyPoint c = point(row + 1, column), d = point(row + 1, column + 1);
            out.insert(out.end(), {a, b, c, c, b, d});
        }
    return out;
}

SkyInView sky_in_view(const map::Sky& sky, std::span<const SkyPoint> dome, const Frustum& view,
                      const std::array<f32, 3>& eye, f32 map_width, f32 map_height) {
    SkyInView out;
    if (only_ground(view, eye, map_width, map_height)) return out;
    const auto planes = view.plane_equations();
    const auto seen = [&](const SkyPoint* t) {
        const Vec a{t[0].x, t[0].y, t[0].z}, b{t[1].x, t[1].y, t[1].z}, c{t[2].x, t[2].y, t[2].z};
        if (!(dot(cross(minus(b, a), minus(c, a)), minus(eye, a)) > 0)) return false;
        return std::none_of(planes.begin(), planes.end(), [&](const auto& p) {
            const Vec n{p[0], p[1], p[2]};
            return dot(n, a) + p[3] < 0 && dot(n, b) + p[3] < 0 && dot(n, c) + p[3] < 0;
        });
    };
    for (size_t i = 0; i + 2 < dome.size() && !out.dome; i += 3) out.dome = seen(&dome[i]);
    out.planets = std::any_of(sky.planets.begin(), sky.planets.end(), [&](const auto& planet) {
        return view.is_sphere_visible(planet.position[0], planet.position[1], planet.position[2],
                                      std::hypot(planet.size[0], planet.size[1]));
    });
    return out;
}

} // namespace osc::renderer
