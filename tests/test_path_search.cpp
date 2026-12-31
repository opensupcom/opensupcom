// The original's layered path search, against a plain Dijkstra on cells. Every map here is made
// up. Each test holds a relation that is true on any map, not a certain route.

#include "map/path_search.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <functional>
#include <limits>
#include <memory>
#include <queue>

using namespace osc;
using namespace osc::map;

namespace {

constexpr f32 kStraight = 1.0f;
constexpr f32 kDiagonal = 1.414f;

/// xorshift: the same maps on every platform, unlike <random>'s distributions.
struct Rng {
    u32 s;
    u32 next() {
        s ^= s << 13;
        s ^= s >> 17;
        s ^= s << 5;
        return s;
    }
    i32 below(i32 n) { return static_cast<i32>(next() % static_cast<u32>(n)); }
};

/// Blocked cells plus a footprint: the smallest honest OccupationSource.
class Field : public OccupationSource {
public:
    Field(i32 w, i32 h, i32 fx = 1, i32 fz = 1)
        : w_(w), h_(h), fx_(fx), fz_(fz), wall_(static_cast<size_t>(w) * h, 0) {}
    i32 width() const override { return w_; }
    i32 height() const override { return h_; }
    i32 footprint_x() const override { return fx_; }
    i32 footprint_z() const override { return fz_; }
    void rows(i32 x0, i32 z0, OccupationRows& out) const override {
        for (i32 z = 0; z < 9; ++z) {
            out.row[z] = 0;
            for (i32 x = 0; x < 9; ++x)
                if (fits(x0 + x, z0 + z)) out.row[z] |= static_cast<u16>(1u << x);
        }
    }
    bool wall(i32 x, i32 z) const {
        return x < 0 || z < 0 || x >= w_ || z >= h_ || wall_[z * w_ + x];
    }
    bool fits(i32 x, i32 z) const {
        for (i32 dz = 0; dz < fz_; ++dz)
            for (i32 dx = 0; dx < fx_; ++dx)
                if (wall(x + dx, z + dz)) return false;
        return true;
    }
    void paint(const PathRect& r, bool on) {
        for (i32 z = std::max(r.z0, 0); z < std::min(r.z1, h_); ++z)
            for (i32 x = std::max(r.x0, 0); x < std::min(r.x1, w_); ++x)
                wall_[z * w_ + x] = on;
    }

private:
    i32 w_, h_, fx_, fz_;
    std::vector<u8> wall_;
};

/// Rooms, buildings or rubble. Three kinds because each is hard in its own way:
/// rubble makes clusters with many nodes, rooms make long detours.
void scatter(Field& f, Rng& rng, int kind) {
    const i32 w = f.width();
    const i32 h = f.height();
    if (kind == 0) {
        const i32 percent = 5 + rng.below(40);
        for (i32 z = 0; z < h; ++z)
            for (i32 x = 0; x < w; ++x)
                if (rng.below(100) < percent) f.paint({x, z, x + 1, z + 1}, true);
    } else if (kind == 1) {
        for (i32 n = w * h / 60; n > 0; --n) {
            const i32 x = rng.below(w);
            const i32 z = rng.below(h);
            f.paint({x, z, x + 1 + rng.below(8), z + 1 + rng.below(8)}, true);
        }
    } else {
        for (i32 at = 6; at < w; at += 7 + rng.below(9)) {
            f.paint({at, 0, at + 1, h}, true);
            for (i32 g = rng.below(3); g >= 0; --g) {
                const i32 z = rng.below(h);
                f.paint({at, z, at + 1, z + 1 + rng.below(4)}, false);
            }
        }
        for (i32 at = 9; at < h; at += 9 + rng.below(12)) {
            f.paint({0, at, w, at + 1}, true);
            for (i32 g = 1 + rng.below(4); g >= 0; --g) {
                const i32 x = rng.below(w);
                f.paint({x, at, x + 1 + rng.below(4), at + 1}, false);
            }
        }
    }
}

/// Cheapest cost from one cell to all, by the same steps: -1 where cut off.
/// `crossed`, when wanted, counts how often the way there changes cluster.
std::vector<f64> dijkstra(const Field& f, PathCell from,
                          std::vector<i32>* crossed = nullptr) {
    static constexpr i32 dx[]{1, -1, 0, 0, 1, 1, -1, -1};
    static constexpr i32 dz[]{0, 0, 1, -1, 1, -1, 1, -1};
    const i32 w = f.width();
    std::vector<f64> dist(static_cast<size_t>(w) * f.height(), -1.0);
    if (crossed) crossed->assign(dist.size(), 0);
    using Entry = std::pair<f64, i32>;
    std::priority_queue<Entry, std::vector<Entry>, std::greater<Entry>> open;
    dist[from.z * w + from.x] = 0;
    open.push({0.0, from.z * w + from.x});
    while (!open.empty()) {
        const auto [d, at] = open.top();
        open.pop();
        if (d > dist[at]) continue;
        const i32 x = at % w;
        const i32 z = at / w;
        for (int s = 0; s < 8; ++s) {
            const i32 nx = x + dx[s];
            const i32 nz = z + dz[s];
            if (!f.fits(nx, nz)) continue;
            if (s >= 4 && (!f.fits(nx, z) || !f.fits(x, nz))) continue;
            const f64 c = d + (s < 4 ? kStraight : kDiagonal);
            f64& known = dist[nz * w + nx];
            if (known >= 0 && c >= known) continue;
            known = c;
            if (crossed)
                (*crossed)[nz * w + nx] =
                    (*crossed)[at] + (nx / 8 != x / 8) + (nz / 8 != z / 8);
            open.push({c, nz * w + nx});
        }
    }
    return dist;
}

class Walker : public RectTraveler {
public:
    Walker(ClusterMap& map, const Field& field) : RectTraveler(map), field_(field) {
        step_limit = 1 << 30;
    }
    bool traversable(PathCell c) override { return field_.fits(c.x, c.z); }
    void on_found(const std::vector<PathCell>& p) override {
        ++answers;
        found = true;
        path = p;
        if (then) then();
    }
    void on_failed(PathStatus s, const std::vector<PathCell>& p) override {
        ++answers;
        found = false;
        why = s;
        path = p;
        if (then) then();
    }
    void to(PathCell a, PathCell b) {
        start = a;
        goal = {b.x, b.z, b.x + 1, b.z + 1};
    }

    std::function<void()> then;
    std::vector<PathCell> path;
    PathStatus why = PathStatus::Found;
    int answers = 0;
    bool found = false;

private:
    const Field& field_;
};

PathStatus run(PathSearch& search, PathTraveler& t) {
    search.begin(t);
    i32 budget = kUnlimitedBudget;
    return search.step(budget);
}

PathCell open_cell(const Field& f, Rng& rng) {
    for (;;) {
        const i32 x = rng.below(f.width());
        const i32 z = rng.below(f.height());
        if (f.fits(x, z)) return {static_cast<u16>(x), static_cast<u16>(z)};
    }
}

/// Cost of a cell-by-cell path, or -1 when a step of it is not legal.
f64 walk_cost(const Field& f, const std::vector<PathCell>& p) {
    if (p.empty() || !f.fits(p[0].x, p[0].z)) return -1;
    f64 cost = 0;
    for (size_t i = 1; i < p.size(); ++i) {
        const i32 dx = p[i].x - p[i - 1].x;
        const i32 dz = p[i].z - p[i - 1].z;
        if (std::max(std::abs(dx), std::abs(dz)) != 1) return -1;
        if (!f.fits(p[i].x, p[i].z)) return -1;
        if (dx && dz &&
            (!f.fits(p[i].x, p[i - 1].z) || !f.fits(p[i - 1].x, p[i].z)))
            return -1;
        cost += dx && dz ? kDiagonal : kStraight;
    }
    return cost;
}

bool same_clusters(const ClusterMap& a, const ClusterMap& b) {
    for (i32 l = 1; l <= kClusterLevels; ++l)
        for (i32 z = 0; z < a.clusters_z(l); ++z)
            for (i32 x = 0; x < a.clusters_x(l); ++x)
                if (!(a.cluster(l, x, z) == b.cluster(l, x, z))) return false;
    return true;
}

void build_all(ClusterMap& map) {
    i32 budget = kUnlimitedBudget;
    REQUIRE(map.background_work(budget));
    REQUIRE(budget == kUnlimitedBudget);
}

} // namespace

TEST_CASE("path search agrees with Dijkstra on made-up maps", "[path_search]") {
    int with_way = 0;
    int without = 0;
    for (u32 seed = 1; seed <= 60; ++seed) {
        Rng rng{seed * 2654435761u};
        const i32 size = 40 + rng.below(100);
        const i32 fx = 1 + rng.below(3);
        // One statement for each: the order of arguments is the compiler's choice.
        const i32 height = 40 + rng.below(100);
        const i32 fz = 1 + rng.below(3);
        Field field(size, height, fx, fz);
        scatter(field, rng, static_cast<int>(seed % 3));
        ClusterCache cache;
        ClusterMap map(field, cache);
        PathSearch search;
        for (int trip = 0; trip < 6; ++trip) {
            Walker unit(map, field);
            const PathCell from = open_cell(field, rng);
            const PathCell goal = open_cell(field, rng);
            unit.to(from, goal);
            INFO("seed " << seed << " trip " << trip << " from " << from.x << ","
                         << from.z << " to " << goal.x << "," << goal.z);
            std::vector<i32> crossed;
            const std::vector<f64> dist = dijkstra(field, from, &crossed);
            const size_t end = static_cast<size_t>(goal.z) * field.width() + goal.x;
            const PathStatus status = run(search, unit);
            // No path is reported exactly when there is none.
            REQUIRE(status ==
                    (dist[end] < 0 ? PathStatus::NoPath : PathStatus::Found));

            std::vector<PathCell> path;
            std::vector<PathCell> cells;
            search.path(path);
            REQUIRE(!path.empty());
            CHECK(path.front() == from);
            // Every step is legal, found or not.
            REQUIRE(expand_path(map, path, cells));
            const f64 walked = walk_cost(field, cells);
            REQUIRE(walked >= 0);
            CHECK(cells.back() == search.best());
            if (status != PathStatus::Found) {
                ++without;
                continue;
            }
            ++with_way;
            CHECK(cells.back() == goal);
            // The search never believes a way is shorter than it is, and the
            // true best is never beaten.
            CHECK(walked <= search.best_cost() * 1.0001);
            CHECK(walked >= dist[end] * 0.9999);
            // How much longer it may be. Each border crossing goes through the
            // middle of an open run, at most 4 cells to the side and 4 back.
            // Costs are rounded up by e^(1/6) at each of two levels, and the
            // estimate is 1.01 times (and a hair) too large.
            const f64 limit = 1.0103 * std::exp(2.0 / 6.0) *
                              (dist[end] + 8.0 * crossed[end]);
            CHECK(search.best_cost() <= limit + 1e-3);
        }
    }
    // Both answers were really asked for.
    CHECK(with_way > 50);
    CHECK(without > 10);
}

TEST_CASE("a start beside the only way out of its cluster needs a second question",
          "[path_search]") {
    // Round the start only cells are looked at, no clusters (exe 0x0076d810), and only cells of
    // the start's own cluster. So a gate beside the start leads nowhere, in the original too.
    Field field(64, 16);
    field.paint({0, 0, 64, 16}, true);
    field.paint({4, 3, 40, 4}, false);
    ClusterCache cache;
    ClusterMap map(field, cache);
    PathSearch search;
    const PathCell gate{8, 3}, goal{36, 3};

    Walker farther(map, field);
    farther.to({6, 3}, goal);
    CHECK(run(search, farther) == PathStatus::Found);

    Walker unit(map, field);
    unit.to({7, 3}, goal);
    CHECK(run(search, unit) == PathStatus::NoPath);
    CHECK(search.best() == gate);
    // The unit goes as far as that and asks again, and then more is looked at by the cell.
    unit.to(search.best(), goal);
    unit.note_repath();
    CHECK(run(search, unit) == PathStatus::Found);
}

TEST_CASE("an unreachable goal gives the way to the nearest place seen",
          "[path_search]") {
    int close_in = 0;
    for (u32 seed = 1; seed <= 60; ++seed) {
        Rng rng{seed * 40503u + 7};
        Field field(96, 96);
        scatter(field, rng, 1);
        const PathCell goal{static_cast<u16>(20 + rng.below(56)),
                            static_cast<u16>(20 + rng.below(56))};
        const i32 half = rng.below(2) ? 1 + rng.below(3) : 5 + rng.below(12);
        // Wall the goal in solid, so that nothing inside is open either.
        field.paint({goal.x - half, goal.z - half, goal.x + half + 1,
                     goal.z + half + 1}, true);
        ClusterCache cache;
        ClusterMap map(field, cache);
        Walker unit(map, field);
        unit.to(open_cell(field, rng), goal);
        INFO("seed " << seed << " half " << half);
        PathSearch search;
        REQUIRE(run(search, unit) == PathStatus::NoPath);
        const std::vector<f64> dist = dijkstra(field, unit.start);
        const auto reached = [&](i32 x, i32 z) {
            return dist[z * field.width() + x] >= 0;
        };
        REQUIRE(reached(search.best().x, search.best().z));
        f32 least = 1e9f;
        f32 least_beside_goal = 1e9f;
        const PathRect beside = map.cells_touching(goal.x, goal.z, 1);
        for (i32 z = 0; z < field.height(); ++z)
            for (i32 x = 0; x < field.width(); ++x) {
                if (!reached(x, z)) continue;
                const f32 h = unit.heuristic({static_cast<u16>(x),
                                              static_cast<u16>(z)});
                least = std::min(least, h);
                if (beside.contains(x, z))
                    least_beside_goal = std::min(least_beside_goal, h);
            }
        // Cells are looked at one by one only round the start and the goal.
        // There the answer is the nearest cell; further out it is the nearest
        // border node, less than one large cluster from the nearest cell.
        CHECK(search.best_heuristic() <= least_beside_goal);
        CHECK(search.best_heuristic() >= least);
        CHECK(search.best_heuristic() <= least + 1.01f * path_octile(32, 32));
        close_in += least_beside_goal < 1e9f;
    }
    CHECK(close_in > 20);
}

TEST_CASE("a goal that is taken: the same answer without looking everywhere", "[path_search]") {
    // A crowd stands on the goal and round it, as a unit sees it that looks for a way round
    // units. The search that knows how near it can get at all, and the one that does not.
    class Round : public Walker {
    public:
        using Walker::Walker;
        PathRect crowd{};
        bool knows = false;
        bool traversable(PathCell c) override { return !crowd.contains(c) && Walker::traversable(c); }
        bool allow_step(PathCell from, PathCell to, f32& cost) override {
            return !crowd.contains(to) && Walker::allow_step(from, to, cost);
        }
        f32 least_heuristic() override {
            if (!knows) return -1.0f;
            f32 least = std::numeric_limits<f32>::max();
            const auto& ground = clusters().source();
            for (i32 z = 0; z < ground.height(); ++z)
                for (i32 x = 0; x < ground.width(); ++x) {
                    const PathCell c{static_cast<u16>(x), static_cast<u16>(z)};
                    if (traversable(c)) least = std::min(least, heuristic(c));
                }
            return least;
        }
    };
    Rng rng{950};
    i64 all = 0, knowing = 0;
    int cut_short = 0;
    for (int round = 0; round < 60; ++round) {
        Field field(96, 96, 1, 1);
        scatter(field, rng, round % 3);
        ClusterCache cache;
        ClusterMap map(field, cache);
        const PathCell from = open_cell(field, rng), to = open_cell(field, rng);
        const i32 half = rng.below(5);
        Round walker(map, field);
        walker.to(from, to);
        walker.crowd = {to.x - half, to.z - half, to.x + half + 1, to.z + half + 1};
        if (walker.crowd.contains(from)) continue;
        PathSearch search;
        CHECK(run(search, walker) != PathStatus::Found);
        std::vector<PathCell> expected, path;
        search.path(expected);
        const i32 steps = search.steps();
        walker.knows = true;
        CHECK(run(search, walker) != PathStatus::Found);
        search.path(path);
        CAPTURE(round, steps, search.steps());
        CHECK(path == expected);
        CHECK(search.steps() <= steps);
        all += steps;
        knowing += search.steps();
        cut_short += search.steps() < steps;
    }
    CHECK(cut_short > 20);
    CHECK(knowing * 2 < all);
}

TEST_CASE("a search cut into pieces is the same search", "[path_search]") {
    for (u32 seed = 1; seed <= 24; ++seed) {
        Rng rng{seed * 7919u};
        const i32 fx = 1 + rng.below(2);
        const i32 fz = 1 + rng.below(2);
        Field field(128, 96, fx, fz);
        scatter(field, rng, static_cast<int>(seed % 3));
        const PathCell from = open_cell(field, rng);
        const PathCell goal = open_cell(field, rng);

        ClusterCache cache_a;
        ClusterMap map_a(field, cache_a);
        Walker a(map_a, field);
        a.to(from, goal);
        PathSearch whole;
        const PathStatus status = run(whole, a);

        // The smallest budget that gets anywhere: retail takes one unit off
        // before it looks, so one unit alone only counts a step.
        for (const i32 piece : {2, 3, 17, 100}) {
            ClusterCache cache_b;
            ClusterMap map_b(field, cache_b);
            Walker b(map_b, field);
            b.to(from, goal);
            PathSearch cut;
            cut.begin(b);
            PathStatus s = PathStatus::OutOfBudget;
            int pieces = 0;
            while (s == PathStatus::OutOfBudget) {
                i32 budget = piece;
                s = cut.step(budget);
                REQUIRE(budget < piece);
                // The last unit may finish a small cluster and the large one it
                // completes, and the look at the next node takes one more.
                REQUIRE(budget >= -2 * kClusterBuildCost);
                REQUIRE(++pieces < 1000000);
            }
            INFO("seed " << seed << " piece " << piece);
            CHECK(s == status);
            CHECK(cut.nodes_opened() == whole.nodes_opened());
            CHECK(cut.best_cost() == whole.best_cost());
            std::vector<PathCell> p, q;
            whole.path(p);
            cut.path(q);
            CHECK(p == q);
        }
    }
}

TEST_CASE("a changed map rebuilds to what a new one would be", "[path_search]") {
    // Eleven and twelve are shipped sizes, and wider than a small cluster.
    for (const i32 foot : {1, 2, 3, 5, 8, 12}) {
        Rng rng{static_cast<u32>(foot) * 977u + 3};
        Field field(128, 96, foot, foot);
        scatter(field, rng, 1);
        ClusterCache cache;
        ClusterMap map(field, cache);
        build_all(map);
        for (int change = 0; change < 60; ++change) {
            const i32 x = rng.below(128);
            const i32 z = rng.below(96);
            const PathRect r{x, z, x + 1 + rng.below(9), z + 1 + rng.below(9)};
            field.paint(r, rng.below(2) != 0);
            map.dirty(r);
            build_all(map);
            ClusterCache fresh_cache;
            ClusterMap fresh(field, fresh_cache);
            build_all(fresh);
            INFO("footprint " << foot << " change " << change << " at " << r.x0
                              << "," << r.z0 << " to " << r.x1 << "," << r.z1);
            REQUIRE(same_clusters(map, fresh));
        }
    }
}

TEST_CASE("cluster edges are the way through the cluster, rounded up",
          "[path_search]") {
    int edges = 0;
    int closed = 0;
    for (u32 seed = 1; seed <= 30; ++seed) {
        Rng rng{seed * 31u + 5};
        Field field(64, 64);
        scatter(field, rng, static_cast<int>(seed % 3));
        ClusterCache cache;
        ClusterMap map(field, cache);
        build_all(map);
        for (i32 level = 1; level <= kClusterLevels; ++level) {
            const i32 size = kClusterSize[level];
            for (i32 cz = 0; cz < map.clusters_z(level); ++cz)
                for (i32 cx = 0; cx < map.clusters_x(level); ++cx) {
                    // The cluster cut out of the map, its far border included.
                    Field part(size + 1, size + 1);
                    for (i32 z = 0; z <= size; ++z)
                        for (i32 x = 0; x <= size; ++x)
                            if (field.wall(cx * size + x, cz * size + z))
                                part.paint({x, z, x + 1, z + 1}, true);
                    const Cluster& c = map.cluster(level, cx, cz);
                    for (u32 i = 0; i < c.node_count(); ++i) {
                        REQUIRE((c.node_x(i) % size == 0 || c.node_z(i) % size == 0));
                        REQUIRE(part.fits(c.node_x(i), c.node_z(i)));
                        const auto dist = dijkstra(part, {c.node_x(i), c.node_z(i)});
                        for (u32 j = 0; j < c.node_count(); ++j) {
                            if (i == j) continue;
                            const f64 d =
                                dist[c.node_z(j) * (size + 1) + c.node_x(j)];
                            REQUIRE(c.edge_open(i, j) == (d >= 0));
                            if (d < 0) {
                                ++closed;
                                continue;
                            }
                            ++edges;
                            REQUIRE(c.edge_cost(i, j) == c.edge_cost(j, i));
                            REQUIRE(c.edge_cost(i, j) >= d * 0.9999);
                            // Exact at level 1. Above it the way must also pass
                            // through the nodes below, so only level 1 is tight.
                            if (level == 1)
                                REQUIRE(c.edge_cost(i, j) <=
                                        d * std::exp(1.0 / 6.0) * 1.0002);
                        }
                    }
                }
        }
    }
    CHECK(edges > 1000);
    CHECK(closed > 10);
}

TEST_CASE("equal ground is stored once, and forgotten when unused",
          "[path_search]") {
    ClusterCache cache;
    Field flat(256, 256);
    {
        ClusterMap map(flat, cache);
        build_all(map);
        // Inside, both borders, and the corner: the map has 1024 + 64 clusters.
        const auto s = cache.stats();
        CHECK(s.distinct_clusters < 20);
        CHECK(s.reused > 1000);

        // Building and clearing must come back to the same store, not grow it.
        Rng rng{99};
        for (int i = 0; i < 200; ++i) {
            const i32 x = rng.below(250);
            const i32 z = rng.below(250);
            const PathRect r{x, z, x + 5, z + 5};
            for (const bool on : {true, false}) {
                flat.paint(r, on);
                map.dirty(r);
                build_all(map);
            }
        }
        CHECK(cache.stats().distinct_clusters == s.distinct_clusters);
        CHECK(cache.stats().recipes == s.recipes);
        CHECK(cache.stats().bytes == s.bytes);
    }
    CHECK(cache.stats().distinct_clusters == 0);
    CHECK(cache.stats().recipes == 0);
}

TEST_CASE("a half finished rebuild cannot lend its ground to another place",
          "[path_search]") {
    // A large cluster is known by its sixteen small ones. Here one of those is
    // replaced while the large one still waits for its turn, and then the same
    // spot of ANOTHER large cluster gets ground of its own. If the first had not
    // kept its small clusters, the store would hand their place to the new one
    // and take the second for the first.
    Field field(128, 96);
    ClusterCache cache;
    ClusterMap map(field, cache);
    const auto change = [&](const PathRect& r, bool on) {
        field.paint(r, on);
        map.dirty(r);
    };
    const PathRect screen{33, 9, 34, 16};
    const PathRect bar{32, 12, 40, 13};
    const PathRect block{64, 9, 72, 16};
    change(screen, true);
    build_all(map);
    const Cluster first = map.cluster(2, 1, 0);
    i32 budget = 1000;
    change(screen, false);
    change(bar, true);
    REQUIRE(map.ensure(1, 4, 1, budget)); // the small one only
    change(block, true);
    REQUIRE(map.ensure(2, 2, 0, budget));

    ClusterCache fresh_cache;
    ClusterMap fresh(field, fresh_cache);
    build_all(fresh);
    REQUIRE_FALSE(first == fresh.cluster(2, 2, 0)); // or this would prove nothing
    CHECK(map.cluster(2, 2, 0) == fresh.cluster(2, 2, 0));
    build_all(map);
    CHECK(same_clusters(map, fresh));
}

TEST_CASE("the same question gets the same answer", "[path_search]") {
    // The second map lives on a store whose slots were used and freed in
    // another order, so anything that leaned on slot numbers would show.
    Rng rng{4242};
    Field field(160, 160, 2, 2);
    scatter(field, rng, 0);
    Field other(160, 160, 3, 3);
    scatter(other, rng, 1);
    ClusterCache cache_a;
    ClusterCache cache_b;
    ClusterMap a(field, cache_a);
    auto noise = std::make_unique<ClusterMap>(other, cache_b);
    build_all(*noise);
    ClusterMap b(field, cache_b);
    i32 some = 500;
    b.background_work(some);
    noise.reset();
    PathSearch search_a;
    PathSearch search_b;
    for (int i = 0; i < 40; ++i) {
        Walker ua(a, field);
        Walker ub(b, field);
        const PathCell from = open_cell(field, rng);
        const PathCell goal = open_cell(field, rng);
        ua.to(from, goal);
        ub.to(from, goal);
        CHECK(run(search_a, ua) == run(search_b, ub));
        std::vector<PathCell> pa, pb;
        search_a.path(pa);
        search_b.path(pb);
        CHECK(pa == pb);
        CHECK(search_a.nodes_opened() == search_b.nodes_opened());
    }
}

TEST_CASE("goal and avoid rectangles, and the playable edge", "[path_search]") {
    Field field(160, 160);
    ClusterCache cache;
    ClusterMap map(field, cache);
    PathSearch search;
    Walker unit(map, field);
    unit.start = {10, 10};
    unit.goal = {40, 40, 61, 61};
    SECTION("stops at the first legal cell of the rectangle") {
        REQUIRE(run(search, unit) == PathStatus::Found);
        CHECK(unit.goal.contains(search.best()));
        CHECK(search.best().x == 40);
        CHECK(search.best().z == 40);
    }
    SECTION("a minimum range is a ring: from inside, walk out of it") {
        unit.avoid = {45, 45, 56, 56};
        unit.start = {50, 50};
        REQUIRE(run(search, unit) == PathStatus::Found);
        CHECK(unit.goal.contains(search.best()));
        CHECK_FALSE(unit.avoid.contains(search.best()));
    }
    SECTION("nothing outside the bounds is used") {
        // The only way round is z < 40, further off than one large cluster.
        const PathRect wall{80, 40, 81, 160};
        field.paint(wall, true);
        map.dirty(wall);
        unit.start = {60, 130};
        unit.goal = {100, 130, 101, 131};
        REQUIRE(run(search, unit) == PathStatus::Found);
        unit.bounds = {2, 75, 157, 157};
        CHECK(run(search, unit) == PathStatus::NoPath);
        CHECK(search.best().x < 80);
    }
}

TEST_CASE("an army's queue serves in order and keeps its place", "[path_search]") {
    Rng rng{11};
    Field field(192, 192);
    scatter(field, rng, 2);
    ClusterCache cache;
    ClusterMap map(field, cache);
    PathQueue queue;
    std::vector<std::unique_ptr<Walker>> units;
    std::vector<size_t> order;
    for (size_t i = 0; i < 6; ++i) {
        units.push_back(std::make_unique<Walker>(map, field));
        units[i]->to(open_cell(field, rng), open_cell(field, rng));
        units[i]->then = [&order, i] { order.push_back(i); };
        queue.add(*units[i]);
    }
    const auto drain = [&](i32 per_tick) {
        int ticks = 0;
        while (queue.waiting()) {
            i32 budget = per_tick;
            queue.update(budget);
            // All of the budget is used while anyone waits.
            CHECK((budget <= 0 || queue.waiting() == 0));
            REQUIRE(++ticks < 100000);
        }
        return ticks;
    };

    SECTION("first come, first served, over many ticks") {
        CHECK(drain(40) > 1);
        CHECK(order == std::vector<size_t>{0, 1, 2, 3, 4, 5});
        for (const auto& u : units) {
            CHECK(u->answers == 1);
            CHECK_FALSE(u->queued());
            CHECK(u->path.front() == u->start);
        }
    }
    SECTION("a larger budget serves the same answers sooner") {
        std::vector<std::vector<PathCell>> slow;
        const int many = drain(40);
        for (const auto& u : units) slow.push_back(u->path);
        for (const auto& u : units) queue.add(*u);
        CHECK(drain(4000) < many);
        for (size_t i = 0; i < units.size(); ++i) CHECK(units[i]->path == slow[i]);
    }
    SECTION("withdrawing the one being served starts the next one cleanly") {
        i32 budget = 30;
        queue.update(budget); // the first is part way
        REQUIRE(units[0]->answers == 0);
        units[0]->cancel();
        units[3].reset(); // and a waiting one is deleted
        drain(40);
        CHECK(order == std::vector<size_t>{1, 2, 4, 5});
        PathSearch alone;
        run(alone, *units[1]);
        std::vector<PathCell> expected;
        alone.path(expected);
        CHECK(units[1]->path == expected);
    }
    SECTION("asking again goes to the back, also from inside the answer") {
        units[1]->then = [&] {
            order.push_back(1);
            if (units[1]->answers == 1) queue.add(*units[1]);
        };
        queue.add(*units[0]);
        drain(500);
        CHECK(order == std::vector<size_t>{1, 2, 3, 4, 5, 0, 1});
    }
    SECTION("an instant search does not disturb the one under way") {
        i32 budget = 30;
        queue.update(budget);
        REQUIRE(units[0]->answers == 0);
        Walker now(map, field);
        now.to(units[2]->start, {units[2]->start.x, units[2]->start.z});
        i32 own = 500;
        CHECK(queue.instant(now, own));
        CHECK(now.answers == 1);
        CHECK(own > 0);
        drain(40);
        CHECK(order == std::vector<size_t>{0, 1, 2, 3, 4, 5});
        CHECK(units[0]->answers == 1);
    }
    SECTION("the queue may go before its travelers") {
        auto brief = std::make_unique<PathQueue>();
        brief->add(*units[0]);
        brief.reset();
        CHECK_FALSE(units[0]->queued());
    }
}

TEST_CASE("a search gives up at its step limit with what it has", "[path_search]") {
    Rng rng{5};
    Field field(256, 256);
    scatter(field, rng, 1);
    field.paint({250, 250, 256, 256}, true); // never reached
    field.paint({0, 0, 40, 40}, false);
    ClusterCache cache;
    ClusterMap map(field, cache);
    build_all(map);
    PathQueue queue;
    Walker unit(map, field);
    unit.to({20, 20}, {255, 255});
    PathSearch all;
    REQUIRE(run(all, unit) == PathStatus::NoPath);
    REQUIRE(all.steps() > 100); // so sixty is really too few
    unit.step_limit = 60;
    queue.add(unit);
    i32 budget = 10000;
    queue.update(budget);
    CHECK_FALSE(unit.found);
    CHECK(unit.why == PathStatus::TimedOut);
    CHECK(unit.path.front() == unit.start);
    // Not a unit more than it was allowed.
    CHECK(10000 - budget == unit.step_limit + 1);

    // Instant searches run out of budget instead, and say so.
    unit.step_limit = 1 << 30;
    budget = 60;
    CHECK_FALSE(queue.instant(unit, budget));
    CHECK(unit.why == PathStatus::OutOfBudget);
    CHECK_FALSE(unit.path.empty());
    CHECK(budget <= 0);
}

TEST_CASE("a repath looks inside the places it was asked from", "[path_search]") {
    Field field(256, 256);
    ClusterCache cache;
    ClusterMap map(field, cache);
    Walker unit(map, field);
    unit.goal = {250, 250, 251, 251};
    unit.start = {4, 4};
    const PathRect here = map.cells_touching(4, 4, 1);
    const PathRect far{100, 100, 109, 109};
    CHECK(unit.refine(here));
    CHECK_FALSE(unit.refine(far));
    for (const u16 at : {4, 60, 104, 160}) {
        unit.start = {at, at};
        unit.note_repath();
    }
    CHECK(unit.repath_rects.size() == 3);
    CHECK_FALSE(unit.refine(here)); // the oldest of four is gone
    CHECK(unit.refine(far));
    CHECK(unit.refine(map.cells_touching(250, 250, 1)));
    unit.repath_rects.clear();
    CHECK_FALSE(unit.refine(far));
}

TEST_CASE("background work: one budget, first map first, nothing twice",
          "[path_search]") {
    Rng rng{8};
    Field small(128, 128);
    Field large(128, 128, 4, 4);
    scatter(small, rng, 1);
    large = [&] {
        Field f(128, 128, 4, 4);
        for (i32 z = 0; z < 128; ++z)
            for (i32 x = 0; x < 128; ++x)
                if (small.wall(x, z)) f.paint({x, z, x + 1, z + 1}, true);
        return f;
    }();
    PathTables tables;
    const size_t first = tables.add(small);
    const size_t second = tables.add(large);
    int beats = 0;
    for (;;) {
        i32 budget = 300;
        const bool clean = tables.update(budget);
        ++beats;
        REQUIRE(beats < 1000);
        if (clean) break;
        CHECK(budget <= 0);
    }
    // Ten units for each of the clusters of both maps, and no more: the last
    // cluster of a beat may overdraw it by less than one cluster.
    const i32 clusters = 2 * (16 * 16 + 4 * 4);
    CHECK(beats <= clusters * kClusterBuildCost / 300 + 1);
    CHECK(beats > clusters * kClusterBuildCost / 330 - 1);
    i32 budget = 300;
    CHECK(tables.update(budget));
    CHECK(budget == 300); // clean costs nothing
    ClusterCache cache;
    ClusterMap fresh_small(small, cache);
    ClusterMap fresh_large(large, cache);
    build_all(fresh_small);
    build_all(fresh_large);
    CHECK(same_clusters(tables.map(first), fresh_small));
    CHECK(same_clusters(tables.map(second), fresh_large));
}
