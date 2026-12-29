#pragma once

#include "map/cluster_map.hpp"

#include <vector>

/// The original's path search in layers, and its queue for each army. Addresses are those of
/// SupremeCommander.exe.
/// 1. One `OccupationSource` for each footprint; `PathTables::add` each.
/// 2. When something is built or goes: `tables.dirty(rect)` with the cells that changed. Once a
/// tick: `i32 b = budgets.background; tables.update(b);`
/// 3. One `PathQueue` for each army. Once a tick: `i32 b = budgets.army; queue.update(b);`
/// 4. A unit's request is a `RectTraveler` that it owns. Fill in `start`, `goal`, `avoid`,
/// `bounds`, `step_limit`, override `traversable`, `on_found`, `on_failed`, then
/// `queue.add(traveler)`. The answer comes in a later `update`. `cancel()` or deleting the
/// traveler withdraws the request.
/// 5. `CanPathTo` is `PathQueue::instant` with its own budget (`budgets.instant`). Orders are
/// always queued.
/// 6. `on_failed` brings a path as well: to the place nearest the goal that the search looked
/// at. Retail walks it.
/// A path goes cell by cell near the start and the goal. Between, there are only the points
/// where it crosses a cluster's border, up to 32 cells apart. Retail walks straight to the next
/// point when it can, and else asks for a new path to that point (0x005b5740, 0x005b5980).
/// `expand_path` does the same at once.
/// At the start of a game no cluster is built. A search builds what it touches out of its own
/// budget, about 170 units for a large one, so an instant search may run out before it has
/// looked anywhere. That is retail's way.
namespace osc::map {

/// Budgets and limits in units of work: one for each node taken off the open list, ten for each
/// cluster built. As the two programs have them.
struct PathBudgets {
    i32 army = 1000;        ///< path_ArmyBudget (0xc1d213)
    i32 instant = 500;      ///< path_MaxInstantWorkUnits (0xc102e3)
    i32 background = 1000;  ///< path_BackgroundBudget (0xc1f243)
    bool background_update = true; ///< path_BackgroundUpdate (0xc1f1c3)
    i32 unreachable_timeout = 1000; ///< path_UnreachableTimeoutSearchSteps (0xc10363)
    i32 preview_timeout = 1000;     ///< path_TimeoutPreview (0xc1fe93)

    static PathBudgets retail() { return {}; }
    /// FAF's program differs in one: path_ArmyBudget (0x00bd9b83) is 2500.
    static PathBudgets faf() {
        PathBudgets b;
        b.army = 2500;
        return b;
    }

    /// Steps one search may take when its goal looked reachable (0x706177; the
    /// same in FAF's 0x6ff6f7), by the longer side of the map in ogrids. A
    /// scenario may replace it per motion type: `ScenarioInfo.pathcap_land`,
    /// `.pathcap_sea`, `.pathcap_both`.
    static i32 path_cap(i32 map_size);
};

/// Retail's result codes (0x76d750).
enum class PathStatus : u8 {
    NoPath = 0,      ///< everything reachable was searched
    Found = 1,
    OutOfBudget = 2, ///< not finished: call `step` again
    TimedOut = 3,    ///< the traveler's step limit
};

class PathQueue;

/// `Moho::IPathTraveler`: what one search asks of whoever wants the path.
class PathTraveler {
public:
    PathTraveler() = default;
    virtual ~PathTraveler();
    PathTraveler(const PathTraveler&) = delete;
    PathTraveler& operator=(const PathTraveler&) = delete;

    virtual ClusterMap& clusters() = 0; ///< the map of its footprint (slot 0)
    virtual PathCell start_cell() = 0;  ///< slot +0x10
    /// May the footprint stand here? Asked for single-cell steps only; cluster
    /// edges were checked when they were built. Never asked off the map. +0x04
    virtual bool traversable(PathCell cell) = 0;
    /// Last word on a step or an edge, and on its cost. +0x08
    virtual bool allow_step(PathCell from, PathCell to, f32& cost) {
        (void)from; (void)to; (void)cost;
        return true;
    }
    virtual f32 heuristic(PathCell cell) = 0; ///< +0x0c
    virtual bool is_goal(PathCell cell) = 0;  ///< +0x14
    /// Ours: no cell that can be reached has a lower `heuristic` than this. Once the search has
    /// been at one that is as low it has its answer, if the goal itself is out of reach; the
    /// original goes on through everything there is and gives the same one.
    virtual f32 least_heuristic() { return -1.0f; }
    /// Must the search look inside `rect`, instead of only crossing it? True
    /// round the start and the goal. +0x1c
    virtual bool refine(const PathRect& rect) = 0;
    /// Steps this search may take in total, over all ticks. +0x28
    virtual i32 timeout() = 0;

    /// The path, start first. The traveler is out of the queue when these run
    /// and may put itself back. +0x18 and +0x24
    virtual void on_found(const std::vector<PathCell>& path) = 0;
    virtual void on_failed(PathStatus why, const std::vector<PathCell>& best) = 0;

    /// Withdraw from the queue. No callback runs.
    void cancel();
    bool queued() const { return queue_ != nullptr; }

private:
    friend class PathQueue;
    PathQueue* queue_ = nullptr;
};

/// `Moho::CAiPathFinder` without the unit: everything that is geometry.
class RectTraveler : public PathTraveler {
public:
    explicit RectTraveler(ClusterMap& map) : map_(&map) {}

    PathCell start{};
    PathRect goal{};  ///< done when standing in this ...
    PathRect avoid{}; ///< ... and not in this (a minimum range); may be empty
    /// When not empty, steps outside are refused (0x5b1150): the playable
    /// rectangle shrunk by the footprint's longer side, edges included. Leave it empty for an
    /// army that uses the whole map, or a unit that is itself outside. As in
    /// retail only the points of the path are held to it: between two of them
    /// a route may bulge out by less than one large cluster.
    PathRect bounds{};
    /// For a repath (retail's modes 1 to 3): look inside these instead of round
    /// the start (0x5b1330). Clear it for an ordinary order.
    std::vector<PathRect> repath_rects;
    i32 step_limit = 1000;

    /// Before a repath, with `start` set: remember eight cells round it, and
    /// the two such places before it (0x5b0f53).
    void note_repath();

    ClusterMap& clusters() override { return *map_; }
    void set_clusters(ClusterMap& map) { map_ = &map; }
    PathCell start_cell() override { return start; }
    bool allow_step(PathCell from, PathCell to, f32& cost) override;
    /// Octile distance to the goal rectangle times 1.01 (0x5b1060).
    f32 heuristic(PathCell cell) override;
    bool is_goal(PathCell cell) override;
    bool refine(const PathRect& rect) override;
    i32 timeout() override { return step_limit; }

private:
    ClusterMap* map_;
};

/// One search (`Moho::PathQueue::Impl`'s A*). Holds its place between calls.
class PathSearch {
public:
    /// Forget the last search and start this one. Keeps the memory.
    void begin(PathTraveler& traveler);

    /// Work until done or until `budget` is used up. A search cut into any
    /// number of pieces visits the same nodes in the same order and returns the
    /// same path. (It counts a step for each interruption, as retail does, so a
    /// search near its step limit can time out earlier when cut finer.)
    PathStatus step(i32& budget);

    /// The goal cell reached, or else the visited cell with the lowest
    /// heuristic; the first of equals.
    PathCell best() const { return best_; }
    f32 best_heuristic() const { return best_h_; }
    /// Cost of the path to `best()` in the search's own (rounded up) units.
    f32 best_cost() const;
    /// From the start to `best()`, both included.
    void path(std::vector<PathCell>& out) const;

    i32 steps() const { return steps_; }
    u32 nodes_opened() const { return static_cast<u32>(nodes_.size()); }

private:
    enum class State : u8 { Open, Closed };
    struct Node {
        PathCell cell;
        State state = State::Open;
        u32 parent = kNoNode;
        f32 g = 0;
        f32 h = 0;
        u32 heap = 0;
    };
    struct HeapEntry {
        f32 f;
        u32 node;
    };
    struct Neighbour {
        PathCell cell;
        f32 cost;
    };
    struct IndexEntry {
        u32 search = 0; ///< in use when equal to `search_`
        u32 node = 0;
    };
    static constexpr u32 kNoNode = 0xffffffffu;

    bool expand(PathCell from, i32& budget);
    bool expand_level(PathCell from, i32 level, i32& budget);
    void expand_cells(PathCell from);
    void relax(u32 from, const Neighbour& to);
    void see(PathCell cell, f32 h);
    u32 find(PathCell cell) const;
    u32 insert(const Node& node);
    void index_node(u32 node);
    void heap_swap(u32 a, u32 b);
    void heap_up(u32 i);
    void heap_down(u32 i);
    void heap_push(u32 node);
    void heap_pop();

    PathTraveler* traveler_ = nullptr;
    ClusterMap* map_ = nullptr;
    std::vector<Node> nodes_;
    std::vector<HeapEntry> open_;
    std::vector<IndexEntry> index_; ///< open addressing, never walked
    u32 search_ = 0;                ///< stamp of the present search
    std::vector<Neighbour> found_;  ///< neighbours of the node in hand
    PathCell best_{};
    f32 best_h_ = 0;
    f32 least_h_ = -1;
    i32 steps_ = 0;
    i32 timeout_ = 0;
};

/// `Moho::PathQueue`: one per army. First come, first served, one search at a
/// time; a search that does not finish goes on in the next tick.
class PathQueue {
public:
    PathQueue() = default;
    ~PathQueue();
    PathQueue(const PathQueue&) = delete;
    PathQueue& operator=(const PathQueue&) = delete;

    /// Join the back of the queue. A traveler already waiting, here or
    /// elsewhere, first leaves its old place; its unfinished search is lost.
    void add(PathTraveler& traveler);
    size_t waiting() const { return waiting_.size(); }

    /// One army tick (0x76d460).
    void update(i32& budget);

    /// Search now, ahead of everything waiting (0x76d360) and without touching
    /// the search under way. Out of budget counts as failure:
    /// `on_failed(OutOfBudget, path so far)`. Returns true if found.
    bool instant(PathTraveler& traveler, i32& budget);

private:
    friend class PathTraveler;
    void remove(PathTraveler& traveler);

    std::vector<PathTraveler*> waiting_; ///< front is next, or is being served
    bool active_ = false;                ///< `search_` belongs to the front one
    PathSearch search_;
    PathSearch instant_; ///< only its memory is kept between calls
};

/// Fill the gaps of a finished path so that consecutive cells are neighbours,
/// each step legal under `map`'s source: a small search inside each cluster
/// that was crossed. Not something retail does here. Returns false if the
/// occupation has changed so much that a gap can no longer be crossed.
bool expand_path(const ClusterMap& map, const std::vector<PathCell>& path,
                 std::vector<PathCell>& out);

} // namespace osc::map
