// May this body stand here? The one rule routes, steps and chosen places all ask (exe
// 0x0056b580 and 0x00727460).
#include <catch2/catch_test_macros.hpp>

#include "map/heightmap.hpp"
#include "map/pathfinder.hpp"
#include "map/pathfinding_grid.hpp"
#include "map/terrain.hpp"
#include "sim/manipulator.hpp"
#include "sim/shield.hpp"
#include "sim/unit.hpp"

#include <map>
#include <random>
#include <vector>

using namespace osc;
using map::Footprint;
using map::Heightmap;
using map::Ogrid;
using map::PathfindingGrid;
using map::Terrain;

namespace {

constexpr u32 kSize = 32;
constexpr f32 kSea = 10.f;

/// Ground at `height(x, z)`, in world units, under water up to `sea`.
template <class F> Terrain ground(F height, f32 sea = 0, u32 size = kSize) {
    std::vector<u16> raw;
    for (u32 z = 0; z <= size; ++z)
        for (u32 x = 0; x <= size; ++x)
            raw.push_back(static_cast<u16>(height(x, z) * 128.f));
    return Terrain(Heightmap(size, size, 1.f / 128.f, std::move(raw)), sea, sea > 0);
}
Terrain plain(u32 size = kSize) { return ground([](u32, u32) { return 20.f; }, 0, size); }

Footprint body(u8 size, u8 caps) {
    Footprint b;
    b.size_x = b.size_z = size;
    b.caps = caps;
    return b;
}

} // namespace

TEST_CASE("a body stands on whole ogrids, and its origin rounds to even", "[footprint]") {
    const Footprint one = body(1, map::kLayerLand), two = body(2, map::kLayerLand);
    CHECK(one.origin(10.5f, 10.5f) == Ogrid{10, 10});
    CHECK(one.origin(11.f, 12.f) == Ogrid{10, 12}); // 10.5 and 11.5: both to the even one
    CHECK(two.origin(11.f, 11.4f) == Ogrid{10, 10});
    for (const Footprint& b : {one, two, body(5, map::kLayerLand)})
        for (i32 x = 0; x < 8; ++x)
            CHECK(b.origin(b.centre_x({x, 3}), b.centre_z({x, 3})) == Ogrid{x, 3});
}

TEST_CASE("slope counts between neighbouring vertices, and only for walkers", "[footprint]") {
    // A single step of `rise` between the vertices at x = 15 and x = 16.
    const auto step = [](f32 rise) { return ground([=](u32 x, u32) { return x < 16 ? 20.f : 20.f + rise; }); };
    for (const f32 limit : {0.75f, 0.5f}) {
        Footprint b = body(1, map::kLayerLand);
        b.max_slope = limit;
        const Terrain steep_ground = step(limit + 0.05f), fair_ground = step(limit - 0.05f);
        const PathfindingGrid steep(steep_ground), fair(fair_ground);
        CHECK_FALSE(steep.may_stand(b, {15, 5})); // the one ogrid with the step in it
        CHECK(steep.may_stand(b, {14, 5}));
        CHECK(steep.may_stand(b, {16, 5}));
        CHECK(fair.may_stand(b, {15, 5}));
        // A wider body has the step under it from further off, by its width.
        Footprint wide = b;
        wide.size_x = wide.size_z = 3;
        CHECK_FALSE(steep.may_stand(wide, {13, 5}));
        CHECK(steep.may_stand(wide, {12, 5}));
        // No limit stated, none asked.
        b.max_slope = 0;
        CHECK(steep.may_stand(b, {15, 5}));
    }
}

TEST_CASE("a ship needs its depth everywhere under it, and no flat sea floor", "[footprint]") {
    // The sea floor falls by 0.5 per ogrid from the shore at x = 8, with a
    // cliff in it further out.
    const Terrain sea_floor = ground([](u32 x, u32) {
        const f32 depth = x < 8 ? -2.f : (static_cast<f32>(x) - 8.f) * 0.5f + (x > 24 ? 1.5f : 0.f);
        return kSea - std::min(depth, 9.f);
    }, kSea);
    const PathfindingGrid grid(sea_floor);
    for (const f32 draught : {0.25f, 1.5f}) {
        for (const u8 size : {u8{1}, u8{4}}) {
            Footprint ship = body(size, map::kLayerWater);
            ship.min_water_depth = draught;
            ship.max_slope = 0.75f; // not asked of a layer that is not walked
            for (i32 x = 0; x + size < static_cast<i32>(kSize); ++x) {
                const f32 shallowest = kSea - sea_floor.heightmap().get_height_at_grid(static_cast<u32>(x), 5);
                CHECK(grid.may_stand(ship, {x, 5}) == (shallowest >= draught));
            }
        }
    }
    // A walker of the sea floor is stopped by the same cliff.
    Footprint walker = body(1, map::kLayerLand | map::kLayerSeabed);
    walker.max_slope = 0.75f;
    walker.max_water_depth = 25;
    CHECK(grid.may_stand(walker, {23, 5}));
    CHECK_FALSE(grid.may_stand(walker, {24, 5}));
    // And no further down than it can go.
    walker.max_water_depth = 3;
    CHECK(grid.may_stand(walker, {13, 5}));
    CHECK_FALSE(grid.may_stand(walker, {14, 5}));
}

TEST_CASE("a submarine at the surface is a ship, a submerged one is not", "[footprint]") {
    const Terrain sea = ground([](u32, u32) { return 2.f; }, kSea);
    PathfindingGrid grid(sea);
    sim::Unit boat;
    boat.set_footprint_size(2, 2);
    boat.set_ground_needs(map::kLayerSub | map::kLayerWater, 0, 1.5f, 0);
    grid.take_ground({10, 10, 14, 14}, map::kLayerWater); // a naval factory
    boat.set_layer("Water");
    CHECK_FALSE(grid.may_stand(boat.footprint(), {10, 10}));
    CHECK(grid.may_stand(boat.footprint(), {20, 10}));
    boat.set_layer("Sub");
    CHECK(grid.may_stand(boat.footprint(), {10, 10}));
}

TEST_CASE("what is built takes ground from those that heed it", "[footprint]") {
    const Terrain flat = plain();
    PathfindingGrid grid(flat);
    Footprint tank = body(1, map::kLayerLand), giant = body(3, map::kLayerLand);
    giant.flags = 1; // IgnoreStructures
    const map::OgridRect factory{10, 10, 15, 15};
    grid.take_ground(factory, map::kLayerLand);
    for (i32 z = 6; z < 19; ++z)
        for (i32 x = 6; x < 19; ++x) {
            CHECK(grid.may_stand(tank, {x, z}) == !factory.contains({x, z}));
            CHECK(grid.may_stand(giant, {x, z}));
        }
    // A neighbour that touches, and one that overlaps: when one of them goes,
    // the other keeps all of its ground.
    const map::OgridRect touching{15, 10, 17, 12}, over{13, 13, 18, 18};
    grid.take_ground(touching, map::kLayerLand);
    grid.take_ground(over, map::kLayerLand);
    grid.free_ground(factory, map::kLayerLand);
    for (i32 z = 6; z < 19; ++z)
        for (i32 x = 6; x < 19; ++x)
            CHECK(grid.may_stand(tank, {x, z}) ==
                  !(touching.contains({x, z}) || over.contains({x, z})));
    grid.free_ground(touching, map::kLayerLand);
    grid.free_ground(over, map::kLayerLand);
    CHECK(grid.may_stand(tank, {14, 14}));
}

TEST_CASE("a lane is as wide as what fits through it", "[footprint]") {
    const Terrain flat = plain();
    for (i32 width = 1; width <= 4; ++width) {
        PathfindingGrid grid(flat);
        grid.take_ground({4, 10, 14, 15}, map::kLayerLand);
        grid.take_ground({14 + width, 10, 28, 15}, map::kLayerLand);
        for (u8 size = 1; size <= 5; ++size) {
            int places = 0;
            for (i32 x = 0; x < static_cast<i32>(kSize) - size; ++x)
                places += x >= 4 && x + size <= 28 &&
                          grid.may_stand(body(size, map::kLayerLand), {x, 12});
            CHECK(places == std::max(0, width - size + 1));
        }
    }
}

TEST_CASE("nobody stands over the edge of the map", "[footprint]") {
    const Terrain flat = plain();
    const PathfindingGrid grid(flat);
    const Footprint b = body(2, map::kLayerLand);
    CHECK(grid.may_stand(b, {0, 0}));
    CHECK_FALSE(grid.may_stand(b, {-1, 0}));
    const i32 last = static_cast<i32>(kSize) - 2; // it would touch the far edge
    CHECK_FALSE(grid.may_stand(b, {last, 5}));
    CHECK(grid.may_stand(b, {last - 1, 5}));
}

namespace {

/// Hills, a lake, a few buildings: ground with something wrong for everybody.
Terrain rough(u32 seed, u32 size) {
    std::mt19937 rng(seed);
    std::vector<f32> bumps;
    for (int i = 0; i < 24; ++i) bumps.push_back(static_cast<f32>(rng() % 1000) / 1000.f);
    return ground([&](u32 x, u32 z) {
        f32 h = 8.f;
        for (size_t i = 0; i + 3 < bumps.size(); i += 4) {
            const f32 dx = static_cast<f32>(x) - bumps[i] * static_cast<f32>(size);
            const f32 dz = static_cast<f32>(z) - bumps[i + 1] * static_cast<f32>(size);
            const f32 r = 4.f + bumps[i + 2] * 12.f;
            h += (bumps[i + 3] - 0.45f) * 18.f * std::exp(-(dx * dx + dz * dz) / (r * r));
        }
        return std::max(h, 0.f);
    }, 6.f, size);
}
void build_on(PathfindingGrid& grid, std::mt19937& rng, u32 size, int buildings) {
    for (int i = 0; i < buildings; ++i) {
        const i32 x = static_cast<i32>(rng() % size), z = static_cast<i32>(rng() % size);
        const i32 side = 1 + static_cast<i32>(rng() % 6);
        grid.take_ground({x, z, x + side, z + side}, map::kLayerLand | (i % 3 ? 0 : map::kLayerWater));
    }
}
std::vector<Footprint> bodies() { // of the kinds /lua/footprints.lua has
    std::vector<Footprint> all;
    for (const u8 size : {u8{1}, u8{2}, u8{5}}) {
        Footprint b = body(size, map::kLayerLand);
        b.max_slope = 0.75f;
        b.max_water_depth = 0.05f;
        all.push_back(b);
        b.caps = map::kLayerLand | map::kLayerWater;
        b.max_water_depth = 1;
        b.min_water_depth = 0.1f;
        all.push_back(b);
        b = body(size, map::kLayerWater);
        b.min_water_depth = 1.5f;
        all.push_back(b);
        b = body(size, map::kLayerLand | map::kLayerSeabed);
        b.max_slope = 0.75f;
        b.max_water_depth = 25;
        b.flags = size > 2;
        all.push_back(b);
    }
    return all;
}

struct Walker final : map::RectTraveler {
    Walker(map::ClusterMap& map, const PathfindingGrid& g, const Footprint& b)
        : RectTraveler(map), grid(g), who(b) {}
    bool traversable(map::PathCell c) override { return grid.may_stand(who, {c.x, c.z}); }
    void on_found(const std::vector<map::PathCell>& p) override { path = p; found = true; }
    void on_failed(map::PathStatus, const std::vector<map::PathCell>& p) override { path = p; }
    const PathfindingGrid& grid;
    Footprint who;
    std::vector<map::PathCell> path;
    bool found = false;
};

} // namespace

TEST_CASE("the route's tables and the step ask the same thing", "[footprint]") {
    constexpr u32 kMap = 64;
    std::map<int, int> stood;
    for (u32 seed = 1; seed <= 6; ++seed) {
        const Terrain land = rough(seed, kMap);
        PathfindingGrid grid(land);
        std::mt19937 rng(seed);
        build_on(grid, rng, kMap, 12);
        map::Pathfinder paths(grid, map::PathBudgets::retail(), /*warm=*/true);
        for (const Footprint& b : bodies()) {
            const auto& source = paths.clusters(b).source();
            int open = 0;
            bool same = true;
            for (i32 z = 0; z < static_cast<i32>(kMap); z += 8)
                for (i32 x = 0; x < static_cast<i32>(kMap); x += 8) {
                    map::OccupationRows rows;
                    source.rows(x, z, rows);
                    for (i32 dz = 0; dz < 9; ++dz)
                        for (i32 dx = 0; dx < 9; ++dx) {
                            const bool table = (rows.row[static_cast<size_t>(dz)] >> dx) & 1;
                            same = same && table == grid.may_stand(b, {x + dx, z + dz});
                            open += table;
                        }
                }
            CAPTURE(seed, int(b.size_x), int(b.caps));
            CHECK(same);
            stood[b.caps] += open;
        }
    }
    for (const auto& [caps, open] : stood) CHECK(open > 0); // there was room for each kind
}

TEST_CASE("every step of a route is legal for the body it is for", "[footprint][route]") {
    constexpr u32 kMap = 128;
    int routes = 0, detours = 0;
    for (u32 seed = 1; seed <= 6; ++seed) {
        const Terrain land = rough(seed, kMap);
        PathfindingGrid grid(land);
        std::mt19937 rng(seed * 7);
        build_on(grid, rng, kMap, 40);
        map::Pathfinder paths(grid, map::PathBudgets::faf());
        for (const Footprint& b : bodies()) {
            std::vector<Ogrid> open;
            for (int i = 0; i < 4000 && open.size() < 8; ++i) {
                const Ogrid o{static_cast<i32>(rng() % kMap), static_cast<i32>(rng() % kMap)};
                if (grid.may_stand(b, o)) open.push_back(o);
            }
            for (size_t i = 0; i + 1 < open.size(); i += 2) {
                Walker walker(paths.clusters(b), grid, b);
                walker.start = {static_cast<u16>(open[i].x), static_cast<u16>(open[i].z)};
                walker.goal = {open[i + 1].x, open[i + 1].z, open[i + 1].x + 1, open[i + 1].z + 1};
                walker.step_limit = 20000;
                paths.queue(1).add(walker);
                for (int t = 0; t < 400 && walker.queued(); ++t) paths.tick();
                REQUIRE_FALSE(walker.queued());
                std::vector<map::PathCell> steps;
                REQUIRE(map::expand_path(paths.clusters(b), walker.path, steps));
                bool legal = !steps.empty();
                for (const auto& c : steps) legal = legal && grid.may_stand(b, {c.x, c.z});
                for (size_t k = 1; k < steps.size(); ++k)
                    legal = legal && std::abs(steps[k].x - steps[k - 1].x) <= 1 &&
                            std::abs(steps[k].z - steps[k - 1].z) <= 1;
                CAPTURE(seed, int(b.size_x), int(b.caps));
                CHECK(legal);
                routes += walker.found;
                detours += walker.found && !grid.may_walk(b, open[i], open[i + 1]);
            }
        }
    }
    CHECK(routes > 50);
    CHECK(detours > 20);
}

TEST_CASE("a route goes through a lane exactly if the body fits", "[footprint][route]") {
    constexpr u32 kMap = 64;
    const Terrain flat = plain(kMap);
    for (i32 width = 1; width <= 4; ++width) {
        PathfindingGrid grid(flat);
        grid.take_ground({0, 30, 30, 33}, map::kLayerLand); // from edge to edge, but for the lane
        grid.take_ground({30 + width, 30, 64, 33}, map::kLayerLand);
        map::Pathfinder paths(grid, map::PathBudgets::retail(), /*warm=*/true);
        for (u8 size = 1; size <= 5; ++size) {
            const Footprint b = body(size, map::kLayerLand);
            CAPTURE(width, int(size));
            CHECK(paths.reach(b, {10, 10}, {10, 50}, {}).found == (size <= width));
            // Straight through it, as a step would go.
            CHECK(grid.may_walk(b, {30, 20}, {30, 40}) == (size <= width));
        }
        // When the lane closes, the tables hear of it.
        grid.take_ground({30, 30, 30 + width, 31}, map::kLayerLand);
        paths.changed({30, 30, 30 + width, 31});
        CHECK_FALSE(paths.reach(body(1, map::kLayerLand), {10, 10}, {10, 50}, {}).found);
        grid.free_ground({30, 30, 30 + width, 31}, map::kLayerLand);
        paths.changed({30, 30, 30 + width, 31});
        CHECK(paths.reach(body(1, map::kLayerLand), {10, 10}, {10, 50}, {}).found);
    }
}

TEST_CASE("CanPathTo does not count the buildings at either end", "[footprint][route]") {
    const Terrain flat = plain(64);
    PathfindingGrid grid(flat);
    grid.take_ground({8, 8, 13, 13}, map::kLayerLand);   // it stands in this one
    grid.take_ground({40, 40, 45, 45}, map::kLayerLand); // and asks about that one
    map::Pathfinder paths(grid, map::PathBudgets::retail(), /*warm=*/true);
    const Footprint tank = body(1, map::kLayerLand);
    REQUIRE_FALSE(grid.may_stand(tank, {10, 10}));
    REQUIRE_FALSE(grid.may_stand(tank, {42, 42}));
    CHECK(paths.reach(tank, {10, 10}, {42, 42}, {}).end == Ogrid{42, 42});
    // The ground itself does count.
    const Terrain island = ground([](u32 x, u32) { return x < 30 || x > 34 ? 20.f : 2.f; }, kSea, 64);
    PathfindingGrid shore(island);
    map::Pathfinder across(shore, map::PathBudgets::retail(), true);
    const auto shoreline = across.reach(tank, {10, 10}, {50, 10}, {});
    CHECK_FALSE(shoreline.found);
    CHECK(shoreline.end.x > 10); // it says how far it could get
    CHECK(shoreline.end.x < 30);

    // Asked before the tables are built it says no, as the original does, and
    // yes once the ticks have built them.
    map::Pathfinder cold(grid, map::PathBudgets::retail());
    CHECK_FALSE(cold.reach(tank, {10, 10}, {42, 42}, {}).found);
    for (int t = 0; t < 20; ++t) cold.tick();
    CHECK(cold.reach(tank, {10, 10}, {42, 42}, {}).end == Ogrid{42, 42});
}
