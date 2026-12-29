#pragma once

#include "core/check.hpp"
#include "core/types.hpp"

#include <array>
#include <memory>
#include <span>
#include <unordered_map>
#include <vector>

/// The half of the original's path search that is worked out in advance (`gpg::HaStar`). For
/// one footprint, a ClusterMap answers which border cells of a block of 8x8 or 32x32 can reach
/// each other inside it, and at what cost. The search in `path_search.hpp` goes along those
/// instead of over every cell.
/// Addresses in this file and its .cpp are those of SupremeCommander.exe. Everything here
/// follows from the occupation source alone: no clock, no order of pointers or of hash tables.
namespace osc::map {

/// A cell in 1-ogrid units: the ORIGIN (low x, low z corner) of a footprint,
/// not its centre. Packed as retail packs it, two unsigned 16-bit coordinates.
struct PathCell {
    u16 x = 0;
    u16 z = 0;
    friend bool operator==(const PathCell&, const PathCell&) = default;
};

/// Half-open rectangle of cells: [x0, x1) x [z0, z1).
struct PathRect {
    i32 x0 = 0;
    i32 z0 = 0;
    i32 x1 = 0;
    i32 z1 = 0;

    bool empty() const { return x0 >= x1 || z0 >= z1; }
    bool contains(i32 x, i32 z) const {
        return x >= x0 && x < x1 && z >= z0 && z < z1;
    }
    bool contains(PathCell c) const { return contains(c.x, c.z); }
    bool contains(const PathRect& r) const {
        return x0 <= r.x0 && z0 <= r.z0 && r.x1 <= x1 && r.z1 <= z1;
    }
    /// Empty rectangles overlap nothing (0x5b1330 tests both for emptiness).
    bool overlaps(const PathRect& r) const {
        return !empty() && !r.empty() && x0 < r.x1 && r.x0 < x1 && z0 < r.z1 &&
               r.z0 < z1;
    }
    friend bool operator==(const PathRect&, const PathRect&) = default;
};

/// Nine rows of nine cells: bit `x` of `row[z]` is set when the footprint may
/// stand with its origin at (x0 + x, z0 + z). Nine and not eight because a
/// cluster shares its border cells with the next one.
struct OccupationRows {
    std::array<u16, 9> row{};
    friend bool operator==(const OccupationRows&, const OccupationRows&) = default;
};

/// `gpg::HaStar::IOccupationSource`, one for each footprint. The answer is about what stands
/// still, the ground and buildings, never about units that move. It must be the same rule that
/// the traveler's `traversable` and the unit's own movement use, and a cell off the map is
/// closed. Retail's (0x00772d00) asks cell by cell and its traveler about the whole rectangle
/// (0x0056b580), so slopes between two cells of a footprint are seen only by the second.
class OccupationSource {
public:
    virtual ~OccupationSource() = default;
    /// Map size in cells. Need not be a multiple of the cluster size.
    virtual i32 width() const = 0;
    virtual i32 height() const = 0;
    /// Footprint size in cells; how far a change reaches (see ClusterMap::dirty).
    virtual i32 footprint_x() const = 0;
    virtual i32 footprint_z() const = 0;
    virtual void rows(i32 x0, i32 z0, OccupationRows& out) const = 0;
};

/// Cluster sizes in cells per level (0xd94e48) and their logarithms (0xd94e4c).
/// Level 0 is the raw cell. Retail instantiates two levels above it.
inline constexpr std::array<i32, 4> kClusterSize{1, 8, 32, 128};
inline constexpr std::array<i32, 4> kClusterShift{0, 3, 5, 7};
inline constexpr i32 kClusterLevels = 2;

/// Work units charged for one built cluster (0x968d30), against one for each
/// node the search takes off its open list.
inline constexpr i32 kClusterBuildCost = 10;
/// A budget that is never used up (0x969160 tests for exactly this value).
inline constexpr i32 kUnlimitedBudget = 0x7fffffff;

/// Octile length exactly as the original computes it (0x76ce60).
f32 path_octile(i32 dx, i32 dz);

/// The finished contents of a cluster: border nodes and the cost of going from
/// each to each other INSIDE the cluster. Position-free, so equal terrain
/// anywhere on the map shares one.
class Cluster {
public:
    u32 node_count() const { return static_cast<u32>(nodes_.size() / 2); }
    u8 node_x(u32 i) const { return nodes_[2 * i]; }
    u8 node_z(u32 i) const { return nodes_[2 * i + 1]; }
    /// -1 when the cluster has no node at that local position.
    i32 node_at(i32 x, i32 z) const;
    bool edge_open(u32 i, u32 j) const {
        return i != j && edges_[edge_index(i, j)] != kBlocked;
    }
    /// Only for an open edge. Never below the octile distance, and at most
    /// e^(1/6) above the true cost inside the cluster (per level).
    f32 edge_cost(u32 i, u32 j) const;

    friend bool operator==(const Cluster&, const Cluster&) = default;

private:
    friend class ClusterCache;
    friend struct ClusterBuilder;
    static constexpr u8 kBlocked = 0xff;
    static u32 edge_index(u32 i, u32 j) {
        return i < j ? j * (j - 1) / 2 + i : i * (i - 1) / 2 + j;
    }
    std::vector<u8> nodes_; ///< x, z, x, z ... sorted by (z, x)
    std::vector<u8> edges_; ///< packed triangle of quantised costs
};

/// The shared store (`gpg::HaStar::ClusterCache`). One per game; every
/// ClusterMap on it must be destroyed before it.
class ClusterCache {
public:
    ClusterCache();
    ~ClusterCache();
    ClusterCache(const ClusterCache&) = delete;
    ClusterCache& operator=(const ClusterCache&) = delete;

    struct Stats {
        u32 distinct_clusters = 0; ///< alive now
        u32 recipes = 0;           ///< different grounds they were built from
        u64 bytes = 0;             ///< node and edge bytes of the clusters
        u64 built = 0;             ///< clusters computed from scratch
        u64 reused = 0;            ///< clusters answered from the store
    };
    Stats stats() const;

private:
    friend class ClusterMap;
    using Id = u32;
    using SubIds = std::array<Id, 16>;
    static constexpr Id kNone = 0xffffffffu;

    struct RowsHash {
        size_t operator()(const OccupationRows& k) const;
    };
    struct SubHash {
        size_t operator()(const SubIds& k) const;
    };
    /// One finished cluster, once for each different content.
    struct Entry {
        Cluster cluster;
        u32 refs = 0;
        u64 hash = 0;
    };
    /// What a cluster was built from. The maps count these, not the clusters:
    /// many different grounds can give one cluster, and each must be forgotten
    /// when the last place that looks like it is gone.
    template <class Key> struct Recipe {
        Key key{};
        Id cluster = kNone;
        u32 refs = 0;
    };
    template <class Key> struct Recipes {
        std::vector<Recipe<Key>> slots;
        std::vector<Id> free;
    };

    // `level` is 1 or 2; a recipe number means something only with its level.
    Id from_rows(const OccupationRows& rows); ///< returned with one reference
    Id from_subs(const SubIds& subs);         ///< returned with one reference
    void release(i32 level, Id recipe);
    Id cluster_of(i32 level, Id recipe) const {
        return level == 1 ? rows_.slots[recipe].cluster
                          : subs_.slots[recipe].cluster;
    }
    const Cluster& get(Id cluster) const { return stored_[cluster].cluster; }

    Id intern(Cluster&& cluster); ///< returned with one reference
    void drop(Id cluster);

    std::vector<Entry> stored_;
    std::vector<Id> free_;
    Recipes<OccupationRows> rows_;
    Recipes<SubIds> subs_; ///< each holds a reference on its sixteen clusters
    // Looked up only. Nothing walks these tables, so their order is not a result.
    std::unordered_map<OccupationRows, Id, RowsHash> by_rows_;
    std::unordered_map<SubIds, Id, SubHash> by_subs_;
    std::unordered_multimap<u64, Id> by_content_;
    u64 built_ = 0;
    u64 reused_ = 0;
};

/// `gpg::HaStar::ClusterMap`: every cluster of one footprint, built on demand.
class ClusterMap {
public:
    /// All of the map starts dirty. `source` and `cache` must outlive the map.
    ClusterMap(const OccupationSource& source, ClusterCache& cache);
    ~ClusterMap();
    ClusterMap(const ClusterMap&) = delete;
    ClusterMap& operator=(const ClusterMap&) = delete;

    const OccupationSource& source() const { return source_; }
    /// Map size rounded up to a whole number of top-level clusters.
    i32 width() const { return width_; }
    i32 height() const { return height_; }
    i32 clusters_x(i32 level) const { return level_[level].width; }
    i32 clusters_z(i32 level) const { return level_[level].height; }

    /// The CELLS in `changed` may answer differently now: a painted or cleared
    /// structure, or levelled ground (then every cell with a changed corner).
    /// Give the raw rectangle: the reach of the footprint is added here.
    void dirty(const PathRect& changed);

    /// Rebuild dirty clusters while `budget` lasts, 10 units each. The last one
    /// may take the budget below zero (see `ensure`). Returns true when nothing is dirty.
    bool background_work(i32& budget);

    /// Make one cluster ready. False, having done what the budget allowed, when
    /// `budget` ran out first. A clean cluster costs nothing. A budget above
    /// zero can end below it: a large cluster whose last small one used up the
    /// budget is still finished.
    bool ensure(i32 level, i32 cx, i32 cz, i32& budget);

    /// Only after `ensure` returned true for it and before the next `dirty`.
    const Cluster& cluster(i32 level, i32 cx, i32 cz) const;

    /// The clusters that own the point, as cluster coordinates: one, or two
    /// along each axis on which the point lies on a border (0x95dd10).
    PathRect clusters_touching(i32 x, i32 z, i32 level) const;
    /// The cells of those clusters, borders included (0x95dca0). At level 0
    /// this is the 3x3 block round the point.
    PathRect cells_touching(i32 x, i32 z, i32 level) const;

private:
    struct Level {
        i32 width = 0;
        i32 height = 0;
        std::vector<ClusterCache::Id> id; ///< recipe of each cluster
        std::vector<u32> dirty; ///< one bit per cluster, 32 rows to a word
    };
    const OccupationSource& source_;
    ClusterCache& cache_;
    i32 width_ = 0;
    i32 height_ = 0;
    std::array<Level, kClusterLevels + 1> level_; ///< [0] is unused
    bool all_clean_ = false;
    size_t cursor_ = 0;
};

/// `Moho::PathTables`: the cluster maps of every footprint, on one store.
class PathTables {
public:
    /// Returns the index of the new map. Order is the order of work, so add
    /// footprints in the order of the mounted `SpecFootprints` list.
    size_t add(const OccupationSource& source);
    size_t size() const { return maps_.size(); }
    ClusterMap& map(size_t index) { return *maps_[index]; }

    /// Fan a change of occupation out to every footprint (0x773160).
    void dirty(const PathRect& changed);
    /// One simulation beat of rebuilding (0x7731a0). One budget for all maps
    /// together, the first map first. Returns true when nothing is dirty.
    bool update(i32& budget);
    /// `/genpath`: rebuild everything now.
    void rebuild_all();

    ClusterCache& cache() { return cache_; }

private:
    ClusterCache cache_; // declared first: destroyed after the maps
    std::vector<std::unique_ptr<ClusterMap>> maps_;
};

} // namespace osc::map
