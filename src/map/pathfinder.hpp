#pragma once

#include "core/types.hpp"
#include "map/footprint.hpp"
#include "map/path_search.hpp"

#include <map>
#include <memory>
#include <vector>

namespace osc::map {

class PathfindingGrid;

/// For the tests and the log.
struct PathfinderStats {
    u64 searches = 0;   // answered, one way or the other
    u64 failures = 0;   // of those, the goal was not reached
    u64 timeouts = 0;   // of those, because the search was cut off
    u64 worst_wait = 0; // most requests left waiting by one tick
};

/// The path tables of every footprint in the game and the queue of every army
/// (Moho::PathTables, Sim+0x98c, and the PathQueue of each army, +0x224), over
/// one PathfindingGrid.
class Pathfinder {
public:
    /// A table starts empty, as in the original: what a search comes upon is
    /// built out of that search's budget, the rest a hundred clusters a tick. So
    /// for a while after a footprint's first use `reach` runs out of its budget
    /// and answers no. That is retail (the instant search has one budget of 500,
    /// exe 0x005b0cf0 to 0x0076d360, clusters come off it at 0x0076dae1, and
    /// EnsureClusterExists, 0x00969120, is called by nobody). `warm` builds each
    /// table whole when it is made, as retail's /genpath does for all of them.
    Pathfinder(const PathfindingGrid& grid, const PathBudgets& budgets, bool warm = false);
    ~Pathfinder();

    /// The table for a footprint, made when it is first asked for. The original makes one for
    /// each entry of footprints.lua at the start; here one that nobody walks with is never
    /// made, so the others are ready sooner.
    ClusterMap& clusters(const Footprint& body);
    /// The queue an army's requests wait in. Those of no army share one.
    PathQueue& queue(i32 army);

    /// These ogrids changed, or the ground under them did. `opens`: a way may lead there
    /// now that did not before.
    void changed(const OgridRect& ogrids, bool opens = true);
    /// How often something has opened. Where there was no way there is none until then.
    u64 openings() const { return openings_; }
    /// One tick: rebuild what changed, then every army's searches, each within
    /// its own budget. An army with many orders does not take from the others.
    void tick();

    /// May the body stand on the goal, or on one of the three ogrids after it
    /// (0x005b0bf0: the goal's rectangle with its far edges)?
    bool goal_open(const Footprint& body, Ogrid goal) const;
    /// Steps one search may take: few if nobody can stand at its goal.
    i32 step_limit(const Footprint& body, Ogrid goal) const;

    /// Is there a way from `start` to `goal` (unit:CanPathTo)? Its own question
    /// (exe 0x005a6a80, request +0x16): buildings do not count where cells are
    /// looked at one by one, so neither the building the unit stands in nor the
    /// one it asks about makes the answer no; the budget is its own; units never
    /// count. On a no, `end` is the place nearest the goal that it came upon.
    struct Reach {
        bool found;
        Ogrid end;
    };
    Reach reach(const Footprint& body, Ogrid start, Ogrid goal, const PathRect& bounds);

    const PathfinderStats& stats() const { return stats_; }
    void note(PathStatus answer);

private:
    class Source;
    struct Table {
        Footprint body;
        std::unique_ptr<Source> source;
        size_t index;
    };
    const PathfindingGrid& grid_;
    PathBudgets budgets_;
    bool warm_;
    i32 map_cap_;
    std::vector<Table> tables_of_;  // few; searched in order
    PathTables tables_;             // destroyed before the sources it reads
    std::map<i32, PathQueue> queues_;
    PathfinderStats stats_;
    u64 openings_ = 0;
};

} // namespace osc::map
