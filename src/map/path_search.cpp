#include "map/path_search.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>

namespace osc::map {

namespace {

/// The eight steps in retail's order, four straight ones first (0x00e8591c, 0x00e85924), and
/// which straight ones a diagonal needs (0x00e8592c): both cells beside it.
constexpr std::array<i32, 8> kStepX{0, -1, 0, 1, -1, -1, 1, 1};
constexpr std::array<i32, 8> kStepZ{-1, 0, 1, 0, -1, 1, 1, -1};
constexpr std::array<u8, 8> kStepNeeds{0, 0, 0, 0, 0x3, 0x6, 0xc, 0x9};
/// 0xe85934. Not sqrt(2), and the same value inside clusters.
constexpr f32 step_cost(i32 direction) { return direction < 4 ? 1.0f : 1.414f; }

constexpr u32 cell_key(PathCell c) { return static_cast<u32>(c.z) << 16 | c.x; }
constexpr u32 cell_hash(PathCell c) {
    const u32 h = cell_key(c) * 0x9e3779b1u;
    return h ^ (h >> 15);
}

} // namespace

i32 PathBudgets::path_cap(i32 map_size) {
    if (map_size >= 4096) return 20000;
    if (map_size >= 2048) return 10000;
    if (map_size >= 1024) return 2000;
    if (map_size >= 512) return 1000;
    return 500;
}

PathTraveler::~PathTraveler() { cancel(); }

void PathTraveler::cancel() {
    if (queue_) queue_->remove(*this);
}

void RectTraveler::note_repath() {
    const i32 last_x = map_->source().width() - 1;
    const i32 last_z = map_->source().height() - 1;
    if (repath_rects.size() > 2) repath_rects.pop_back();
    repath_rects.insert(repath_rects.begin(),
                        PathRect{std::max(start.x - 8, 0), std::max(start.z - 8, 0),
                                 std::min(start.x + 8, last_x),
                                 std::min(start.z + 8, last_z)});
}

bool RectTraveler::allow_step(PathCell, PathCell to, f32&) {
    return bounds.empty() || (to.x >= bounds.x0 && to.x <= bounds.x1 &&
                              to.z >= bounds.z0 && to.z <= bounds.z1);
}

f32 RectTraveler::heuristic(PathCell c) {
    const i32 dx = std::max({0, goal.x0 - c.x, c.x - goal.x1 + 1});
    const i32 dz = std::max({0, goal.z0 - c.z, c.z - goal.z1 + 1});
    return path_octile(dx, dz) * 1.01f;
}

bool RectTraveler::is_goal(PathCell c) {
    return goal.contains(c) && !avoid.contains(c);
}

bool RectTraveler::refine(const PathRect& r) {
    if (repath_rects.empty()) {
        if (r.contains(start)) return true;
    } else {
        // Edges that only touch count here, and here alone (0x5b1330).
        for (const PathRect& p : repath_rects)
            if (r.x0 <= p.x1 && p.x0 <= r.x1 && r.z0 <= p.z1 && p.z0 <= r.z1)
                return true;
    }
    return r.overlaps(goal) && !avoid.contains(r);
}

// -- The open list --
// Retail's binary heap step for step (0x00770b90, 0x00770c30, 0x00770d70). The order it gives
// equal entries decides which of two equally good routes is taken: a new entry climbs past
// equals, so the latest of them comes out first.

void PathSearch::heap_swap(u32 a, u32 b) {
    std::swap(open_[a], open_[b]);
    nodes_[open_[a].node].heap = a;
    nodes_[open_[b].node].heap = b;
}

void PathSearch::heap_up(u32 i) {
    while (i != 0) {
        const u32 parent = (i - 1) / 2;
        if (open_[parent].f < open_[i].f) return;
        heap_swap(i, parent);
        i = parent;
    }
}

void PathSearch::heap_down(u32 i) {
    const u32 n = static_cast<u32>(open_.size());
    for (;;) {
        const u32 left = 2 * i + 1;
        const u32 right = left + 1;
        if (left >= n) return;
        u32 least = i;
        if (open_[left].f < open_[i].f) least = left;
        if (right < n && open_[right].f < open_[least].f) least = right;
        if (least == i) return;
        heap_swap(i, least);
        i = least;
    }
}

void PathSearch::heap_push(u32 node) {
    const u32 i = static_cast<u32>(open_.size());
    nodes_[node].heap = i;
    open_.push_back({nodes_[node].g + nodes_[node].h, node});
    heap_up(i);
}

void PathSearch::heap_pop() {
    if (open_.size() > 1) heap_swap(0, static_cast<u32>(open_.size()) - 1);
    open_.pop_back();
    if (!open_.empty()) heap_down(0);
}

u32 PathSearch::find(PathCell cell) const {
    if (index_.empty()) return kNoNode;
    const u32 mask = static_cast<u32>(index_.size()) - 1;
    for (u32 i = cell_hash(cell) & mask;; i = (i + 1) & mask) {
        const IndexEntry& e = index_[i];
        if (e.search != search_) return kNoNode;
        if (nodes_[e.node].cell == cell) return e.node;
    }
}

void PathSearch::index_node(u32 node) {
    const u32 mask = static_cast<u32>(index_.size()) - 1;
    u32 i = cell_hash(nodes_[node].cell) & mask;
    while (index_[i].search == search_) i = (i + 1) & mask;
    index_[i] = {search_, node};
}

u32 PathSearch::insert(const Node& node) {
    const u32 id = static_cast<u32>(nodes_.size());
    nodes_.push_back(node);
    if (nodes_.size() * 2 > index_.size()) {
        index_.assign(std::max<size_t>(1024, index_.size() * 2), {});
        for (u32 i = 0; i <= id; ++i) index_node(i);
    } else {
        index_node(id);
    }
    return id;
}

void PathSearch::begin(PathTraveler& traveler) {
    traveler_ = &traveler;
    map_ = &traveler.clusters();
    nodes_.clear();
    open_.clear();
    if (++search_ == 0) { // the stamp came round: no old entry may match it
        std::fill(index_.begin(), index_.end(), IndexEntry{});
        search_ = 1;
    }
    steps_ = 0;
    timeout_ = traveler.timeout();
    least_h_ = traveler.least_heuristic();
    best_ = traveler.start_cell();
    best_h_ = std::numeric_limits<f32>::max();

    Node start;
    start.cell = best_;
    start.h = traveler.heuristic(best_);
    see(start.cell, start.h);
    heap_push(insert(start));
}

void PathSearch::see(PathCell cell, f32 h) {
    if (h < best_h_) {
        best_ = cell;
        best_h_ = h;
    }
}

PathStatus PathSearch::step(i32& budget) {
    OSC_CHECK(traveler_, "step() before begin()");
    for (;;) {
        if (open_.empty()) return PathStatus::NoPath;
        const u32 at = open_.front().node;
        const PathCell cell = nodes_[at].cell;
        // The node stays on the list until it is expanded in full, so stopping
        // here or in expand() loses nothing (0x76fb30, 0x76d750).
        --budget;
        ++steps_;
        if (budget < 1) return PathStatus::OutOfBudget;
        if (traveler_->is_goal(cell)) {
            best_ = cell;
            best_h_ = nodes_[at].h;
            return PathStatus::Found;
        }
        // Nothing nearer is to come, and the way to a cell that is closed stays as it is.
        if (cell == best_ && best_h_ <= least_h_) return PathStatus::NoPath;
        if (steps_ > timeout_) return PathStatus::TimedOut;
        found_.clear();
        if (!expand(cell, budget)) return PathStatus::OutOfBudget;
        nodes_[at].state = State::Closed;
        heap_pop();
        for (const Neighbour& n : found_) relax(at, n);
    }
}

void PathSearch::relax(u32 from, const Neighbour& to) {
    const f32 g = nodes_[from].g + to.cost;
    const u32 id = find(to.cell);
    if (id == kNoNode) {
        Node node;
        node.cell = to.cell;
        node.parent = from;
        node.g = g;
        node.h = traveler_->heuristic(to.cell);
        see(node.cell, node.h);
        heap_push(insert(node));
        return;
    }
    Node& node = nodes_[id];
    // A closed node is never opened again, even for a better cost. With an
    // estimate 1.01 times too large that happens, and is why a route can be a
    // little longer than the best one.
    if (node.state == State::Closed || !(g < node.g)) return;
    node.parent = from;
    node.g = g;
    f32& f = open_[node.heap].f;
    const f32 before = f;
    f = g + node.h;
    if (f < before) heap_up(node.heap);
    else heap_down(node.heap);
}

bool PathSearch::expand(PathCell c, i32& budget) {
    // Beside the start or the goal: cells only. Elsewhere, the largest cluster
    // on whose border this is, and smaller ones only where a cluster has the
    // start or the goal in it (0x76d810).
    i32 level =
        traveler_->refine(map_->cells_touching(c.x, c.z, 0)) ? 0 : kClusterLevels;
    for (; level > 0; --level) {
        const i32 mask = kClusterSize[level] - 1;
        if ((c.x & mask) != 0 && (c.z & mask) != 0) continue;
        if (!expand_level(c, level, budget)) return false;
        if (!traveler_->refine(map_->cells_touching(c.x, c.z, level))) return true;
    }
    expand_cells(c);
    return true;
}

bool PathSearch::expand_level(PathCell c, i32 level, i32& budget) {
    const i32 shift = kClusterShift[level];
    const PathRect touching = map_->clusters_touching(c.x, c.z, level);
    for (i32 cx = touching.x0; cx < touching.x1; ++cx) {
        for (i32 cz = touching.z0; cz < touching.z1; ++cz) {
            if (!map_->ensure(level, cx, cz, budget)) return false;
            const Cluster& cluster = map_->cluster(level, cx, cz);
            const i32 x0 = cx << shift;
            const i32 z0 = cz << shift;
            const i32 here = cluster.node_at(c.x - x0, c.z - z0);
            if (here < 0) continue;
            for (u32 to = 0, n = cluster.node_count(); to < n; ++to) {
                if (!cluster.edge_open(static_cast<u32>(here), to)) continue;
                const PathCell far{static_cast<u16>(x0 + cluster.node_x(to)),
                                   static_cast<u16>(z0 + cluster.node_z(to))};
                if (level != kClusterLevels &&
                    !traveler_->refine(
                        map_->cells_touching(far.x, far.z, level + 1)))
                    continue;
                f32 cost = cluster.edge_cost(static_cast<u32>(here), to);
                if (traveler_->allow_step(c, far, cost))
                    found_.push_back({far, cost});
            }
        }
    }
    return true;
}

void PathSearch::expand_cells(PathCell c) {
    const i32 width = map_->source().width();
    const i32 height = map_->source().height();
    u8 open = 0;
    for (i32 d = 0; d < 8; ++d) {
        if ((open & kStepNeeds[d]) != kStepNeeds[d]) continue;
        const i32 x = c.x + kStepX[d];
        const i32 z = c.z + kStepZ[d];
        if (x < 0 || z < 0 || x >= width || z >= height) continue;
        if (!traveler_->refine(map_->cells_touching(x, z, 1))) continue;
        const PathCell to{static_cast<u16>(x), static_cast<u16>(z)};
        f32 cost = step_cost(d);
        if (!traveler_->traversable(to) || !traveler_->allow_step(c, to, cost))
            continue;
        found_.push_back({to, cost});
        open |= static_cast<u8>(1u << d);
    }
}

f32 PathSearch::best_cost() const {
    const u32 id = find(best_);
    return id == kNoNode ? 0.0f : nodes_[id].g;
}

void PathSearch::path(std::vector<PathCell>& out) const {
    out.clear();
    for (u32 id = find(best_); id != kNoNode; id = nodes_[id].parent)
        out.push_back(nodes_[id].cell);
    std::reverse(out.begin(), out.end());
}

PathQueue::~PathQueue() {
    for (PathTraveler* t : waiting_) t->queue_ = nullptr;
}

void PathQueue::add(PathTraveler& traveler) {
    traveler.cancel();
    waiting_.push_back(&traveler);
    traveler.queue_ = this;
}

void PathQueue::remove(PathTraveler& traveler) {
    const auto it = std::find(waiting_.begin(), waiting_.end(), &traveler);
    OSC_CHECK(it != waiting_.end(), "remove() of a traveler that waits elsewhere");
    if (it == waiting_.begin()) active_ = false;
    waiting_.erase(it);
    traveler.queue_ = nullptr;
}

void PathQueue::update(i32& budget) {
    while (budget > 0 && !waiting_.empty()) {
        PathTraveler& traveler = *waiting_.front();
        if (!active_) {
            search_.begin(traveler);
            active_ = true;
        }
        const PathStatus status = search_.step(budget);
        if (status == PathStatus::OutOfBudget) return;
        std::vector<PathCell> path;
        search_.path(path);
        // Out of the queue first: the callback may put it back or delete it.
        remove(traveler);
        if (status == PathStatus::Found) traveler.on_found(path);
        else traveler.on_failed(status, path);
    }
}

bool PathQueue::instant(PathTraveler& traveler, i32& budget) {
    traveler.cancel();
    PathSearch search = std::move(instant_); // the callback may ask again
    search.begin(traveler);
    const PathStatus status = search.step(budget);
    std::vector<PathCell> path;
    search.path(path);
    instant_ = std::move(search);
    if (status == PathStatus::Found) traveler.on_found(path);
    else traveler.on_failed(status, path);
    return status == PathStatus::Found;
}

namespace {

/// The cheapest way from `a` to `b` through the cells of one cluster.
class ClusterWalk {
public:
    ClusterWalk(const OccupationSource& source, i32 level, i32 cx, i32 cz)
        : side_(kClusterSize[level] + 1), x0_(cx << kClusterShift[level]),
          z0_(cz << kClusterShift[level]),
          open_(static_cast<size_t>(side_) * side_, 0) {
        const i32 parts = kClusterSize[level] / kClusterSize[1];
        OccupationRows rows;
        for (i32 pz = 0; pz < parts; ++pz)
            for (i32 px = 0; px < parts; ++px) {
                source.rows(x0_ + px * 8, z0_ + pz * 8, rows);
                for (i32 z = 0; z < 9; ++z)
                    for (i32 x = 0; x < 9; ++x)
                        open_[(pz * 8 + z) * side_ + px * 8 + x] =
                            (rows.row[z] >> x) & 1;
            }
    }

    /// The cells after `a`, up to and including `b`. Negative when cut off.
    f32 walk(PathCell a, PathCell b, std::vector<PathCell>& out) const {
        const i32 from = index(a);
        const i32 to = index(b);
        std::vector<f32> cost(open_.size(), -1.0f);
        std::vector<i32> parent(open_.size(), -1);
        // (cost, cell): the cell number settles equal costs.
        std::vector<std::pair<f32, i32>> heap{{0.0f, from}};
        const auto later = [](const auto& l, const auto& r) { return l > r; };
        cost[from] = 0;
        while (!heap.empty()) {
            std::pop_heap(heap.begin(), heap.end(), later);
            const auto [d, at] = heap.back();
            heap.pop_back();
            if (d > cost[at]) continue;
            if (at == to) break;
            u8 open = 0;
            for (i32 s = 0; s < 8; ++s) {
                if ((open & kStepNeeds[s]) != kStepNeeds[s]) continue;
                const i32 x = at % side_ + kStepX[s];
                const i32 z = at / side_ + kStepZ[s];
                if (x < 0 || z < 0 || x >= side_ || z >= side_) continue;
                const i32 next = z * side_ + x;
                if (!open_[next]) continue;
                open |= static_cast<u8>(1u << s);
                const f32 c = d + step_cost(s);
                if (cost[next] >= 0 && c >= cost[next]) continue;
                cost[next] = c;
                parent[next] = at;
                heap.push_back({c, next});
                std::push_heap(heap.begin(), heap.end(), later);
            }
        }
        if (cost[to] < 0) return -1.0f;
        out.clear();
        for (i32 at = to; at != from; at = parent[at])
            out.push_back({static_cast<u16>(x0_ + at % side_),
                           static_cast<u16>(z0_ + at / side_)});
        std::reverse(out.begin(), out.end());
        return cost[to];
    }

private:
    i32 index(PathCell c) const { return (c.z - z0_) * side_ + (c.x - x0_); }
    i32 side_;
    i32 x0_;
    i32 z0_;
    std::vector<u8> open_;
};

} // namespace

bool expand_path(const ClusterMap& map, const std::vector<PathCell>& path,
                 std::vector<PathCell>& out) {
    out.clear();
    if (path.empty()) return true;
    out.push_back(path.front());
    std::vector<PathCell> leg;
    std::vector<PathCell> best;
    for (size_t i = 1; i < path.size(); ++i) {
        const PathCell a = path[i - 1];
        const PathCell b = path[i];
        if (std::abs(a.x - b.x) <= 1 && std::abs(a.z - b.z) <= 1) {
            out.push_back(b);
            continue;
        }
        f32 least = -1.0f;
        for (i32 level = 1; level <= kClusterLevels && least < 0; ++level) {
            const PathRect ta = map.clusters_touching(a.x, a.z, level);
            const PathRect tb = map.clusters_touching(b.x, b.z, level);
            for (i32 cx = std::max(ta.x0, tb.x0); cx < std::min(ta.x1, tb.x1); ++cx)
                for (i32 cz = std::max(ta.z0, tb.z0); cz < std::min(ta.z1, tb.z1);
                     ++cz) {
                    const f32 cost =
                        ClusterWalk(map.source(), level, cx, cz).walk(a, b, leg);
                    if (cost < 0 || (least >= 0 && cost >= least)) continue;
                    least = cost;
                    best.swap(leg);
                }
        }
        if (least < 0) return false;
        out.insert(out.end(), best.begin(), best.end());
    }
    return true;
}

} // namespace osc::map
