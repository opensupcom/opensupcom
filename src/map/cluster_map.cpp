#include "map/cluster_map.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <utility>

namespace osc::map {

namespace {

/// Octile's diagonal part (0xea2b40). One below sqrt(2)-1 as a float; spelled
/// as retail stores it, because a tie between two routes can turn on it.
constexpr f32 kDiagonalPart = 0.414213538f;

/// e^(q/6), as the 32 floats at 0xe85850. An edge stores q.
constexpr std::array<f32, 32> kEdgeFactor{
    1.0f,        1.18136001f, 1.395612f,   1.64872098f, 1.947734f,
    2.30097604f, 2.71828198f, 3.21127105f, 3.79366803f, 4.48168898f,
    5.29448986f, 6.25470114f, 7.38905621f, 8.72913837f, 10.3122587f,
    12.1824942f, 14.3919163f, 17.0020409f, 20.085537f,  23.7282581f,
    28.0316257f, 33.1154518f, 39.1212845f, 46.2163353f, 54.5981483f,
    64.5000916f, 76.1978607f, 90.017128f,  106.342674f, 125.629028f,
    148.413162f, 175.329437f};

/// Retail stores ceil(6 ln(cost / length)), held to 0..31 (0x963c10). Found
/// here by comparison: the logarithm of a platform's maths library is not the
/// same everywhere, and this byte decides routes.
u8 quantise(f32 cost, f32 length) {
    const f64 ratio = static_cast<f64>(cost) / static_cast<f64>(length);
    for (u8 q = 0; q < 31; ++q)
        if (ratio <= static_cast<f64>(kEdgeFactor[q])) return q;
    return 31;
}

u64 fnv(const void* data, size_t bytes, u64 h) {
    const auto* p = static_cast<const u8*>(data);
    for (size_t i = 0; i < bytes; ++i) h = (h ^ p[i]) * 1099511628211ull;
    return h;
}
constexpr u64 kFnvStart = 14695981039346656037ull;

} // namespace

f32 path_octile(i32 dx, i32 dz) {
    const f32 a = static_cast<f32>(dx < 0 ? -dx : dx);
    const f32 b = static_cast<f32>(dz < 0 ? -dz : dz);
    return a < b ? a * kDiagonalPart + b : b * kDiagonalPart + a;
}

i32 Cluster::node_at(i32 x, i32 z) const {
    for (u32 i = 0, n = node_count(); i < n; ++i)
        if (node_x(i) == x && node_z(i) == z) return static_cast<i32>(i);
    return -1;
}

f32 Cluster::edge_cost(u32 i, u32 j) const {
    return path_octile(node_x(i) - node_x(j), node_z(i) - node_z(j)) *
           kEdgeFactor[edges_[edge_index(i, j)]];
}

struct ClusterBuilder {
    /// Border nodes as z << 8 | x, which is the order retail sorts them in.
    std::vector<u16> nodes;

    void sort_nodes() {
        std::sort(nodes.begin(), nodes.end());
        nodes.erase(std::unique(nodes.begin(), nodes.end()), nodes.end());
    }

    /// Drop the nodes that reach no other (0x95e100), and pack.
    Cluster finish(const std::vector<u8>& edges) const {
        const u32 n = static_cast<u32>(nodes.size());
        std::vector<u8> used(n, 0);
        for (u32 j = 1; j < n; ++j)
            for (u32 i = 0; i < j; ++i)
                if (edges[Cluster::edge_index(i, j)] != Cluster::kBlocked)
                    used[i] = used[j] = 1;
        Cluster out;
        for (u32 j = 0; j < n; ++j) {
            if (!used[j]) continue;
            for (u32 i = 0; i < j; ++i)
                if (used[i])
                    out.edges_.push_back(edges[Cluster::edge_index(i, j)]);
            out.nodes_.push_back(static_cast<u8>(nodes[j] & 0xff));
            out.nodes_.push_back(static_cast<u8>(nodes[j] >> 8));
        }
        // Retail stores the count in a byte. The largest cluster we build has
        // 4 * 32 border cells, so this cannot be reached.
        OSC_CHECK(out.node_count() < 256, "a cluster with too many nodes");
        return out;
    }

    /// One node for each unbroken run of open cells along each side of the
    /// 9x9 block (0x9642b0). Neighbours share the side, so they agree on it.
    void find_border_nodes(const OccupationRows& rows) {
        static constexpr std::array<std::array<u8, 4>, 4> kSides{
            {{0, 0, 1, 0}, {0, 8, 1, 0}, {0, 0, 0, 1}, {8, 0, 0, 1}}};
        nodes.clear();
        for (const auto& [x0, z0, dx, dz] : kSides) {
            i32 first = -1;
            i32 last = -1;
            const auto flush = [&, x0 = x0, z0 = z0, dx = dx, dz = dz] {
                if (first < 0) return;
                i32 at;
                if (first < 5 && last > 3) at = 4;
                else if (first == 0) at = 0;
                else if (last == 8) at = 8;
                else at = (first + last + (last < 4 ? 1 : 0)) >> 1;
                nodes.push_back(static_cast<u16>((z0 + dz * at) << 8 |
                                                 (x0 + dx * at)));
                first = -1;
            };
            for (i32 i = 0; i < 9; ++i) {
                if ((rows.row[z0 + dz * i] >> (x0 + dx * i)) & 1) {
                    if (first < 0) first = i;
                    last = i;
                } else {
                    flush();
                }
            }
            flush();
        }
        sort_nodes();
    }

    /// Level 1 from cells (0x963c10). A diagonal step needs both cells beside
    /// it open, and costs 1.414, not sqrt(2).
    Cluster from_rows(const OccupationRows& rows) {
        find_border_nodes(rows);
        const u32 n = static_cast<u32>(nodes.size());
        std::vector<u8> edges(n > 1 ? n * (n - 1) / 2 : 0, Cluster::kBlocked);
        for (u32 i = 0; i + 1 < n; ++i) {
            std::array<f32, 81> dist;
            flood(rows, nodes[i], dist);
            for (u32 j = i + 1; j < n; ++j) {
                const i32 x = nodes[j] & 0xff;
                const i32 z = nodes[j] >> 8;
                const f32 d = dist[z * 9 + x];
                if (d < 0) continue;
                edges[Cluster::edge_index(i, j)] = quantise(
                    d, path_octile(x - (nodes[i] & 0xff), z - (nodes[i] >> 8)));
            }
        }
        return finish(edges);
    }

    /// Shortest cost to every cell of the 9x9 block, -1 where there is no way.
    /// Order of work does not matter to the result: float addition is monotone,
    /// so the least cost over all routes is one well-defined number.
    static void flood(const OccupationRows& rows, u16 from,
                      std::array<f32, 81>& dist) {
        static constexpr std::array<i32, 8> kDx{0, -1, 0, 1, -1, -1, 1, 1};
        static constexpr std::array<i32, 8> kDz{-1, 0, 1, 0, -1, 1, 1, -1};
        static constexpr std::array<u8, 8> kNeeds{0, 0, 0, 0, 0x3, 0x6, 0xc, 0x9};
        dist.fill(-1.0f);
        std::array<u8, 82> ring;
        std::array<bool, 81> waiting{};
        size_t head = 0;
        size_t tail = 0;
        const auto push = [&](i32 c) {
            if (waiting[c]) return;
            waiting[c] = true;
            ring[tail] = static_cast<u8>(c);
            tail = (tail + 1) % ring.size();
        };
        const i32 start = (from >> 8) * 9 + (from & 0xff);
        dist[start] = 0;
        push(start);
        while (head != tail) {
            const i32 c = ring[head];
            head = (head + 1) % ring.size();
            waiting[c] = false;
            u8 open = 0;
            for (i32 d = 0; d < 8; ++d) {
                if ((open & kNeeds[d]) != kNeeds[d]) continue;
                const i32 x = c % 9 + kDx[d];
                const i32 z = c / 9 + kDz[d];
                if (x < 0 || z < 0 || x > 8 || z > 8) continue;
                if (!((rows.row[z] >> x) & 1)) continue;
                open |= static_cast<u8>(1u << d);
                const f32 cost = dist[c] + (d < 4 ? 1.0f : 1.414f);
                const i32 to = z * 9 + x;
                if (dist[to] >= 0 && cost >= dist[to]) continue;
                dist[to] = cost;
                push(to);
            }
        }
    }

    /// Level 2 from its sixteen level 1 clusters (0x9636c0): the nodes on the
    /// outer border, and the cheapest way between each two over the edges below.
    Cluster from_subs(const std::array<const Cluster*, 16>& subs) {
        constexpr i32 kSub = kClusterSize[1];
        constexpr i32 kMask = kClusterSize[2] - 1;
        // Every node of the sixteen, once each; -1 where there is none.
        std::array<i16, 33 * 33> point;
        point.fill(-1);
        std::vector<u16> cell_of;
        struct Edge {
            u16 to;
            f32 cost;
        };
        std::vector<std::vector<Edge>> links;
        nodes.clear();
        for (i32 s = 0; s < 16; ++s) {
            const Cluster& c = *subs[s];
            const u32 n = c.node_count();
            std::vector<u16> ids(n);
            for (u32 i = 0; i < n; ++i) {
                const i32 x = (s % 4) * kSub + c.node_x(i);
                const i32 z = (s / 4) * kSub + c.node_z(i);
                i16& id = point[z * 33 + x];
                if (id < 0) {
                    id = static_cast<i16>(cell_of.size());
                    cell_of.push_back(static_cast<u16>(z << 8 | x));
                    links.emplace_back();
                    if ((x & kMask) == 0 || (z & kMask) == 0)
                        nodes.push_back(cell_of.back());
                }
                ids[i] = static_cast<u16>(id);
            }
            for (u32 j = 1; j < n; ++j)
                for (u32 i = 0; i < j; ++i)
                    if (c.edge_open(i, j)) {
                        const f32 cost = c.edge_cost(i, j);
                        links[ids[i]].push_back({ids[j], cost});
                        links[ids[j]].push_back({ids[i], cost});
                    }
        }
        sort_nodes();

        const u32 n = static_cast<u32>(nodes.size());
        std::vector<u8> edges(n > 1 ? n * (n - 1) / 2 : 0, Cluster::kBlocked);
        std::vector<f32> dist(cell_of.size());
        std::vector<std::pair<f32, u16>> heap;
        const auto later = [](const auto& a, const auto& b) { return a > b; };
        const auto id_of = [&](u16 cell) {
            return static_cast<u16>(point[(cell >> 8) * 33 + (cell & 0xff)]);
        };
        for (u32 j = 1; j < n; ++j) {
            std::fill(dist.begin(), dist.end(), -1.0f);
            heap.clear();
            const u16 start = id_of(nodes[j]);
            dist[start] = 0;
            heap.push_back({0.0f, start});
            while (!heap.empty()) {
                std::pop_heap(heap.begin(), heap.end(), later);
                const auto [d, at] = heap.back();
                heap.pop_back();
                if (d > dist[at]) continue;
                for (const Edge& e : links[at]) {
                    const f32 cost = d + e.cost;
                    if (dist[e.to] >= 0 && cost >= dist[e.to]) continue;
                    dist[e.to] = cost;
                    heap.push_back({cost, e.to});
                    std::push_heap(heap.begin(), heap.end(), later);
                }
            }
            for (u32 i = 0; i < j; ++i) {
                const f32 d = dist[id_of(nodes[i])];
                if (d < 0) continue;
                edges[Cluster::edge_index(i, j)] = quantise(
                    d, path_octile((nodes[i] & 0xff) - (nodes[j] & 0xff),
                                   (nodes[i] >> 8) - (nodes[j] >> 8)));
            }
        }
        return finish(edges);
    }
};

ClusterCache::ClusterCache() = default;
ClusterCache::~ClusterCache() = default;

size_t ClusterCache::RowsHash::operator()(const OccupationRows& k) const {
    return static_cast<size_t>(fnv(k.row.data(), sizeof(k.row), kFnvStart));
}
size_t ClusterCache::SubHash::operator()(const SubIds& k) const {
    return static_cast<size_t>(fnv(k.data(), sizeof(k), kFnvStart));
}

namespace {

/// A free slot of `slots`, or a new one.
template <class T> u32 take_slot(std::vector<T>& slots, std::vector<u32>& free) {
    if (free.empty()) {
        slots.emplace_back();
        return static_cast<u32>(slots.size() - 1);
    }
    const u32 id = free.back();
    free.pop_back();
    return id;
}

} // namespace

ClusterCache::Id ClusterCache::intern(Cluster&& cluster) {
    u64 h = fnv(cluster.nodes_.data(), cluster.nodes_.size(), kFnvStart);
    h = fnv(cluster.edges_.data(), cluster.edges_.size(), h);
    const auto [lo, hi] = by_content_.equal_range(h);
    for (auto it = lo; it != hi; ++it)
        if (stored_[it->second].cluster == cluster) { // at most one is equal
            ++stored_[it->second].refs;
            return it->second;
        }
    const Id id = take_slot(stored_, free_);
    stored_[id] = {std::move(cluster), 1, h};
    by_content_.emplace(h, id);
    return id;
}

void ClusterCache::drop(Id id) {
    Entry& e = stored_[id];
    if (--e.refs != 0) return;
    const auto [lo, hi] = by_content_.equal_range(e.hash);
    for (auto it = lo; it != hi; ++it)
        if (it->second == id) {
            by_content_.erase(it);
            break;
        }
    e = {};
    free_.push_back(id);
}

ClusterCache::Id ClusterCache::from_rows(const OccupationRows& rows) {
    if (const auto it = by_rows_.find(rows); it != by_rows_.end()) {
        ++reused_;
        ++rows_.slots[it->second].refs;
        return it->second;
    }
    ++built_;
    const Id cluster = intern(ClusterBuilder{}.from_rows(rows));
    const Id id = take_slot(rows_.slots, rows_.free);
    rows_.slots[id] = {rows, cluster, 1};
    by_rows_.emplace(rows, id);
    return id;
}

ClusterCache::Id ClusterCache::from_subs(const SubIds& subs) {
    if (const auto it = by_subs_.find(subs); it != by_subs_.end()) {
        ++reused_;
        ++subs_.slots[it->second].refs;
        return it->second;
    }
    ++built_;
    std::array<const Cluster*, 16> parts;
    for (size_t i = 0; i < parts.size(); ++i) parts[i] = &get(subs[i]);
    Cluster made = ClusterBuilder{}.from_subs(parts);
    // The recipe names clusters by slot, so it keeps them: a slot given to
    // something else would make it a recipe for the wrong ground.
    for (const Id sub : subs) ++stored_[sub].refs;
    const Id cluster = intern(std::move(made));
    const Id id = take_slot(subs_.slots, subs_.free);
    subs_.slots[id] = {subs, cluster, 1};
    by_subs_.emplace(subs, id);
    return id;
}

void ClusterCache::release(i32 level, Id id) {
    if (id == kNone) return;
    if (level == 1) {
        Recipe<OccupationRows>& r = rows_.slots[id];
        if (--r.refs != 0) return;
        by_rows_.erase(r.key);
        drop(r.cluster);
        rows_.free.push_back(id);
    } else {
        Recipe<SubIds>& r = subs_.slots[id];
        if (--r.refs != 0) return;
        by_subs_.erase(r.key);
        for (const Id sub : r.key) drop(sub);
        drop(r.cluster);
        subs_.free.push_back(id);
    }
}

ClusterCache::Stats ClusterCache::stats() const {
    Stats s;
    for (const Entry& e : stored_) {
        if (e.refs == 0) continue;
        ++s.distinct_clusters;
        s.bytes += e.cluster.nodes_.size() + e.cluster.edges_.size();
    }
    s.recipes = static_cast<u32>(by_rows_.size() + by_subs_.size());
    s.built = built_;
    s.reused = reused_;
    return s;
}

ClusterMap::ClusterMap(const OccupationSource& source, ClusterCache& cache)
    : source_(source), cache_(cache) {
    constexpr i32 top = kClusterSize[kClusterLevels];
    width_ = (source.width() + top - 1) / top * top;
    height_ = (source.height() + top - 1) / top * top;
    for (i32 l = 1; l <= kClusterLevels; ++l) {
        Level& level = level_[l];
        level.width = width_ >> kClusterShift[l];
        level.height = height_ >> kClusterShift[l];
        level.id.assign(static_cast<size_t>(level.width) * level.height,
                        ClusterCache::kNone);
        level.dirty.assign(
            static_cast<size_t>(level.width) * ((level.height + 31) / 32), 0);
    }
    dirty({0, 0, width_, height_});
}

ClusterMap::~ClusterMap() {
    for (i32 l = kClusterLevels; l >= 1; --l)
        for (const ClusterCache::Id id : level_[l].id) cache_.release(l, id);
}

void ClusterMap::dirty(const PathRect& changed) {
    if (changed.empty()) return;
    // A footprint of n cells stands on cell c from origins c-n+1 .. c. Retail
    // widens the rectangle by a fixed one cell down and n+1 up (0x772f50,
    // 0x968b80), which misses origins of a footprint wider than three when the
    // rectangle starts just inside a cluster. Such a cluster would keep saying
    // that a new wall is open, so the reach is counted in full here.
    const i32 x0 = changed.x0 - (source_.footprint_x() - 1);
    const i32 z0 = changed.z0 - (source_.footprint_z() - 1);
    for (i32 l = 1; l <= kClusterLevels; ++l) {
        Level& level = level_[l];
        const i32 shift = kClusterShift[l];
        // The further -1: a border cell belongs to the cluster before it too.
        const i32 cx0 = std::max((x0 - 1) >> shift, 0);
        const i32 cz0 = std::max((z0 - 1) >> shift, 0);
        const i32 cx1 = std::min(((changed.x1 - 1) >> shift) + 1, level.width);
        const i32 cz1 = std::min(((changed.z1 - 1) >> shift) + 1, level.height);
        for (i32 cz = cz0; cz < cz1; ++cz)
            for (i32 cx = cx0; cx < cx1; ++cx)
                level.dirty[static_cast<size_t>(cz >> 5) * level.width + cx] |=
                    1u << (cz & 31);
    }
    all_clean_ = false;
}

bool ClusterMap::ensure(i32 l, i32 cx, i32 cz, i32& budget) {
    Level& level = level_[l];
    u32& word = level.dirty[static_cast<size_t>(cz >> 5) * level.width + cx];
    const u32 bit = 1u << (cz & 31);
    if (!(word & bit)) return true;
    if (budget <= 0) return false;

    ClusterCache::Id made;
    if (l == 1) {
        OccupationRows rows;
        source_.rows(cx << kClusterShift[1], cz << kClusterShift[1], rows);
        for (u16& row : rows.row) row &= 0x1ff;
        made = cache_.from_rows(rows);
    } else {
        const Level& below = level_[l - 1];
        ClusterCache::SubIds subs;
        for (i32 i = 0; i < 16; ++i) {
            const i32 sx = cx * 4 + i % 4;
            const i32 sz = cz * 4 + i / 4;
            if (!ensure(l - 1, sx, sz, budget)) return false;
            subs[i] = cache_.cluster_of(
                l - 1, below.id[static_cast<size_t>(sz) * below.width + sx]);
        }
        made = cache_.from_subs(subs);
    }
    budget -= kClusterBuildCost;
    ClusterCache::Id& slot =
        level.id[static_cast<size_t>(cz) * level.width + cx];
    cache_.release(l, std::exchange(slot, made));
    word &= ~bit;
    return true;
}

bool ClusterMap::background_work(i32& budget) {
    // Only the top level is walked: making one of those ready makes everything
    // under it ready (0x969160). The place is kept from beat to beat.
    const std::vector<u32>& words = level_[kClusterLevels].dirty;
    const i32 across = level_[kClusterLevels].width;
    const bool unlimited = budget == kUnlimitedBudget;
    while (!all_clean_ && budget > 0) {
        size_t looked = 0;
        while (looked < words.size() && words[cursor_] == 0) {
            cursor_ = cursor_ + 1 == words.size() ? 0 : cursor_ + 1;
            ++looked;
        }
        if (looked == words.size()) {
            all_clean_ = true;
            break;
        }
        const i32 cx = static_cast<i32>(cursor_ % across);
        const i32 cz = static_cast<i32>(cursor_ / across) * 32 +
                       std::countr_zero(words[cursor_]);
        if (unlimited) budget = kUnlimitedBudget;
        ensure(kClusterLevels, cx, cz, budget);
    }
    if (unlimited) budget = kUnlimitedBudget;
    return all_clean_;
}

const Cluster& ClusterMap::cluster(i32 l, i32 cx, i32 cz) const {
    const Level& level = level_[l];
    return cache_.get(cache_.cluster_of(
        l, level.id[static_cast<size_t>(cz) * level.width + cx]));
}

PathRect ClusterMap::clusters_touching(i32 x, i32 z, i32 level) const {
    const i32 shift = kClusterShift[level];
    return {std::max((x - 1) >> shift, 0), std::max((z - 1) >> shift, 0),
            std::min((x >> shift) + 1, width_ >> shift),
            std::min((z >> shift) + 1, height_ >> shift)};
}

PathRect ClusterMap::cells_touching(i32 x, i32 z, i32 level) const {
    const i32 size = kClusterSize[level];
    return {std::max((x - 1) & -size, 0), std::max((z - 1) & -size, 0),
            std::min(((x + size) & -size) + 1, width_),
            std::min(((z + size) & -size) + 1, height_)};
}

size_t PathTables::add(const OccupationSource& source) {
    maps_.push_back(std::make_unique<ClusterMap>(source, cache_));
    return maps_.size() - 1;
}

void PathTables::dirty(const PathRect& changed) {
    for (const auto& map : maps_) map->dirty(changed);
}

bool PathTables::update(i32& budget) {
    bool clean = true;
    for (const auto& map : maps_) clean = map->background_work(budget) && clean;
    return clean;
}

void PathTables::rebuild_all() {
    i32 budget = kUnlimitedBudget;
    update(budget);
}

} // namespace osc::map
