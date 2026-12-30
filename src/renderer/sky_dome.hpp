#pragma once
/// The shape of the sky and whether a view has any of it. Without a graphics card, for tests.

#include "map/sky.hpp"
#include "renderer/frustum.hpp"

#include <array>
#include <span>
#include <vector>

namespace osc::renderer {

struct SkyPoint {
    f32 x, y, z;
    f32 turn; ///< how far round the dome, 0 to 1
};

/// The cap of a ball in triangles of three points each, which show their front to who is inside
/// (Moho 0x103e12f0, 0x103e1570). Empty if the map's numbers make none.
std::vector<SkyPoint> sky_dome(const map::Sky& sky);

/// Which parts of the sky have to be drawn for a view.
struct SkyInView {
    bool dome = false, planets = false;
};

/// None if there is ground behind every point of the picture. Else the dome if one of its
/// triangles is in the view and shows its front, and the planets if one of them is in it.
SkyInView sky_in_view(const map::Sky& sky, std::span<const SkyPoint> dome, const Frustum& view,
                      const std::array<f32, 3>& eye, f32 map_width, f32 map_height);

} // namespace osc::renderer
