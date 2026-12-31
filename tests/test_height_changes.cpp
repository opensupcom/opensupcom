// What follows the ground after a building flattens it must be what a full rebuild gives, from
// the changed blocks alone.
#include <catch2/catch_test_macros.hpp>

#include "map/heightmap.hpp"
#include "map/terrain.hpp"
#include "map/terrain_quadtree.hpp"

#include <algorithm>
#include <random>
#include <vector>

using namespace osc;
using map::GridRect;
using map::Heightmap;

namespace {

std::vector<u16> rough_ground(u32 width, u32 height) {
    std::mt19937 dice(7);
    std::vector<u16> out(static_cast<size_t>(width + 1) * (height + 1));
    for (auto& h : out) h = static_cast<u16>(1000 + dice() % 4000);
    return out;
}

bool inside(const GridRect& r, u32 x, u32 z) {
    return x >= r.x0 && x <= r.x1 && z >= r.z0 && z <= r.z1;
}

} // namespace

TEST_CASE("a heightmap says which blocks changed since a revision",
          "[map]") {
    Heightmap hm(64, 48, 1.0f / 128, rough_ground(64, 48));
    const auto before = hm.samples();
    const u64 seen = hm.revision();
    CHECK(hm.changed_since(seen).empty());
    REQUIRE(hm.flatten_rect(10, 12, 17, 15, 20.0f));
    REQUIRE(hm.flatten_rect(-5, -5, 2, 2, 3.0f)); // cut at the map's edge
    REQUIRE(hm.flatten_rect(60, 40, 90, 90, 9.0f));

    const auto changed = hm.changed_since(seen);
    CHECK(changed.size() == 3);
    CHECK(hm.changed_since(seen + 1).size() == 2);
    for (u32 z = 0; z < hm.grid_height(); ++z) {
        for (u32 x = 0; x < hm.grid_width(); ++x) {
            const size_t i = static_cast<size_t>(z) * hm.grid_width() + x;
            if (before[i] == hm.samples()[i]) continue;
            bool covered = false;
            for (const auto& r : changed) covered |= inside(r, x, z);
            INFO("sample " << x << "," << z);
            REQUIRE(covered);
        }
    }

    // Asked about longer ago than it remembers, it says everything.
    for (int i = 0; i < 5000; ++i) hm.flatten_rect(1, 1, 2, 2, 4.0f);
    const auto all = hm.changed_since(seen);
    REQUIRE(all.size() == 1);
    CHECK(inside(all[0], 0, 0));
    CHECK(inside(all[0], hm.map_width(), hm.map_height()));

    // Nor does it take a later map's revision for its own.
    CHECK(hm.changed_since(hm.revision()).empty());
    const auto other = hm.changed_since(hm.revision() + 1);
    REQUIRE(other.size() == 1);
    CHECK(inside(other[0], hm.map_width(), hm.map_height()));
}

TEST_CASE("the air lookahead heights follow a flatten exactly",
          "[map]") {
    for (const u32 width : {64u, 96u, 130u}) {
        Heightmap live(width, 64, 1.0f / 128, rough_ground(width, 64));
        live.get_air_lookahead_height(5, 5, 8); // builds the tiers
        std::mt19937 dice(11);
        for (int i = 0; i < 40; ++i) {
            const i32 x = static_cast<i32>(dice() % width);
            const i32 z = static_cast<i32>(dice() % 64);
            live.flatten_rect(x, z, x + static_cast<i32>(dice() % 9),
                              z + static_cast<i32>(dice() % 9),
                              static_cast<f32>(dice() % 60));
            if (i % 3) continue;
            const Heightmap rebuilt(width, 64, 1.0f / 128, live.samples());
            for (const f32 radius : {2.0f, 5.0f, 9.0f, 33.0f, 70.0f})
                for (u32 pz = 0; pz <= 64; pz += 3)
                    for (u32 px = 0; px <= width; px += 3) {
                        const f32 fx = static_cast<f32>(px);
                        const f32 fz = static_cast<f32>(pz);
                        REQUIRE(live.get_air_lookahead_height(fx, fz, radius) ==
                                rebuilt.get_air_lookahead_height(fx, fz,
                                                                 radius));
                    }
        }
    }
}

TEST_CASE("the shadow fit's height tree follows a flatten exactly",
          "[map]") {
    Heightmap hm(70, 50, 1.0f / 128, rough_ground(70, 50));
    const auto heights_of = [&] {
        std::vector<f32> out;
        for (u32 z = 0; z < hm.grid_height(); ++z)
            for (u32 x = 0; x < hm.grid_width(); ++x)
                out.push_back(hm.get_height_at_grid(x, z));
        return out;
    };
    auto live_heights = heights_of();
    map::TerrainQuadtree live;
    live.build(live_heights.data(), hm.grid_width(), hm.grid_height(), 1.0f);
    const u64 seen = hm.revision();
    hm.flatten_rect(20, 20, 31, 27, 90.0f); // a new top
    hm.flatten_rect(60, 41, 69, 49, 0.0f);  // a new bottom
    const auto now = heights_of(); // same buffer, new contents
    std::copy(now.begin(), now.end(), live_heights.begin());
    for (const auto& r : hm.changed_since(seen)) live.update(r);

    const auto fresh_heights = heights_of();
    map::TerrainQuadtree fresh;
    fresh.build(fresh_heights.data(), hm.grid_width(), hm.grid_height(), 1.0f);
    // Boxes over the map: what is accepted, and how high and low it reaches.
    u32 accepted = 0;
    for (f32 x = -5; x < 75; x += 9)
        for (f32 z = -5; z < 55; z += 9)
            for (const f32 y : {0.0f, 25.0f, 60.0f, 89.0f}) {
                const map::TerrainQuadtree::ConvexPlanes box{{
                    {1, 0, 0, -x}, {-1, 0, 0, x + 12}, {0, 1, 0, -y},
                    {0, -1, 0, y + 6}, {0, 0, 1, -z}, {0, 0, -1, z + 12}}};
                map::TerrainQuadtree::ConvexBounds a{}, b{};
                CHECK(live.convex_intersection(box, a) ==
                      fresh.convex_intersection(box, b));
                CHECK(a.accepted_cells == b.accepted_cells);
                CHECK(a.min_y == b.min_y);
                CHECK(a.max_y == b.max_y);
                accepted += b.accepted_cells;
            }
    CHECK(accepted > 0);
}

TEST_CASE("a copy of the ground has heights of its own and follows by blocks", "[terrain]") {
    map::Terrain ground(map::Heightmap(32, 32, 0.1f, std::vector<u16>(33 * 33, 7)), 0.0f, false);
    ground.set_terrain_types(std::vector<u8>(32 * 32, 5));
    map::Terrain copy = ground;
    CHECK(copy.terrain_types().data() == ground.terrain_types().data()); // one, however large the map

    const auto part = [&](const GridRect& r) {
        std::vector<u16> out;
        for (u32 z = r.z0; z <= r.z1; ++z)
            for (u32 x = r.x0; x <= r.x1; ++x) out.push_back(ground.heightmap().samples()[z * 33 + x]);
        return out;
    };
    REQUIRE(ground.flatten_rect(4, 6, 9, 8, 20.0f));
    CHECK(copy.heightmap().samples() == std::vector<u16>(33 * 33, 7));
    const GridRect square{0, 0, 15, 31}; // larger than what has changed
    copy.follow_heights(square, part(square));
    CHECK(copy.heightmap().samples() == ground.heightmap().samples());
    // Whoever has a mesh of the copy hears of what has changed alone, and of nothing twice.
    const auto heard = copy.heightmap().changed_since(0), told = ground.heightmap().changed_since(0);
    REQUIRE((heard.size() == 1 && told.size() == 1));
    CHECK((heard[0].x0 == told[0].x0 && heard[0].z0 == told[0].z0));
    CHECK((heard[0].x1 == told[0].x1 && heard[0].z1 == told[0].z1));
    copy.follow_heights(square, part(square));
    CHECK(copy.heightmap().revision() == 1);
}
