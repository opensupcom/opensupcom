#include "sim/entity_registry.hpp"

#include <algorithm>
#include "sim/entity.hpp"
#include "sim/aa_stats.hpp"
#include "sim/combat_tally.hpp"
#include "sim/projectile.hpp"
#include "sim/surface_contact.hpp"
#include "sim/unit.hpp"

#include <cmath>
#include <tuple>
#include <spdlog/spdlog.h>

namespace osc::sim {

EntityRegistry::EntityRegistry() = default;
EntityRegistry::~EntityRegistry() = default;

EntityRegistry::Kind EntityRegistry::kind_of(const Entity& e) {
    return e.is_unit()     ? kUnit
           : e.is_prop()   ? kProp
           : e.is_shield() ? kShield
           : e.is_decoy()  ? kDecoy
                           : kOther;
}

bool EntityRegistry::in(Among among, Kind kind) {
    switch (among) {
    case Among::All: return true;
    case Among::Units: return kind == kUnit;
    case Among::UnitsAndDecoys: return kind == kUnit || kind == kDecoy;
    case Among::Shields: return kind == kShield;
    case Among::Others: return kind != kUnit && kind != kProp;
    case Among::AllButProps: return kind != kProp;
    }
    return true;
}

namespace {
/// Entity::collision_reach, or below 0 for what has no body.
f32 body_reach(const Entity& e) {
    return e.collision_shape().type == CollisionShapeType::NONE ? -1.0f : e.collision_reach();
}

bool is_ball(const Entity& e) { return e.collision_shape().type == CollisionShapeType::SPHERE; }

/// Where `id` is or belongs in a list by ascending id.
auto place_in(std::vector<Entity*>& list, u32 id) {
    return std::lower_bound(list.begin(), list.end(), id,
                            [](const Entity* e, u32 want) { return e->entity_id() < want; });
}
} // namespace

bool EntityRegistry::is_dome(const Entity& e) const {
    return e.is_shield() && e.collision_reach() > max_collision_bound_;
}

void EntityRegistry::notify_collision_shape_changed(const Entity& entity) {
    if (grid_initialized_ && entity.grid_cell_x() >= 0) {
        auto& entry = entry_in_grid(entity);
        entry.reach = body_reach(entity);
        entry.ball = is_ball(entity);
    }
    const auto& s = entity.collision_shape();
    if (s.type == CollisionShapeType::NONE) return;
    // A dome is many times larger than anything else and would widen every query for
    // the rest of the game. There are few: bodies_in_rect asks each. The
    // shield of a single unit is no larger than some unit is, and there can be hundreds:
    // those are found in the grid like the units.
    if (entity.is_prop()) {
        max_prop_bound_ = std::max(max_prop_bound_, entity.collision_reach());
    } else if (!entity.is_shield()) {
        max_collision_bound_ = std::max(max_collision_bound_, entity.collision_reach());
    } else if (is_dome(entity)) {
        const u32 id = entity.entity_id();
        const auto at = std::lower_bound(dome_ids_.begin(), dome_ids_.end(), id);
        if (at == dome_ids_.end() || *at != id) dome_ids_.insert(at, id);
    }
    if (entity.is_unit()) {
        const f32 offset = std::sqrt(s.cx*s.cx + s.cy*s.cy + s.cz*s.cz);
        const f32 radius = s.type == CollisionShapeType::SPHERE ? s.sx :
            std::sqrt(s.sx*s.sx + s.sy*s.sy + s.sz*s.sz);
        max_unit_collision_bound_ = std::max(max_unit_collision_bound_, offset + radius);
    }
}

std::vector<u32> EntityRegistry::bodies_in_rect(
        f32 x0, f32 z0, f32 x1, f32 z1, Among among, bool with_going) const {
    if (x0 > x1) std::swap(x0, x1);
    if (z0 > z1) std::swap(z0, z1);
    // Bodies in cells along the way (retail 0x00722e30). Our grid knows only origins, so the
    // rectangle grows by the largest body there is, and the hits are then checked one by one. A
    // body that has shrunk only costs time.
    std::vector<u32> ids;
    const auto near = [&](const GridEntry& at) { // most are out of reach already
        return at.reach >= 0 && at.x + at.reach >= x0 && at.x - at.reach <= x1 &&
               at.z + at.reach >= z0 && at.z - at.reach <= z1;
    };
    const auto consider = [&](u32 id, const Entity& e) {
        const auto b = entity_collision_bounds(e);
        if (b.centre.x+b.half.x < x0 || b.centre.x-b.half.x > x1 ||
            b.centre.z+b.half.z < z0 || b.centre.z-b.half.z > z1)
            return;
        ids.push_back(id);
    };
    const f32 most = among == Among::All ? std::max(max_collision_bound_, max_prop_bound_)
                                         : max_collision_bound_;
    visit_near(x0-most, z0-most, x1+most, z1+most, among,
               near, [&](const GridEntry& at) {
                   if (!is_dome(*at.e)) consider(at.id, *at.e);
               }, with_going);
    for (u32 id : dome_ids_) // or was one: it shrank, or something larger came
        if (Entity* e = find(id); e && is_dome(*e) && (with_going || !e->destroyed()) &&
                                  near(entry_of(*e)))
            consider(id, *e);
    std::sort(ids.begin(), ids.end());
    return ids;
}

namespace {

constexpr f32 GRID_CELL = 4.0f; // EXE 0x503d26, 0x5036e0

/// The cells under a body: under all that it reaches in x and z (0x5036e0). A unit
/// with a box is in those of its skirt, if that is wider (0x6b1fe0).
Entity::GridCells cells_under(const Entity& e) {
    f32 x0, z0, x1, z1;
    if (e.collision_shape().type == CollisionShapeType::BOX) {
        auto box = world_collision_box(e);
        if (e.is_unit()) {
            const auto& unit = static_cast<const Unit&>(e);
            const Vector3 size = unit.blueprint_size();
            if (size.x > 0) // every blueprint says one
                box.extent[0] = .5f * std::max(size.x, std::abs(unit.skirt_offset_x()) +
                                                           unit.skirt_size_x());
            if (size.z > 0)
                box.extent[2] = .5f * std::max(size.z, std::abs(unit.skirt_offset_z()) +
                                                           unit.skirt_size_z());
        }
        f32 across = 0, down = 0;
        for (int i = 0; i < 3; ++i) {
            across += std::abs(box.axis[i].x) * box.extent[i];
            down += std::abs(box.axis[i].z) * box.extent[i];
        }
        x0 = box.center.x - across, x1 = box.center.x + across;
        z0 = box.center.z - down, z1 = box.center.z + down;
    } else {
        const auto b = entity_collision_bounds(e);
        x0 = b.centre.x - b.half.x, x1 = b.centre.x + b.half.x;
        z0 = b.centre.z - b.half.z, z1 = b.centre.z + b.half.z;
    }
    const auto first = [](f32 at) {
        return std::clamp(static_cast<i32>(std::floor(at / GRID_CELL)), 0, 0xffff);
    };
    const auto count = [](f32 end, i32 from) {
        return std::clamp(static_cast<i32>(std::ceil(end / GRID_CELL)) - from, 0, 0xffff - from);
    };
    const i32 x = first(x0), z = first(z0);
    return {x, z, count(x1, x), count(z1, z)};
}

} // namespace

void EntityRegistry::update_collision_cells(Entity& entity) {
    if (!shots_ask_the_grid() || entity.is_prop()) return; // nobody wants to know
    const auto cells = entity_has_collision_volume(entity) ? cells_under(entity)
                                                           : Entity::GridCells{};
    if (cells != entity.collision_cells()) entity.set_collision_cells(cells, ++cell_changes_);
}

std::vector<u32> EntityRegistry::in_grid_order(const std::vector<u32>& ids,
                                               const Vector3& from,
                                               const Vector3& to) const {
    struct Met {
        u32 id;
        u32 step;     ///< how many cells later
        bool unit;
        u64 since;
    };
    std::vector<Met> met;
    std::vector<const Entity*> left;
    for (const u32 id : ids)
        if (const Entity* e = find(id)) left.push_back(e);

    // The way as if it went to larger numbers in both (EXE 0x40d860).
    f32 x0 = from.x / GRID_CELL, x1 = to.x / GRID_CELL;
    f32 z0 = from.z / GRID_CELL, z1 = to.z / GRID_CELL;
    const bool back_x = x1 < x0, back_z = z1 < z0;
    if (back_x) x0 = -x0, x1 = -x1;
    if (back_z) z0 = -z0, z1 = -z1;
    const f32 dx = x1 - x0, dz = z1 - z0;
    i32 x = static_cast<i32>(std::floor(x0)), z = static_cast<i32>(std::floor(z0));
    for (u32 step = 0; !left.empty() && static_cast<f32>(x) <= x1 && static_cast<f32>(z) <= z1;
         ++step) {
        const i32 cx = back_x ? ~x : x, cz = back_z ? ~z : z;
        std::erase_if(left, [&](const Entity* e) {
            if (!e->collision_cells().hold(cx, cz)) return false;
            met.push_back({e->entity_id(), step, e->is_unit(), e->in_cells_since()});
            return true;
        });
        // The nearer edge first (0x503e7c..0x503eaf).
        if ((static_cast<f32>(z + 1) - z1) * dx > (static_cast<f32>(x + 1) - x1) * dz) ++x;
        else ++z;
    }
    std::sort(met.begin(), met.end(), [](const Met& a, const Met& b) {
        return std::tuple(a.step, a.unit, b.since) < std::tuple(b.step, b.unit, a.since);
    });
    std::vector<u32> order;
    order.reserve(met.size());
    for (const Met& m : met) order.push_back(m.id);
    return order;
}

u32 EntityRegistry::register_entity(std::unique_ptr<Entity> entity) {
    u32 id = next_id_++;
    entity->set_entity_id(id);
    entity->set_registry(this);
    // The published positions start where it is made, before any job reads them.
    entity->snap_sim_position();
    if (by_id_.size() <= id) by_id_.resize(id + 1);
    by_id_[id] = entity.get();
    entities_[id] = std::move(entity);

    // Ids only grow, so this nearly always appends; the check is for a caller that rewinds
    // next_id_.
    if (ordered_ids_.empty() || ordered_ids_.back() < id)
        ordered_ids_.push_back(id);
    else
        ordered_ids_.insert(
            std::lower_bound(ordered_ids_.begin(), ordered_ids_.end(), id), id);

    Entity* registered = entities_[id].get();
    notify_collision_shape_changed(*registered);
    note_site(*registered);
    update_collision_cells(*registered);
    if (registered->is_shield())
        ordered_shield_ids_.insert(std::lower_bound(ordered_shield_ids_.begin(),
                                                   ordered_shield_ids_.end(), id), id);
    if (!registered->intel_states().empty()) note_intel(id);
    registered->set_awake(true);
    awake_list_.insert(place_in(awake_list_, id), registered);
    if (const Kind kind = kind_of(*registered); kind != kProp) {
        auto& list = kind == kUnit ? unit_list_ : other_list_;
        list.insert(place_in(list, id), registered);
    } else {
        registered->watch_look(true);
        note_look(*registered);
    }
    if (registered->is_unit() && registered->army() >= 0) {
        const auto army = static_cast<std::size_t>(registered->army());
        if (ordered_unit_ids_by_army_.size() <= army)
            ordered_unit_ids_by_army_.resize(army + 1);
        auto& army_ids = ordered_unit_ids_by_army_[army];
        if (army_ids.empty() || army_ids.back() < id)
            army_ids.push_back(id);
        else
            army_ids.insert(
                std::lower_bound(army_ids.begin(), army_ids.end(), id), id);
    }

    if (grid_initialized_) grid_insert(*registered);

    return id;
}

void EntityRegistry::note_intel(u32 id) {
    const auto at = std::lower_bound(ordered_intel_ids_.begin(),
                                     ordered_intel_ids_.end(), id);
    if (at == ordered_intel_ids_.end() || *at != id)
        ordered_intel_ids_.insert(at, id);
}

void EntityRegistry::unregister_entity(u32 id) {
    auto it = entities_.find(id);
    if (it != entities_.end()) {
        AaStats::instance().observe_target_removal(id, current_tick_);
        if (CombatTally::on()) CombatTally::instance().gone(id);
        // On every way out, so that sound loops and the like never stay behind.
        if (on_unregister_) on_unregister_(*it->second);
        if (grid_initialized_ && it->second->grid_cell_x() >= 0) grid_remove(*it->second);
        if (it->second->awake()) {
            const auto at = place_in(awake_list_, id);
            if (at != awake_list_.end() && *at == it->second.get()) awake_list_.erase(at);
        }
        if (const Kind kind = kind_of(*it->second); kind != kProp) {
            auto& list = kind == kUnit ? unit_list_ : other_list_;
            const auto at = place_in(list, id);
            if (at != list.end() && *at == it->second.get()) list.erase(at);
        } else {
            ++prop_clock_;
        }
        if (!it->second->destroyed()) note_gone(id);
        it->second->set_registry(nullptr);
        // The object is freed in flush_destroyed(): the caller may be its own update().
        it->second->mark_destroyed();
        it->second->mark_gone();

        if (it->second->is_unit() && it->second->army() >= 0) {
            const auto army = static_cast<std::size_t>(it->second->army());
            if (army < ordered_unit_ids_by_army_.size()) {
                auto& army_ids = ordered_unit_ids_by_army_[army];
                auto uit = std::lower_bound(army_ids.begin(), army_ids.end(), id);
                if (uit != army_ids.end() && *uit == id) army_ids.erase(uit);
            }
        }

        if (it->second->is_shield()) {
            auto sit = std::lower_bound(ordered_shield_ids_.begin(), ordered_shield_ids_.end(), id);
            if (sit != ordered_shield_ids_.end() && *sit == id) ordered_shield_ids_.erase(sit);
            const auto dome = std::lower_bound(dome_ids_.begin(), dome_ids_.end(), id);
            if (dome != dome_ids_.end() && *dome == id) dome_ids_.erase(dome);
        }
        const auto carrier = std::lower_bound(ordered_intel_ids_.begin(),
                                              ordered_intel_ids_.end(), id);
        if (carrier != ordered_intel_ids_.end() && *carrier == id)
            ordered_intel_ids_.erase(carrier);
        pending_destroy_.push_back(std::move(it->second));
        entities_.erase(it);
        by_id_[id] = nullptr;

        auto oit = std::lower_bound(ordered_ids_.begin(), ordered_ids_.end(), id);
        if (oit != ordered_ids_.end() && *oit == id) ordered_ids_.erase(oit);
    }
}

std::vector<u32> EntityRegistry::ordered_unit_ids(i32 army) const {
    if (army < 0) return {};
    const auto index = static_cast<std::size_t>(army);
    if (index >= ordered_unit_ids_by_army_.size()) return {};
    return ordered_unit_ids_by_army_[index];
}

std::vector<u32> EntityRegistry::ordered_unit_ids() const {
    std::vector<u32> ids;
    ids.reserve(unit_list_.size());
    for (const Entity* e : unit_list_) ids.push_back(e->entity_id());
    return ids;
}

Entity* EntityRegistry::next_awake(u32 after, size_t& at) const {
    // Where it was left, unless something before it has come or gone.
    const auto id_at = [&](size_t i) { return awake_list_[i]->entity_id(); };
    if (at > awake_list_.size() || (at > 0 && id_at(at - 1) != after) ||
        (at == 0 && after != 0))
        at = static_cast<size_t>(
            std::upper_bound(awake_list_.begin(), awake_list_.end(), after,
                             [](u32 id, const Entity* e) { return id < e->entity_id(); }) -
            awake_list_.begin());
    return at < awake_list_.size() ? awake_list_[at++] : nullptr;
}

void EntityRegistry::wake(Entity& entity) {
    if (entity.awake()) return;
    entity.set_awake(true);
    awake_list_.insert(place_in(awake_list_, entity.entity_id()), &entity);
}

void EntityRegistry::publish_positions() {
    std::erase_if(awake_list_, [](Entity* e) {
        if (e->destroyed()) return false;
        e->publish_sim_position();
        if (!e->at_rest()) return false;
        e->set_awake(false);
        return true;
    });
}

void EntityRegistry::flush_destroyed() {
    pending_destroy_.clear();
}

void EntityRegistry::init_spatial_grid(u32 map_width, u32 map_height) {
    for (const auto& [id, e] : entities_)
        e->set_grid_cell(-1, -1);
    props_in_.cover(map_width, map_height);
    bodies_in_.cover(map_width, map_height);
    grid_cells_.clear();
    grid_cells_.resize(props_in_.cells());
    body_cells_.clear();
    body_cells_.resize(bodies_in_.cells());
    bodies_in_cell_.assign(bodies_in_.cells(), 0);
    cell_changed_.assign(grid_cells_.size(), ++prop_clock_);
    grid_initialized_ = true;

    // Those that were made before the grid.
    for (const auto& [id, e] : entities_) grid_insert(*e);

    spdlog::info("Spatial hash grid: {}x{} cells (cell_size={}u, {} entities indexed)",
                 props_in_.width, props_in_.height, CELL_SIZE, entities_.size());
}

void EntityRegistry::Raster::cover(u32 map_width, u32 map_height) {
    width = std::max(1u, (map_width + size - 1) / size);
    height = std::max(1u, (map_height + size - 1) / size);
}

void EntityRegistry::Raster::cell_at(f32 wx, f32 wz, i32& cx, i32& cz) const {
    const auto cell = [this](f32 at, u32 count) {
        return static_cast<i32>(std::clamp(std::floor(at / static_cast<f32>(size)), 0.0f,
                                           static_cast<f32>(count - 1)));
    };
    cx = cell(wx, width);
    cz = cell(wz, height);
}

EntityRegistry::GridEntry EntityRegistry::entry_of(Entity& e) {
    return {&e, e.entity_id(), is_ball(e), e.position().x, e.position().z, body_reach(e)};
}

EntityRegistry::GridEntry& EntityRegistry::entry_in_grid(const Entity& e) {
    return entries_in(kind_of(e), e.grid_cell_x(), e.grid_cell_z())[e.grid_slot()];
}

void EntityRegistry::grid_insert(Entity& e) {
    const Kind kind = kind_of(e);
    i32 cx, cz;
    raster_of(kind).cell_at(e.position().x, e.position().z, cx, cz);
    auto& entries = entries_in(kind, cx, cz);
    e.set_grid_cell(cx, cz);
    e.set_grid_slot(static_cast<u32>(entries.size()));
    entries.push_back(entry_of(e));
    if (kind != kProp) {
        ++bodies_in_cell_[bodies_in_.index(cx, cz)];
        return;
    }
    note_prop_height(e, cx, cz);
    cell_changed_[props_in_.index(cx, cz)] = ++prop_clock_;
}

void EntityRegistry::note_look(Entity& prop) {
    prop.set_look(++prop_clock_);
    if (grid_initialized_ && prop.grid_cell_x() >= 0)
        cell_changed_[props_in_.index(prop.grid_cell_x(), prop.grid_cell_z())] = prop_clock_;
}

void EntityRegistry::note_prop_height(const Entity& prop, i32 cx, i32 cz) {
    GridCell& cell = grid_cells_[props_in_.index(cx, cz)];
    cell.prop_lo = std::min(cell.prop_lo, prop.position().y);
    cell.prop_hi = std::max(cell.prop_hi, prop.position().y);
}

EntityRegistry::PropBox EntityRegistry::prop_box(size_t index) const {
    const GridCell& cell = grid_cells_[index];
    const u32 cx = static_cast<u32>(index % props_in_.width),
              cz = static_cast<u32>(index / props_in_.width);
    // What is beyond the map is in the cells at its edge.
    constexpr f32 kSize = static_cast<f32>(CELL_SIZE), kBeyond = 1000.0f;
    return {{cx == 0 ? -kBeyond : static_cast<f32>(cx) * kSize, cell.prop_lo,
             cz == 0 ? -kBeyond : static_cast<f32>(cz) * kSize},
            {static_cast<f32>(cx + 1) * kSize + (cx + 1 == props_in_.width ? kBeyond : 0.0f),
             cell.prop_hi,
             static_cast<f32>(cz + 1) * kSize + (cz + 1 == props_in_.height ? kBeyond : 0.0f)}};
}

void EntityRegistry::grid_remove(const Entity& e) {
    const Kind kind = kind_of(e);
    const i32 cx = e.grid_cell_x(), cz = e.grid_cell_z();
    if (kind == kProp) cell_changed_[props_in_.index(cx, cz)] = ++prop_clock_;
    else --bodies_in_cell_[bodies_in_.index(cx, cz)];
    auto& cell = entries_in(kind, cx, cz);
    // The last one takes its place.
    cell[e.grid_slot()] = cell.back();
    cell.back().e->set_grid_slot(e.grid_slot());
    cell.pop_back();
}

bool EntityRegistry::note_bad_position(const Entity& entity) {
    ++bad_positions_;
    return bad_position_blueprints_.insert(entity.blueprint_id()).second;
}

void EntityRegistry::notify_position_changed(Entity& entity) {
    if (!grid_initialized_) return;

    const Kind kind = kind_of(entity);
    i32 cx, cz;
    raster_of(kind).cell_at(entity.position().x, entity.position().z, cx, cz);
    if (entity.grid_cell_x() == cx && entity.grid_cell_z() == cz) {
        auto& entry = entries_in(kind, cx, cz)[entity.grid_slot()];
        entry.x = entity.position().x;
        entry.z = entity.position().z;
        if (kind == kProp) note_prop_height(entity, cx, cz);
        return;
    }
    if (entity.grid_cell_x() >= 0) grid_remove(entity);
    grid_insert(entity);
}

namespace {

/// A query answers by ascending id, whatever the grid or the map holds, so every machine gets
/// the same order. A caller that wants the nearest first sorts by distance itself.
void sort_canonical(std::vector<u32>& ids) {
    std::sort(ids.begin(), ids.end());
}

} // namespace

template <typename Ask, typename F>
void EntityRegistry::visit_near(f32 x0, f32 z0, f32 x1, f32 z1, Among among, Ask&& ask, F&& fn,
                                bool with_going) const {
    if (!grid_initialized_) {
        for (const auto& [id, e] : entities_)
            if ((with_going || !e->destroyed()) && in(among, kind_of(*e)))
                if (const GridEntry entry = entry_of(*e); ask(entry)) fn(entry);
        return;
    }
    const auto visit = [&](const std::vector<GridEntry>& entries) {
        for (const auto& entry : entries)
            if (ask(entry) && (with_going || !entry.e->destroyed())) fn(entry);
    };
    const auto each_cell = [&](const Raster& raster, auto&& at) {
        i32 x_first, z_first, x_last, z_last;
        raster.cell_at(x0, z0, x_first, z_first);
        raster.cell_at(x1, z1, x_last, z_last);
        for (i32 cz = z_first; cz <= z_last; ++cz)
            for (i32 cx = x_first; cx <= x_last; ++cx) at(raster.index(cx, cz));
    };
    each_cell(bodies_in_, [&](size_t cell) {
        if (bodies_in_cell_[cell] == 0) return;
        for (const Kind kind : {kUnit, kDecoy, kShield, kOther})
            if (in(among, kind)) visit(body_cells_[cell][kind]);
    });
    if (in(among, kProp)) each_cell(props_in_, [&](size_t cell) { visit(grid_cells_[cell].props); });
}

std::vector<u32> EntityRegistry::collect_in_radius(f32 x, f32 z, f32 radius,
                                                   Among among) const {
    std::vector<u32> result;
    const f32 r2 = radius * radius;
    visit_near(x - radius, z - radius, x + radius, z + radius, among,
               [&](const GridEntry& at) {
                   const f32 dx = at.x - x, dz = at.z - z;
                   return dx * dx + dz * dz <= r2;
               },
               [&](const GridEntry& at) { result.push_back(at.id); });
    sort_canonical(result);
    return result;
}

std::vector<EntityRegistry::Found> EntityRegistry::find_in_radius(
        f32 x, f32 z, f32 radius, Among among,
        const std::function<bool(const Entity&)>& wanted) const {
    std::vector<Found> result;
    const f32 r2 = radius * radius;
    visit_near(x - radius, z - radius, x + radius, z + radius, among,
               [&](const GridEntry& at) {
                   const f32 dx = at.x - x, dz = at.z - z;
                   return dx * dx + dz * dz <= r2;
               },
               [&](const GridEntry& at) {
                   if (wanted(*at.e)) result.push_back({at.id, at.e});
               });
    std::sort(result.begin(), result.end(), [](const Found& a, const Found& b) { return a.id < b.id; });
    return result;
}

std::vector<u32> EntityRegistry::rect_query(f32 x0, f32 z0, f32 x1, f32 z1,
                                            Among among, bool with_going) const {
    std::vector<u32> result;
    if (x0 > x1) std::swap(x0, x1);
    if (z0 > z1) std::swap(z0, z1);
    visit_near(x0, z0, x1, z1, among,
               [&](const GridEntry& at) {
                   return at.x >= x0 && at.x <= x1 && at.z >= z0 && at.z <= z1;
               },
               [&](const GridEntry& at) { result.push_back(at.id); }, with_going);
    sort_canonical(result);
    return result;
}

std::vector<u32> EntityRegistry::collect_in_rect(f32 x0, f32 z0, f32 x1, f32 z1,
                                                 bool with_going) const {
    return rect_query(x0, z0, x1, z1, Among::All, with_going);
}

void EntityRegistry::note_site(const Entity& entity) {
    max_site_reach_ = std::max(max_site_reach_, entity.site_reach());
}

bool EntityRegistry::any_site_near(f32 x0, f32 z0, f32 x1, f32 z1,
                                   const std::function<bool(const Entity&)>& is_it) const {
    bool found = false;
    visit_near(x0 - max_site_reach_, z0 - max_site_reach_, x1 + max_site_reach_,
               z1 + max_site_reach_, Among::Units, [&](const GridEntry&) { return !found; },
               [&](const GridEntry& at) {
                   const f32 reach = at.e->site_reach();
                   found = at.x + reach >= x0 && at.x - reach <= x1 && at.z + reach >= z0 &&
                           at.z - reach <= z1 && is_it(*at.e);
               });
    return found;
}

std::vector<Entity*> EntityRegistry::units_touching(f32 x, f32 z, f32 reach,
                                                    f32 reach_of_balls) const {
    std::vector<Entity*> result;
    const f32 most = std::max(reach, reach_of_balls) + max_unit_collision_bound_;
    visit_near(x - most, z - most, x + most, z + most, Among::Units,
               [&](const GridEntry& at) {
                   return can_touch(at, x, z, at.ball ? reach_of_balls : reach);
               },
               [&](const GridEntry& at) { result.push_back(at.e); });
    std::sort(result.begin(), result.end(), [](const Entity* a, const Entity* b) {
        return a->entity_id() < b->entity_id();
    });
    return result;
}

bool EntityRegistry::any_unit_touching(f32 x, f32 z, f32 reach,
                                       const std::function<bool(const Entity&)>& is_it) const {
    bool found = false;
    const f32 most = reach + max_unit_collision_bound_;
    visit_near(x - most, z - most, x + most, z + most, Among::Units,
               [&](const GridEntry& at) { return !found && can_touch(at, x, z, reach); },
               [&](const GridEntry& at) { found = is_it(*at.e); });
    return found;
}

bool EntityRegistry::any_unit_on_way(const Vector3& from, const Vector3& to, f32 width,
                                     const std::function<bool(const Entity&)>& is_it) const {
    const f32 dx = to.x - from.x, dz = to.z - from.z;
    const f32 length = std::sqrt(dx * dx + dz * dz);
    if (length <= 0) return false;
    const f32 ax = dx / length, az = dz / length, half = length * .5f;
    const f32 mx = (from.x + to.x) * .5f, mz = (from.z + to.z) * .5f;
    constexpr f32 kSpare = 1.0f; // far more than all rounding here
    const auto on_way = [&](const GridEntry& at) {
        const f32 x = at.x - mx, z = at.z - mz, far = at.reach + kSpare;
        return std::abs(x * az - z * ax) <= width + far && std::abs(x * ax + z * az) <= half + far &&
               can_touch(at, mx, mz, half + width) && !at.e->destroyed() && is_it(*at.e);
    };
    if (!grid_initialized_) {
        return std::any_of(unit_list_.begin(), unit_list_.end(),
                           [&](Entity* e) { return on_way(entry_of(*e)); });
    }
    // Row after row, the cells that the way passes within `aside`.
    const f32 aside = width + max_unit_collision_bound_ + 2 * kSpare;
    const auto side = static_cast<f32>(bodies_in_.size);
    i32 x_first, z_first, x_last, z_last;
    bodies_in_.cell_at(0, std::min(from.z, to.z) - aside, x_first, z_first);
    bodies_in_.cell_at(0, std::max(from.z, to.z) + aside, x_last, z_last);
    for (i32 cz = z_first; cz <= z_last; ++cz) {
        // The part of it that is no further than that from this row; the rows at the edge of the
        // map go on for ever.
        f32 t0 = 0, t1 = 1;
        if (dz != 0) {
            const f32 low = (static_cast<f32>(cz) * side - aside - from.z) / dz,
                      high = (static_cast<f32>(cz + 1) * side + aside - from.z) / dz;
            if (cz > 0) (dz > 0 ? t0 : t1) = std::clamp(low, 0.0f, 1.0f);
            if (cz + 1 < static_cast<i32>(bodies_in_.height))
                (dz > 0 ? t1 : t0) = std::clamp(high, 0.0f, 1.0f);
        }
        const f32 x0 = from.x + dx * t0, x1 = from.x + dx * t1;
        i32 row;
        bodies_in_.cell_at(std::min(x0, x1) - aside, 0, x_first, row);
        bodies_in_.cell_at(std::max(x0, x1) + aside, 0, x_last, row);
        for (i32 cx = x_first; cx <= x_last; ++cx) {
            const auto& units = body_cells_[bodies_in_.index(cx, cz)][kUnit];
            if (std::any_of(units.begin(), units.end(), on_way)) return true;
        }
    }
    return false;
}

std::vector<u32> EntityRegistry::units_in_rect(f32 x0, f32 z0, f32 x1, f32 z1) const {
    return rect_query(x0, z0, x1, z1, Among::Units);
}

} // namespace osc::sim
