// How long the path search takes on real maps.
//   osc_path_bench <footprints.lua> <map.scmap>... [--trips N] [--floods N] [--cold N] [--limit STEPS] [--only NAME]
// Only the ground, without buildings. For each footprint: the time to build all clusters, then
// N trips between random places. The first `floods` routes are held against the best possible
// one; `cold` trips are made with nothing built; `limit` is instead of retail's. The times
// depend on the computer, the counts do not.

#include "map/heightmap.hpp"
#include "map/path_search.hpp"
#include "map/scmap_parser.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <functional>
#include <iterator>
#include <queue>
#include <string>

using namespace osc;
using namespace osc::map;
using Clock = std::chrono::steady_clock;

namespace {

f64 us_since(Clock::time_point t) {
    return std::chrono::duration<f64, std::micro>(Clock::now() - t).count();
}

struct Spec {
    std::string name;
    i32 size_x = 1;
    i32 size_z = 1;
    u32 caps = 0;
    f32 max_slope = 0;
    f32 min_depth = -10000.0f;
    f32 max_depth = 10000.0f;
};

/// The shipped file is one record to a line; that is all this reads.
std::vector<Spec> read_specs(const char* file) {
    std::ifstream in(file);
    std::vector<Spec> out;
    const auto number = [](const std::string& line, const char* key, f32 or_else) {
        const size_t at = line.find(key);
        if (at == std::string::npos) return or_else;
        return std::strtof(line.c_str() + at + std::strlen(key), nullptr);
    };
    for (std::string line; std::getline(in, line);) {
        const size_t name = line.find("Name = '");
        const size_t caps = line.find("Caps=");
        if (name == std::string::npos || caps == std::string::npos) continue;
        Spec s;
        s.name = line.substr(name + 8, line.find('\'', name + 8) - name - 8);
        const std::string c = line.substr(caps, line.find(',', caps) - caps);
        if (c.find("LAND") != std::string::npos) s.caps |= 1;
        if (c.find("SEABED") != std::string::npos) s.caps |= 2;
        if (c.find("SUB") != std::string::npos) s.caps |= 4;
        if (c.find("WATER") != std::string::npos) s.caps |= 8;
        s.size_x = static_cast<i32>(number(line, "SizeX=", 1));
        s.size_z = static_cast<i32>(number(line, "SizeZ=", 1));
        s.max_slope = number(line, "MaxSlope=", 0);
        s.min_depth = number(line, "MinWaterDepth=", s.min_depth);
        s.max_depth = number(line, "MaxWaterDepth=", s.max_depth);
        out.push_back(s);
    }
    return out;
}

/// The ground's part of retail's test for one cell (exe 0x0056b8c0), over the footprint as in
/// 0x00772d00. For measuring only.
class Ground : public OccupationSource {
public:
    Ground(const Heightmap& h, const ScmapData& map, const Spec& spec)
        : h_(h), w_(static_cast<i32>(map.map_width)),
          d_(static_cast<i32>(map.map_height)),
          water_(map.has_water ? map.water_elevation : -10000.0f), spec_(spec) {
        // The answer for every cell, so that a trip's time is the search's own.
        // (Building clusters asks the terrain, as an engine must.)
        fit_.assign(static_cast<size_t>(w_ + 8) * (d_ + 8), 0);
        OccupationRows r;
        for (i32 z = 0; z < d_; z += 8)
            for (i32 x = 0; x < w_; x += 8) {
                rows(x, z, r);
                for (i32 dz = 0; dz < 8; ++dz)
                    for (i32 dx = 0; dx < 8; ++dx)
                        fit_[(z + dz) * (w_ + 8) + x + dx] = (r.row[dz] >> dx) & 1;
            }
    }
    i32 width() const override { return w_; }
    i32 height() const override { return d_; }
    i32 footprint_x() const override { return spec_.size_x; }
    i32 footprint_z() const override { return spec_.size_z; }
    bool cell(i32 x, i32 z) const {
        if (x < 0 || z < 0 || x >= w_ || z >= d_) return false;
        const f32 a = h_.get_height_at_grid(x, z);
        const f32 b = h_.get_height_at_grid(x + 1, z);
        const f32 c = h_.get_height_at_grid(x, z + 1);
        const f32 d = h_.get_height_at_grid(x + 1, z + 1);
        const f32 lo = std::min({a, b, c, d});
        const f32 hi = std::max({a, b, c, d});
        u32 mask = spec_.caps;
        if (water_ - hi < spec_.min_depth) mask &= 0xf1;
        if (water_ - lo > spec_.max_depth) mask &= 0xfc;
        if ((mask & 3) && spec_.max_slope != 0 &&
            std::max({std::abs(a - b), std::abs(c - d), std::abs(a - c),
                      std::abs(b - d)}) > spec_.max_slope)
            mask &= 0xfc;
        return mask != 0;
    }
    bool fits(i32 x, i32 z) const {
        return x >= 0 && z >= 0 && x < w_ && z < d_ && fit_[z * (w_ + 8) + x];
    }
    void rows(i32 x0, i32 z0, OccupationRows& out) const override {
        std::array<u32, 32> line{};
        const i32 across = 8 + spec_.size_x;
        const i32 down = 8 + spec_.size_z;
        for (i32 z = 0; z < down; ++z) {
            u32 open = 0;
            for (i32 x = 0; x < across; ++x)
                if (cell(x0 + x, z0 + z)) open |= 1u << x;
            u32 fit = open;
            for (i32 i = 1; i < spec_.size_x; ++i) fit &= open >> i;
            line[z] = fit;
        }
        for (i32 z = 0; z < 9; ++z) {
            u32 fit = line[z];
            for (i32 i = 1; i < spec_.size_z; ++i) fit &= line[z + i];
            out.row[z] = static_cast<u16>(fit & 0x1ff);
        }
    }

private:
    const Heightmap& h_;
    i32 w_;
    i32 d_;
    f32 water_;
    Spec spec_;
    std::vector<u8> fit_;
};

class Trip : public RectTraveler {
public:
    Trip(ClusterMap& map, const Ground& ground) : RectTraveler(map), ground_(ground) {}
    bool traversable(PathCell c) override { return ground_.fits(c.x, c.z); }
    void on_found(const std::vector<PathCell>&) override {}
    void on_failed(PathStatus, const std::vector<PathCell>&) override {}

private:
    const Ground& ground_;
};

struct Rng {
    u32 s = 20261223;
    u32 next() {
        s ^= s << 13;
        s ^= s >> 17;
        s ^= s << 5;
        return s;
    }
};

struct Series {
    std::vector<f64> v;
    void add(f64 x) { v.push_back(x); }
    f64 mean() const {
        f64 s = 0;
        for (const f64 x : v) s += x;
        return v.empty() ? 0 : s / static_cast<f64>(v.size());
    }
    f64 at(f64 part) {
        if (v.empty()) return 0;
        std::sort(v.begin(), v.end());
        return v[static_cast<size_t>(part * static_cast<f64>(v.size() - 1))];
    }
};

/// Cheapest cell route from `from` to every cell, and how long it took.
std::vector<f32> flood(const Ground& g, PathCell from) {
    static constexpr i32 dx[]{0, -1, 0, 1, -1, -1, 1, 1};
    static constexpr i32 dz[]{-1, 0, 1, 0, -1, 1, 1, -1};
    const i32 w = g.width();
    std::vector<f32> dist(static_cast<size_t>(w) * g.height(), -1.0f);
    using Entry = std::pair<f32, i32>;
    std::priority_queue<Entry, std::vector<Entry>, std::greater<Entry>> open;
    dist[from.z * w + from.x] = 0;
    open.push({0.0f, from.z * w + from.x});
    while (!open.empty()) {
        const auto [d, at] = open.top();
        open.pop();
        if (d > dist[at]) continue;
        const i32 x = at % w;
        const i32 z = at / w;
        for (int s = 0; s < 8; ++s) {
            const i32 nx = x + dx[s];
            const i32 nz = z + dz[s];
            if (!g.fits(nx, nz)) continue;
            if (s >= 4 && (!g.fits(nx, z) || !g.fits(x, nz))) continue;
            const f32 c = d + (s < 4 ? 1.0f : 1.414f);
            f32& known = dist[nz * w + nx];
            if (known >= 0 && c >= known) continue;
            known = c;
            open.push({c, nz * w + nx});
        }
    }
    return dist;
}

} // namespace

int main(int argc, char** argv) {
    int trips = 400;
    size_t floods = 6;
    int cold = 0;
    int limit = 0;
    std::string only;
    std::vector<const char*> files;
    for (int i = 1; i < argc; ++i) {
        if (!std::strcmp(argv[i], "--trips") && i + 1 < argc)
            trips = std::atoi(argv[++i]);
        else if (!std::strcmp(argv[i], "--floods") && i + 1 < argc)
            floods = static_cast<size_t>(std::atoi(argv[++i]));
        else if (!std::strcmp(argv[i], "--cold") && i + 1 < argc)
            cold = std::atoi(argv[++i]);
        else if (!std::strcmp(argv[i], "--limit") && i + 1 < argc)
            limit = std::atoi(argv[++i]);
        else if (!std::strcmp(argv[i], "--only") && i + 1 < argc)
            only = argv[++i];
        else
            files.push_back(argv[i]);
    }
    if (files.size() < 2) {
        std::puts("usage: osc_path_bench <footprints.lua> <map.scmap>... "
                  "[--trips N] [--floods N] [--cold N] [--limit STEPS] "
                  "[--only NAME]");
        return 2;
    }
    const std::vector<Spec> specs = read_specs(files[0]);
    if (specs.empty()) {
        std::printf("no footprints in %s\n", files[0]);
        return 2;
    }

    for (size_t f = 1; f < files.size(); ++f) {
        std::ifstream in(files[f], std::ios::binary);
        const std::vector<u8> bytes((std::istreambuf_iterator<char>(in)), {});
        const auto parsed = parse_scmap(bytes);
        if (!parsed.ok()) {
            std::printf("%s: not read\n", files[f]);
            return 1;
        }
        const ScmapData& data = parsed.value();
        const Heightmap heights(data.map_width, data.map_height,
                                data.height_scale, data.heightmap);
        std::printf("\n== %s %ux%u\n", files[f], data.map_width, data.map_height);
        std::printf("%-18s %8s %9s %6s | %5s %5s %5s | %7s %7s %7s | %8s %8s "
                    "| %6s %6s\n",
                    "footprint", "build ms", "clusters", "KB", "found", "none",
                    "limit", "steps50", "steps95", "stepmax", "us mean", "us 95%",
                    "len", "worst");
        std::vector<std::unique_ptr<Ground>> grounds;
        PathTables tables;
        f64 all_build = 0;
        for (const Spec& spec : specs) {
            grounds.push_back(std::make_unique<Ground>(heights, data, spec));
            const Ground& ground = *grounds.back();
            const auto before = tables.cache().stats();
            ClusterMap& map = tables.map(tables.add(ground));
            const auto t0 = Clock::now();
            i32 budget = kUnlimitedBudget;
            map.background_work(budget);
            const f64 build = us_since(t0) / 1000;
            all_build += build;
            const auto after = tables.cache().stats();
            if (!only.empty() && spec.name != only) continue;

            // Places the footprint can stand, by lot over the whole map.
            Rng rng;
            const auto pick = [&](PathCell& out) {
                for (int i = 0; i < 20000; ++i) {
                    const i32 x = static_cast<i32>(rng.next() % data.map_width);
                    const i32 z = static_cast<i32>(rng.next() % data.map_height);
                    if (!ground.fits(x, z)) continue;
                    out = {static_cast<u16>(x), static_cast<u16>(z)};
                    return true;
                }
                return false;
            };
            Trip trip(map, ground);
            trip.step_limit = PathBudgets::path_cap(static_cast<i32>(
                std::max(data.map_width, data.map_height)));
            if (limit > 0) trip.step_limit = limit;
            PathSearch search;
            Series steps, micros, length;
            int count[4]{};
            for (int i = 0; i < trips; ++i) {
                PathCell goal;
                if (!pick(trip.start) || !pick(goal)) break;
                trip.goal = {goal.x, goal.z, goal.x + 1, goal.z + 1};
                const auto t = Clock::now();
                search.begin(trip);
                i32 work = kUnlimitedBudget;
                const PathStatus s = search.step(work);
                micros.add(us_since(t));
                steps.add(search.steps());
                ++count[static_cast<int>(s)];
                if (s != PathStatus::Found || length.v.size() >= floods) continue;
                std::vector<PathCell> path, cells;
                search.path(path);
                if (!expand_path(map, path, cells)) {
                    std::puts("PATH NOT WALKABLE");
                    return 1;
                }
                f64 walked = 0;
                for (size_t c = 1; c < cells.size(); ++c)
                    walked += cells[c].x != cells[c - 1].x &&
                                      cells[c].z != cells[c - 1].z
                                  ? 1.414
                                  : 1.0;
                const f64 best =
                    flood(ground, trip.start)[goal.z * ground.width() + goal.x];
                if (best > 0) length.add(walked / best);
            }
            // What a trip costs in work units when no cluster is built yet, as
            // at the start of a game, against all of them built; and how many
            // of the trips an instant search (CanPathTo) can answer in each case.
            if (cold > 0) {
                const i32 instant = PathBudgets::retail().instant;
                Series units[2];
                int in_time[2]{};
                int ways = 0;
                for (int i = 0; i < cold; ++i) {
                    PathCell goal;
                    if (!pick(trip.start) || !pick(goal)) break;
                    trip.goal = {goal.x, goal.z, goal.x + 1, goal.z + 1};
                    ClusterCache fresh_cache;
                    ClusterMap fresh(ground, fresh_cache);
                    i32 used[2];
                    PathStatus s[2];
                    for (int warm = 0; warm < 2; ++warm) {
                        trip.set_clusters(warm ? map : fresh);
                        i32 left = kUnlimitedBudget;
                        search.begin(trip);
                        s[warm] = search.step(left);
                        used[warm] = kUnlimitedBudget - left;
                    }
                    if (s[1] != PathStatus::Found) continue;
                    ++ways;
                    for (int warm = 0; warm < 2; ++warm) {
                        units[warm].add(used[warm]);
                        in_time[warm] += used[warm] < instant;
                    }
                }
                trip.set_clusters(map);
                std::printf("  %-16s of %d trips with a way: units cold %.0f (95%% "
                            "%.0f), built %.0f (95%% %.0f); within the instant "
                            "budget: %d cold, %d built\n",
                            spec.name.c_str(), ways, units[0].at(0.5),
                            units[0].at(0.95), units[1].at(0.5), units[1].at(0.95),
                            in_time[0], in_time[1]);
            }
            std::printf("%-18s %8.1f %9u %6llu | %5d %5d %5d | %7.0f %7.0f %7.0f "
                        "| %8.1f %8.1f | %6.3f %6.3f\n",
                        spec.name.c_str(), build,
                        after.distinct_clusters - before.distinct_clusters,
                        static_cast<unsigned long long>((after.bytes - before.bytes) /
                                                        1024),
                        count[1], count[0], count[3], steps.at(0.5), steps.at(0.95),
                        steps.at(1), micros.mean(), micros.at(0.95), length.mean(),
                        length.at(1));
        }
        const auto stats = tables.cache().stats();
        size_t grid = 0;
        for (i32 l = 1; l <= kClusterLevels; ++l)
            grid += static_cast<size_t>(tables.map(0).clusters_x(l)) *
                    tables.map(0).clusters_z(l) * 4;
        std::printf("all footprints: build %.0f ms, %u distinct clusters, %llu KB "
                    "of contents, %zu KB of grids, %llu built, %llu reused\n",
                    all_build, stats.distinct_clusters,
                    static_cast<unsigned long long>(stats.bytes / 1024),
                    grid * tables.size() / 1024,
                    static_cast<unsigned long long>(stats.built),
                    static_cast<unsigned long long>(stats.reused));
    }
}
