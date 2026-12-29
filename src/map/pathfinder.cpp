#include "map/pathfinder.hpp"
#include "map/pathfinding_grid.hpp"

#include <algorithm>

namespace osc::map {

/// The grid seen by one footprint, a cluster at a time.
class Pathfinder::Source final : public OccupationSource {
public:
    Source(const PathfindingGrid& grid, const Footprint& body) : grid_(grid), body_(body) {}
    i32 width() const override { return static_cast<i32>(grid_.grid_width()); }
    i32 height() const override { return static_cast<i32>(grid_.grid_height()); }
    i32 footprint_x() const override { return body_.size_x; }
    i32 footprint_z() const override { return body_.size_z; }

    /// may_stand for 81 ogrids. A layer is left to a footprint exactly where it
    /// is left to each ogrid of it, so ask once per ogrid and fold.
    void rows(i32 x0, i32 z0, OccupationRows& out) const override {
        Footprint one = body_;
        one.size_x = one.size_z = 1;
        constexpr i32 kSide = 9;
        const i32 w = kSide + body_.size_x - 1, h = kSide + body_.size_z - 1;
        thread_local std::vector<u8> layers;
        layers.resize(static_cast<size_t>(w) * h);
        for (i32 z = 0; z < h; ++z)
            for (i32 x = 0; x < w; ++x)
                layers[static_cast<size_t>(z) * w + x] = grid_.open_layers(one, {x0 + x, z0 + z});
        for (i32 z = 0; z < h; ++z) // along x, in place: each value reads only to its right
            for (i32 x = 0; x < kSide; ++x)
                for (i32 i = 1; i < body_.size_x; ++i)
                    layers[static_cast<size_t>(z) * w + x] &= layers[static_cast<size_t>(z) * w + x + i];
        for (i32 z = 0; z < kSide; ++z) {
            out.row[static_cast<size_t>(z)] = 0;
            for (i32 x = 0; x < kSide; ++x) {
                u8 left = 0xff;
                for (i32 i = 0; i < body_.size_z; ++i)
                    left &= layers[static_cast<size_t>(z + i) * w + x];
                if (left) out.row[static_cast<size_t>(z)] |= static_cast<u16>(1u << x);
            }
        }
    }

private:
    const PathfindingGrid& grid_;
    Footprint body_;
};

Pathfinder::Pathfinder(const PathfindingGrid& grid, const PathBudgets& budgets, bool warm)
    : grid_(grid), budgets_(budgets), warm_(warm),
      map_cap_(PathBudgets::path_cap(static_cast<i32>(std::max(grid.grid_width(), grid.grid_height())))) {}

Pathfinder::~Pathfinder() = default;

ClusterMap& Pathfinder::clusters(const Footprint& body) {
    for (const Table& t : tables_of_)
        if (t.body == body) return tables_.map(t.index);
    auto source = std::make_unique<Source>(grid_, body);
    const size_t index = tables_.add(*source);
    tables_of_.push_back({body, std::move(source), index});
    if (warm_) {
        i32 budget = kUnlimitedBudget;
        tables_.map(index).background_work(budget);
    }
    return tables_.map(index);
}

PathQueue& Pathfinder::queue(i32 army) { return queues_[army]; }

void Pathfinder::changed(const OgridRect& r, bool opens) {
    tables_.dirty({r.x0, r.z0, r.x1, r.z1});
    if (opens) ++openings_;
}

void Pathfinder::tick() {
    if (budgets_.background_update) {
        i32 budget = budgets_.background;
        tables_.update(budget);
    }
    for (auto& [army, queue] : queues_) {
        i32 budget = budgets_.army;
        queue.update(budget);
        stats_.worst_wait = std::max<u64>(stats_.worst_wait, queue.waiting());
    }
}

bool Pathfinder::goal_open(const Footprint& body, Ogrid goal) const {
    for (const Ogrid o : {goal, Ogrid{goal.x, goal.z + 1}, Ogrid{goal.x + 1, goal.z},
                          Ogrid{goal.x + 1, goal.z + 1}})
        if (grid_.may_stand(body, o)) return true;
    return false;
}

i32 Pathfinder::step_limit(const Footprint& body, Ogrid goal) const {
    return goal_open(body, goal) ? map_cap_ : budgets_.unreachable_timeout; // 0x005b1500
}

void Pathfinder::note(PathStatus answer) {
    ++stats_.searches;
    if (answer != PathStatus::Found) ++stats_.failures;
    if (answer == PathStatus::TimedOut) ++stats_.timeouts;
}

namespace {
class Asker final : public RectTraveler {
public:
    Asker(ClusterMap& map, const PathfindingGrid& grid, const Footprint& body)
        : RectTraveler(map), grid_(grid), body_(body) {}
    bool traversable(PathCell c) override { return grid_.may_stand(body_, {c.x, c.z}); }
    void on_found(const std::vector<PathCell>& path) override { end = path.back(); }
    void on_failed(PathStatus, const std::vector<PathCell>& path) override {
        if (!path.empty()) end = path.back();
    }
    PathCell end{};

private:
    const PathfindingGrid& grid_;
    Footprint body_;
};
} // namespace

Pathfinder::Reach Pathfinder::reach(const Footprint& who, Ogrid start, Ogrid goal,
                                    const PathRect& bounds) {
    const auto on_map = [&](Ogrid o) {
        return o.x >= 0 && o.z >= 0 && o.x < static_cast<i32>(grid_.grid_width()) &&
               o.z < static_cast<i32>(grid_.grid_height());
    };
    Reach answer{false, start};
    if (!on_map(start) || !on_map(goal)) return answer;
    Footprint body = who;
    body.flags |= 1; // IgnoreStructures (0x005b1222)
    if (!goal_open(body, goal)) return answer; // not searched for at all (0x005b0cff)
    Asker asker(clusters(who), grid_, body);
    asker.start = {static_cast<u16>(start.x), static_cast<u16>(start.z)};
    asker.goal = {goal.x, goal.z, goal.x + 1, goal.z + 1};
    asker.bounds = bounds;
    asker.step_limit = map_cap_;
    asker.end = asker.start;
    i32 budget = budgets_.instant;
    answer.found = queues_[-1].instant(asker, budget);
    answer.end = {asker.end.x, asker.end.z};
    return answer;
}

} // namespace osc::map
