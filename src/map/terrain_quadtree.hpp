#pragma once

#include "core/types.hpp"
#include "map/heightmap.hpp"

#include <array>
#include <vector>

namespace osc::map {

/// The heights in a tree of boxes, to find quickly where a ray meets the ground. The heights
/// are not copied and have to stay.
class TerrainQuadtree {
public:
    using ConvexPlanes = std::array<std::array<f32, 4>, 6>;

    struct ConvexBounds {
        f32 min_x = 0.0f, min_y = 0.0f, min_z = 0.0f;
        f32 max_x = 0.0f, max_y = 0.0f, max_z = 0.0f;
        u32 accepted_cells = 0;
    };

    void build(const f32* heights, u32 width, u32 height, f32 cell_size);

    /// The buffer changed inside this block of samples; bring the nodes over
    /// it up to date.
    void update(const GridRect& changed);

    bool raycast(f32 ox, f32 oy, f32 oz,
                 f32 dx, f32 dy, f32 dz,
                 f32& hx, f32& hy, f32& hz) const;

    /// The box around all of the ground that the camera may see, which can be a little too
    /// large (Moho 0x10074960).
    bool convex_intersection(const ConvexPlanes& planes,
                             ConvexBounds& bounds) const;

    bool built() const { return !nodes_.empty(); }

private:
    struct Node {
        f32 min_h, max_h;
        f32 x0, z0, x1, z1;
        i32 children[4] = {-1, -1, -1, -1};
    };

    void build_recursive(i32 node_idx, const f32* heights,
                         u32 hmap_w, u32 hmap_h, f32 cell_size,
                         u32 cx0, u32 cz0, u32 cx1, u32 cz1);

    void update_node(i32 idx, const GridRect& changed);

    bool raycast_node(i32 idx, f32 ox, f32 oy, f32 oz,
                      f32 dx, f32 dy, f32 dz,
                      f32& best_t, f32& hx, f32& hy, f32& hz) const;

    bool convex_intersection_node(i32 idx, const ConvexPlanes& planes,
                                  ConvexBounds& bounds) const;
    bool union_cell_if_intersecting(u32 cx, u32 cz,
                                    const ConvexPlanes& planes,
                                    ConvexBounds& bounds) const;
    static bool aabb_intersects_convex(f32 x0, f32 y0, f32 z0,
                                       f32 x1, f32 y1, f32 z1,
                                       const ConvexPlanes& planes);
    static bool aabb_inside_convex(f32 x0, f32 y0, f32 z0,
                                   f32 x1, f32 y1, f32 z1,
                                   const ConvexPlanes& planes);

    static bool ray_aabb(f32 ox, f32 oy, f32 oz,
                         f32 dx, f32 dy, f32 dz,
                         f32 x0, f32 y0, f32 z0,
                         f32 x1, f32 y1, f32 z1,
                         f32& t_enter, f32& t_exit);

    std::vector<Node> nodes_;
    const f32* heights_ = nullptr;
    u32 hmap_w_ = 0, hmap_h_ = 0;
    f32 cell_size_ = 1.0f;
};

} // namespace osc::map
