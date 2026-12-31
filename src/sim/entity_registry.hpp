#pragma once

#include "core/math_types.hpp"
#include "core/types.hpp"
#include "sim/sim_random.hpp"

#include <algorithm>
#include <array>
#include <functional>
#include <limits>
#include <memory>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <cstdint>
#include <vector>

namespace osc::sim {

class Entity;

class EntityRegistry {
public:
    static constexpr u32 CELL_SIZE = 32;     ///< of the props, which are drawn by the cell
    static constexpr u32 BODY_CELL_SIZE = 16; ///< of all the rest

    EntityRegistry();
    ~EntityRegistry();

    u32 register_entity(std::unique_ptr<Entity> entity);

    void unregister_entity(u32 id);

    Entity* find(u32 id) const { return id < by_id_.size() ? by_id_[id] : nullptr; }

    size_t count() const { return entities_.size(); }
    u32 next_entity_id() const { return next_id_; }

    /// Until then the queries look at every entity.
    void init_spatial_grid(u32 map_width, u32 map_height);

    void notify_position_changed(Entity& entity);

    /// An entity was given a position that is no number. True for the first of
    /// its blueprint, which is the one to report.
    bool note_bad_position(const Entity& entity);
    u32 bad_positions() const { return bad_positions_; }

    // The largest body so far. It does not shrink when that body goes.
    void notify_collision_shape_changed(const Entity& entity);
    f32 max_unit_collision_bound() const { return max_unit_collision_bound_; }

    /// Is there a live unit for which `is_it` holds and whose ground (Entity::site_reach)
    /// can touch the rectangle? Asked in no order, and no more once one is found.
    bool any_site_near(f32 x0, f32 z0, f32 x1, f32 z1,
                       const std::function<bool(const Entity&)>& is_it) const;
    void note_site(const Entity& entity);

    /// For vanilla: the same ids in the order in which its grid hands them to a shot (exe
    /// 0x00503d00). Cell after cell on the way; in each, shots and shields before units, and
    /// the unit that came into its cells last first. `cell_changes_` numbers those entries, in
    /// the order of the ids when a tick is over: the same on every machine.
    std::vector<u32> in_grid_order(const std::vector<u32>& ids, const Vector3& from,
                                   const Vector3& to) const;
    /// An entity has moved, or has another shape: is it in other cells now?
    void update_collision_cells(Entity& entity);

    /// What a query looks for. Most look for units, and most of what stands about
    /// is trees and rocks, so the grid keeps the three apart. `Others` is what is
    /// neither a unit nor a prop: projectiles, shields, beams, scripted entities, and
    /// decoys, which are no units but are taken for one: `UnitsAndDecoys`.
    enum class Among : u8 { All, Units, UnitsAndDecoys, Shields, Others, AllButProps };

    /// Every body whose bounds touch the rectangle, props included, as area damage asks for
    /// them (exe 0x00503a20). Large, turned and off-centre bodies are found too.
    std::vector<u32> collect_collision_in_rect(f32 x0, f32 z0, f32 x1, f32 z1,
                                               bool with_going = false) const {
        return bodies_in_rect(x0, z0, x1, z1, Among::All, with_going);
    }
    /// The same for a shot or a beam: units and the rest. Retail keeps the props in a
    /// table of their own (EXE 0x503aab, their flag 0x200 from 0x70076f), and what a shot
    /// meets is looked up in the other two (0x503d00, or by flag 0xd00 at 0x6a434e). It
    /// flies through trees, rocks and wrecks.
    std::vector<u32> collect_shot_obstacles_in_rect(f32 x0, f32 z0, f32 x1, f32 z1) const {
        return bodies_in_rect(x0, z0, x1, z1, Among::AllButProps, false);
    }
    /// The shields alone, for an explosion: also what was destroyed this tick.
    std::vector<u32> collect_shields_in_rect(f32 x0, f32 z0, f32 x1, f32 z1) const {
        return bodies_in_rect(x0, z0, x1, z1, Among::Shields, true);
    }

    /// Distance over the ground.
    std::vector<u32> collect_in_radius(f32 x, f32 z, f32 radius,
                                       Among among = Among::All) const;

    /// The same, but only those of which `wanted` says so, and the entities with their ids.
    struct Found {
        u32 id;
        Entity* e;
    };
    std::vector<Found> find_in_radius(f32 x, f32 z, f32 radius, Among among,
                                      const std::function<bool(const Entity&)>& wanted) const;

    /// Collect entity IDs within an axis-aligned rectangle (2D, ignoring Y).
    /// `with_going`: also what was destroyed this tick and is still there, for scripts.
    std::vector<u32> collect_in_rect(f32 x0, f32 z0, f32 x1, f32 z1,
                                     bool with_going = false) const;
    std::vector<u32> units_in_rect(f32 x0, f32 z0, f32 x1, f32 z1) const;

    /// The live units, by ascending id, whose body can come within `reach` of a point, however
    /// they are turned. Those with no body are left out. The far corner of a turned body as
    /// large as the largest is not found; retail finds it (Moho 0x102f53d0).
    std::vector<Entity*> units_touching(f32 x, f32 z, f32 reach) const {
        return units_touching(x, z, reach, reach);
    }
    /// The same, with another reach for bodies that are a ball.
    std::vector<Entity*> units_touching(f32 x, f32 z, f32 reach, f32 reach_of_balls) const;

    /// Is there one among them for which `is_it` holds? Asked in no order, and no more once one is
    /// found.
    bool any_unit_touching(f32 x, f32 z, f32 reach,
                           const std::function<bool(const Entity&)>& is_it) const;
    /// Is there one for which `is_it` holds among those that units_touching finds round the middle
    /// of a straight way, within half its length and `width`? Whoever cannot touch the way is not
    /// asked about: `is_it` must say no to him.
    bool any_unit_on_way(const Vector3& from, const Vector3& to, f32 width,
                         const std::function<bool(const Entity&)>& is_it) const;

    /// By ascending id, which every machine agrees on; for_each has no such order. A copy, so
    /// the caller may make and destroy entities meanwhile.
    std::vector<u32> ordered_ids() const { return ordered_ids_; }

    /// A copy: scripts called on the way may destroy shields.
    std::vector<u32> ordered_shield_ids() const { return ordered_shield_ids_; }

    /// The entities that carry intel, ascending: units, and the markers scripts
    /// give a radius to.
    std::vector<u32> ordered_intel_ids() const { return ordered_intel_ids_; }
    void note_intel(u32 id);

    /// The live units of one army, ascending. A copy, like ordered_ids().
    std::vector<u32> ordered_unit_ids(i32 army) const;
    /// The same of all armies together, and of none.
    std::vector<u32> ordered_unit_ids() const;

    /// What a tick has to look at (Entity::awake), by ascending id: the first after
    /// `after`, or none. The list may change between two calls; `at` is where the
    /// caller is in it and starts at 0.
    Entity* next_awake(u32 after, size_t& at) const;
    void wake(Entity& entity);
    /// Publish every position, and let what stands still go to sleep.
    void publish_positions();

    /// In no fixed order: use ordered_ids() where the order can change the simulation.
    template <typename F>
    void for_each(F&& fn) const {
        for (const auto& [id, e] : entities_)
            fn(*e);
    }

    size_t unit_count() const { return unit_list_.size(); }

    /// Every unit, and none of the props, projectiles and effects that are most of
    /// what there is. By ascending id. `fn` must not make or remove a unit.
    template <typename F>
    void for_each_unit(F&& fn) const {
        for (size_t i = 0; i < unit_list_.size(); ++i) fn(*unit_list_[i]);
    }

    /// Likewise what is neither a unit nor a prop, see Among::Others.
    template <typename F>
    void for_each_other(F&& fn) const {
        for (size_t i = 0; i < other_list_.size(); ++i) fn(*other_list_[i]);
    }

    /// The trees, rocks and wrecks by the cell, for whoever draws them. Before there is a grid
    /// they are all in one cell, which has no box.
    size_t prop_cells() const { return grid_initialized_ ? grid_cells_.size() : 1; }
    /// The box holds their positions.
    struct PropBox {
        f32 lo[3], hi[3];
    };
    PropBox prop_box(size_t cell) const;
    template <typename F>
    void for_each_prop(size_t cell, F&& fn) const {
        if (!grid_initialized_) {
            for_each([&](const Entity& e) { if (is_a_prop(e)) fn(e); });
            return;
        }
        for (const auto& entry : grid_cells_[cell].props) fn(*entry.e);
    }

    /// Goes on with each change to how a prop is drawn, and with each that comes or goes. So who
    /// remembers it knows which cells to look at again, and which props in them (Entity::look).
    u64 prop_clock() const { return prop_clock_; }
    u64 props_changed(size_t cell) const { return grid_initialized_ ? cell_changed_[cell] : prop_clock_; }
    void note_look(Entity& prop);

    u32 grid_width() const { return props_in_.width; }
    u32 grid_height() const { return props_in_.height; }
    bool grid_initialized() const { return grid_initialized_; }

    /// For those who only have the registry, to compare with last_update_tick().
    u32 current_tick() const { return current_tick_; }
    void set_current_tick(u32 t) { current_tick_ = t; }

    /// The random numbers of the simulation. Without a SimState the registry has its own.
    void set_sim_random(SimRandom* r) { sim_random_ = r ? r : &default_random_; }
    SimRandom& sim_random() { return *sim_random_; }

    /// Called for each entity right before it is erased, however that comes about. Not when the
    /// registry itself goes.
    void set_on_unregister(std::function<void(Entity&)> cb) {
        on_unregister_ = std::move(cb);
    }

    /// The ids of all that was destroyed since the last call, some of them twice.
    std::vector<u32> take_gone() { return std::exchange(gone_, {}); }
    void note_gone(u32 id) { gone_.push_back(id); }

    /// Frees what was unregistered since the last call. At the end of a tick, because an entity
    /// may be unregistered from inside its own update().
    void flush_destroyed();

private:
    f32 max_unit_collision_bound_ = 0;
    f32 max_collision_bound_ = 0; ///< without the props
    f32 max_prop_bound_ = 0;
    f32 max_site_reach_ = 0;
    u64 cell_changes_ = 0; ///< a clock: every entry into other cells is a step
    std::unordered_map<u32, std::unique_ptr<Entity>> entities_;
    /// By id, for find().
    std::vector<Entity*> by_id_;
    std::vector<std::unique_ptr<Entity>> pending_destroy_;
    std::vector<u32> gone_;
    u32 next_id_ = 1;

    /// Kept ascending. Ids only grow, so a new one is appended.
    std::vector<u32> ordered_ids_;
    std::vector<u32> ordered_shield_ids_;
    /// The shields that reach further than anything else there is, ascending. A shield
    /// not in it is within max_collision_bound_, which never shrinks; one that is no
    /// dome any more stays in it until it goes.
    std::vector<u32> dome_ids_;
    bool is_dome(const Entity& e) const;
    std::vector<u32> ordered_intel_ids_;

    /// By army, each list ascending.
    std::vector<std::vector<u32>> ordered_unit_ids_by_army_;
    /// All units, and all that is neither unit nor prop, by ascending id. An entity
    /// leaves its list before it is marked destroyed, like its grid cell.
    std::vector<Entity*> unit_list_, other_list_;
    std::vector<Entity*> awake_list_; ///< Likewise, whatever is awake.

    u32 bad_positions_ = 0;
    std::unordered_set<std::string> bad_position_blueprints_;

    SimRandom default_random_;
    SimRandom* sim_random_ = &default_random_;

    std::function<void(Entity&)> on_unregister_;

    // What a query asks of everything near by stands here, so that it only looks at the entities
    // that it is about; to look at one costs more than all the rest. An entity leaves its cell
    // before it is freed.
    struct GridEntry {
        Entity* e;
        u32 id : 31;
        u32 ball : 1; // the shape of its body
        f32 x, z;     // position()
        f32 reach; // collision_reach(), or below 0 without a body
    };
    bool grid_initialized_ = false;
    u32 current_tick_ = 0;
    enum Kind : u8 { kUnit, kDecoy, kShield, kOther, kProp };
    static Kind kind_of(const Entity& e);
    static bool in(Among among, Kind kind);
    struct GridCell {
        std::vector<GridEntry> props;
        f32 prop_lo = std::numeric_limits<f32>::max(), prop_hi = -prop_lo;
    };
    using BodyCell = std::array<std::vector<GridEntry>, kProp>; // by kind
    static bool is_a_prop(const Entity& e) { return kind_of(e) == kProp; }
    void note_prop_height(const Entity& prop, i32 cx, i32 cz);
    /// Cells of one size over the map. What is beyond it is in those at its edge.
    struct Raster {
        u32 size, width = 1, height = 1;
        void cover(u32 map_width, u32 map_height);
        size_t cells() const { return static_cast<size_t>(width) * height; }
        void cell_at(f32 wx, f32 wz, i32& cx, i32& cz) const;
        size_t index(i32 cx, i32 cz) const {
            return static_cast<size_t>(cz) * width + static_cast<size_t>(cx);
        }
    };
    Raster props_in_{CELL_SIZE}, bodies_in_{BODY_CELL_SIZE};
    const Raster& raster_of(Kind kind) const { return kind == kProp ? props_in_ : bodies_in_; }
    std::vector<GridCell> grid_cells_;
    std::vector<BodyCell> body_cells_;
    /// How many are in each of them, for whoever asks about half the map: most are empty.
    std::vector<u32> bodies_in_cell_;
    std::vector<GridEntry>& entries_in(Kind kind, i32 cx, i32 cz) {
        const size_t at = raster_of(kind).index(cx, cz);
        return kind == kProp ? grid_cells_[at].props : body_cells_[at][kind];
    }
    u64 prop_clock_ = 0;
    std::vector<u64> cell_changed_; ///< by cell; apart, because all of them are looked through

    void grid_insert(Entity& e);
    void grid_remove(const Entity& e);
    static GridEntry entry_of(Entity& e);
    GridEntry& entry_in_grid(const Entity& e);
    /// For units_touching, by what stands in the entry.
    bool can_touch(const GridEntry& at, f32 x, f32 z, f32 reach) const {
        constexpr f32 kCorner = 1.4143f;
        const f32 dx = at.x - x, dz = at.z - z;
        const f32 most = std::min(reach + kCorner * at.reach, reach + max_unit_collision_bound_);
        return at.reach >= 0 && dx * dx + dz * dz <= most * most;
    }
    /// The live entities of these kinds in the cells the rectangle touches, or all of them where
    /// there is no grid: those of whose entry `ask` says so, and only they are looked at.
    template <typename Ask, typename F>
    void visit_near(f32 x0, f32 z0, f32 x1, f32 z1, Among among, Ask&& ask, F&& fn,
                    bool with_going = false) const;
    std::vector<u32> rect_query(f32 x0, f32 z0, f32 x1, f32 z1, Among among,
                                bool with_going = false) const;
    std::vector<u32> bodies_in_rect(f32 x0, f32 z0, f32 x1, f32 z1, Among among,
                                    bool with_going) const;
};

} // namespace osc::sim
