#include "sim/sim_state.hpp"
#include "sim/order_rules.hpp"

#include "sim/intel_probe.hpp"
#include <cstdlib>
#include "sim/anim_cache.hpp"
#include "sim/blueprint_bool.hpp"
#include "sim/bone_cache.hpp"
#include "core/game_profile.hpp"
#include "core/profiler.hpp"
#include "core/game_profile.hpp"
#include "core/maths.h"
#include "map/pathfinder.hpp"
#include "map/pathfinding_grid.hpp"
#include "map/terrain.hpp"
#include "map/visibility_grid.hpp"
// Units are handed over by the same primitive as ChangeUnitArmy; cloning one needs its script
// object, so it is in the Lua layer.
#include "lua/sim_bindings.hpp"
#include "lua/moho_bindings.hpp"
#include "lua/weak_tables.hpp"
#include "sim/entity.hpp"
#include "sim/formation_instance.hpp"
#include "sim/collision_beam.hpp"
#include "sim/decoy.hpp"
#include "sim/manipulator.hpp"
#include "sim/projectile.hpp"
#include "sim/prop.hpp"
#include "sim/route.hpp"
#include "sim/bone_data.hpp"
#include "sim/unit.hpp"

extern "C" {
#include <lua.h>
#include <lauxlib.h>
}

#include <spdlog/spdlog.h>

#include <string_view>
#include <unordered_set>

#include <algorithm>
#include <cmath>
#include <cctype>
#include <cstring>
#include <limits>
#include <map>
#include <utility>
#include <vector>

namespace osc::sim {

u32 SimState::s_sim_generation_ = 0;

namespace {

/// Clears `_c_object` in the table behind `ref` and gives the reference back. The slot stays,
/// empty: that is how the thread manager sees that the owner is gone.
void retire_table(lua_State* L, int ref) {
    lua_rawgeti(L, LUA_REGISTRYINDEX, ref);
    if (lua_istable(L, -1)) {
        lua_pushstring(L, "_c_object");
        lua_pushlightuserdata(L, nullptr);
        lua_rawset(L, -3);
    }
    lua_pop(L, 1);
    luaL_unref(L, LUA_REGISTRYINDEX, ref);
}

/// Lua collects when its heap has doubled, and does so again after each collection. No heap
/// gets as far as this.
void hold_collector(lua_State* L) {
    if (L) lua_setgcthreshold(L, std::numeric_limits<int>::max());
}

void release_ref(lua_State* L, int& ref) {
    if (ref >= 0) luaL_unref(L, LUA_REGISTRYINDEX, ref);
    ref = LUA_NOREF;
}

} // namespace

void sever_lua_handles(lua_State* L, Entity& e) {
    if (e.is_unit()) {
        auto& unit = static_cast<Unit&>(e);
        for (const auto& m : unit.manipulators()) {
            if (m->lua_wrapper_ref() < 0) continue;
            retire_table(L, m->lua_wrapper_ref());
            m->set_lua_wrapper_ref(LUA_NOREF);
        }
        for (const auto& w : unit.weapons()) {
            if (w->lua_table_ref >= 0) retire_table(L, w->lua_table_ref);
            w->lua_table_ref = LUA_NOREF;
            release_ref(L, w->blueprint_ref);
            release_ref(L, w->targeting_priorities_ref);
            release_ref(L, w->weapon_priorities_ref);
        }
        unit.release_script_task(L);
    }
    if (e.beam_fx_ref() >= 0) {
        luaL_unref(L, LUA_REGISTRYINDEX, e.beam_fx_ref());
        e.set_beam_fx_ref(LUA_NOREF);
    }
    if (e.lua_table_ref() >= 0) {
        // Cleared as well as released: a C++ frame that is still running must not push whatever
        // gets the slot next.
        retire_table(L, e.lua_table_ref());
        e.set_lua_table_ref(LUA_NOREF);
    }
}

SimState::SimState(lua_State* L, blueprints::BlueprintStore* store)
    : L_(L), thread_manager_(L), blueprint_store_(store),
      beam_trace_(std::getenv("OSC_BEAM_TRACE") != nullptr) {
    ++s_sim_generation_;
    hold_collector(L_);
    if (const char* ticks = std::getenv("OSC_LUA_GC_EVERY"); ticks && std::atoi(ticks) > 0)
        ticks_between_collections_ = static_cast<u32>(std::atoi(ticks));
    effect_registry_.set_on_remove([this](IEffect& fx) {
        if (L_ && fx.lua_table_ref() >= 0) {
            luaL_unref(L_, LUA_REGISTRYINDEX, fx.lua_table_ref());
            fx.set_lua_table_ref(LUA_NOREF);
        }
    });
    // Only with OSC_INTEL_PROBE.
    if (std::getenv("OSC_INTEL_PROBE") != nullptr) {
        osc::sim::intel_probe::g_counters.enabled.store(true);
        spdlog::info("[intel-probe] enabled (OSC_INTEL_PROBE set)");
    }
    // Everything in the simulation draws from this seeded stream, so all machines roll the
    // same.
    entity_registry_.set_sim_random(&sim_random_);

    // An entity's loop stops however the entity leaves.
    entity_registry_.set_on_unregister([this](Entity& e) {
        take_away_intel(e);
        if (e.is_unit()) remove_economy_events_of(e.entity_id());
        if (L_) sever_lua_handles(L_, e);
        // A blip that no army has any more is told nothing of its unit's end (exe 0x006ada40).
        if (e.is_unit() && !any_blip_snapshot(e.entity_id()))
            if (const auto blip = blip_tables_.find(e.entity_id()); blip != blip_tables_.end()) {
                luaL_unref(L_, LUA_REGISTRYINDEX, blip->second);
                blip_tables_.erase(blip);
            }
        if (L_ && e.lua_position_ref() >= 0) {
            luaL_unref(L_, LUA_REGISTRYINDEX, e.lua_position_ref());
            e.set_lua_position_ref(-2);
        }
        // As in ~Unit (Moho 0x102865f6): whichever way it leaves, and only once.
        if (e.is_unit() && e.army() >= 0 &&
            static_cast<size_t>(e.army()) < armies_.size()) {
            if (auto* b = armies_[e.army()].get())
                b->on_unit_released(static_cast<Unit&>(e));
        }
        if (e.ambient_sound()) set_ambient_sound(e, nullptr);
        // It gives back the ground it stood on and the place it was going to, whichever way it
        // leaves.
        release_ground(e.entity_id());
        if (e.is_unit() && pathfinding_grid_) {
            auto& u = static_cast<Unit&>(e);
            u.release_reservation(pathfinding_grid_.get());
        }
    });
}

SimState::~SimState() {
    // The Lua state may outlive the match, and so may a Destroy that was called after the last
    // beat.
    drain_destruction();
    while (!economy_events_.empty()) erase_economy_event(economy_events_.begin());
    effect_registry_.clear(); // Lua VM outlives the session; release live handles too.
    for (const auto& [id, ref] : blip_tables_) luaL_unref(L_, LUA_REGISTRYINDEX, ref);
    blip_tables_.clear();
    // The Lua state may outlive the match, so the position tables are released here too.
    if (L_) for (const auto id : entity_registry_.ordered_ids()) {
        auto* e = entity_registry_.find(id);
        if (e && e->lua_position_ref() >= 0) {
            luaL_unref(L_, LUA_REGISTRYINDEX, e->lua_position_ref());
            e->set_lua_position_ref(-2);
        }
    }
    // Only with OSC_INTEL_PROBE.
    if (osc::sim::intel_probe::enabled()) {
        auto& c = osc::sim::intel_probe::g_counters;
        spdlog::info(
            "[intel-probe] dispatched over {} ticks: LOSNow={} Radar={} "
            "Sonar={} Omni={} distinct_entities={}",
            tick_count_, c.dispatched_losnow.load(), c.dispatched_radar.load(),
            c.dispatched_sonar.load(), c.dispatched_omni.load(),
            c.distinct_entities.load());
        spdlog::info(
            "[intel-probe] IntelTriggerList samples={} max_entries={}",
            c.trigger_samples.load(), c.trigger_entries_max.load());
        spdlog::info(
            "[intel-probe] EntityCategoryContains(sim) calls={} "
            "string_arg2={} table_arg2={}",
            c.cat_calls.load(), c.cat_string_arg.load(),
            c.cat_table_arg.load());
        // Who owns the living units and how the armies regard each other at the end.
        std::array<u32, 16> live{};
        u32 live_total = 0;
        entity_registry_.for_each([&](Entity& e) {
            if (e.destroyed() || !e.is_unit()) return;
            i32 a = e.army();
            if (a >= 0 && a < static_cast<i32>(live.size())) {
                live[static_cast<size_t>(a)]++;
                live_total++;
            }
        });
        for (size_t a = 0; a < armies_.size() && a < live.size(); ++a) {
            if (!armies_[a]) continue;
            std::string row;
            for (size_t b = 0; b < armies_.size() && b < live.size(); ++b) {
                row += (a == b) ? '.'
                     : is_ally(static_cast<i32>(a), static_cast<i32>(b)) ? 'A'
                     : is_neutral(static_cast<i32>(a),
                                  static_cast<i32>(b)) ? 'N'
                     : is_enemy(static_cast<i32>(a), static_cast<i32>(b)) ? 'E'
                     : '?';
            }
            spdlog::info(
                "[intel-probe] army {} '{}'{} live_units={} row={}",
                a, armies_[a]->name(),
                armies_[a]->is_civilian() ? " CIV" : "", live[a], row);
        }
        spdlog::info("[intel-probe] live_units_total={}", live_total);
    }
}

f32 SimState::water_level() const {
    return terrain_ && terrain_->has_water() ? terrain_->water_elevation() : -10000.0f;
}

FogMode parse_fog_mode(const std::string& value) {
    std::string v;
    v.reserve(value.size());
    for (unsigned char c : value) v.push_back(static_cast<char>(std::tolower(c)));
    if (v == "none" || v == "off") return FogMode::None;
    if (v == "unexplored") return FogMode::Unexplored;
    return FogMode::Explored; // FA default (covers "explored")
}

void SimState::set_fog_of_war(std::string mode) {
    fog_mode_ = parse_fog_mode(mode);
}

void SimState::set_no_rush(f32 seconds, f32 radius) {
    no_rush_seconds_ = seconds > 0.0f ? seconds : 0.0f;
    if (radius > 0.0f) no_rush_radius_ = radius;
}

// Exe 0x0057e8c0: each edge is clamped to the map, and a rectangle with nothing left is
// refused.
bool SimState::set_playable_rect(f32 x0, f32 z0, f32 x1, f32 z1) {
    if (terrain_) {
        const f32 mw = static_cast<f32>(terrain_->map_width());
        const f32 mh = static_cast<f32>(terrain_->map_height());
        x0 = std::clamp(x0, 0.0f, mw);
        x1 = std::clamp(x1, 0.0f, mw);
        z0 = std::clamp(z0, 0.0f, mh);
        z1 = std::clamp(z1, 0.0f, mh);
    }
    if (x1 <= x0 || z1 <= z0) return false;
    playable_x0_ = x0; playable_z0_ = z0;
    playable_x1_ = x1; playable_z1_ = z1;
    has_playable_rect_ = true;
    return true;
}

i32 SimState::deposit_index_at(f32 x, f32 z) const {
    // On a deposit is within its own extent. The nearest wins.
    i32 best = -1;
    f32 best_d2 = std::numeric_limits<f32>::max();
    for (size_t i = 0; i < resource_deposits_.size(); i++) {
        const auto& d = resource_deposits_[i];
        const f32 h = std::max(d.size, 1.0f) * 0.5f;
        if (std::abs(x - d.x) > h || std::abs(z - d.z) > h) continue;
        const f32 dx = x - d.x, dz = z - d.z;
        const f32 d2 = dx * dx + dz * dz;
        if (d2 < best_d2) { best_d2 = d2; best = static_cast<i32>(i); }
    }
    return best;
}

void SimState::snap_to_deposit(const std::string& blueprint_id, f32& x,
                               f32& z) const {
    if (blueprint_id.empty() || !L_) return;
    // Asked for every building, so only this field is read.
    std::string restriction;
    const int base = lua_gettop(L_);
    lua_pushstring(L_, "__blueprints");
    lua_rawget(L_, LUA_GLOBALSINDEX);
    if (lua_istable(L_, -1)) {
        lua_pushstring(L_, blueprint_id.c_str());
        lua_rawget(L_, -2);
        if (lua_istable(L_, -1)) {
            lua_pushstring(L_, "Physics");
            lua_rawget(L_, -2);
            if (lua_istable(L_, -1)) {
                lua_pushstring(L_, "BuildRestriction");
                lua_rawget(L_, -2);
                if (lua_isstring(L_, -1)) restriction = lua_tostring(L_, -1);
                lua_pop(L_, 1);
            }
            lua_pop(L_, 1);
        }
    }
    lua_settop(L_, base);
    if (restriction != "RULEUBR_OnMassDeposit" &&
        restriction != "RULEUBR_OnHydrocarbonDeposit")
        return;

    if (const auto* d = deposit_at(x, z)) {
        x = d->x;
        z = d->z;
    }
}

i32 SimState::army_of_first_unit(const std::vector<u32>& unit_ids) const {
    for (u32 uid : unit_ids) {
        auto* e = entity_registry_.find(uid);
        if (e && !e->destroyed() && e->is_unit()) return e->army();
    }
    return -1;
}

void SimState::set_terrain(std::unique_ptr<map::Terrain> terrain) {
    terrain_ = std::move(terrain);
}

void SimState::set_bone_cache(std::unique_ptr<BoneCache> cache) {
    bone_cache_ = std::move(cache);
}

void SimState::set_anim_cache(std::unique_ptr<AnimCache> cache) {
    anim_cache_ = std::move(cache);
}

f32 SimState::surface_height(f32 x, f32 z) const {
    if (!terrain_) return 0.0f;
    return terrain_->has_water() ? terrain_->get_surface_height(x, z)
                                 : terrain_->get_terrain_height(x, z);
}

void SimState::build_pathfinding_grid() {
    if (!terrain_) return;
    pathfinder_.reset(); // it reads the old grid
    ground_claims_.clear();
    pathfinding_grid_ = std::make_unique<map::PathfindingGrid>(*terrain_);
    // OSC_WARM_PATHS builds the path tables at once and not bit by bit.
    pathfinder_ = std::make_unique<map::Pathfinder>(
        *pathfinding_grid_,
        faf_path_army_budget() ? map::PathBudgets::faf() : map::PathBudgets::retail(),
        std::getenv("OSC_WARM_PATHS") != nullptr);
    spdlog::info("Built the ogrid map: {}x{}", pathfinding_grid_->grid_width(),
                 pathfinding_grid_->grid_height());
}

void SimState::claim_ground(u32 owner, GroundClaim claim) {
    release_ground(owner);
    if (!pathfinding_grid_ || claim.caps == 0) return;
    for (const auto& r : claim.rects) {
        pathfinding_grid_->take_ground(r, claim.caps);
        pathfinder_->changed(r, /*opens=*/false);
    }
    ground_claims_.emplace(owner, std::move(claim));
}

const std::vector<SimState::Platform>& SimState::platforms() {
    if (platforms_of_tick_ == tick_count_) return platforms_;
    platforms_of_tick_ = tick_count_;
    std::erase_if(platforms_, [&](Platform& p) {
        const auto* e = entity_registry_.find(p.building);
        if (!e || e->destroyed()) return true;
        p = {p.building, e->position().x, e->position().z, e->collision_reach()};
        return false;
    });
    return platforms_;
}

void SimState::release_ground(u32 owner) {
    const auto it = ground_claims_.find(owner);
    if (it == ground_claims_.end()) return;
    if (pathfinding_grid_)
        for (const auto& r : it->second.rects) {
            pathfinding_grid_->free_ground(r, it->second.caps);
            pathfinder_->changed(r);
        }
    ground_claims_.erase(it);
}

void SimState::flatten_map_rect(f32 x, f32 z, f32 sizex, f32 sizez,
                                f32 elevation) {
    if (!terrain_) return;
    // The scripts can produce one: FAF's FlattenGradientMapRect divides by the width of the
    // skirt. It is only counted here.
    if (std::isnan(elevation)) ++nan_flatten_calls_;
    // Truncated, as the binding does it (0x007607a0).
    const i32 x0 = static_cast<i32>(x);
    const i32 z0 = static_cast<i32>(z);
    const i32 x1 = x0 + static_cast<i32>(sizex);
    const i32 z1 = z0 + static_cast<i32>(sizez);

    static const bool flat_trace = std::getenv("OSC_FLATTENTRACE") != nullptr;
    if (flat_trace)
        spdlog::info("[flatten] rect ({},{})-({},{}) elevation={:.2f}", x0, z0,
                     x1, z1, elevation);

    if (!terrain_->flatten_rect(x0, z0, x1, z1, elevation)) {
        spdlog::warn("FlattenMapRect: ({}, {}) to ({}, {}) is not on the map, nothing was flattened",
                     x0, z0, x1, z1);
        return;
    }

    // Whatever stands on land or on the sea bed is put on the new ground, in a box of twice the
    // rectangle's sides and one ogrid more. What cannot move is put there at once (exe 0x00752723):
    // FAF's OnCreate levels the ground and then takes the building's height for its slope.
    {
        const auto kept = [](i32 v, i32 most) { return static_cast<f32>(std::clamp(v, 0, most)); };
        const i32 w = static_cast<i32>(terrain_->map_width()), h = static_cast<i32>(terrain_->map_height());
        const f32 ax = kept(x0 - 1, w), az = kept(z0 - 1, h), bx = kept(x1 + 1, w), bz = kept(z1 + 1, h);
        const f32 mid_x = (ax + bx) * 0.5f, mid_z = (az + bz) * 0.5f;
        for (u32 id : entity_registry_.collect_in_radius(
                 mid_x, mid_z, maths::length(bx - ax, bz - az), EntityRegistry::Among::Units)) {
            auto* e = entity_registry_.find(id);
            if (!e || !e->is_unit() || e->destroyed() || e->is_killed()) continue;
            auto& unit = static_cast<Unit&>(*e);
            const Vector3 p = unit.position();
            if ((unit.layer() != "Land" && unit.layer() != "Seabed") || unit.transport_id() != 0 ||
                unit.has_unit_state("Attached") || std::abs(p.x - mid_x) > bx - ax || std::abs(p.z - mid_z) > bz - az)
                continue;
            if (unit.max_speed() <= 0) {
                unit.stand_on_new_ground(*terrain_, L_);
            } else if (!unit.is_being_built()) {
                unit.lie_on_ground(*terrain_);
                unit.navigator().note_placed();
            }
        }
    }

    // A vertex belongs to the ogrids on both sides of it, so the rectangle grows by one.
    if (pathfinder_) pathfinder_->changed({x0 - 1, z0 - 1, x1 + 1, z1 + 1});
}

void SimState::set_terrain_blocking(const std::array<bool, 256>& blocking) {
    if (!terrain_) return;
    terrain_->set_terrain_blocking(blocking);
    u32 codes = 0, ogrids = 0;
    for (bool b : blocking) codes += b ? 1u : 0u;
    if (codes && !terrain_->terrain_types().empty())
        for (u32 z = 0; z < terrain_->map_height(); ++z)
            for (u32 x = 0; x < terrain_->map_width(); ++x)
                ogrids += terrain_->terrain_blocks_at(static_cast<i32>(x), static_cast<i32>(z));
    if (pathfinder_ && ogrids)
        pathfinder_->changed({0, 0, static_cast<i32>(terrain_->map_width()),
                              static_cast<i32>(terrain_->map_height())});
    spdlog::info("Terrain blocking: {} blocking TypeCodes, {} ogrids", codes, ogrids);
}

ArmyBrain& SimState::add_army(const std::string& name,
                               const std::string& nickname,
                               bool civilian) {
    auto brain = std::make_unique<ArmyBrain>();
    brain->set_index(static_cast<i32>(armies_.size()));
    brain->set_name(name);
    brain->set_nickname(nickname);
    // From the setup table's "Civilian" field, never from the name of the army (exe
    // 0x00705368).
    brain->set_civilian(civilian);
    brain->set_shows_score(!civilian);
    armies_.push_back(std::move(brain));
    return *armies_.back();
}

ArmyBrain* SimState::get_army(i32 index) {
    if (index < 0 || index >= static_cast<i32>(armies_.size()))
        return nullptr;
    return armies_[index].get();
}

void SimState::truncate_armies(size_t n) {
    if (armies_.size() > n) armies_.resize(n);
}

ArmyBrain* SimState::get_army_by_name(const std::string& name) {
    for (auto& brain : armies_) {
        if (brain->name() == name) return brain.get();
    }
    return nullptr;
}

void SimState::set_alliance(i32 army1, i32 army2, Alliance alliance) {
    if (auto* a1 = get_army(army1)) a1->set_alliance(army2, alliance);
    if (auto* a2 = get_army(army2)) a2->set_alliance(army1, alliance);
}

void SimState::set_alliance_one_way(i32 army1, i32 army2, Alliance alliance) {
    if (auto* a1 = get_army(army1)) a1->set_alliance(army2, alliance);
}

bool SimState::is_ally(i32 army1, i32 army2) const {
    if (army1 < 0 || army1 >= static_cast<i32>(armies_.size())) return false;
    return armies_[army1]->is_ally(army2);
}

bool SimState::is_enemy(i32 army1, i32 army2) const {
    if (army1 < 0 || army1 >= static_cast<i32>(armies_.size())) return false;
    return armies_[army1]->is_enemy(army2);
}

bool SimState::is_neutral(i32 army1, i32 army2) const {
    if (army1 < 0 || army1 >= static_cast<i32>(armies_.size())) return false;
    return armies_[army1]->is_neutral(army2);
}

void SimState::build_visibility_grid() {
    if (!terrain_) return;
    visibility_grid_ = std::make_unique<map::VisibilityGrid>(
        terrain_->map_width(), terrain_->map_height());
    spdlog::info("Built visibility grid: {}x{} cells (cell_size={})",
                 visibility_grid_->grid_width(),
                 visibility_grid_->grid_height(),
                 visibility_grid_->cell_size());
}

void SimState::collect_vision_volume_circles(
    u32 army, std::vector<VisionVolumeCircle>& out) const {
    out.clear();

    // Without fog one circle covers the map.
    if (fog_mode_ == FogMode::None && terrain_) {
        const f32 w = static_cast<f32>(terrain_->map_width());
        const f32 h = static_cast<f32>(terrain_->map_height());
        out.push_back({w * 0.5f, h * 0.5f,
                       std::sqrt(w * w + h * h)});
        return;
    }

    auto shared_with = [&](i32 source_army) {
        return source_army >= 0 &&
               (source_army == static_cast<i32>(army) ||
                is_ally(source_army, static_cast<i32>(army)));
    };

    for (u32 id : entity_registry_.ordered_intel_ids()) {
        const Entity* carrier = entity_registry_.find(id);
        if (!carrier || carrier->destroyed()) continue;
        const Entity& entity = *carrier;
        const i32 source_army = !entity.is_unit() && entity.intel_army() >= 0
                                   ? entity.intel_army()
                                   : entity.army();
        if (!shared_with(source_army)) continue;

        f32 radius = 0.0f;
        if (entity.is_intel_enabled("Vision"))
            radius = std::max(radius, entity.get_intel_radius("Vision"));
        if (entity.is_intel_enabled("WaterVision"))
            radius = std::max(radius,
                              entity.get_intel_radius("WaterVision"));
        if (radius > 0.0f) {
            const auto& p = entity.position();
            out.push_back({p.x, p.z, radius});
        }
    }
}

void SimState::build_spatial_grid() {
    if (!terrain_) return;
    entity_registry_.init_spatial_grid(
        terrain_->map_width(), terrain_->map_height());
}

// --- What each army knows ---

const BlipSnapshot* SimState::any_blip_snapshot(u32 entity_id) const {
    for (const auto& known : blips_)
        if (const auto it = known.find(entity_id); it != known.end()) return &it->second;
    return nullptr;
}

const BlipSnapshot* SimState::get_blip_snapshot(u32 entity_id,
                                                 u32 army) const {
    if (army >= MAX_VIS_ARMIES) return nullptr;
    const auto it = blips_[army].find(entity_id);
    return it != blips_[army].end() ? &it->second : nullptr;
}

void SimState::flush_intel_in_rect(f32 x0, f32 z0, f32 x1, f32 z1) {
    if (x0 > x1) std::swap(x0, x1);
    if (z0 > z1) std::swap(z0, z1);
    for (u32 army = 0; army < MAX_VIS_ARMIES; ++army) {
        std::vector<u32> inside;
        for (const auto& [id, blip] : blips_[army]) {
            const auto& p = blip.last_known_position;
            if (p.x >= x0 && p.x <= x1 && p.z >= z0 && p.z <= z1)
                inside.push_back(id);
        }
        for (u32 id : inside) drop_blip(army, id);
    }
}

std::vector<const BlipSnapshot*> SimState::remembered_structures(
    u32 army) const {
    std::vector<const BlipSnapshot*> out;
    if (army >= MAX_VIS_ARMIES) return out;
    for (const auto& [id, blip] : blips_[army])
        if (blip.seen_in_vision() && !blip.mobile) out.push_back(&blip);
    return out;
}

std::vector<const BlipSnapshot*> SimState::recon_presentations(u32 army) const {
    std::vector<const BlipSnapshot*> out;
    if (army >= MAX_VIS_ARMIES) return out;
    for (const auto& [id, blip] : blips_[army])
        if (blip.presentation() != BlipSnapshot::Presentation::None)
            out.push_back(&blip);
    return out;
}

const BlipSnapshot* SimState::recon_presentation_for(u32 entity_id,
                                                      i32 focus) const {
    if (focus < 0 || !fog_presentation_ || !visibility_grid_) return nullptr;
    const auto* snap = get_blip_snapshot(entity_id, static_cast<u32>(focus));
    return snap && snap->presentation() != BlipSnapshot::Presentation::None
               ? snap : nullptr;
}

bool SimState::interface_has(const Entity& unit, i32 focus) const {
    return focus < 0 || unit.army() == focus ||
           (unit.army() >= 0 && is_ally(unit.army(), focus)) || !fog_presentation_ ||
           !visibility_grid_ || get_blip_snapshot(unit.entity_id(), static_cast<u32>(focus));
}

const BlipSnapshot* SimState::interface_snapshot_for(
    const Entity& entity, i32 focus) const {
    if (focus < 0 || entity.army() == focus ||
        (entity.army() >= 0 && is_ally(entity.army(), focus)) ||
        !fog_presentation_ || !visibility_grid_)
        return nullptr;
    const u32 army = static_cast<u32>(focus);
    if (has_visual_intel(&entity, army)) return nullptr;
    return get_blip_snapshot(entity.entity_id(), army);
}

const BlipSnapshot* SimState::frozen_presentation_for(
    const Entity& entity, i32 focus) const {
    const auto* snap = interface_snapshot_for(entity, focus);
    return snap && snap->presentation() ==
                       BlipSnapshot::Presentation::FrozenStructure
               ? snap : nullptr;
}

u8 SimState::recon_flags(const Entity* entity, u32 army) const {
    if (!visibility_grid_ || !entity) return 0;
    if (entity->army() == static_cast<i32>(army)) return kReconNow;
    if (entity->is_decoy()) return static_cast<const Decoy*>(entity)->recon(army);
    return entity->is_unit() ? static_cast<const Unit*>(entity)->recon(army)
                             : recon_can_detect(*entity, army);
}

bool SimState::knows_of(const Entity& thing, u32 army) const {
    if (thing.army() == static_cast<i32>(army)) return true;
    if (!visibility_grid_) return thing.has_category("VISIBLETORECON");
    const u8 flags = recon_flags(&thing, army);
    return flags != 0 && !(flags & kReconKnownFake);
}

u8 SimState::recon_can_detect(const Entity& entity, u32 army) const {
    // The published place, also while the entity has moved on already (exe 0x005c7ba7, 0x006ab440).
    ReconSubject subject{entity.published_position(), entity.army()};
    if (const Unit* of = taken_for(entity)) {
        const Unit& unit = *of;
        subject.submerged = unit.layer() == "Sub" || unit.layer() == "Seabed";
        subject.afloat = unit.layer() == "Water";
        subject.cloak = unit.is_cloaked();
        subject.radar_stealth = unit.has_radar_stealth();
        subject.sonar_stealth = unit.has_sonar_stealth();
    } else if (entity.is_projectile()) {
        subject.submerged = static_cast<const Projectile&>(entity).in_water;
    }
    return detect(subject, army);
}

u8 SimState::detect(const ReconSubject& subject, u32 army) const {
    if (!visibility_grid_) return 0;
    const auto& grid = *visibility_grid_;
    const f32 x = subject.at.x;
    const f32 z = subject.at.z;

    // Nothing is known of what leaves the playable area, and everything of an
    // ally (exe 0x005c83e6, 0x005c8414).
    if (confined_to_play(static_cast<i32>(army)) && !on_playable_ground(subject.at)) return 0;
    if (subject.army >= 0 && is_ally(static_cast<i32>(army), subject.army))
        return kReconNow;

    // What the sensors of the army and its allies reach (exe 0x005d1e30). Eyes
    // look under the water or over it, radar does not go under, and sonar finds
    // only what is in the water.
    u8 flags = 0;
    if (grid.has_layer_vision(x, z, army, subject.submerged))
        flags |= kReconLosNow;
    if ((subject.submerged || subject.afloat) && grid.has_sonar(x, z, army))
        flags |= kReconSonar;
    if (!subject.submerged && grid.has_radar(x, z, army)) flags |= kReconRadar;
    if (grid.has_omni(x, z, army)) flags |= kReconOmni;

    // What hides it (exe 0x005d1f30). Omni beats everything. The fields come
    // before the unit's own stealth, and that counts only out of sight.
    if (flags == 0 || (flags & kReconOmni)) return flags;
    using map::IntelLayer;
    if (grid.in_foreign_field(x, z, army, IntelLayer::RadarStealthField))
        flags &= static_cast<u8>(~kReconRadar);
    if (grid.in_foreign_field(x, z, army, IntelLayer::SonarStealthField))
        flags &= static_cast<u8>(~kReconSonar);
    if (subject.cloak ||
        grid.in_foreign_field(x, z, army, IntelLayer::CloakField))
        flags &= static_cast<u8>(~kReconLosNow);
    if (!(flags & kReconLosNow)) {
        if (subject.radar_stealth) flags &= static_cast<u8>(~kReconRadar);
        if (subject.sonar_stealth) flags &= static_cast<u8>(~kReconSonar);
    }
    return flags;
}

// Selecting needs sight and not ownership: an enemy's unit may be looked at, and only orders to
// it are refused. The rule is the one by which units are drawn.
bool SimState::selectable_by(const Entity& e, i32 focus) const {
    if (e.destroyed()) return false;
    if (!e.is_unit()) // a jammer's false contact has a blip and no more
        return recon_presentation_for(e.entity_id(), focus) != nullptr;
    if (focus < 0) return true; // observer sees everything
    const i32 a = e.army();
    if (a == focus) return true;
    if (a >= 0 && is_ally(a, focus)) return true;
    if (!fog_presentation_ || !visibility_grid_) return true;
    const u32 army = static_cast<u32>(focus);
    const auto* blip = get_blip_snapshot(e.entity_id(), army);
    if (blip && blip->dead) return false; // exe 0x0089a29d
    if (has_any_intel(&e, army)) return true;
    return frozen_presentation_for(e, focus) != nullptr;
}

bool SimState::selectable_by_id(u32 entity_id, i32 focus) const {
    if (const auto* e = entity_registry_.find(entity_id)) {
        if (!e->destroyed()) return selectable_by(*e, focus);
    }
    const auto* blip = recon_presentation_for(entity_id, focus);
    return blip && !blip->dead;
}

u32 SimState::schedule_command(u32 source, const std::vector<u32>& unit_ids,
                               const UnitCommand& command, bool clear_existing) {
    const u32 exec_tick = tick_count_ + 1 + command_delay_;
    ScheduledCommand sc;
    sc.exec_tick = exec_tick;
    sc.source = source;
    sc.command = command;
    sc.unit_ids = unit_ids;
    sc.clear_existing = clear_existing;
    command_scheduler_.submit(std::move(sc));
    return exec_tick;
}

// For the log. A command without a name here is given as a number.
static std::string command_kind_name(CommandType t) {
    switch (t) {
        case CommandType::Stop:        return "Stop";
        case CommandType::Move:        return "Move";
        case CommandType::AggressiveMove: return "AggressiveMove";
        case CommandType::Attack:      return "Attack";
        case CommandType::Guard:       return "Guard";
        case CommandType::Patrol:      return "Patrol";
        case CommandType::BuildMobile: return "BuildMobile";
        case CommandType::BuildSiloNuke: return "BuildSiloNuke";
        case CommandType::BuildSiloTactical: return "BuildSiloTactical";
        case CommandType::SetTarget:   return "SetTarget";
        case CommandType::Withdraw:    return "Withdraw";
        default:
            return "Command#" + std::to_string(static_cast<int>(t));
    }
}

namespace {

/// Who gets this order together, for one that transports and their cargo carry out
/// between them (Moho::UNIT_IssueCommand, exe 0x006f7d40, and what calls it).
std::vector<u32> join_transport_order(const EntityRegistry& registry, std::vector<u32> ids,
                                      UnitCommand& command) {
    const auto unit = [&](u32 id) -> const Unit* {
        const auto* e = registry.find(id);
        return e && e->is_unit() && !e->destroyed() && !e->is_killed() ? static_cast<const Unit*>(e) : nullptr;
    };
    const auto add = [&](u32 id) {
        if (std::find(ids.begin(), ids.end(), id) == ids.end()) ids.push_back(id);
    };
    switch (command.type) {
    case CommandType::TransportLoad: {
        // The one to be loaded has it as well as those who board it (exe 0x006ff4b0,
        // DLL 0x102d1d39; the player's, 0x103e99da).
        const auto* target = unit(command.target_id);
        const auto* first = ids.empty() ? nullptr : unit(ids.front());
        if (target && target->is_air_transport() && first && first->army() == target->army())
            add(command.target_id);
        break;
    }
    case CommandType::TransportReverseLoad: {
        // One of them fetches it: the nearest that can, and one with nothing to do
        // counts half the way (DLL 0x102ca080).
        const auto* cargo = unit(command.target_id);
        const Unit* best = nullptr;
        f32 nearest = std::numeric_limits<f32>::infinity();
        for (u32 id : ids) {
            const auto* t = unit(id);
            if (!cargo || !t || cargo->max_speed() <= 0 || t->is_being_built() || !t->is_air_transport() ||
                t->has_category("TELEPORTATION") || !t->could_carry(*cargo, registry))
                continue;
            f32 way = maths::length(t->position().x - cargo->position().x, t->position().z - cargo->position().z);
            if (t->command_queue().empty()) way *= 0.5f;
            if (way < nearest) {
                nearest = way;
                best = t;
            }
        }
        ids.clear();
        if (!best) return ids;
        ids = {best->entity_id(), command.target_id};
        break;
    }
    case CommandType::TransportUnload:
    case CommandType::TransportUnloadSpecific:
    case CommandType::Ferry:
    case CommandType::AssistMove: break;
    default: return ids;
    }
    command.shared = std::make_shared<SharedOrder>();
    command.shared->units = ids;
    return ids;
}

} // namespace

void SimState::note_order(const std::vector<u32>& ids, const UnitCommand& command, bool clear_existing) {
    const i32 army = army_of_first_unit(ids);
    if (army < 0) return;
    if (auto* brain = get_army(army)) brain->note_command(command_kind_name(command.type).c_str(), tick_count());

    // OSC_LOG_COMMANDS=<army|all> logs every order.
    static const char* want = std::getenv("OSC_LOG_COMMANDS");
    if (want && *want && (std::strcmp(want, "all") == 0 || std::atoi(want) == army + 1))
        spdlog::info("[cmd] tick={} army={} {} units={} target=({:.1f},{:.1f}) bp='{}' clear={}", tick_count(),
                     army + 1, command_kind_name(command.type), ids.size(), command.target_pos.x,
                     command.target_pos.z, command.blueprint_id, clear_existing);
}

void SimState::route_command(const std::vector<u32>& unit_ids,
                             const UnitCommand& command, bool clear_existing) {
    if (relaying_) return send_input({.unit_ids = unit_ids, .what = SimInput::Order{command, clear_existing}});
    note_order(unit_ids, command, clear_existing);
    carry_out(unit_ids, command, clear_existing);
}

// UNIT_IssueCommand (exe 0x006f7d40).
void SimState::carry_out(const std::vector<u32>& ids, const UnitCommand& given,
                         bool clear_existing) {
    if (given.type == CommandType::ChangeBuilds) {
        for (u32 id : ids)
            if (auto* e = entity_registry_.find(id); e && e->is_unit() && !e->destroyed())
                static_cast<Unit*>(e)->change_builds({given.target_id, given.command_id},
                                                     static_cast<i32>(given.target_pos.x),
                                                     entity_registry_, L_, pathfinding_grid());
        return;
    }
    if (given.type == CommandType::SetTarget || given.type == CommandType::Withdraw) {
        change_order(ids, given);
        return;
    }
    UnitCommand command = given;
    if (command.blip != 0) aim_at_blip(*this, army_of_first_unit(ids), command);
    if (command.for_products) {
        give_factory_order(ids, command, clear_existing);
        return;
    }
    if (clear_existing && repeats_order(*this, ids, command)) return;
    const bool silo = command.type == CommandType::BuildSiloNuke ||
                      command.type == CommandType::BuildSiloTactical;
    const bool empties = command.type == CommandType::Stop &&
                         (clear_existing || command.only_clears);
    std::vector<Unit*> takers;
    for (u32 uid : ids) {
        auto* e = entity_registry_.find(uid);
        if (!e || !e->is_unit()) continue;
        auto* unit = static_cast<Unit*>(e);
        if (silo || empties || accepts_order(*this, *unit, command, clear_existing))
            takers.push_back(unit);
    }
    UnitCommand applied = command;
    applied.made = ++orders_made_;
    if (!command.formation_name.empty() && takers.size() > 1) {
        std::vector<u32> members;
        for (const auto* unit : takers) members.push_back(unit->entity_id());
        applied.formation = std::make_shared<FormationInstance>(std::move(members),
            command.formation_name, command.target_pos,
            euler_to_quat(command.formation_heading * 0.017453292519943295f, 0, 0));
        // A patrol with a formation is always a FormPatrol (Moho 0x103e956c).
        applied.in_formation |= command.type == CommandType::Patrol;
    }
    std::vector<u32> taker_ids;
    for (const auto* unit : takers) taker_ids.push_back(unit->entity_id());
    // Who carries it out, or who is carried, was not among those given and has to
    // be able to as well: a commander that is enhancing is not fetched.
    const auto holders = join_transport_order(entity_registry_, taker_ids, applied);
    const auto live = [&](u32 id) -> Unit* {
        auto* e = entity_registry_.find(id);
        return e && e->is_unit() ? static_cast<Unit*>(e) : nullptr;
    };
    for (u32 uid : holders) {
        if (std::find(taker_ids.begin(), taker_ids.end(), uid) != taker_ids.end()) continue;
        const auto* unit = live(uid);
        if (!unit || !accepts_order(*this, *unit, command, clear_existing)) return;
    }
    // All of them let go before one of them begins: a transport that ends its
    // order empties the queues of those it carries.
    if (clear_existing && !empties && !silo)
        for (u32 uid : holders)
            if (auto* unit = live(uid)) unit->end_task(L_, entity_registry_, pathfinding_grid());
    for (u32 uid : holders) {
        // A script of one before it may have done away with it.
        auto* unit = live(uid);
        if (!unit) continue;
        // A Stop that replaces the queue is carried out here; one that does not waits its turn.
        // What is being built has to be ended first, or its effects stay (Unit::end_task).
        if (empties) {
            unit->drop_commands(entity_registry_, L_, pathfinding_grid(),
                                command.source ? command.source
                                               : "route_command:Stop");
            if (!command.only_clears) unit->stop_silo_build(L_);
        } else if (silo) {
            unit->add_silo_build(command.type == CommandType::BuildSiloNuke, L_);
        } else {
            unit->push_command(applied, clear_existing);
        }
    }
}

GivenOrder SimState::find_order(u64 number, i32 army) const {
    GivenOrder found;
    if (number == 0) return found;
    for (u32 id : entity_registry_.ordered_unit_ids(army)) {
        const auto* e = entity_registry_.find(id);
        if (!e || e->destroyed() || !e->is_unit()) continue;
        const auto* order = static_cast<const Unit*>(e)->order_of_number(number);
        if (!order) continue;
        if (!found.order) found.order = order;
        found.units.push_back(id);
    }
    return found;
}

/// To an order that is there (CommandType::SetTarget, Withdraw).
void SimState::change_order(const std::vector<u32>& ids, const UnitCommand& given) {
    // A script may answer by doing away with any of them.
    const auto live = [&](u32 id) -> Unit* {
        auto* e = entity_registry_.find(id);
        return e && e->is_unit() && !e->destroyed() && !e->is_killed() ? static_cast<Unit*>(e) : nullptr;
    };
    if (given.type == CommandType::Withdraw) {
        for (u32 id : ids)
            if (auto* unit = live(id))
                unit->withdraw_order(given.command_id, L_, entity_registry_, pathfinding_grid());
        return;
    }
    const i32 army = army_of_first_unit(ids);
    UnitCommand to = given;
    if (army < 0 || (to.blip != 0 && !aim_at_blip(*this, army, to))) return;
    for (u32 id : find_order(given.command_id, army).units)
        if (auto* unit = live(id))
            unit->set_order_target(given.command_id, to, L_, entity_registry_, pathfinding_grid());
}

void SimState::give_order(Unit& unit, const UnitCommand& order) {
    if (!accepts_order(*this, unit, order, /*clear_existing=*/false)) return;
    UnitCommand applied = order;
    applied.made = ++orders_made_;
    unit.push_command(applied, /*clear_existing=*/false);
}

void SimState::dispatch_due_commands() {
    PROFILE_ZONE("Sim::commands");
    command_scheduler_.dispatch_due(tick_count_, [&](const ScheduledCommand& sc) {
        take_input({sc.source, sc.unit_ids, SimInput::Order{sc.command, sc.clear_existing, sc.count}});
    });
}

// UNIT_IssueFactoryCommand (exe 0x006f7f50). Which of them can have such an
// order is all it asks: the products are not built yet.
void SimState::give_factory_order(const std::vector<u32>& unit_ids,
                                  const UnitCommand& order, bool clear_existing) {
    UnitCommand applied = order;
    applied.made = ++orders_made_;
    for (u32 id : unit_ids) {
        auto* e = entity_registry_.find(id);
        if (!e || !e->is_unit() || e->destroyed() || e->is_killed()) continue;
        auto* unit = static_cast<Unit*>(e);
        if (!unit->has_category("FACTORY") || unit->transport_id() != 0 ||
            beyond_no_rush(*unit, order.target_pos))
            continue;
        if (clear_existing) unit->clear_factory_orders();
        unit->add_factory_order(applied);
    }
}

std::optional<GroundRect> SimState::ground_in_play() const {
    if (has_playable_rect_) return GroundRect{playable_x0_, playable_z0_, playable_x1_, playable_z1_};
    if (!terrain_) return std::nullopt;
    return GroundRect{0, 0, static_cast<f32>(terrain_->map_width()),
                      static_cast<f32>(terrain_->map_height())};
}

bool SimState::on_playable_ground(const Vector3& at) const {
    const auto play = ground_in_play();
    return !play || (at.x >= play->x0 && at.z >= play->z0 && at.x <= play->x1 && at.z <= play->z1);
}

bool SimState::confined_to_play(i32 army) const {
    const ArmyBrain* brain = army_at(static_cast<size_t>(army));
    return has_playable_rect_ && !(brain && brain->ignores_playable_rect());
}

std::optional<GroundRect> SimState::army_ground(i32 army) const {
    if (confined_to_play(army)) return ground_in_play();
    if (!terrain_) return std::nullopt;
    return GroundRect{0, 0, static_cast<f32>(terrain_->map_width()),
                      static_cast<f32>(terrain_->map_height())};
}

bool SimState::on_army_ground(i32 army, const Vector3& at, f32 margin) const {
    const auto ground = army_ground(army);
    return !ground || (at.x - margin >= ground->x0 && at.z - margin >= ground->z0 &&
                       at.x + margin <= ground->x1 && at.z + margin <= ground->z1);
}

Vector3 SimState::clamp_to_army_ground(i32 army, Vector3 at) const {
    const auto ground = army_ground(army);
    if (!ground) return at;
    at.x = std::clamp(at.x, ground->x0, ground->x1);
    at.z = std::clamp(at.z, ground->z0, ground->z1);
    return at;
}

bool SimState::beyond_no_rush(const Unit& unit, const Vector3& target) const {
    if (!no_rush_active()) return false;
    const Vector3 at = clamp_to_no_rush(unit, target);
    return at.x != target.x || at.z != target.z;
}

Vector3 SimState::clamp_to_no_rush(const Unit& unit, const Vector3& target) const {
    const ArmyBrain* brain = army_at(static_cast<size_t>(unit.army()));
    // Civilians have no start, so they are not confined.
    if (!brain || brain->is_civilian()) return target;
    const Vector3 c = brain->no_rush_centre();
    f32 dx = target.x - c.x;
    f32 dz = target.z - c.z;
    f32 dist_sq = dx * dx + dz * dz;
    if (dist_sq <= no_rush_radius_ * no_rush_radius_) return target;
    f32 scale = no_rush_radius_ / std::sqrt(dist_sq);
    Vector3 clamped = target;
    clamped.x = c.x + dx * scale;
    clamped.z = c.z + dz * scale;
    return clamped;
}

void SimState::enforce_no_rush() {
    if (!no_rush_active()) return;
    PROFILE_ZONE("Sim::no_rush");
    // In id order, because moving a unit changes the shared grid.
    for (u32 eid : entity_registry_.ordered_ids()) {
        Entity* ep = entity_registry_.find(eid);
        if (!ep) continue;
        Entity& e = *ep;
        if (e.destroyed() || !e.is_unit()) continue;
        auto* unit = static_cast<Unit*>(&e);
        const ArmyBrain* brain = army_at(static_cast<size_t>(unit->army()));
        if (!brain || brain->is_civilian()) continue; // wildlife/props aren't confined
        const Vector3 c = brain->no_rush_centre();
        const Vector3& p = unit->position();
        f32 dx = p.x - c.x;
        f32 dz = p.z - c.z;
        f32 dist_sq = dx * dx + dz * dz;
        if (dist_sq <= no_rush_radius_ * no_rush_radius_) continue;
        // Pin the unit at the no-rush boundary.
        f32 scale = no_rush_radius_ / std::sqrt(dist_sq);
        Vector3 pinned = p;
        pinned.x = c.x + dx * scale;
        pinned.z = c.z + dz * scale;
        unit->set_position(pinned);
    }
}

void SimState::tick() {
    PROFILE_ZONE("Sim::tick");
    // These shapes last one tick: they stay for every picture until then, and the scripts of
    // the next tick start a new list.
    debug_draw_primitives_.clear();
    camera_shake_events_.clear();
    ticking_ = true;
    tick_count_++;
    if (auto& profiler = Profiler::instance(); profiler.enabled()) {
        profiler.set_tick(tick_count_);
        profiler.count("entities", entity_registry_.count());
        u64 units = 0;
        for (const auto& army : armies_)
            units += entity_registry_.ordered_unit_ids(army->index()).size();
        profiler.count("units", units);
        profiler.count("effects", effect_registry_.count());
    }
    game_time_ = tick_count_ * SECONDS_PER_TICK;
    entity_registry_.set_current_tick(tick_count_);

    // The orders of this tick come before everything else.
    dispatch_due_commands();

    reap_finished_platoons();
    // An army's turn ends its platoons first and then grants (exe 0x00706838, 0x00706844).
    grants_in_hand_ = true;

    if (pathfinder_) {
        PROFILE_ZONE("Sim::pathfind");
        pathfinder_->tick();
    }

    update_economies();
    // The weapons, the orders, the threads of the scripts, and then everything moves (exe 0x007514c3
    // to 0x007514e6). So a thread that OnFire or OnStopBuild starts has its turn at once, one that a
    // hit starts in the next tick, and an order that a thread gives begins in the next tick.
    update_weapons();
    update_orders();
    {
        PROFILE_ZONE("Sim::threads");
        thread_manager_.resume_all(tick_count_);
    }
    update_entities();
    grants_in_hand_ = false;

    // "No Rush": pin units that strayed beyond their confinement radius.
    enforce_no_rush();

    // One army looks around while everything is still published where it was a tick ago, and only with
    // the new places the circles of sight go along (exe 0x0075154f, 0x00751615, 0x0067fb5b).
    look_around();
    {
        // All positions are published together after everything has moved (FAF 0x0074a239), so that
        // no projectile sees another's new place early.
        PROFILE_ZONE("Sim::publish");
        entity_registry_.publish_positions();
    }
    move_intel();

    note_results();

    {
        PROFILE_ZONE("Sim::sounds");
        update_sounds();
    }

    {
        PROFILE_ZONE("Sim::econ_events");
        tick_economy_events();
    }

    {
        PROFILE_ZONE("Sim::vfx_gc");
        effect_registry_.expire_timed(game_time_);
        // An emitter on an entity dies with it.
        effect_registry_.expire_orphaned(
            [this](u32 eid) {
                const auto* e = entity_registry_.find(eid);
                return e && !e->destroyed();
            },
            entity_registry_.take_gone());
        beam_trace_.poll(effect_registry_, entity_registry_, tick_count_);
        effect_registry_.gc();
        // A leak here would not show otherwise.
        if (tick_count_ % 1000 == 0 && spdlog::should_log(spdlog::level::debug)) {
            size_t handles = 0, decals = 0;
            for (const auto& fx : effect_registry_.all()) {
                if (fx->lua_table_ref() >= 0) ++handles;
                if (fx->type() == EffectType::DECAL) ++decals;
            }
            spdlog::debug("[fx] tick={} live effects={} with a script handle={} "
                          "decals={}",
                          tick_count_, effect_registry_.count(), handles, decals);
        }
    }

    end_beat();
    ticking_ = false;

    // OSC_LUA_WEAK_CHECK=<ticks> asks whether a collection takes anything alive out of the
    // scripts' weak tables.
    static const int check_every = [] {
        const char* v = std::getenv("OSC_LUA_WEAK_CHECK");
        return v ? std::atoi(v) : 0;
    }();
    if (L_ && check_every > 0 && tick_count_ % check_every == 0)
        lua::log_weak_table_check(L_, tick_count_);

    // Last, as in the original (exe 0x007519ad).
    if (tick_count_ % ticks_between_collections_ == 0) collect_garbage();
    hold_collector(L_); // a script or a check may have woken it

    if (recorder_) recorder_->ticked(*this);
}

void SimState::collect_garbage() {
    if (!L_) return;
    PROFILE_ZONE("Sim::collect_garbage");
    const int before = lua_getgccount(L_);
    lua_setgcthreshold(L_, 0);
    hold_collector(L_);
    spdlog::debug("[lua] garbage collected after tick {}: {} KB, {} left", tick_count_, before,
                  lua_getgccount(L_));
}

void SimState::end_beat() {
    // Freed only now: an entity may be destroyed from inside its own update.
    drain_destruction();
    entity_registry_.flush_destroyed();
}

void SimState::remember_ferry(const std::shared_ptr<SharedOrder>& order) { ferries_.push_back(order); }

void SimState::end_ferries() {
    std::erase_if(ferries_, [&](const std::shared_ptr<SharedOrder>& order) {
        for (u32 id : order->units) {
            const auto* e = entity_registry_.find(id);
            if (!e || !e->is_unit() || e->destroyed() || e->is_killed()) continue;
            for (const auto& c : static_cast<const Unit*>(e)->command_queue())
                if (c.shared == order) return false;
        }
        if (auto* beacon = entity_registry_.find(order->beacon); beacon && !beacon->destroyed())
            static_cast<Unit*>(beacon)->destroy_through_lua(L_, entity_registry_);
        return true;
    });
}

void SimState::queue_destroy(Entity& e) {
    if (e.destroy_begun()) return;
    e.begin_destroy();
    e.mark_destroyed();
    pending_destruction_.push_back(e.entity_id());
}

void SimState::add_bounded_prop(const Entity& prop, i32 priority) {
    const auto standing = [&](u32 id) {
        const auto* e = entity_registry_.find(id);
        return e && !e->destroyed();
    };
    std::erase_if(bounded_props_, [&](const BoundedProp& p) { return !standing(p.id); });
    while (bounded_props_.size() >= 1000) {
        const auto least = std::min_element(bounded_props_.begin(), bounded_props_.end());
        queue_destroy(*entity_registry_.find(least->id));
        bounded_props_.erase(least);
    }
    bounded_props_.push_back({priority, tick_count_, prop.entity_id()});
}

void SimState::drain_destruction() {
    // Until it is empty, with what an OnDestroy adds (FAF 0x0074a491). The vector may grow
    // meanwhile, so no reference into it is kept.
    for (size_t i = 0, blip = 0; i < pending_destruction_.size() || blip < ended_blips_.size();) {
        if (i == pending_destruction_.size()) {
            retire_blip(ended_blips_[blip++]);
            continue;
        }
        const auto id = pending_destruction_[i++];
        auto* e = entity_registry_.find(id);
        if (!e) continue;
        if (L_) lua::finalize_destruction(L_, *this, *e);
        else entity_registry_.unregister_entity(id);
    }
    pending_destruction_.clear();
    ended_blips_.clear();
}

void SimState::push_blip(lua_State* L, u32 entity_id) {
    const auto [it, made] = blip_tables_.try_emplace(entity_id, LUA_NOREF);
    if (!made) {
        lua_rawgeti(L, LUA_REGISTRYINDEX, it->second);
        return;
    }
    lua_newtable(L);
    const int blip = lua_gettop(L);
    if (auto* entity = entity_registry_.find(entity_id)) {
        lua_pushstring(L, "_c_object");
        lua_pushlightuserdata(L, entity);
        lua_rawset(L, blip);
    }
    lua_pushstring(L, "_c_entity_id");
    lua_pushnumber(L, static_cast<lua_Number>(entity_id));
    lua_rawset(L, blip);
    lua_pushstring(L, "_c_blip");
    lua_pushboolean(L, 1);
    lua_rawset(L, blip);
    lua::set_instance_metatable(L, blip, "blip_methods", "__blip_class");
    lua_pushvalue(L, blip);
    it->second = luaL_ref(L, LUA_REGISTRYINDEX);
}

/// No army has it any more, and its unit is dead or it was a false one. From now on it counts as
/// destroyed, and hears of it when the tick is over, as any entity does (exe 0x005c62c9).
void SimState::end_blip(u32 entity_id) {
    const auto it = blip_tables_.find(entity_id);
    if (it == blip_tables_.end()) return;
    lua_rawgeti(L_, LUA_REGISTRYINDEX, it->second);
    lua_pushstring(L_, "_c_blip");
    lua_pushboolean(L_, 0);
    lua_rawset(L_, -3);
    lua_pop(L_, 1);
    ended_blips_.push_back(it->second);
    blip_tables_.erase(it);
}

void SimState::retire_blip(int ref) {
    lua_rawgeti(L_, LUA_REGISTRYINDEX, ref);
    const int blip = lua_gettop(L_);
    lua_pushstring(L_, "OnDestroy");
    lua_gettable(L_, blip);
    if (lua_isfunction(L_, -1)) {
        lua_pushvalue(L_, blip);
        if (lua_pcall(L_, 1, 0, 0) != 0) spdlog::warn("blip OnDestroy error: {}", lua_tostring(L_, -1));
    }
    lua_settop(L_, blip - 1);
    retire_table(L_, ref);
}

// Tells the scripts of a stat that has crossed a trigger's value. FAF's AI switches consumers
// off by it.
void SimState::dispatch_stats_triggers() {
    if (!L_) return;
    // Once a beat for each army, and not before tick 10 (Moho 0x102d9a5f): until the stores are
    // filled an army would count as out of energy.
    if (tick_count_ <= 10) return;
    for (auto& brain : armies_) {
        if (!brain || brain->lua_table_ref() < 0) continue;
        auto fired = brain->take_fired_stats_triggers(L_);
        for (const auto& t : fired) {
            lua_rawgeti(L_, LUA_REGISTRYINDEX, brain->lua_table_ref());
            int btbl = lua_gettop(L_);
            lua_pushstring(L_, "OnStatsTrigger");
            lua_gettable(L_, btbl);
            if (lua_isfunction(L_, -1)) {
                lua_pushvalue(L_, btbl);
                lua_pushstring(L_, t.trigger_name.c_str());
                if (lua_pcall(L_, 2, 0, 0) != 0) {
                    spdlog::warn("OnStatsTrigger('{}') error: {}",
                                 t.trigger_name, lua_tostring(L_, -1));
                    lua_pop(L_, 1);
                }
            } else {
                lua_pop(L_, 1);
            }
            lua_pop(L_, 1);
        }
    }
}

// Clears the pointer in the platoon's table, so that the object can be freed while scripts
// still hold the table. PlatoonExists asks for that pointer (Moho 0x1017e4b0).
void SimState::neutralize_platoon_handle(Platoon* p) {
    if (!L_ || !p || p->lua_table_ref() < 0) return;
    lua_rawgeti(L_, LUA_REGISTRYINDEX, p->lua_table_ref());
    if (lua_istable(L_, -1)) {
        lua_pushstring(L_, "_c_object");
        lua_pushnil(L_);
        lua_rawset(L_, -3);
    }
    lua_pop(L_, 1);
    luaL_unref(L_, LUA_REGISTRYINDEX, p->lua_table_ref());
    p->set_lua_table_ref(-2);
}

void SimState::dispatch_platoon_on_destroy(Platoon* p) {
    if (!L_ || !p || p->lua_table_ref() < 0) return;
    lua_rawgeti(L_, LUA_REGISTRYINDEX, p->lua_table_ref());
    int ptbl = lua_gettop(L_);
    if (!lua_istable(L_, ptbl)) { lua_pop(L_, 1); return; }
    lua_pushstring(L_, "OnDestroy");
    lua_gettable(L_, ptbl);
    if (lua_isfunction(L_, -1)) {
        lua_pushvalue(L_, ptbl);
        if (lua_pcall(L_, 1, 0, 0) != 0) {
            spdlog::warn("Platoon OnDestroy error (reap): {}",
                         lua_tostring(L_, -1));
            lua_pop(L_, 1);
        }
    } else {
        lua_pop(L_, 1);
    }
    lua_pop(L_, 1);
}

/// The platoons without a unit end at the beginning of a beat, before its threads (exe
/// 0x007072a0, 0x007514c3). So a thread that finds its platoon alive finds a unit in it, unless
/// another thread of the same beat has taken it away.
void SimState::reap_finished_platoons() {
    for (auto& brain : armies_) {
        if (!brain) continue;
        std::vector<Platoon*> doomed;
        for (size_t i = 0; i < brain->platoon_count(); i++) {
            auto* p = brain->platoon_at(i);
            if (!p || p->destroyed()) continue;
            // Every platoon loses the ids of units that are gone, also those that are never
            // ended.
            std::vector<u32> dead;
            for (u32 uid : p->unit_ids()) {
                const auto* e = entity_registry_.find(uid);
                if (!e || e->destroyed()) dead.push_back(uid);
            }
            for (u32 uid : dead) p->remove_unit(uid);

            // One with a unique name stays (Moho 0x102da3c0), and a template's name does not
            // count as one. A platoon that nobody has filled yet is ended too (0x00707399).
            if (!p->uniquely_named() && p->unit_ids().empty()) doomed.push_back(p);
        }
        // Its OnDestroy has to run: only that gives back the place that the platoon took at its
        // builder. The table is left alone, since scripts may still hold it.
        for (auto* p : doomed) {
            note_platoon_died(*p, /*by_lua=*/false);
            dispatch_platoon_on_destroy(p);
            // Only after OnDestroy, which may use the platoon.
            neutralize_platoon_handle(p);
            brain->destroy_platoon(p);
        }
        // All at once, since each erase would move the rest.
        brain->compact_platoons();
    }
}

void SimState::update_economies() {
    PROFILE_ZONE("Sim::economy");
    std::vector<ResourceRequest*> events;
    for (auto& army : armies_) {
        if (tick_count_ % InfluenceMap::kTicksBetween == static_cast<u32>(army->index())) {
            PROFILE_ZONE("Sim::influence");
            influence(*army).update(*this, army->index());
        }
        events.clear();
        for (auto& [id, event] : economy_events_) {
            const auto* unit = entity_registry_.find(event->unit_id());
            if (unit && unit->army() == army->index() && !event->is_done())
                events.push_back(&event->request());
        }
        army->update_economy(entity_registry_, SECONDS_PER_TICK, events);
        share_overflow(*army);
    }
    dispatch_stats_triggers();
}

/// What an army has no room for goes to its allies while it shares (brain:
/// SetResourceSharing): to each that has room for anything the same part, as far
/// as it goes in (exe 0x007796a2). It is income of their next turn, which for
/// those after it is in this tick. The rest is lost.
void SimState::share_overflow(ArmyBrain& giver) {
    EconomyState& from = giver.economy();
    const auto room = [](const ResourceState& r) {
        return std::max(0.0, r.max_storage - r.stored);
    };
    const f64 mass = from.mass.overflow, energy = from.energy.overflow;
    if (giver.resource_sharing() && (from.mass.overflow > 0 || from.energy.overflow > 0)) {
        std::vector<EconomyState*> takers;
        for (auto& other : armies_) {
            if (other.get() == &giver || !giver.is_ally(other->index())) continue;
            EconomyState& to = other->economy();
            if (room(to.mass) > 0 || room(to.energy) > 0) takers.push_back(&to);
        }
        for (size_t i = 0; i < takers.size(); ++i) {
            const auto give = [&](ResourceState& have, ResourceState& to) {
                const f64 part = std::min(have.overflow / static_cast<f64>(takers.size() - i),
                                          room(to));
                to.shared += part / SECONDS_PER_TICK;
                have.overflow -= part;
            };
            give(from.mass, takers[i]->mass);
            give(from.energy, takers[i]->energy);
        }
    }
    giver.add_stat("Economy_Shared_Mass", mass - from.mass.overflow); // (0x00779f0d)
    giver.add_stat("Economy_Shared_Energy", energy - from.energy.overflow);
    giver.add_stat("Economy_AccumExcess_Mass", from.mass.overflow);
    giver.add_stat("Economy_AccumExcess_Energy", from.energy.overflow);
}

EconomyEvent& SimState::create_economy_event(u32 unit_id, f64 mass, f64 energy, f64 seconds) {
    auto& slot = economy_events_[++last_economy_event_];
    slot = std::make_unique<EconomyEvent>(unit_id, mass, energy, seconds);
    return *slot;
}

EconomyEvents::iterator SimState::erase_economy_event(EconomyEvents::iterator it) {
    auto& event = *it->second;
    if (event.waiting_thread_ref() >= 0)
        thread_manager_.wake_thread(event.waiting_thread_ref());
    if (L_) {
        if (event.lua_handle_ref >= 0) retire_table(L_, event.lua_handle_ref);
        release_ref(L_, event.progress_ref);
    }
    return economy_events_.erase(it);
}

void SimState::remove_economy_event(const EconomyEvent* event) {
    for (auto it = economy_events_.begin(); it != economy_events_.end(); ++it) {
        if (it->second.get() != event) continue;
        erase_economy_event(it);
        return;
    }
}

void SimState::remove_economy_events_of(u32 unit_id) {
    for (auto it = economy_events_.begin(); it != economy_events_.end();)
        it = it->second->unit_id() == unit_id ? erase_economy_event(it) : std::next(it);
}

void SimState::tick_economy_events() {
    for (auto it = economy_events_.begin(); it != economy_events_.end();) {
        const u64 id = it->first;
        auto& event = *it->second;
        if (event.advance()) {
            // The script may remove this event, or make others, from inside.
            const auto* unit = entity_registry_.find(event.unit_id());
            if (L_ && event.progress_ref >= 0 && unit && unit->lua_table_ref() >= 0) {
                lua_rawgeti(L_, LUA_REGISTRYINDEX, event.progress_ref);
                lua_rawgeti(L_, LUA_REGISTRYINDEX, unit->lua_table_ref());
                lua_pushnumber(L_, event.progress());
                if (lua_pcall(L_, 2, 0, 0) != 0) {
                    spdlog::warn("the progress function of an economy event raised: {}", lua_tostring(L_, -1));
                    lua_pop(L_, 1);
                }
            }
            if (const auto now = economy_events_.find(id);
                now != economy_events_.end() && now->second->is_done() &&
                now->second->waiting_thread_ref() >= 0) {
                thread_manager_.wake_thread(now->second->waiting_thread_ref());
                now->second->set_waiting_thread_ref(-2);
            }
        }
        it = economy_events_.upper_bound(id);
    }
}

SimContext SimState::context() {
    return {entity_registry_, L_, terrain_.get(), pathfinder_.get(), pathfinding_grid_.get(), visibility_grid_.get(), this};
}

void SimState::update_weapons() {
    PROFILE_ZONE("Sim::weapons");
    SimContext ctx = context();
    size_t at = 0;
    u32 id = 0;
    // First how fast everybody was in the last tick, for all that aim at somebody or go with him.
    while (auto* e = entity_registry_.next_awake(id, at)) {
        id = e->entity_id();
        if (e->is_unit()) static_cast<Unit*>(e)->sample_tick_velocity();
    }
    at = id = 0;
    while (auto* e = entity_registry_.next_awake(id, at)) {
        id = e->entity_id();
        if (e->is_unit()) static_cast<Unit*>(e)->use_weapons(SECONDS_PER_TICK, ctx);
    }
}

void SimState::update_orders() {
    PROFILE_ZONE("Sim::orders");
    // By ascending id, which is the same on every machine; the order decides much of what
    // happens. The list is walked live, so what is begun meanwhile comes at its end.
    SimContext ctx = context();
    size_t at = 0;
    u32 id = 0;
    while (auto* e = entity_registry_.next_awake(id, at)) {
        id = e->entity_id();
        if (!e->is_unit() || e->destroyed()) continue;
        static_cast<Unit*>(e)->take_orders(SECONDS_PER_TICK, ctx);
    }
}

void SimState::update_entities() {
    PROFILE_ZONE("Sim::entities");
    // Until nobody is left: what is born meanwhile moves in this tick as well, at the end (exe
    // 0x00409ac0), and what hangs on something that has not moved yet waits for that, also at the
    // end (0x0068070c). A tree that a unit fells falls in this tick if its id is still to come.
    SimContext ctx = context();
    const auto waits = [&](const Entity& e) {
        const u32 on = e.is_unit() && static_cast<const Unit&>(e).transport_id() != 0
                           ? static_cast<const Unit&>(e).transport_id() : e.parent_entity_id();
        const auto* parent = on != 0 ? entity_registry_.find(on) : nullptr;
        return parent && !parent->destroyed() && parent->awake() && parent->last_update_tick() != tick_count_;
    };
    std::vector<u32> later;
    size_t at = 0, next = 0;
    size_t in_vain = 0; // how many of `later` were looked at since the last one that moved
    u32 id = 0;
    for (;;) {
        Entity* e = entity_registry_.next_awake(id, at);
        const bool again = !e;
        if (e) {
            id = e->entity_id();
        } else {
            if (next == later.size()) break;
            e = entity_registry_.find(later[next++]);
        }
        if (!e || e->destroyed()) continue;
        // Two that hang on each other would wait for ever.
        if (waits(*e) && in_vain <= later.size() - next) {
            later.push_back(e->entity_id());
            if (again) ++in_vain;
            continue;
        }
        in_vain = 0;
        update_entity(*e, ctx);
    }
    end_ferries();
}

void SimState::update_entity(Entity& entity, SimContext& ctx) {
    const u32 id = entity.entity_id();
    entity.set_last_update_tick(tick_count_);
    entity.tick_scroller();
    if (entity.is_unit()) {
        // A stun is counted down after the body has stood still for it. In the original that comes
        // before (exe 0x006afafe), but there the steering has seen it already (0x005d96d0), which
        // here is part of the motion. Looked up again, because a script may have removed the unit.
        PROFILE_ZONE("Sim::units");
        auto& unit = static_cast<Unit&>(entity);
        unit.move(SECONDS_PER_TICK, ctx);
        if (entity_registry_.find(id) == &unit) {
            unit.tick_stun();
            unit.help_of_itself(*this);
        }
    } else if (entity.is_projectile()) {
        PROFILE_ZONE("Sim::projectiles");
        static_cast<Projectile&>(entity).update(SECONDS_PER_TICK, entity_registry_, L_, terrain_.get());
    } else if (entity.is_collision_beam()) {
        // A beam is cast anew, not moved.
        PROFILE_ZONE("Sim::beams");
        tick_collision_beam(entity, entity_registry_, L_, terrain_.get(), this);
    } else if (entity.is_prop()) {
        static_cast<Prop&>(entity).tick_fall_motor();
    } else if (entity.is_decoy()) {
        static_cast<Decoy&>(entity).follow();
    } else if (entity.parent_entity_id() != 0) {
        // A plain entity on another one follows it: a shield its unit, the sphere of a
        // flare its projectile.
        auto* parent = entity_registry_.find(entity.parent_entity_id());
        if (parent && !parent->destroyed()) {
            const Place at = attached_place(*parent, entity);
            entity.set_position(at.position);
            entity.set_orientation(at.orientation);
        }
    }

    // After the entity's own update, which would undo it. Looked up again, because a script
    // may have removed the entity.
    if (auto* current = entity_registry_.find(id); current && !current->destroyed())
        current->tick_sink_away_motors();
}

/// Follow a unit an army has a blip of, as far as the army can tell
/// (exe 0x005c8660).
static void refresh_blip(BlipSnapshot& blip, const Unit& unit) {
    if (blip.flags & kReconNow) {
        blip.last_known_position = unit.position();
        blip.layer = layer_to_bit(unit.layer());
        blip.submerged = (blip.layer & 0x06) != 0; // Seabed, Sub
        blip.dead = unit.is_killed();
    }
    if (!(blip.flags & kReconLosNow)) return;
    if (blip.blueprint_id != unit.blueprint_id())
        blip.blueprint_id = unit.blueprint_id();
    if (blip.mesh_override != unit.mesh_override())
        blip.mesh_override = unit.mesh_override();
    if (blip.categories.size() != unit.categories().size())
        blip.categories = unit.categories();
    blip.last_known_orientation = unit.orientation();
    blip.health = unit.health();
    blip.max_health = unit.max_health();
    blip.fraction_complete = unit.fraction_complete();
    blip.scale_x = unit.scale_x();
    blip.scale_y = unit.scale_y();
    blip.scale_z = unit.scale_z();
    blip.footprint_x = unit.footprint_size_x();
    blip.footprint_z = unit.footprint_size_z();
    blip.mesh_extent_y = unit.mesh_extent_y();
    // Only a building is ever drawn from its blip.
    if (!blip.mobile && (blip.bone_matrices.empty() ||
                         blip.pose_revision != unit.pose_revision())) {
        blip.bone_matrices = unit.animated_bone_matrices();
        blip.pose_revision = unit.pose_revision();
    }
}

void SimState::look_around() {
    PROFILE_ZONE("Sim::visibility");
    if (!visibility_grid_) return;
    static_assert(MAX_VIS_ARMIES == map::VisibilityGrid::MAX_ARMIES);
    const u32 total = static_cast<u32>(army_count());
    const u32 armies = std::min(total, MAX_VIS_ARMIES);

    auto& grid = *visibility_grid_;
    grid.set_fog(fog_mode_ != FogMode::None);
    grid.set_explored(fog_mode_ != FogMode::Unexplored);
    // An army reads the grids of those that call it an ally (exe 0x005d0131), one hop and no
    // further.
    for (u32 viewer = 0; viewer < armies; ++viewer) {
        u32 shared = 0;
        for (u32 other = 0; other < armies; ++other)
            if (is_ally(static_cast<i32>(other), static_cast<i32>(viewer)))
                shared |= 1u << other;
        grid.set_sharing(viewer, shared);
    }

    for (u32 id : entity_registry_.ordered_intel_ids())
        if (auto* e = entity_registry_.find(id)) switch_intel(*e);

    // Each tick one army looks around; the others only follow what they have
    // in sight (exe 0x00751513).
    for (u32 army = 0; army < armies; ++army) {
        if (army == tick_count_ % total)
            tick_recon(army);
        else
            refresh_blips(army);
    }

    // For the log: how many intel triggers each brain has.
    if (osc::sim::intel_probe::enabled() && L_ &&
        tick_count_ % 250 == 0) {
        auto& c = osc::sim::intel_probe::g_counters;
        c.trigger_samples.fetch_add(1, std::memory_order_relaxed);
        for (auto& brain : armies_) {
            if (!brain || brain->lua_table_ref() < 0) continue;
            lua_rawgeti(L_, LUA_REGISTRYINDEX, brain->lua_table_ref());
            if (!lua_istable(L_, -1)) { lua_pop(L_, 1); continue; }
            lua_pushstring(L_, "IntelTriggerList");
            lua_rawget(L_, -2);
            if (lua_istable(L_, -1)) {
                int n_entries = luaL_getn(L_, -1); // Lua 5.0: no lua_objlen
                long cur = c.trigger_entries_max.load();
                while (n_entries > cur &&
                       !c.trigger_entries_max.compare_exchange_weak(
                           cur, static_cast<long>(n_entries))) {}
            }
            lua_pop(L_, 2);
        }
    }
}

void SimState::raster_intel(const PaintedIntel& painted, size_t layer,
                            bool add) {
    const auto& circle = painted.circles[layer];
    visibility_grid_->raster(static_cast<u32>(painted.army),
                             static_cast<map::IntelLayer>(layer), circle.at.x,
                             circle.at.z, circle.radius, add);
}

/// What scripts and the movement have done with the circles of one entity in this tick. All of it is at
/// the place that is published still: one that is switched on, and one that has to be where its
/// entity is, because that was warped or has come to a stop (exe 0x0067fd0f, 0x0067fbb0).
void SimState::switch_intel(Entity& entity) {
    static constexpr std::array<const char*, map::kIntelLayers> kTypes = {
        "Vision", "WaterVision",       "Radar",             "Sonar",
        "Omni",   "RadarStealthField", "SonarStealthField", "CloakField"};
    // Who was destroyed in this tick still sees in it: the circles go with the entity (exe 0x0067f16c).
    if (entity.destroyed()) return;
    auto& painted = entity.painted_intel();
    if (!painted) {
        // InitIntel names the army a scripted marker works for.
        const i32 army = !entity.is_unit() && entity.intel_army() >= 0
                             ? entity.intel_army()
                             : entity.army();
        if (army < 0 || army >= static_cast<i32>(MAX_VIS_ARMIES)) return;
        painted = std::make_unique<PaintedIntel>();
        painted->army = army;
    }

    const Vector3& at = entity.published_position();
    if (painted->revision != entity.intel_revision()) {
        painted->revision = entity.intel_revision();
        for (size_t layer = 0; layer < kTypes.size(); ++layer) {
            auto& circle = painted->circles[layer];
            const bool on = entity.is_intel_enabled(kTypes[layer]);
            // Whole units, as retail keeps it (exe 0x006951b8).
            const u32 radius = static_cast<u32>(
                std::max(0.0f, entity.get_intel_radius(kTypes[layer])));
            if (on == circle.on && radius == circle.radius) continue;
            if (circle.on) raster_intel(*painted, layer, false);
            if (!circle.on) circle.at = at;
            circle.on = on;
            circle.radius = radius;
            if (on) raster_intel(*painted, layer, true);
        }
    }

    bool now = entity.take_warp();
    if (entity.is_unit()) {
        const bool stopped = static_cast<Unit&>(entity).motion_state() ==
                             MotionHorzState::Stopped;
        now = now || (stopped && !painted->stopped);
        painted->stopped = stopped;
    }
    if (now)
        for (size_t layer = 0; layer < kTypes.size(); ++layer) put_intel(*painted, layer, at);
}

void SimState::put_intel(PaintedIntel& painted, size_t layer, const Vector3& at) {
    auto& circle = painted.circles[layer];
    if (!circle.on) return;
    circle.tick = tick_count_;
    if (at.x == circle.at.x && at.y == circle.at.y && at.z == circle.at.z) return;
    raster_intel(painted, layer, false);
    circle.at = at;
    raster_intel(painted, layer, true);
}

/// The circles go to the places that have just been published. Retail does not paint again each
/// tick but when the entity has moved a third of the radius, or when the circle has been there for a
/// while (exe 0x00776770).
void SimState::move_intel() {
    if (!visibility_grid_) return;
    PROFILE_ZONE("Sim::visibility");
    const u32 patience = faf_intel_raster_fast() ? 5 : 30;
    for (u32 id : entity_registry_.ordered_intel_ids()) {
        auto* e = entity_registry_.find(id);
        if (!e || !e->painted_intel()) continue;
        if (e->destroyed()) {
            take_away_intel(*e);
            continue;
        }
        PaintedIntel& painted = *e->painted_intel();
        const Vector3& at = e->published_position();
        for (size_t layer = 0; layer < painted.circles.size(); ++layer) {
            const auto& circle = painted.circles[layer];
            const f32 dx = at.x - circle.at.x;
            const f32 dy = at.y - circle.at.y;
            const f32 dz = at.z - circle.at.z;
            const f32 limit = static_cast<f32>(circle.radius) * 0.333f;
            if (dx * dx + dy * dy + dz * dz >= limit * limit || tick_count_ - circle.tick > patience)
                put_intel(painted, layer, at);
        }
    }
}

void SimState::take_away_intel(Entity& entity) {
    auto& painted = entity.painted_intel();
    if (!painted) return;
    if (visibility_grid_)
        for (size_t layer = 0; layer < painted->circles.size(); ++layer)
            if (painted->circles[layer].on) raster_intel(*painted, layer, false);
    painted.reset();
}

void SimState::tick_recon(u32 army) {
    if (!visibility_grid_ || army >= MAX_VIS_ARMIES) return;
    auto& blips = blips_[army];

    // Scripts run in between and may create, destroy and flush, so walk lists
    // of ids and look each one up again.
    std::vector<u32> gone;
    for (const auto& [id, blip] : blips) {
        const auto* source = entity_registry_.find(id);
        if (!source || source->destroyed() ||
            (source->is_decoy() && !entity_registry_.find(static_cast<const Decoy*>(source)->unit_id())))
            gone.push_back(id);
    }
    for (u32 id : gone) {
        const auto it = blips.find(id);
        if (it == blips.end()) continue;
        BlipSnapshot& blip = it->second;
        ReconSubject place{blip.last_known_position, blip.entity_army};
        place.submerged = blip.submerged;
        if (blip.mobile) {
            drop_blip(army, id);
        } else if (detect(place, army) & kReconLosNow) {
            if (ArmyBrain* brain = army_at(army)) influence(*brain).forget(id);
            drop_blip(army, id);
        } else {
            blip.flags |= kReconMaybeDead;
        }
    }

    std::vector<std::pair<u32, u8>> found;
    for (i32 owner = 0; owner < static_cast<i32>(army_count()); ++owner) {
        if (owner == static_cast<i32>(army)) continue;
        for (u32 id : entity_registry_.ordered_unit_ids(owner)) {
            auto* entity = entity_registry_.find(id);
            if (!entity || entity->destroyed()) continue;
            auto& unit = static_cast<Unit&>(*entity);
            const u8 before = unit.recon(army);
            const u8 now = recon_can_detect(unit, army);
            if (now == 0 && before == 0) continue;
            // Some things can never be detected (exe 0x005c7b5d).
            if (before == 0) {
                if (unit.has_category("VISIBLETORECON"))
                    found.emplace_back(id, now);
            } else if (now != 0 ||
                       ((before & kReconLosEver) && !unit.is_mobile())) {
                update_blip(army, unit, now);
                update_decoys(army, id);
            } else {
                drop_blip(army, id);
                drop_decoys(army, id);
            }
        }
    }
    for (const auto& [id, now] : found) {
        auto* entity = entity_registry_.find(id);
        if (!entity || entity->destroyed()) continue;
        update_blip(army, static_cast<Unit&>(*entity), now);
        tell_detected(id, army);
    }
}

/// unit:OnDetectedBy(army), for each new blip (exe 0x005c76be).
void SimState::tell_detected(u32 entity_id, u32 army) {
    const auto* entity = entity_registry_.find(entity_id);
    if (!L_ || !entity || entity->destroyed() || entity->lua_table_ref() < 0)
        return;
    const int top = lua_gettop(L_);
    lua_rawgeti(L_, LUA_REGISTRYINDEX, entity->lua_table_ref());
    lua_pushstring(L_, "OnDetectedBy");
    lua_gettable(L_, -2);
    if (lua_isfunction(L_, -1)) {
        lua_pushvalue(L_, -2);
        lua_pushnumber(L_, army + 1);
        if (lua_pcall(L_, 2, 0, 0) != 0)
            spdlog::warn("OnDetectedBy error: {}", lua_tostring(L_, -1));
    }
    lua_settop(L_, top);
}

InfluenceMap& SimState::influence(ArmyBrain& brain) {
    InfluenceMap& map = brain.influence();
    if (!map.size() && terrain_) map.fit(terrain_->map_width(), terrain_->map_height());
    return map;
}

void SimState::update_blip(u32 army, Unit& unit, u8 now) {
    BlipSnapshot& blip = blips_[army][unit.entity_id()];
    if (blip.entity_id == 0) {
        blip.entity_id = unit.entity_id();
        blip.entity_army = unit.army();
        blip.source_blueprint = unit.blueprint_id();
        blip.mobile = unit.is_mobile();
    }
    const u8 before = blip.flags;
    blip.flags = static_cast<u8>(kReconBlip | now | (before & kReconLosEver));
    if (now & kReconLosNow) blip.flags |= kReconLosEver;
    unit.set_recon(army, blip.flags);
    refresh_blip(blip, unit);
    if (ArmyBrain* brain = army_at(army)) influence(*brain).see(unit, unit.entity_id(), unit.position());
    fire_recon_events(army, unit.entity_id(), before, blip.flags);
}

namespace {
/// Nobody takes a blip for real that is not on the map (exe 0x00633530).
bool has_room_at(const Vector3& at, f32 margin, f32 x0, f32 z0, f32 x1, f32 z1) {
    return at.x - margin >= x0 && at.z - margin >= z0 && at.x + margin < x1 && at.z + margin < z1;
}
} // namespace

/// The false blips an army is given with the blip of a unit whose Jammer is on:
/// as many as the blueprint says (exe 0x005c8a50). They go when it is off.
void SimState::update_decoys(u32 army, u32 unit_id) {
    // Scripts hear of each, so nothing is held over a call.
    const auto unit = [&]() -> Unit* {
        auto* e = entity_registry_.find(unit_id);
        return e && !e->destroyed() ? static_cast<Unit*>(e) : nullptr;
    };
    const auto all = [&] {
        const auto it = decoys_.find(unit_id);
        return it == decoys_.end() ? std::vector<u32>{} : it->second;
    };
    const Unit* of = unit();
    if (!of || of->jammer().blips == 0) return;
    const i32 wanted = of->is_intel_enabled("Jammer") ? of->jammer().blips : 0;
    i32 given = 0;
    for (const u32 id : all()) {
        const auto* e = entity_registry_.find(id);
        if (!e || e->destroyed() || static_cast<const Decoy*>(e)->recon(army) == 0) continue;
        if (given < wanted) {
            ++given;
            update_decoy(army, id);
        } else {
            drop_blip(army, id);
        }
    }
    for (; given < wanted && (of = unit()); ++given) {
        // One that other armies have already is good for this one too.
        u32 decoy = 0;
        for (const u32 id : all()) {
            const auto* e = entity_registry_.find(id);
            if (!e || e->destroyed() || static_cast<const Decoy*>(e)->recon(army) != 0) continue;
            decoy = id;
            break;
        }
        if (decoy == 0) decoy = make_decoy(*of);
        update_decoy(army, decoy);
        tell_detected(unit_id, army);
    }
}

/// Somewhere around the unit: a whole number between JamRadius Min and Max, any
/// share of it, in any direction (exe 0x005c54b8).
u32 SimState::make_decoy(const Unit& unit) {
    auto& random = entity_registry_.sim_random();
    const Unit::Jammer& jammer = unit.jammer();
    const u32 span = static_cast<u32>(std::max(0, jammer.max_radius - jammer.min_radius));
    const f32 reach = static_cast<f32>(jammer.min_radius + static_cast<i32>(random.below(span)));
    const f32 z = random.gaussian(), x = random.gaussian();
    const f32 length = maths::length(x, z);
    const f32 far = length > 0 ? random.unit() * reach / length : 0.0f;
    const u32 unit_id = unit.entity_id();
    const u32 id = entity_registry_.register_entity(
        std::make_unique<Decoy>(unit, Vector3{x * far, 0, z * far}));
    decoys_[unit_id].push_back(id);
    return id;
}

/// One of them, detected where it is. It is known to be false for good once that
/// place has been in sight or in omni range (exe 0x005c8902-0x005c899f).
void SimState::update_decoy(u32 army, u32 id) {
    auto* e = entity_registry_.find(id);
    if (!e || e->destroyed()) return;
    auto& decoy = static_cast<Decoy&>(*e);
    const auto* of = entity_registry_.find(decoy.unit_id()); // dead or not
    if (!of || of->destroyed()) return;
    const auto* unit = static_cast<const Unit*>(of);
    const Vector3& at = decoy.position();
    const u8 before = decoy.recon(army);
    const u8 now = recon_can_detect(decoy, army);
    u8 flags = static_cast<u8>(kReconBlip | now | (before & (kReconLosEver | kReconKnownFake)));
    if (now & kReconLosNow) flags |= kReconLosEver | kReconKnownFake;
    ArmyBrain* brain = army_at(army);
    const f32 margin = std::max(unit->footprint_size_x(), unit->footprint_size_z());
    const bool on_the_map =
        confined_to_play(static_cast<i32>(army))
            ? has_room_at(at, margin, playable_x0_, playable_z0_, playable_x1_, playable_z1_)
            : !terrain_ || has_room_at(at, margin, 0, 0, static_cast<f32>(terrain_->map_width()),
                                       static_cast<f32>(terrain_->map_height()));
    if ((now & kReconOmni) || is_ally(static_cast<i32>(army), decoy.army()) || !on_the_map)
        flags |= kReconKnownFake;
    decoy.set_recon(army, flags);

    BlipSnapshot& blip = blips_[army][id];
    if (blip.entity_id == 0) {
        blip.entity_id = id;
        blip.entity_army = decoy.army();
        blip.source_blueprint = unit->blueprint_id();
        blip.mobile = unit->is_mobile();
    }
    blip.flags = flags;
    blip.last_known_position = at;
    blip.layer = layer_to_bit(unit->layer());
    blip.submerged = (blip.layer & 0x06) != 0;
    if (brain) influence(*brain).see(*unit, id, at);
    fire_recon_events(army, id, before, flags);
}

void SimState::drop_decoys(u32 army, u32 unit_id) {
    const auto it = decoys_.find(unit_id);
    if (it == decoys_.end()) return;
    for (const u32 id : std::vector<u32>(it->second)) drop_blip(army, id);
}

/// The scripts hear of it while the blip still answers as before, then it goes
/// (exe 0x005c7895, 0x005c78db).
void SimState::drop_blip(u32 army, u32 entity_id) {
    const auto it = blips_[army].find(entity_id);
    if (it == blips_[army].end()) return;
    fire_recon_events(army, entity_id, it->second.flags, 0);
    blips_[army].erase(entity_id);
    auto* entity = entity_registry_.find(entity_id);
    // A unit that lives keeps its blip, though nobody sees it (exe 0x005c61ed).
    const bool lives = entity && entity->is_unit() && !entity->destroyed() && !entity->is_killed();
    if (!lives && !any_blip_snapshot(entity_id)) end_blip(entity_id);
    if (!entity) return;
    if (entity->is_unit()) static_cast<Unit*>(entity)->set_recon(army, 0);
    if (!entity->is_decoy()) return;
    // A decoy that no army has any more is gone (exe 0x005c61fd).
    auto& decoy = static_cast<Decoy&>(*entity);
    decoy.set_recon(army, 0);
    if (decoy.used()) return;
    if (const auto of = decoys_.find(decoy.unit_id()); of != decoys_.end()) {
        std::erase(of->second, entity_id);
        if (of->second.empty()) decoys_.erase(of);
    }
    entity_registry_.unregister_entity(entity_id);
}

/// A false blip only goes along with its unit. That the unit was killed it is not told (exe
/// 0x005c8675 leaves out what +0x294 calls a fake, before 0x005c879f copies the dead byte):
/// it stays until the army looks round, and then goes with the jammer.
void SimState::refresh_blips(u32 army) {
    for (auto& [id, blip] : blips_[army]) {
        const auto* entity = entity_registry_.find(id);
        if (!entity || entity->destroyed()) continue;
        if (entity->is_unit()) refresh_blip(blip, static_cast<const Unit&>(*entity));
        else if (blip.flags & kReconNow) blip.last_known_position = entity->position();
    }
}

void SimState::fire_recon_events(u32 army, u32 entity_id, u8 before, u8 after) {
    static constexpr std::pair<u8, const char*> kEvents[] = {
        {kReconLosNow, "LOSNow"},
        {kReconRadar, "Radar"},
        {kReconSonar, "Sonar"},
        {kReconOmni, "Omni"},
    };
    for (const auto& [flag, name] : kEvents)
        if ((before ^ after) & flag)
            fire_on_intel_change(entity_id, army, name, (after & flag) != 0);
}

void SimState::fire_on_intel_change(u32 entity_id, u32 army_idx,
                                    const char* recon_type, bool val) {
    // Counted before anything is asked.
    if (osc::sim::intel_probe::enabled()) {
        auto& c = osc::sim::intel_probe::g_counters;
        if (std::strcmp(recon_type, "LOSNow") == 0)
            c.dispatched_losnow.fetch_add(1, std::memory_order_relaxed);
        else if (std::strcmp(recon_type, "Radar") == 0)
            c.dispatched_radar.fetch_add(1, std::memory_order_relaxed);
        else if (std::strcmp(recon_type, "Sonar") == 0)
            c.dispatched_sonar.fetch_add(1, std::memory_order_relaxed);
        else if (std::strcmp(recon_type, "Omni") == 0)
            c.dispatched_omni.fetch_add(1, std::memory_order_relaxed);
        {
            std::lock_guard<std::mutex> lock(
                osc::sim::intel_probe::g_counters.entity_mutex);
            auto& seen = osc::sim::intel_probe::g_counters.entities_seen;
            if (seen.insert(entity_id).second)
                c.distinct_entities.fetch_add(1, std::memory_order_relaxed);
        }
    }

    auto* brain = get_army(static_cast<i32>(army_idx));
    if (!brain || brain->lua_table_ref() < 0) return;

    lua_rawgeti(L_, LUA_REGISTRYINDEX, brain->lua_table_ref());
    int brain_tbl = lua_gettop(L_);

    // A method of the brain's class, so not a raw read.
    lua_pushstring(L_, "OnIntelChange");
    lua_gettable(L_, brain_tbl);
    if (!lua_isfunction(L_, -1)) {
        lua_pop(L_, 2); // pop non-function + brain_tbl
        return;
    }

    lua_pushvalue(L_, brain_tbl); // self (brain)

    push_blip(L_, entity_id);
    lua_pushstring(L_, recon_type);
    lua_pushboolean(L_, val ? 1 : 0);

    if (lua_pcall(L_, 4, 0, 0) != 0) {
        spdlog::warn("OnIntelChange error: {}", lua_tostring(L_, -1));
        lua_pop(L_, 1);
    }

    lua_pop(L_, 1); // pop brain_tbl
}

void SimState::abandon_army(i32 army) {
    const ArmyBrain* brain = get_army(army);
    if (!brain || !L_ || brain->lua_table_ref() < 0) return;
    lua_rawgeti(L_, LUA_REGISTRYINDEX, brain->lua_table_ref());
    const int self = lua_gettop(L_);
    lua_pushstring(L_, "AbandonedByPlayer");
    lua_gettable(L_, self);
    if (lua_isfunction(L_, -1)) {
        lua_pushvalue(L_, self);
        if (lua_pcall(L_, 1, 0, 0) != 0)
            spdlog::warn("AbandonedByPlayer error: {}", lua_tostring(L_, -1));
    }
    lua_settop(L_, self - 1);
}

// What the scripts told the interface: Sync.GameResult, rows of
// {army, "defeat"}. FAF puts a score behind the word.
void SimState::note_results() {
    if (!L_) return;
    const int top = lua_gettop(L_);
    lua_pushstring(L_, "Sync");
    lua_rawget(L_, LUA_GLOBALSINDEX);
    if (!lua_istable(L_, -1)) return lua_settop(L_, top);
    lua_pushstring(L_, "GameResult");
    lua_rawget(L_, -2);
    const int rows = lua_gettop(L_);
    for (int row = 1; lua_istable(L_, rows); ++row) {
        lua_rawgeti(L_, rows, row);
        if (!lua_istable(L_, -1)) break;
        lua_rawgeti(L_, -1, 1);
        lua_rawgeti(L_, -2, 2);
        ArmyBrain* brain = get_army(static_cast<i32>(lua_tonumber(L_, -2)) - 1);
        const std::string_view text = lua_isstring(L_, -1) ? lua_tostring(L_, -1) : "";
        const std::string_view word = text.substr(0, text.find(' '));
        if (brain && word == "victory") brain->set_state(BrainState::Victory);
        if (brain && word == "defeat") {
            // A script that fails because its army has lost is told from a fault of ours by this line
            // (shipped-script-faults.tsv).
            if (brain->state() != BrainState::Defeat)
                spdlog::debug("Army {} is defeated in tick {}", brain->index() + 1, tick_count_);
            brain->set_state(BrainState::Defeat);
        }
        if (brain && word == "draw") brain->set_state(BrainState::Draw);
        lua_settop(L_, rows);
    }
    lua_settop(L_, top);
}

namespace {

class DigestHash {
public:
    void integer(u64 value) {
        hash_ ^= value;
        hash_ *= 1099511628211ULL;
    }
    void boolean(bool value) { integer(value ? 1 : 0); }
    void number(f32 value) { integer(maths::bits(value)); }
    void number(f64 value) { integer(maths::bits(value)); }
    void string(const std::string& value) {
        integer(value.size());
        for (unsigned char c : value) integer(c);
    }
    u64 value() const { return hash_; }

private:
    u64 hash_ = 1469598103934665603ULL;
};

void hash_vector(DigestHash& h, const Vector3& v) {
    h.number(v.x);
    h.number(v.y);
    h.number(v.z);
}

void hash_command(DigestHash& h, const UnitCommand& command) {
    h.integer(static_cast<u64>(command.type));
    hash_vector(h, command.target_pos);
    h.integer(command.target_id);
    if (command.blip != 0) {
        h.integer(command.blip);
        h.boolean(command.blip_lost);
        h.boolean(command.unseen);
    }
    h.string(command.blueprint_id);
    if (!command.script_params.empty()) h.string(command.script_params);
    h.integer(command.command_id);
    h.string(command.source ? command.source : "");
    h.string(command.formation_name);
    h.number(command.formation_heading);
    if (command.type == CommandType::BuildFactory)
        h.boolean(command.factory_finish_pending);
    if (command.type == CommandType::Patrol) h.integer(command.made);
    h.boolean(command.formation != nullptr);
    if (command.formation) {
        h.boolean(command.formation->initialized());
        h.integer(command.formation->members().size());
        for (u32 id : command.formation->members()) h.integer(id);
        h.integer(command.formation->locations().size());
        for (const auto& location : command.formation->locations()) {
            h.integer(location.entity_id);
            hash_vector(h, location.position);
            hash_vector(h, location.authored_position);
            h.number(location.row);
            h.boolean(location.air);
            h.boolean(location.resolved);
            h.number(location.footprint);
            if (location.moving_slot) hash_vector(h, *location.moving_slot);
            if (location.turned) h.number(*location.turned);
            if (location.left) h.boolean(true);
        }
    }
}

struct LuaKey {
    int type = LUA_TNIL;
    lua_Number number = 0;
    bool boolean = false;
    std::string string;
};

bool lua_key_less(const LuaKey& a, const LuaKey& b) {
    if (a.type != b.type) return a.type < b.type;
    if (a.type == LUA_TNUMBER) return a.number < b.number;
    if (a.type == LUA_TBOOLEAN) return a.boolean < b.boolean;
    return a.string < b.string;
}

void push_lua_key(lua_State* L, const LuaKey& key) {
    if (key.type == LUA_TNUMBER) lua_pushnumber(L, key.number);
    else if (key.type == LUA_TBOOLEAN) lua_pushboolean(L, key.boolean);
    else lua_pushlstring(L, key.string.data(), key.string.size());
}

struct LuaDigestContext {
    std::map<const void*, u64> seen_tables;
    u64 next_table = 1;
};

void hash_lua_value(lua_State* L, int index, DigestHash& h,
                    LuaDigestContext& context, int depth);

void hash_lua_table(lua_State* L, int index, DigestHash& h,
                    LuaDigestContext& context, int depth) {
    const int table_index = index > 0 ? index : lua_gettop(L) + index + 1;
    const void* identity = lua_topointer(L, table_index);
    auto found = context.seen_tables.find(identity);
    if (found != context.seen_tables.end()) {
        h.integer(0x524546); // REF
        h.integer(found->second);
        return;
    }
    const u64 ordinal = context.next_table++;
    context.seen_tables.emplace(identity, ordinal);
    h.integer(0x5441424c45); // TABLE
    h.integer(ordinal);

    if (depth >= 16) {
        h.integer(0x4445505448); // DEPTH
        return;
    }

    std::vector<LuaKey> keys;
    lua_pushnil(L);
    while (lua_next(L, table_index) != 0) {
        const int type = lua_type(L, -2);
        LuaKey key;
        key.type = type;
        if (type == LUA_TNUMBER) {
            key.number = lua_tonumber(L, -2);
            keys.push_back(std::move(key));
        } else if (type == LUA_TBOOLEAN) {
            key.boolean = lua_toboolean(L, -2) != 0;
            keys.push_back(std::move(key));
        } else if (type == LUA_TSTRING) {
            const char* text = lua_tostring(L, -2);
            key.string.assign(text ? text : "", lua_strlen(L, -2));
            keys.push_back(std::move(key));
        }
        lua_pop(L, 1);
    }
    std::sort(keys.begin(), keys.end(), lua_key_less);
    h.integer(keys.size());
    for (const auto& key : keys) {
        h.integer(static_cast<u64>(key.type));
        if (key.type == LUA_TNUMBER) h.number(static_cast<f32>(key.number));
        else if (key.type == LUA_TBOOLEAN) h.boolean(key.boolean);
        else h.string(key.string);
        push_lua_key(L, key);
        lua_rawget(L, table_index);
        hash_lua_value(L, -1, h, context, depth + 1);
        lua_pop(L, 1);
    }
}

void hash_lua_value(lua_State* L, int index, DigestHash& h,
                    LuaDigestContext& context, int depth) {
    const int type = lua_type(L, index);
    h.integer(static_cast<u64>(type));
    switch (type) {
    case LUA_TNIL:
        break;
    case LUA_TBOOLEAN:
        h.boolean(lua_toboolean(L, index) != 0);
        break;
    case LUA_TNUMBER:
        h.number(static_cast<f32>(lua_tonumber(L, index)));
        break;
    case LUA_TSTRING: {
        const char* text = lua_tostring(L, index);
        h.string(std::string(text ? text : "", lua_strlen(L, index)));
        break;
    }
    case LUA_TTABLE:
        hash_lua_table(L, index, h, context, depth);
        break;
    default:
        // Addresses differ between two runs, so only the type counts; what they hold is reached
        // from the tables and frames below.
        break;
    }
}

void hash_lua_ref(lua_State* L, int ref, DigestHash& h,
                  LuaDigestContext& context) {
    // The number of a reference is an accident of the Lua state. Whether there is one counts,
    // and what it holds.
    h.boolean(L && ref >= 0);
    if (!L || ref < 0) return;
    lua_rawgeti(L, LUA_REGISTRYINDEX, ref);
    hash_lua_value(L, -1, h, context, 0);
    lua_pop(L, 1);
}

void hash_coroutine(lua_State* co, DigestHash& h,
                    LuaDigestContext& context) {
    if (!co) {
        h.integer(0);
        return;
    }
    h.integer(static_cast<u64>(lua_gettop(co)));
    for (int level = 0;; ++level) {
        lua_Debug ar{};
        if (!lua_getstack(co, level, &ar)) break;
        h.integer(static_cast<u64>(level));
        if (lua_getinfo(co, "Sln", &ar)) {
            h.string(ar.source ? ar.source : "");
            h.integer(static_cast<u64>(static_cast<u32>(ar.linedefined)));
            h.integer(static_cast<u64>(static_cast<u32>(ar.currentline)));
            h.string(ar.name ? ar.name : "");
        }
        for (int local = 1;; ++local) {
            const char* name = lua_getlocal(co, &ar, local);
            if (!name) break;
            h.string(name);
            hash_lua_value(co, -1, h, context, 0);
            lua_pop(co, 1);
        }
    }
}

} // namespace

u64 SyncDigest::aggregate() const {
    DigestHash h;
    h.integer(clock_rng_ids);
    h.integer(armies);
    h.integer(scheduler);
    h.integer(entities);
    h.integer(unit_orders);
    h.integer(weapons);
    h.integer(economy_events);
    h.integer(lua_state);
    return h.value();
}

const char* SyncDigest::first_difference(const SyncDigest& other) const {
    if (clock_rng_ids != other.clock_rng_ids) return "clock_rng_ids";
    if (armies != other.armies) return "armies";
    if (scheduler != other.scheduler) return "scheduler";
    if (entities != other.entities) return "entities";
    if (unit_orders != other.unit_orders) return "unit_orders";
    if (weapons != other.weapons) return "weapons";
    if (economy_events != other.economy_events) return "economy_events";
    if (lua_state != other.lua_state) return "lua_state";
    return nullptr;
}

SyncDigest SimState::compute_sync_digest() const {
    SyncDigest digest;

    DigestHash clock;
    clock.integer(tick_count_);
    clock.number(game_time_);
    clock.integer(sim_random_.seed_value());
    clock.integer(sim_random_.draws());
    clock.boolean(sim_random_.has_spare());
    clock.number(sim_random_.spare());
    clock.integer(entity_registry_.next_entity_id());
    // Not the number of the next thread, which says who watches: scripts of both games start
    // some for the watched army alone, and when another is watched. The 1 stands for it in
    // tests/data/determinism-digest.tsv.
    clock.integer(1);
    clock.integer(next_command_id_);
    clock.integer(command_delay_);
    clock.boolean(game_ended_);
    clock.string(victory_condition_);
    clock.string(share_condition_);
    clock.integer(static_cast<u64>(fog_mode_));
    digest.clock_rng_ids = clock.value();

    DigestHash armies;
    LuaDigestContext lua_context;
    DigestHash lua;
    armies.integer(armies_.size());
    for (const auto& brain_ptr : armies_) {
        const auto& brain = *brain_ptr;
        armies.integer(static_cast<u64>(static_cast<u32>(brain.index())));
        armies.string(brain.name());
        armies.integer(static_cast<u64>(static_cast<u32>(brain.faction())));
        armies.boolean(brain.is_human());
        armies.boolean(brain.is_civilian());
        armies.integer(static_cast<u64>(brain.state()));
        armies.boolean(brain.is_out_of_game());
        const auto hash_resource = [&](const ResourceState& r) {
            armies.number(r.income);
            armies.number(r.requested);
            armies.number(r.used);
            armies.number(r.stored);
            armies.number(r.max_storage);
            armies.number(r.overflow);
        };
        hash_resource(brain.economy().mass);
        hash_resource(brain.economy().energy);
        armies.number(brain.mass_efficiency());
        armies.number(brain.energy_efficiency());
        armies.integer(static_cast<u64>(static_cast<u32>(brain.unit_cap())));
        armies.number(brain.handicap());
        hash_vector(armies, brain.start_position());
        armies.integer(static_cast<u64>(static_cast<u32>(
            brain.current_enemy_index())));
        armies.integer(brain.commands_issued());
        armies.string(brain.last_command());
        armies.integer(brain.last_command_tick());
        armies.integer(brain.next_platoon_id());
        armies.string(brain.current_plan_);
        armies.boolean(brain.resource_sharing_);
        armies.number(brain.economy_.mass.shared);
        armies.number(brain.economy_.energy.shared);
        armies.number(brain.economy_.mass.given);
        armies.number(brain.economy_.energy.given);
        // In the order they were issued, which matters.
        for (const auto& [restrict, expression] :
             brain.build_restrictions_.ops()) {
            armies.boolean(restrict);
            armies.string(expression);
        }
        std::vector<std::pair<std::string, f64>> army_stats(
            brain.stats_.begin(), brain.stats_.end());
        std::sort(army_stats.begin(), army_stats.end());
        for (const auto& [name, value] : army_stats) {
            armies.string(name);
            armies.number(value);
        }
        for (const auto& trigger : brain.stats_triggers_) {
            armies.string(trigger.stat);
            armies.string(trigger.trigger_name);
            armies.string(trigger.comparator);
            armies.number(trigger.value);
        }
        std::vector<std::pair<i32, u32>> reservations(
            brain.reserved_deposits_.begin(), brain.reserved_deposits_.end());
        std::sort(reservations.begin(), reservations.end());
        for (const auto& [deposit, builder] : reservations) {
            armies.integer(static_cast<u64>(static_cast<u32>(deposit)));
            armies.integer(builder);
        }
        // GetListOfUnits reads this list, so it is part of the state.
        for (u32 id : entity_registry_.ordered_unit_ids(brain.index()))
            armies.integer(id);
        for (size_t other = 0; other < armies_.size(); ++other)
            armies.integer(static_cast<u64>(brain.get_alliance(
                static_cast<i32>(other))));
        for (const auto& [bp, stats] : brain.blueprint_stats()) {
            armies.string(bp);
            std::vector<std::string> categories(stats.categories.begin(),
                                                stats.categories.end());
            std::sort(categories.begin(), categories.end());
            for (const auto& category : categories) armies.string(category);
            for (const auto& [name, value] : stats.values) {
                armies.string(name);
                armies.number(value);
            }
        }
        armies.integer(brain.platoon_count());
        for (size_t i = 0; i < brain.platoon_count(); ++i) {
            const auto* platoon = brain.platoon_at(i);
            if (!platoon) continue;
            armies.integer(platoon->platoon_id());
            armies.string(platoon->name());
            armies.string(platoon->plan_name());
            armies.boolean(platoon->destroyed());
            armies.boolean(platoon->uniquely_named());
            armies.integer(platoon->created_tick());
            armies.string(platoon->formation_override());
            armies.integer(platoon->squad_formations().size());
            for (const auto& [squad, formation] : platoon->squad_formations()) {
                armies.string(squad);
                armies.string(formation);
            }
            armies.integer(platoon->unit_ids().size());
            for (u32 id : platoon->unit_ids()) {
                armies.integer(id);
                armies.string(platoon->get_unit_squad(id));
            }
            hash_lua_ref(L_, platoon->lua_table_ref(), lua, lua_context);
        }
        hash_lua_ref(L_, brain.lua_table_ref(), lua, lua_context);
    }
    digest.armies = armies.value();

    DigestHash scheduler;
    scheduler.boolean(command_scheduler_.lockstep());
    scheduler.integer(command_scheduler_.next_sequence());
    for (u32 source : command_scheduler_.sources()) {
        scheduler.integer(source);
        scheduler.integer(command_scheduler_.confirmed_frame(source));
    }
    command_scheduler_.for_each_pending([&](const ScheduledCommand& command) {
        scheduler.integer(command.exec_tick);
        scheduler.integer(command.source);
        scheduler.integer(command.sequence);
        scheduler.boolean(command.clear_existing);
        for (u32 id : command.unit_ids) scheduler.integer(id);
        hash_command(scheduler, command.command);
    });
    digest.scheduler = scheduler.value();

    DigestHash entities;
    DigestHash orders;
    DigestHash weapons;
    // Usually empty here; within a beat the order of the coming OnDestroy calls counts.
    if (!pending_destruction_.empty()) {
        entities.string("pending-projectile-destruction");
        entities.integer(pending_destruction_.size());
        for (const auto id : pending_destruction_)
            entities.integer(id);
    }
    for (const BoundedProp& p : bounded_props_) {
        entities.integer(static_cast<u32>(p.priority));
        entities.integer(p.tick);
        entities.integer(p.id);
    }
    const auto ids = entity_registry_.ordered_ids();
    entities.integer(ids.size());
    for (u32 id : ids) {
        const Entity* entity = entity_registry_.find(id);
        if (!entity) continue;
        entities.integer(id);
        entities.integer(static_cast<u64>(static_cast<u32>(entity->army())));
        entities.string(entity->blueprint_id());
        entities.boolean(entity->destroyed());
        entities.boolean(entity->is_killed());
        entities.boolean(entity->do_not_target());
        entities.boolean(entity->reclaimable());
        hash_vector(entities, entity->position());
        // Shots are decided by the published positions, so they belong to the state.
        hash_vector(entities, entity->published_position());
        hash_vector(entities, entity->previous_published_position());
        entities.number(entity->published_motion_scale());
        entities.number(entity->staged_motion_scale());
        // Which of several a shot of vanilla's takes (EntityRegistry::in_grid_order).
        if (shots_ask_the_grid()) entities.integer(entity->in_cells_since());
        hash_vector(entities, {entity->orientation().x, entity->orientation().y,
                               entity->orientation().z});
        entities.number(entity->orientation().w);
        entities.number(entity->health());
        entities.number(entity->max_health());
        entities.number(entity->regen_rate());
        entities.number(entity->fraction_complete());
        entities.integer(entity->last_update_tick());
        entities.integer(entity->parent_entity_id());
        entities.integer(static_cast<u64>(static_cast<u32>(
            entity->parent_bone())));
        for (const auto& child : entity->children()) {
            entities.integer(child.entity_id);
            entities.integer(static_cast<u64>(static_cast<u32>(child.bone)));
        }
        std::vector<std::string> intel_names;
        for (const auto& [name, state] : entity->intel_states())
            intel_names.push_back(name);
        std::sort(intel_names.begin(), intel_names.end());
        for (const auto& name : intel_names) {
            const auto& state = entity->intel_states().at(name);
            entities.string(name);
            entities.number(state.radius);
            entities.boolean(state.enabled);
        }
        if (entity->is_decoy()) {
            const auto& decoy = static_cast<const Decoy&>(*entity);
            entities.integer(decoy.unit_id());
            hash_vector(entities, decoy.offset());
            for (u32 army = 0; army < army_count(); ++army) entities.integer(decoy.recon(army));
        }
        if (entity->is_collision_beam()) {
            entities.boolean(entity->beam_enabled());
            hash_vector(entities, entity->beam_origin());
            hash_vector(entities, entity->beam_endpoint());
            entities.integer(entity->beam_launcher_id());
            entities.integer(static_cast<u64>(static_cast<u32>(
                entity->beam_weapon_index())));
            entities.integer(static_cast<u64>(static_cast<u32>(
                entity->beam_check_countdown())));
            entities.integer(static_cast<u64>(static_cast<u32>(
                entity->beam_check_interval())));
        }

        if (entity->is_unit()) {
            const auto& unit = static_cast<const Unit&>(*entity);
            entities.string(unit.unit_id());
            entities.string(unit.layer());
            entities.string(unit.motion_type_);
            entities.boolean(unit.is_being_built_);
            entities.integer(static_cast<u64>(unit.stat_membership_));
            entities.number(unit.work_progress());
            entities.integer(unit.build_target_id());
            entities.boolean(unit.is_paused());
            entities.boolean(unit.busy());
            entities.boolean(unit.block_command_queue());
            entities.integer(static_cast<u64>(static_cast<u32>(unit.fire_state())));
            entities.integer(static_cast<u64>(static_cast<u32>(unit.stun_ticks())));
            entities.integer(unit.shield_entity_id());
            entities.number(unit.fuel_ratio());
            entities.boolean(unit.fuel_empty_);
            entities.number(unit.fuel_use_time_);
            if (unit.fuel_recharge_rate_ != 0 || unit.refueling_multiplier_ != 1 ||
                unit.refueling_engaged_) {
                entities.string("fuel-recharge-723");
                entities.number(unit.fuel_recharge_rate_);
                entities.number(unit.refueling_multiplier_);
                entities.boolean(unit.refueling_engaged_);
            }
            entities.integer(unit.transport_id());
            // Nothing is added while there is none, so that other games keep their digest.
            if (unit.staging_phase_ != Unit::StagingPhase::None ||
                unit.reserved_transport_ || !unit.approaching_cargo_.empty() ||
                unit.staging_repair_request_) {
                entities.string("air-staging-742");
                entities.integer(static_cast<u64>(unit.staging_phase_));
                entities.integer(unit.staging_platform_);
                entities.integer(unit.staging_command_id_);
                entities.integer(unit.command_generation_);
                entities.integer(unit.staging_command_generation_);
                entities.integer(static_cast<u32>(unit.staging_army_));
                entities.integer(unit.reserved_transport_);
                entities.integer(static_cast<u32>(unit.reserved_slot_.anchor));
                for (auto id : unit.approaching_cargo_) entities.integer(id);
                const auto& state = unit.navigator_.air_flight_state().body;
                hash_vector(entities, state.angular_momentum);
                hash_vector(entities, state.previous_velocity);
                entities.boolean(state.initialized);
                entities.boolean(unit.staging_repair_request_.has_value());
                if (unit.staging_repair_request_) {
                    entities.integer(unit.repair_platform_);
                    entities.integer(static_cast<u32>(unit.repair_army_));
                    for (auto v : unit.staging_repair_request_->desired) entities.number(v);
                    for (auto v : unit.staging_repair_request_->credit) entities.number(v);
                }
            }
            if (const auto& order = unit.transport_order_; order.order != 0 || !unit.pickup_.units.empty()) {
                entities.string("transport-order");
                entities.integer(order.order);
                entities.boolean(order.going);
                entities.integer(static_cast<u32>(order.rest));
                entities.boolean(unit.pickup_.ready);
                hash_vector(entities, unit.pickup_.at);
                for (u32 id : unit.pickup_.units) entities.integer(id);
                if (order.load) {
                    entities.integer(static_cast<u64>(order.load->step));
                    entities.integer(static_cast<u32>(order.load->waited));
                }
                if (order.unload) {
                    entities.integer(static_cast<u64>(order.unload->step));
                    entities.integer(static_cast<u32>(order.unload->launched));
                }
                if (order.board) {
                    entities.integer(static_cast<u64>(order.board->step));
                    entities.integer(static_cast<u32>(order.board->tries));
                    entities.number(order.board->lift);
                }
            }
            entities.integer(static_cast<u64>(static_cast<u32>(
                unit.transport_class_)));
            entities.integer(static_cast<u64>(static_cast<u32>(
                unit.transport_capacity_)));
            entities.number(unit.speed_mult_);
            if (unit.on_alt_footprint_) entities.boolean(true);
            for (u32 cargo : unit.cargo_ids()) entities.integer(cargo);
            entities.number(unit.current_airspeed());
            entities.number(unit.current_altitude_);
            if (unit.is_air_unit()) {
                const auto& nav=unit.navigator_;
                const auto& flight=nav.flight_state_;
                entities.boolean(flight.body.initialized);
                hash_vector(entities,flight.body.angular_momentum);
                hash_vector(entities,flight.body.previous_velocity);
                entities.number(flight.filtered_ground);
                entities.boolean(nav.air_hold_initialized_);
                hash_vector(entities,nav.air_hold_target_);
                hash_vector(entities,nav.air_final_forward_);
                entities.boolean(nav.air_moving_down_);
                entities.boolean(nav.air_landed_);
                if (nav.air_down_) entities.string("sent-down");
                if (nav.air_place_height_) entities.number(*nav.air_place_height_);
                entities.boolean(unit.air_can_fly_low_);
                entities.number(unit.ground_collision_offset_);
            }
            entities.number(unit.heading());
            entities.number(unit.pitch_angle());
            entities.number(unit.bank_angle());
            entities.number(unit.max_speed_);
            entities.number(unit.max_acceleration_);
            entities.number(unit.max_steer_force_);
            entities.number(unit.max_brake_);
            entities.number(unit.reverse_speed_);
            entities.integer(unit.footprint_flags_);
            entities.number(unit.backup_distance_);
            entities.number(unit.surface_turn_rate_degrees_);
            entities.number(unit.turn_radius_);
            entities.boolean(unit.rotate_on_spot_);
            entities.number(unit.rotate_on_spot_threshold_);
            entities.number(unit.accel_mult_);
            entities.number(unit.turn_mult_);
            entities.number(unit.break_off_distance_mult_);
            entities.number(unit.break_off_trigger_mult_);
            hash_vector(entities, unit.velocity());
            entities.boolean(unit.motion_ballistic());
            entities.boolean(unit.ground_impact_dispatched_);
            hash_vector(entities, unit.angular_velocity_);
            entities.boolean(unit.pushed());
            entities.integer(unit.pushed_ticks());
            // Were the engine's own veterancy, and below its own overcharge. They only keep
            // tests/data/determinism-digest.tsv as it is, and can go when that is written anew.
            entities.integer(0);
            entities.integer(0);
            for (const auto& [attacker, damage] : unit.damage_contributions_) {
                entities.integer(attacker);
                entities.number(damage);
            }
            for (int bit = 0; bit <= 8; ++bit)
                entities.boolean(unit.get_script_bit(bit));

            const auto hash_unit_economy = [&](const UnitEconomy& economy) {
                entities.number(economy.production_mass);
                entities.number(economy.production_energy);
                entities.number(economy.reclaim_mass);
                entities.number(economy.reclaim_energy);
                entities.number(economy.consumption_mass);
                entities.number(economy.consumption_energy);
                entities.boolean(economy.production_active);
                entities.boolean(economy.consumption_active);
                entities.boolean(economy.maintenance_active);
                entities.number(economy.energy_maintenance_override);
                entities.number(economy.storage_mass);
                entities.number(economy.storage_energy);
                for (const auto& pair : {economy.request.desired, economy.request.credit})
                    for (const f64 value : pair) entities.number(value);
                entities.number(economy.share);
            };
            hash_unit_economy(unit.economy_);
            // A rally point is one Move; the rest of the list when there is more.
            const auto& tells = unit.factory_orders_;
            entities.boolean(!tells.empty());
            hash_vector(entities, tells.empty() ? Vector3{} : tells.front().target_pos);
            if (tells.size() > 1 || (tells.size() == 1 && tells.front().type != CommandType::Move))
                for (const auto& order : tells) hash_command(entities, order);
            if (unit.block_command_queue_) entities.integer(unit.begun_order_);
            entities.integer(unit.task_.command_id);
            entities.number(unit.build_time_);
            entities.number(unit.build_cost_mass_);
            entities.number(unit.build_cost_energy_);
            entities.integer(unit.reclaim_target_id());
            entities.number(unit.reclaim_.rate);
            if (unit.task_.work != Unit::Work::None) {
                entities.integer(static_cast<u64>(unit.task_.work));
                entities.integer(unit.task_.order);
                entities.boolean(unit.task_.engaged);
            }
            if (unit.is_being_built_) entities.integer(unit.last_work_tick_);
            if (unit.task_.work == Unit::Work::Launch) {
                entities.integer(static_cast<u64>(unit.launch_.step));
                entities.boolean(unit.launch_.fired);
                entities.integer(unit.launch_.again);
            }
            if (unit.closed_in_order_ != 0) {
                entities.integer(unit.closed_in_order_);
                entities.integer(unit.closed_in_target_.entity);
                if (unit.closed_in_target_.place) hash_vector(entities, *unit.closed_in_target_.place);
            }
            if (unit.layer_change_.tick != 0) {
                entities.string("layer-change-997");
                entities.integer(static_cast<u64>(unit.layer_change_.tick));
                hash_vector(entities, unit.layer_change_.to);
            }
            if (unit.pod_.order != 0) {
                entities.string("pod-assist-997");
                entities.integer(unit.pod_.order);
                entities.integer(unit.pod_.home);
                entities.integer(static_cast<u64>(unit.pod_.step));
                entities.integer(unit.pod_.wake);
            }
            if (unit.errand_.order != 0) {
                entities.integer(unit.errand_.order);
                entities.integer(static_cast<u64>(unit.errand_.type));
                entities.integer(unit.errand_.target);
                entities.integer(unit.errand_.look_again);
                if (unit.patrol_.at_end) entities.integer(unit.patrol_.order);
                if (unit.patrol_.under_way) entities.boolean(true);
            }
            if (unit.guards_for_one_job_) entities.boolean(true);
            if (unit.work_walk_.under_way) {
                entities.integer(unit.work_walk_.order);
                entities.integer(unit.work_walk_.subject);
            }
            if (unit.site_.clearing != 0 || unit.site_.wreck != 0 || unit.site_.share != 0) {
                entities.integer(unit.site_.order);
                entities.integer(unit.site_.clearing);
                entities.integer(unit.site_.wreck);
                entities.number(unit.site_.share);
            }
            if (unit.in_place_.order != 0) {
                entities.integer(unit.in_place_.order);
                hash_vector(entities, unit.in_place_.at);
            }
            if (unit.own_place_.order != 0) {
                entities.integer(unit.own_place_.order);
                hash_vector(entities, unit.own_place_.at);
            }
            if (unit.post_.place) {
                entities.integer(unit.post_.order);
                hash_vector(entities, *unit.post_.place);
            }
            if (unit.guards_.ring)
                for (const auto& slot : unit.guards_.ring->locations()) {
                    entities.integer(slot.entity_id);
                    if (slot.moving_slot) hash_vector(entities, *slot.moving_slot);
                    if (slot.turned) entities.number(*slot.turned);
                }
            if (unit.work_walk_.asked != 0 || unit.work_walk_.look_again != 0) {
                entities.integer(unit.work_walk_.order);
                entities.integer(unit.work_walk_.asked);
                entities.integer(unit.work_walk_.look_again);
            }
            entities.integer(unit.repair_target_id());
            entities.number(unit.repair_build_time_);
            entities.number(unit.repair_cost_mass_);
            entities.number(unit.repair_cost_energy_);
            entities.integer(unit.capture_target_id());
            entities.number(unit.capture_ ? static_cast<f64>(unit.capture_->ticks) : 0.0);
            entities.number(unit.capture_ ? static_cast<f64>(unit.capture_->done) : 0.0);
            entities.boolean(unit.capturable_);
            entities.boolean(unit.is_being_captured());
            entities.boolean(unit.repeat_build_queue_);
            entities.integer(static_cast<u64>(
                static_cast<u8>(unit.motion_state_)));
            entities.number(unit.surface_threat_);
            entities.number(unit.air_threat_);
            entities.number(unit.sub_threat_);
            entities.number(unit.economy_threat_);
            entities.boolean(unit.is_enhancing());
            entities.boolean(unit.immobile_);
            entities.number(unit.shield_ratio_);
            entities.integer(static_cast<u64>(static_cast<u32>(
                unit.nuke_silo_ammo_)));
            entities.integer(static_cast<u64>(static_cast<u32>(
                unit.tactical_silo_ammo_)));
            // Nothing is added while there is none, so that other games keep their digest.
            for (const auto& made : unit.finished_products_) {
                entities.string("repeat-order");
                entities.integer(made.command_id);
                entities.string(made.blueprint_id);
                entities.integer(static_cast<u64>(made.count));
            }
            if (const auto& help = unit.factory_help_; !help.build.blueprint_id.empty()) {
                entities.string("factory-help");
                entities.integer(help.guard);
                entities.string(help.build.blueprint_id);
                entities.integer(help.own);
                entities.integer(help.of);
                entities.boolean(help.rolls_out);
            }
            if (unit.script_task_.ref >= 0) {
                entities.string("script-task");
                entities.integer(static_cast<u64>(unit.script_task_.wait));
            }
            if (const auto& missile = unit.silo_build_impl_; missile.request || !unit.silo_builds_.empty()) {
                entities.string("silo-builds");
                for (const bool nuke : unit.silo_builds_) entities.boolean(nuke);
                entities.integer(static_cast<u64>(missile.step));
                entities.number(missile.cur_segments);
                for (const f64 v : missile.bank) entities.number(v);
                if (missile.request) for (const f64 v : missile.request->credit) entities.number(v);
            }
            entities.integer(unit.creator_id_);
            entities.integer(0);
            entities.boolean(unit.overcharge_paused_);
            entities.boolean(unit.cloaked_);
            entities.boolean(unit.radar_stealth_);
            entities.boolean(unit.sonar_stealth_);
            entities.boolean(unit.auto_mode_);
            entities.integer(unit.focus_entity_id_);
            entities.integer(unit.last_attacker_id_);
            entities.number(unit.elevation_override_);

            auto hash_strings = [&](const auto& set) {
                std::vector<std::string> values(set.begin(), set.end());
                std::sort(values.begin(), values.end());
                for (const auto& value : values) entities.string(value);
            };
            // By the accessor: SimState is no friend of Entity.
            hash_strings(unit.categories());
            hash_strings(unit.toggle_caps_);
            hash_strings(unit.unit_states_);
            hash_strings(unit.command_caps_);
            // Empty unless a script has used AlterArmor.
            for (const auto& [damage_type, multiplier] :
                 unit.armor_multipliers_) {
                entities.string(damage_type);
                entities.number(multiplier);
            }
            // In the order they were issued, which matters.
            for (const auto& [restrict, expression] :
                 unit.build_restrictions_.ops()) {
                entities.boolean(restrict);
                entities.string(expression);
            }
            std::vector<std::pair<std::string, f64>> unit_stats(
                unit.stats_.begin(), unit.stats_.end());
            std::sort(unit_stats.begin(), unit_stats.end());
            for (const auto& [name, value] : unit_stats) {
                entities.string(name);
                entities.number(value);
            }
            std::vector<u32> adjacent(unit.adjacent_unit_ids_.begin(),
                                      unit.adjacent_unit_ids_.end());
            std::sort(adjacent.begin(), adjacent.end());
            for (u32 adjacent_id : adjacent) entities.integer(adjacent_id);

            entities.boolean(unit.air_winged_);
            entities.number(unit.air_idle_time_);
            entities.number(unit.min_airspeed_);
            entities.number(unit.combat_turn_speed_);
            entities.number(unit.engage_distance_);
            entities.number(unit.break_off_trigger_);
            entities.number(unit.break_off_distance_);
            entities.integer(unit.air_attack_order_);
            entities.boolean(unit.air_engaged_);
            hash_vector(entities, {static_cast<f32>(unit.air_combat_.phase),
                                   static_cast<f32>(unit.air_combat_.until),
                                   static_cast<f32>(unit.air_combat_.turning)});

            const auto& nav = unit.navigator();
            hash_vector(entities, nav.goal_);
            entities.integer(static_cast<u64>(nav.status_));
            entities.boolean(nav.speed_through_goal_);
            entities.number(nav.current_speed_);
            if (nav.route_) {
                const Route& route = *nav.route_;
                const auto ogrid = [&](map::Ogrid o) {
                    entities.integer(static_cast<u64>(static_cast<i64>(o.x)));
                    entities.integer(static_cast<u64>(static_cast<i64>(o.z)));
                };
                entities.string("route");
                entities.integer(static_cast<u64>(route.state_));
                for (const map::Ogrid o : {route.at_, route.target_, route.goal_, route.blocked_at_})
                    ogrid(o);
                entities.boolean(route.next_goal_.has_value());
                if (route.next_goal_) ogrid(*route.next_goal_);
                if (route.dead_end_.goal != map::Ogrid{-1, -1}) {
                    ogrid(route.dead_end_.from);
                    ogrid(route.dead_end_.goal);
                    entities.integer(route.dead_end_.openings);
                }
                entities.integer(route.path_.size());
                for (const map::PathCell c : route.path_)
                    entities.integer(static_cast<u64>(c.z) << 16 | c.x);
                for (const int count : {route.retries_, route.restarts_, route.retry_in_, route.stood_})
                    entities.integer(static_cast<u64>(count));
                for (const bool flag : {route.old_path_, route.gave_up_, route.start_clear_,
                                        route.interrupted_, route.heed_all_, route.next_step_})
                    entities.boolean(flag);
                entities.integer(route.start_in_);
                if (route.in_formation_) {
                    entities.integer(route.leader_);
                    entities.boolean(route.leader_waits_);
                    if (route.slot_) hash_vector(entities, *route.slot_);
                    if (route.lost_on_) entities.integer(*route.lost_on_);
                }
                entities.number(route.progress_);
                entities.integer(route.last_look_);
                entities.integer(route.requests_);
            }
            entities.boolean(nav.contact_interrupted_);
            entities.boolean(nav.sidestep_);
            hash_vector(entities, nav.local_target_);
            entities.integer(nav.local_stop_type_);
            entities.boolean(nav.stop_requested_);
            entities.integer(nav.prediction_.partner);
            entities.integer(nav.prediction_.due_tick);
            hash_vector(entities, nav.prediction_.partner_position);
            entities.boolean(nav.prediction_.pending);
            entities.integer(nav.spline_index_);
            entities.integer(nav.spline_path_type_);
            hash_vector(entities, nav.spline_target_);
            hash_vector(entities, nav.spline_committed_position_);
            const auto hash_spline_point = [&](const SurfaceSplinePoint& point) {
                hash_vector(entities, point.position);
                hash_vector(entities, point.forward);
                hash_vector(entities, point.velocity);
                entities.integer(point.mode);
            };
            hash_spline_point(nav.spline_continuation_);
            entities.integer(nav.surface_spline_.size());
            for (const auto& point : nav.surface_spline_) hash_spline_point(point);
            orders.integer(id);
            orders.integer(unit.command_queue().size());
            orders.integer(static_cast<u64>(unit.motion_.way));
            orders.boolean(unit.navigator_.arrived());
            orders.integer(unit.sent_.order);
            hash_vector(orders, unit.sent_.to);
            for (const auto& command : unit.command_queue())
                hash_command(orders, command);

            orders.integer(unit.manipulators_.size());
            for (const auto& manip_ptr : unit.manipulators_) {
                const auto* manip = manip_ptr.get();
                orders.boolean(manip != nullptr);
                if (!manip) continue;
                orders.integer(static_cast<u64>(static_cast<u32>(
                    manip->bone_index())));
                orders.integer(static_cast<u64>(static_cast<u32>(
                    manip->precedence())));
                orders.boolean(manip->enabled());
                orders.boolean(manip->is_destroyed());
                orders.boolean(manip->is_at_goal());
                if (const auto* aim = dynamic_cast<const AimManipulator*>(manip)) {
                    orders.string("aim");
                    orders.number(aim->heading());
                    orders.number(aim->pitch());
                    orders.number(aim->goal_heading());
                    orders.number(aim->goal_pitch());
                    orders.boolean(aim->on_target());
                } else if (const auto* anim =
                               dynamic_cast<const AnimManipulator*>(manip)) {
                    orders.string("anim");
                    orders.string(anim->current_anim());
                    orders.number(anim->rate());
                    orders.number(anim->animation_fraction());
                    orders.number(anim->blend_time());
                    if (anim->directional_anim()) orders.string("directional-animation-746");
                } else if (const auto* rotate =
                               dynamic_cast<const RotateManipulator*>(manip)) {
                    orders.string("rotate");
                    orders.integer(static_cast<u64>(rotate->axis()));
                    orders.number(rotate->current_angle());
                    orders.boolean(rotate->has_goal());
                } else if (const auto* slide =
                               dynamic_cast<const SlideManipulator*>(manip)) {
                    orders.string("slide");
                    hash_vector(orders, slide->current());
                    hash_vector(orders, slide->goal());
                } else {
                    orders.string("other");
                }
            }

            weapons.integer(id);
            weapons.integer(unit.weapons().size());
            for (const auto& weapon_ptr : unit.weapons()) {
                const auto& weapon = *weapon_ptr;
                weapons.integer(static_cast<u64>(weapon.weapon_index));
                weapons.string(weapon.label);
                weapons.string(weapon.projectile_bp_id);
                weapons.boolean(weapon.enabled);
                weapons.integer(weapon.target_entity_id);
                if (weapon.command_target.entity != 0) {
                    weapons.string("command-target-303");
                    weapons.integer(weapon.command_target.entity);
                }
                if (weapon.command_target.place)
                    hash_vector(weapons, *weapon.command_target.place);
                weapons.integer(static_cast<u64>(weapon.last_refusal));
                weapons.integer(static_cast<u64>(static_cast<u32>(
                    weapon.fire_cooldown_ticks)));
                weapons.integer(static_cast<u64>(static_cast<u32>(
                    weapon.target_check_countdown)));
                weapons.integer(static_cast<u64>(static_cast<u32>(
                    weapon.aim_bone_index)));
                if (weapon.misses != 0 || !weapon.given_up.empty()) {
                    weapons.string("misses-997");
                    weapons.integer(static_cast<u64>(weapon.misses));
                    for (const auto& g : weapon.given_up) {
                        weapons.integer(g.target);
                        weapons.integer(static_cast<u64>(g.changes));
                    }
                }
                weapons.boolean(weapon.target_ground);
                if (weapon.target_ground) {
                    hash_vector(weapons, weapon.target_ground_position);
                    weapons.integer(static_cast<u64>(static_cast<u32>(
                        weapon.shots_at_target)));
                }
                hash_vector(weapons, weapon.last_aim_position);
                for (const auto& ac : weapon.aim_controllers) {
                    weapons.boolean(ac.way.has_value());
                    if (ac.way) hash_vector(weapons, *ac.way);
                }
                weapons.number(weapon.max_range);
                weapons.number(weapon.min_range);
                weapons.number(weapon.rate_of_fire);
                weapons.number(weapon.muzzle_velocity);
                weapons.number(weapon.muzzle_velocity_reduce_distance);
                weapons.number(weapon.muzzle_velocity_random);
                weapons.number(weapon.projectile_lifetime);
                weapons.integer(weapon.fire_target_layer_caps);
                weapons.number(weapon.max_height_diff);
                weapons.number(weapon.firing_tolerance);
                weapons.number(weapon.heading_arc_center);
                weapons.number(weapon.heading_arc_range);
                weapons.boolean(weapon.above_water_targets_only);
                weapons.boolean(weapon.below_water_targets_only);
                weapons.integer(static_cast<u64>(weapon.target_kind));
                weapons.boolean(weapon.counted_projectile);
                weapons.boolean(weapon.nuke_weapon);
                weapons.integer(static_cast<u64>(static_cast<u32>(
                    weapon.max_projectile_storage)));
                // Only whether there is one: nothing reads the label.
                weapons.boolean(!weapon.fire_control.empty());
                weapons.boolean(weapon.need_compute_bomb_drop);
                weapons.number(weapon.bomb_drop_threshold);
                weapons.boolean(weapon.high_ballistic_arc());
                weapons.number(weapon.target_check_interval);
                weapons.boolean(weapon.always_recheck_target);
                weapons.number(weapon.tracking_radius);
                hash_lua_ref(L_, weapon.target_restrict_allow_ref,
                             lua, lua_context);
                hash_lua_ref(L_, weapon.target_restrict_disallow_ref,
                             lua, lua_context);
                hash_lua_ref(L_, weapon.targeting_priorities_ref,
                             lua, lua_context);
                hash_lua_ref(L_, weapon.weapon_priorities_ref,
                             lua, lua_context);
                hash_lua_ref(L_, weapon.lua_table_ref, lua, lua_context);
            }
        } else if (entity->is_projectile()) {
            const auto& projectile = static_cast<const Projectile&>(*entity);
            hash_vector(entities, projectile.velocity);
            entities.integer(projectile.target_entity_id);
            hash_vector(entities, projectile.target_position);
            entities.integer(projectile.launcher_id);
            entities.integer(projectile.last_tick);
            entities.number(projectile.acceleration);
            entities.number(projectile.max_speed);
            entities.number(projectile.turn_rate);
            entities.number(projectile.ballistic_accel);
            entities.boolean(projectile.tracking);
            entities.boolean(projectile.lead_target);
            entities.number(projectile.max_zig_zag);
            entities.number(projectile.zig_zag_freq);
            entities.integer(projectile.zig_zag_until);
            hash_vector(entities, projectile.zig_zag_offset);
            entities.number(projectile.bp_detonate_above_height);
            entities.number(projectile.bp_detonate_below_height);
            entities.number(projectile.detonate_above_height);
            entities.number(projectile.detonate_below_height);
            entities.boolean(projectile.destroy_on_water);
            entities.boolean(projectile.stay_upright);
            entities.boolean(projectile.velocity_align);
            hash_vector(entities, projectile.angular_velocity);
            entities.boolean(projectile.collision_enabled);
            entities.boolean(projectile.collide_surface);
            entities.boolean(projectile.collide_entity);
            entities.boolean(projectile.stay_underwater);
            entities.boolean(projectile.collide_friendly);
            entities.integer(static_cast<u64>(static_cast<u32>(
                projectile.bounces_left)));
            entities.number(projectile.bounce_vel_damp);
            entities.boolean(projectile.in_water);
            entities.boolean(projectile.impact_pending);
            entities.integer(static_cast<u64>(projectile.pending_type));
            entities.integer(projectile.pending_target_id);
            hash_vector(entities, projectile.pending_position);
        } else if (entity->is_prop()) {
            const auto& prop = static_cast<const Prop&>(*entity);
            entities.boolean(prop.has_fall_motor());
            entities.boolean(prop.fall_motor_active());
            entities.number(prop.fall_angle());
        }
        hash_lua_ref(L_, entity->lua_table_ref(), lua, lua_context);
        // Scripts see these tables, so they count, by content and not by the number of the
        // reference.
        if (L_ && entity->lua_position_ref() >= 0) {
            lua.string("Entity.GetPosition.cache");
            lua.integer(entity->entity_id());
            hash_lua_ref(L_, entity->lua_position_ref(), lua, lua_context);
        }
    }
    digest.entities = entities.value();
    digest.unit_orders = orders.value();
    digest.weapons = weapons.value();

    DigestHash events;
    events.integer(economy_events_.size());
    for (const auto& [id, event] : economy_events_) {
        events.integer(id);
        events.integer(event->unit_id());
        events.integer(static_cast<u32>(event->ticks_total()));
        events.integer(static_cast<u32>(event->ticks_left()));
        for (const f64 v : event->request().desired) events.number(v);
        for (const f64 v : event->request().credit) events.number(v);
    }
    digest.economy_events = events.value();

    for (const auto& thread : thread_manager_.sync_snapshot()) {
        lua.integer(thread.id);
        lua.integer(static_cast<u64>(static_cast<u32>(thread.wait_until_tick)));
        lua.boolean(thread.dead);
        lua.integer(thread.resumes);
        lua.string(thread.source);
        hash_coroutine(thread.coroutine, lua, lua_context);
    }
    digest.lua_state = lua.value();
    return digest;
}

i32 SimState::result_of(i32 army) const {
    if (!game_ended_) return 0;
    const auto won = [](const std::unique_ptr<ArmyBrain>& brain) {
        return brain->state() == BrainState::Victory;
    };
    if (army >= 0 && static_cast<size_t>(army) < armies_.size() &&
        won(armies_[static_cast<size_t>(army)]))
        return 1;
    return std::any_of(armies_.begin(), armies_.end(), won) ? 2 : 3;
}

std::string SimState::winners() const {
    std::string names;
    for (const auto& brain : armies_)
        if (brain->state() == BrainState::Victory)
            names += (names.empty() ? "" : ", ") + brain->name();
    return names.empty() ? "DRAW" : names + " WINS";
}

namespace {

/// Whose place is asked of the water's grid: the layers Seabed and Sub.
bool submerged(const Entity& e) {
    if (e.is_projectile()) return static_cast<const Projectile&>(e).in_water;
    if (!e.is_unit()) return false;
    const auto& layer = static_cast<const Unit&>(e).layer();
    return layer == "Sub" || layer == "Seabed";
}

/// The size the renderer culls it by.
f32 view_radius(const Entity& e) {
    if (!e.is_unit()) return 5.0f;
    return std::max(static_cast<const Unit&>(e).footprint_size_x() * 1.5f, 5.0f);
}

} // namespace

// Retail's FilterSound with snd_CheckLOS, which ships on (exe 0x008b19a0; FAF's
// 0x008abbf0 is the same): what the player's army and its allies do not see now is
// not heard, radar or not. An observer hears everything, and so does everybody
// without the fog. A cutoff by the camera's distance is the sound manager's.
bool SimState::hears(const Entity& e) const {
    if (!fog_presentation_ || !visibility_grid_ || focus_army_ < 0) return true;
    const auto& at = e.position();
    return visibility_grid_->has_layer_vision(at.x, at.z, static_cast<u32>(focus_army_),
                                              submerged(e));
}

void SimState::play_sound(const Entity& e, const std::string& bank, const std::string& cue,
                          const std::string& cutoff) {
    if (!has_listener() || !hears(e)) return;
    // One of a kind in a beat, however many guns fire in it (exe 0x008b22a0).
    if (!cues_this_tick_.insert(bank + '/' + cue).second) return;
    sounds_.list.push_back(SoundOrders::Once{{bank, cue, cutoff}, e.position()});
}

void SimState::set_ambient_sound(Entity& e, std::shared_ptr<const SoundCue> sound) {
    // The one it has already goes on (exe 0x008b26cb compares the two).
    if (sound && e.ambient_sound() && *sound == *e.ambient_sound()) return;
    if (e.ambient_sound()) sounds_.list.push_back(SoundOrders::LoopEnds{e.entity_id()});
    if (sound) with_a_loop_.insert(e.entity_id());
    else with_a_loop_.erase(e.entity_id());
    e.set_ambient_sound(std::move(sound));
}

// The end of retail's UpdateSoundRequests, every beat (exe 0x008b2420..0x008b2951).
void SimState::update_sounds() {
    cues_this_tick_.clear();
    if (!has_listener()) return;
    SoundOrders::Loops loops;
    for (const u32 id : with_a_loop_) {
        const auto* e = entity_registry_.find(id);
        if (e && !e->destroyed())
            loops.all.push_back({id, e->ambient_sound(), e->position(), view_radius(*e), hears(*e)});
    }
    sounds_.list.push_back(std::move(loops));
}

} // namespace osc::sim
