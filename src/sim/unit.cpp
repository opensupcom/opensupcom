#include "sim/unit.hpp"
#include "core/game_profile.hpp"
#include "core/maths.h"
#include "core/profiler.hpp"
#include "sim/command_names.hpp"
#include "sim/bone_data.hpp"
#include "sim/decoy.hpp"
#include "sim/entity_registry.hpp"
#include "sim/formation_instance.hpp"
#include "sim/manipulator.hpp"
#include "sim/mat4.hpp"
#include "sim/order_rules.hpp"
#include "sim/sim_state.hpp"
#include "sim/starting_layer.hpp"
#include "sim/surface_contact.hpp"
#include "sim/terrain_types.hpp"
#include "sim/thread_manager.hpp"
#include "map/pathfinding_grid.hpp"
#include "map/terrain.hpp"
// A captured unit is cloned for the captor's army and then destroyed, by the same primitive as
// ChangeUnitArmy.
#include "lua/lua_handles.hpp"
#include "lua/sim_bindings.hpp"
#include "lua/category_utils.hpp"
#include "lua/script_task.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <limits>
#include <spdlog/spdlog.h>

extern "C" {
#include <lua.h>
#include <lauxlib.h>
}

namespace osc::sim {

std::string Unit::activity() const {
    if (command_queue_.empty()) return "It has no order.";
    const UnitCommand& order = command_queue_.front();
    return fmt::format("Its order is {} to ({:.1f}, {:.1f}, {:.1f}), target #{}, and "
                       "{} more after it.",
                       describe_command(order).command, order.target_pos.x,
                       order.target_pos.y, order.target_pos.z, order.target_id,
                       command_queue_.size() - 1);
}

std::optional<i32> Unit::parse_fire_state(std::string_view text) {
    constexpr std::string_view kPrefix = "FIRESTATE_";
    if (text.starts_with(kPrefix)) text.remove_prefix(kPrefix.size());
    constexpr std::string_view kNames[] = {"ReturnFire", "HoldFire", "HoldGround"};
    for (i32 i = 0; i < 3; ++i)
        if (text == kNames[i] || (text.size() == 1 && text[0] == '0' + i)) return i;
    return std::nullopt;
}

void Unit::add_surface_impulse(f32 ix, f32 iz, f32 max_speed) {
    // Per tick (Moho 0x10288e10, 0x1029782b): a push is limited to 0.2 of MaxSpeed times
    // SpeedMult.
    constexpr f32 tick = static_cast<f32>(SimState::SECONDS_PER_TICK);
    navigator_.note_contact_interruption();
    add_impulse(ix / tick, iz / tick, max_speed / tick);
}

namespace {

SimState* sim_of(lua_State* L) {
    if (!L) return nullptr;
    lua_pushstring(L, "osc_sim_state");
    lua_rawget(L, LUA_REGISTRYINDEX);
    auto* sim = static_cast<SimState*>(lua_touserdata(L, -1));
    lua_pop(L, 1);
    return sim;
}

/// Follows OnStartBuild and OnStopBuild.
void trace_build_task(lua_State* L, const Unit& unit, bool begin) {
    auto* state = sim_of(L);
    if (!state) return;
    if (begin) state->beam_trace().begin(unit, state->tick_count());
    else state->beam_trace().end(unit, state->tick_count());
}

/// For the tests: starts and stops must pair, so a call that fails is counted too.
void count_build_callback_dispatch(lua_State* L, u64 SimState::BuildCallbackCounts::* what) {
    if (auto* sim = sim_of(L)) ++(sim->build_callback_counts().*what);
}

/// builder:OnStartBuild(target, order). Only this sets UnitBeingBuilt in the scripts, so work
/// that is resumed needs it too: without it the AI takes the builder for busy for ever.
void dispatch_on_start_build(lua_State* L, int builder_ref, Entity* target,
                             const char* order_str) {
    if (!L || builder_ref < 0 || !target || target->lua_table_ref() < 0) return;
    count_build_callback_dispatch(L, &SimState::BuildCallbackCounts::on_start_build);
    lua_rawgeti(L, LUA_REGISTRYINDEX, builder_ref);
    const int builder_tbl = lua_gettop(L);
    if (!lua_istable(L, builder_tbl)) { lua_pop(L, 1); return; }
    lua_rawgeti(L, LUA_REGISTRYINDEX, target->lua_table_ref());
    const int target_tbl = lua_gettop(L);
    lua_pushstring(L, "OnStartBuild");
    lua_gettable(L, builder_tbl);
    if (lua_isfunction(L, -1)) {
        lua_pushvalue(L, builder_tbl);
        lua_pushvalue(L, target_tbl);
        lua_pushstring(L, order_str);
        if (lua_pcall(L, 3, 0, 0) != 0) {
            spdlog::warn("OnStartBuild error: {}", lua_tostring(L, -1));
            lua_pop(L, 1);
        }
    } else {
        lua_pop(L, 1);
    }
    lua_pop(L, 2); // target_tbl, builder_tbl
}

} // namespace

namespace {

std::unordered_set<std::string> read_blueprint_categories(lua_State* L,
                                                          const std::string& bp_id) {
    std::unordered_set<std::string> categories;
    if (!L || bp_id.empty()) return categories;

    lua_pushstring(L, "__blueprints");
    lua_rawget(L, LUA_GLOBALSINDEX);
    if (!lua_istable(L, -1)) {
        lua_pop(L, 1);
        return categories;
    }

    lua_pushstring(L, bp_id.c_str());
    lua_gettable(L, -2);
    if (lua_istable(L, -1)) {
        lua_pushstring(L, "CategoriesHash");
        lua_gettable(L, -2);
        if (lua_istable(L, -1)) {
            int cat_tbl = lua_gettop(L);
            lua_pushnil(L);
            while (lua_next(L, cat_tbl) != 0) {
                if (lua_isstring(L, -2)) {
                    categories.insert(lua_tostring(L, -2));
                }
                lua_pop(L, 1);
            }
        }
        lua_pop(L, 1); // CategoriesHash
    }
    lua_pop(L, 2); // blueprint entry + __blueprints
    return categories;
}

void call_script(lua_State* L, Entity& entity, const char* method, const Entity* argument = nullptr) {
    if (!L || entity.destroyed() || entity.lua_table_ref() < 0) return;
    const int top = lua_gettop(L);
    lua_rawgeti(L, LUA_REGISTRYINDEX, entity.lua_table_ref());
    lua_pushstring(L, method);
    lua_gettable(L, top + 1);
    if (lua_isfunction(L, -1)) {
        lua_pushvalue(L, top + 1);
        if (argument && argument->lua_table_ref() >= 0)
            lua_rawgeti(L, LUA_REGISTRYINDEX, argument->lua_table_ref());
        else
            lua_pushnil(L);
        if (lua_pcall(L, 2, 0, 0) != 0) spdlog::warn("{} error: {}", method, lua_tostring(L, -1));
    }
    lua_settop(L, top);
}

/// A number the scripts keep on their unit, 0 without one.
f64 script_number(lua_State* L, const Entity& entity, const char* key) {
    if (!L || entity.lua_table_ref() < 0) return 0;
    lua_rawgeti(L, LUA_REGISTRYINDEX, entity.lua_table_ref());
    lua_pushstring(L, key);
    lua_gettable(L, -2);
    const f64 value = lua_isnumber(L, -1) ? lua_tonumber(L, -1) : 0;
    lua_pop(L, 2);
    return value;
}

/// The number its script answers to `method`, `otherwise` without an answer.
f64 ask_script_number(lua_State* L, const Entity& entity, const char* method, f64 otherwise) {
    if (!L || entity.lua_table_ref() < 0) return otherwise;
    const int top = lua_gettop(L);
    lua_rawgeti(L, LUA_REGISTRYINDEX, entity.lua_table_ref());
    lua_pushstring(L, method);
    lua_gettable(L, -2);
    if (lua_isfunction(L, -1)) {
        lua_pushvalue(L, -2);
        if (lua_pcall(L, 1, 1, 0) != 0) spdlog::warn("{} error: {}", method, lua_tostring(L, -1));
        else if (lua_isnumber(L, -1)) otherwise = lua_tonumber(L, -1);
    }
    lua_settop(L, top);
    return otherwise;
}

void set_script_number(lua_State* L, const Entity& entity, const char* key, f64 value) {
    if (!L || entity.lua_table_ref() < 0) return;
    lua_rawgeti(L, LUA_REGISTRYINDEX, entity.lua_table_ref());
    lua_pushstring(L, key);
    lua_pushnumber(L, value);
    lua_settable(L, -3);
    lua_pop(L, 1);
}

/// Destroy an entity as its script would.
void retire_through_lua(lua_State* L, Entity& entity, EntityRegistry& registry) {
    // The flag alone would leave the entity in the registry: the script's Destroy releases its
    // references, calls OnDestroy and counts it out of its army.
    if (entity.destroyed()) return;
    if (L && entity.lua_table_ref() >= 0) {
        lua_rawgeti(L, LUA_REGISTRYINDEX, entity.lua_table_ref());
        const int tbl = lua_gettop(L);
        lua_pushstring(L, "Destroy");
        lua_gettable(L, tbl);
        if (lua_isfunction(L, -1)) {
            lua_pushvalue(L, tbl);
            if (lua_pcall(L, 1, 0, 0) != 0)
                spdlog::warn("Destroy error ({}): {}", entity.blueprint_id(), lua_tostring(L, -1));
        }
        lua_settop(L, tbl - 1);
        if (entity.destroyed()) return;
        // Its script did not do it. OnDestroy is owed all the same.
        entity.begin_destroy();
        call_script(L, entity, "OnDestroy");
        if (entity.destroyed()) return;
    }
    // The engine's half by hand, and the flag paired with the unregister so
    // that the counters still balance.
    const u32 id = entity.entity_id();
    entity.mark_destroyed();
    registry.unregister_entity(id);
}

/// unit:CreateWreckageProp(0). The id of what it left, or 0.
u32 leave_wreckage(lua_State* L, const Unit& unit) {
    if (!L || unit.lua_table_ref() < 0) return 0;
    const int top = lua_gettop(L);
    lua_rawgeti(L, LUA_REGISTRYINDEX, unit.lua_table_ref());
    lua_pushstring(L, "CreateWreckageProp");
    lua_gettable(L, top + 1);
    u32 id = 0;
    if (lua_isfunction(L, -1)) {
        lua_pushvalue(L, top + 1);
        lua_pushnumber(L, 0);
        if (lua_pcall(L, 2, 1, 0) != 0)
            spdlog::warn("CreateWreckageProp error: {}", lua_tostring(L, -1));
        else if (const auto* wreck = lua::check_entity(L, -1))
            id = wreck->entity_id();
    }
    lua_settop(L, top);
    return id;
}

// __blueprints[bp_id].<section>.<key>, or without the section. False when any part of it is
// missing.
bool read_blueprint_string(lua_State* L, const std::string& bp_id,
                           const char* section, const char* key, std::string& out) {
    if (!L || bp_id.empty()) return false;
    const int top = lua_gettop(L);
    lua_pushstring(L, "__blueprints");
    lua_rawget(L, LUA_GLOBALSINDEX);
    for (const char* step : {bp_id.c_str(), section, key}) {
        if (!lua_istable(L, -1)) break;
        lua_pushstring(L, step);
        lua_gettable(L, -2);
    }
    const bool found = lua_type(L, -1) == LUA_TSTRING;
    if (found) out = lua_tostring(L, -1);
    lua_settop(L, top);
    return found;
}

bool read_blueprint_number(lua_State* L, const std::string& bp_id,
                           std::initializer_list<const char*> path, f32& out) {
    if (!L || bp_id.empty()) return false;

    const int top = lua_gettop(L);
    lua_pushstring(L, "__blueprints");
    lua_rawget(L, LUA_GLOBALSINDEX);
    lua_pushstring(L, bp_id.c_str());
    if (lua_istable(L, -2)) lua_gettable(L, -2);
    for (const char* step : path) {
        if (!step) continue;
        if (!lua_istable(L, -1)) break;
        lua_pushstring(L, step);
        lua_gettable(L, -2);
    }
    const bool found = lua_isnumber(L, -1);
    if (found) out = static_cast<f32>(lua_tonumber(L, -1));
    lua_settop(L, top);
    return found;
}

bool read_blueprint_number(lua_State* L, const std::string& bp_id,
                           const char* section, const char* key, f32& out) {
    return read_blueprint_number(L, bp_id, {section, key}, out);
}

/// Has it a builder at all (CUnit+0x554, exe 0x006aca9f to 0x006acb52)? A guard does not
/// ask for its BuildRate.
bool has_builder(lua_State* L, const Unit& unit) {
    if (unit.has_category("REBUILDER")) return true;
    const int top = lua_gettop(L);
    lua_pushstring(L, "__blueprints");
    lua_rawget(L, LUA_GLOBALSINDEX);
    for (const char* step : {unit.blueprint_id().c_str(), "Economy", "BuildableCategory"}) {
        if (!lua_istable(L, -1)) break;
        lua_pushstring(L, step);
        lua_gettable(L, -2);
    }
    const bool some = lua_istable(L, -1) && luaL_getn(L, -1) > 0;
    lua_settop(L, top);
    return some;
}

// What it takes to build this blueprint. The build_time() of a unit is about what that unit
// builds, which is another thing. 0 for a missing field.
bool read_build_params_from_blueprint(lua_State* L,
                                      const std::string& blueprint_id,
                                      f64* out_time,
                                      f64* out_mass,
                                      f64* out_energy) {
    if (!L || blueprint_id.empty()) return false;

    bool found = false;
    lua_pushstring(L, "__blueprints");
    lua_rawget(L, LUA_GLOBALSINDEX);
    if (lua_istable(L, -1)) {
        lua_pushstring(L, blueprint_id.c_str());
        lua_gettable(L, -2);
        if (lua_istable(L, -1)) {
            lua_pushstring(L, "Economy");
            lua_gettable(L, -2);
            if (lua_istable(L, -1)) {
                auto num = [&](const char* k) {
                    lua_pushstring(L, k);
                    lua_gettable(L, -2);
                    f64 v = lua_isnumber(L, -1) ? lua_tonumber(L, -1) : 0.0;
                    lua_pop(L, 1);
                    return v;
                };
                if (out_time) *out_time = num("BuildTime");
                if (out_mass) *out_mass = num("BuildCostMass");
                if (out_energy) *out_energy = num("BuildCostEnergy");
                found = true;
            }
            lua_pop(L, 1);
        }
        lua_pop(L, 1);
    }
    lua_pop(L, 1);
    return found;
}

/// The longer side of the ground `e` stands on, in cells. An entity that states
/// no footprint has its size rounded up (DLL 0x10100a70).
f32 footprint_side(lua_State* L, const Entity& e) {
    f32 x = 0, z = 0;
    if (e.is_unit()) {
        const auto& unit = static_cast<const Unit&>(e);
        x = unit.footprint_size_x();
        z = unit.footprint_size_z();
    } else {
        read_blueprint_number(L, e.blueprint_id(), "Footprint", "SizeX", x);
        read_blueprint_number(L, e.blueprint_id(), "Footprint", "SizeZ", z);
        if (x <= 0 && read_blueprint_number(L, e.blueprint_id(), nullptr, "SizeX", x)) x = std::ceil(x);
        if (z <= 0 && read_blueprint_number(L, e.blueprint_id(), nullptr, "SizeZ", z)) z = std::ceil(z);
    }
    return std::max(x, z);
}

f32 skirt_side(const Unit& u) { return std::max(u.skirt_size_x(), u.skirt_size_z()); }

/// How far a builder stands from its work: the distance of the centres, less the longer side of
/// its own footprint and of what it works on. That is the skirt to build (exe 0x005fe073) and
/// to repair or assist (0x00600180), the footprint to reclaim (0x00625eb2) and to capture
/// (0x0060b0a4).
f32 work_gap(lua_State* L, const Unit& builder, const Vector3& site, f32 size) {
    const f32 dx = site.x - builder.position().x;
    const f32 dz = site.z - builder.position().z;
    return std::sqrt(dx * dx + dz * dz) - footprint_side(L, builder) - size;
}

/// What the builder's arm points at.
Vector3 middle_of(const Entity& e) {
    Vector3 at = e.position();
    at.y += entity_middle(e).y;
    return at;
}

/// Two rectangles overlap or share an edge; an empty one touches nothing
/// (gpg::Rect2::OverlapsOrTouching, exe 0x00416cf0).
bool touch(const GroundRect& a, const GroundRect& b) {
    return a.x0 < a.x1 && a.z0 < a.z1 && b.x0 < b.x1 && b.z0 < b.z1 &&
           a.x0 <= b.x1 && b.x0 <= a.x1 && a.z0 <= b.z1 && b.z0 <= a.z1;
}

GroundRect skirt_rect(lua_State* L, const std::string& bp_id, const Vector3& at,
                      bool foot_only = false) {
    return read_skirt(L, bp_id, foot_only).at(at.x, at.z);
}

} // namespace

/// Where a builder goes to work (exe 0x00632250): the cell nearest to it on the first ring
/// round the site that has one clear of `keep_out`, fit to stand on, and neither claimed nor
/// taken. The site itself when nothing is in the way there, nothing after 900 tries.
std::optional<Vector3> place_beside(const Unit& unit, const Vector3& site,
                                    const GroundRect& keep_out, const SimContext& ctx,
                                    const PlaceSearch& how) {
    const map::Footprint body = how.body.value_or(unit.footprint());
    const f32 fx = how.body ? body.size_x : unit.footprint_size_x();
    const f32 fz = how.body ? body.size_z : unit.footprint_size_z();
    const f32 margin = std::max(fx, fz);
    const f32 ox = std::nearbyint(site.x - fx * 0.5f), oz = std::nearbyint(site.z - fz * 0.5f);
    const auto* grid = ctx.pathfinding_grid;
    const auto free = [&](f32 x, f32 z) {
        if (touch({x, z, x + 1, z + 1}, keep_out)) return false;
        const Vector3 at{x + fx * 0.5f, site.y, z + fz * 0.5f};
        if (ctx.sim && !ctx.sim->on_army_ground(unit.army(), at, margin)) return false;
        if (grid && (!grid->may_stand(body, body.origin(at.x, at.z)) ||
                     unit.claimed_by_another(*grid, at, body)))
            return false;
        return formation_destination_clear(unit, ctx.registry, at, /*anybody=*/true,
                                           how.body ? &body : nullptr);
    };
    if (free(ox, oz)) return site;
    int tried = 0;
    for (int ring = 1; tried < 900; ++ring) {
        std::optional<Vector3> best;
        f32 nearest = 0;
        for (int x = -ring; x <= ring; ++x) {
            const int step = x == -ring || x == ring ? 1 : ring * 2;
            for (int z = -ring; z <= ring; z += step) {
                ++tried;
                const f32 cx = ox + static_cast<f32>(x * how.step), cz = oz + static_cast<f32>(z * how.step);
                if (!free(cx, cz)) continue;
                const Vector3 at{cx + fx * 0.5f, site.y, cz + fz * 0.5f};
                const f32 dx = at.x - unit.position().x, dz = at.z - unit.position().z;
                const f32 d = dx * dx + dz * dz;
                if (best && d >= nearest) continue;
                best = at;
                nearest = d;
            }
        }
        if (best) return best;
    }
    return std::nullopt;
}

namespace {

bool can_walk(const Unit& u) { return u.is_air_unit() || u.max_speed() > 0; }

/// It may stop where it stands (exe 0x005fdfbc, 0x00600150).
bool may_stand_here(const Unit& u, const SimContext& ctx) {
    return !ctx.pathfinding_grid || u.formation_terrain_available(*ctx.pathfinding_grid, u.position());
}

/// Beside `rect`, or the middle of it when there is no room anywhere.
Vector3 beside(const Unit& unit, const Vector3& middle, GroundRect rect, f32 margin,
               const SimContext& ctx) {
    rect = {rect.x0 - margin, rect.z0 - margin, rect.x1 + margin, rect.z1 + margin};
    return place_beside(unit, middle, rect, ctx).value_or(middle);
}

/// What can move about: on the ground, on the water or under it.
bool walks_about(const Unit& u) {
    return !u.destroyed() && !u.is_killed() && u.max_speed() > 0 &&
           u.motion_type() != "RULEUMT_None" && u.transport_id() == 0 && u.layer() != "Air";
}

/// Everybody whose body is in this rectangle and who could walk out of it.
std::vector<Unit*> walkers_in(EntityRegistry& registry, const GroundRect& r) {
    const ContactBox box{{(r.x0 + r.x1) * 0.5f, 0, (r.z0 + r.z1) * 0.5f},
                         {{{1, 0, 0}, {0, 1, 0}, {0, 0, 1}}},
                         {(r.x1 - r.x0) * 0.5f, 100.f, (r.z1 - r.z0) * 0.5f}};
    std::vector<Unit*> found;
    for (Entity* e : registry.units_touching(box.center.x, box.center.z,
                                             maths::length(box.extent[0], box.extent[2]))) {
        auto& unit = static_cast<Unit&>(*e);
        if (!walks_about(unit) ||
            !box_surface_contact(world_collision_box(unit), box).intersects)
            continue;
        found.push_back(&unit);
    }
    return found;
}

/// Who stands in the way is sent off (exe 0x00634810): everybody of that army who stands still
/// in the rectangle goes straight away from its middle, to the first free ogrids on the way
/// out. If there are none within three times the longer half side, rings round where the unit
/// stands, four footprints apart, up to 900 tries. Only its navigator gets a goal; its orders
/// stay.
void send_off(const GroundRect& site, i32 army, const SimContext& ctx) {
    const f32 mid_x = (site.x0 + site.x1) * 0.5f, mid_z = (site.z0 + site.z1) * 0.5f;
    const f32 reach = std::max(site.x1 - site.x0, site.z1 - site.z0) * 0.5f * 3.f;
    std::vector<GroundRect> taken; // by those sent off before it
    for (Unit* unit : walkers_in(ctx.registry, site)) {
        const auto v = unit->tick_velocity();
        if (unit->army() != army || v.x != 0 || v.y != 0 || v.z != 0) continue;
        const f32 fx = unit->footprint_size_x(), fz = unit->footprint_size_z();
        const auto at = unit->position();
        std::optional<Vector3> to;
        const auto fits = [&](f32 x, f32 z) {
            const f32 ox = std::nearbyint(x - fx * 0.5f), oz = std::nearbyint(z - fz * 0.5f);
            const GroundRect body{ox, oz, ox + fx, oz + fz};
            if (touch(site, body)) return false;
            const Vector3 place{ox + fx * 0.5f, at.y, oz + fz * 0.5f};
            const auto* grid = ctx.pathfinding_grid;
            if (grid && (!unit->formation_terrain_available(*grid, place) ||
                         unit->claimed_by_another(*grid, place)))
                return false;
            for (const auto& other : taken)
                if (body.x0 < other.x1 && other.x0 < body.x1 && body.z0 < other.z1 && other.z0 < body.z1)
                    return false;
            for (const Unit* other : walkers_in(ctx.registry, body))
                if (other != unit) return false;
            to = place;
            taken.push_back(body);
            return true;
        };
        const f32 dx = at.x - mid_x, dz = at.z - mid_z;
        const f32 length = maths::length(dx, dz);
        const f32 ux = length > 0.001f ? dx / length : 0, uz = length > 0.001f ? dz / length : 0;
        // Ogrid by ogrid along the line, one side at a time.
        f32 x = std::floor(at.x + 0.5f), z = std::floor(at.z + 0.5f);
        const f32 end_x = std::floor(at.x + ux * reach + 0.5f), end_z = std::floor(at.z + uz * reach + 0.5f);
        const f32 sx = ux < 0 ? -1.f : 1.f, sz = uz < 0 ? -1.f : 1.f;
        while (!fits(x, z) && (x != end_x || z != end_z)) {
            const f32 to_x = x == end_x ? 1e9f : (x + (sx > 0 ? 1.f : 0.f) - at.x - 0.5f) / ux;
            const f32 to_z = z == end_z ? 1e9f : (z + (sz > 0 ? 1.f : 0.f) - at.z - 0.5f) / uz;
            if (to_x < to_z) x += sx;
            else z += sz;
        }
        const f32 apart = std::max(fx, fz) * 4.f;
        int tried = 0;
        for (int ring = 1; !to && apart > 0 && tried < 900; ++ring)
            for (int i = -ring; i <= ring && !to; ++i) {
                const int step = i == -ring || i == ring ? 1 : ring * 2;
                for (int j = -ring; j <= ring && !to; j += step) {
                    ++tried;
                    fits(at.x + i * apart, at.z + j * apart);
                }
            }
        if (to)
            unit->navigator().set_goal(*to);
    }
}

/// `out_gap` and `out_reach` are for tests.
bool builder_in_build_range(lua_State* L, const Unit& builder, const std::string& target_bp,
                            const Vector3& site, f32* out_gap = nullptr, f32* out_reach = nullptr) {
    f32 skirt_x = 0, skirt_z = 0;
    read_blueprint_number(L, target_bp, "Physics", "SkirtSizeX", skirt_x);
    read_blueprint_number(L, target_bp, "Physics", "SkirtSizeZ", skirt_z);
    const f32 gap = work_gap(L, builder, site, std::max(skirt_x, skirt_z));
    const f32 reach = max_build_distance(L, builder);
    if (out_gap) *out_gap = gap;
    if (out_reach) *out_reach = reach;
    return gap <= reach;
}

bool build_blocked_by_lobby_rules(const Unit& builder, const UnitCommand& cmd,
                                  const SimContext& ctx) {
    if (!ctx.sim) return false;

    auto* brain = ctx.sim->get_army(builder.army());
    if (!brain) return false;

    auto categories = read_blueprint_categories(ctx.L, cmd.blueprint_id);
    if (!categories.empty() &&
        brain->is_build_restricted(ctx.L, categories)) {
        spdlog::info("Build blocked: army {} restricted blueprint {}",
                     builder.army(), cmd.blueprint_id);
        return true;
    }

    // The restrictions of the builder itself. The panel's filter is not enough: the AI does not
    // go through it, and an order may be older than the restriction.
    if (!categories.empty() &&
        builder.is_build_restricted(ctx.L, categories)) {
        spdlog::info("Build blocked: unit #{} restricted blueprint {}",
                     builder.entity_id(), cmd.blueprint_id);
        return true;
    }

    return false;
}

} // namespace

GroundRect Skirt::at(f32 px, f32 pz) const {
    const f32 x0 = std::nearbyint(px - x.cells * 0.5f) + x.shift;
    const f32 z0 = std::nearbyint(pz - z.cells * 0.5f) + z.shift;
    return {x0, z0, x0 + (x.width != 0 ? x.width : x.cells),
            z0 + (z.width != 0 ? z.width : z.cells)};
}

f32 max_build_distance(lua_State* L, const Unit& builder) {
    f32 reach = 5.0f; // when the blueprint leaves it out (DLL 0x1010e43a)
    read_blueprint_number(L, builder.blueprint_id(), "Economy", "MaxBuildDistance", reach);
    return reach;
}

Skirt read_skirt(lua_State* L, const std::string& bp_id, bool foot_only) {
    const auto side = [&](const char* foot, const char* size, const char* skirt,
                          const char* offset) {
        Skirt::Side s;
        read_blueprint_number(L, bp_id, "Footprint", foot, s.cells);
        if (s.cells <= 0 && read_blueprint_number(L, bp_id, nullptr, size, s.cells))
            s.cells = std::ceil(s.cells);
        if (!foot_only) read_blueprint_number(L, bp_id, "Physics", skirt, s.width);
        if (s.width != 0) read_blueprint_number(L, bp_id, "Physics", offset, s.shift);
        return s;
    };
    return {side("SizeX", "SizeX", "SkirtSizeX", "SkirtOffsetX"),
            side("SizeZ", "SizeZ", "SkirtSizeZ", "SkirtOffsetZ")};
}

bool Unit::is_build_restricted(
    lua_State* L,
    const std::unordered_set<std::string>& blueprint_categories) const {
    // As ArmyBrain::is_build_restricted, for this unit's own list.
    if (!L || build_restrictions_.empty()) return false;
    return osc::lua::restriction_ops_match(L, build_restrictions_.ops(),
                                           blueprint_categories);
}

void Unit::add_weapon(std::unique_ptr<Weapon> w) {
    weapons_.push_back(std::move(w));
}

const Weapon* Unit::get_weapon(i32 index) const {
    if (index < 0 || static_cast<size_t>(index) >= weapons_.size())
        return nullptr;
    return weapons_[static_cast<size_t>(index)].get();
}

Weapon* Unit::get_weapon(i32 index) {
    if (index < 0 || index >= static_cast<i32>(weapons_.size()))
        return nullptr;
    return weapons_[index].get();
}

/// What is still being built takes no orders, but for a factory, which may fill its
/// queue for later (exe 0x006f6536..0x006f6576), and in FAF some others.
bool Unit::old_enough_for_orders() const {
    return !is_being_built() || has_category("FACTORY") ||
           (faf_unfinished_cquemov_takes_orders() && has_category("CQUEMOV"));
}

void Unit::push_command(const UnitCommand& cmd, bool clear_existing) {
    if (!old_enough_for_orders()) return;
    // Nor does a queue grow without end (exe 0x006f7e3f). A factory's order for
    // many units is one there and many here, so it is not counted.
    if (!clear_existing && cmd.type != CommandType::BuildFactory && command_queue_.size() > 500) return;
    // A blocked queue (SetBlockCommandQueue) takes orders; it begins none.
    if (clear_existing || (command_queue_.empty() && navigator_.is_sidestep())) {
        front_order_ends();
        command_queue_.clear();
        navigator_.abort_move();
        // A new order also ends the attack in the air. Two attacks on the ground have the same
        // target id, 0, so comparing targets would not tell.
        end_air_attack();
    }
    // One point more in a patrol that is under way goes to the end of the round:
    // before the point that was given first, wherever that is by now (exe
    // 0x006f4800, Moho 0x102c8890).
    size_t at = command_queue_.size();
    if (cmd.type == CommandType::Patrol && at > 1 &&
        command_queue_.front().type == CommandType::Patrol) {
        const auto first = std::min_element(
            command_queue_.begin(), command_queue_.end(),
            [](const UnitCommand& a, const UnitCommand& b) { return a.made < b.made; });
        if (first != command_queue_.begin())
            at = static_cast<size_t>(first - command_queue_.begin());
    }
    enqueue(cmd, at);
}

BuildOrderFate& build_order_fate() {
    static BuildOrderFate f;
    return f;
}

BuildOrderFate& build_order_fate(i32 army) {
    static std::map<i32, BuildOrderFate> by_army;
    return by_army[army];
}

BuildResumeCensus& build_resume_census() {
    static BuildResumeCensus c;
    return c;
}

BuildStartRangeCensus& build_start_range_census() {
    static BuildStartRangeCensus c;
    return c;
}

AiBuildSiteCensus& ai_build_site_census() {
    static AiBuildSiteCensus c;
    return c;
}

DeathCensus& death_census() {
    static DeathCensus c;
    return c;
}

u64& transport_cycles_refused() {
    static u64 n = 0;
    return n;
}

u64& transport_slots_refused() {
    static u64 n = 0;
    return n;
}

/// CUnitScriptTask (exe 0x00629380, 0x0062a9e0): what TaskTick returns is the
/// task's status. -1 ends it, a number of ticks waits, 0 runs it again at once.
/// The others (suspend, abort, delay) leave the unit standing on the order in
/// retail as well, says FAF's ScriptTask.lua; here none of them runs again.
bool Unit::progress_script_task(const UnitCommand& cmd, EntityRegistry& registry, lua_State* L) {
    if (task_.work != Work::Script) {
        begin_task(Work::Script, 0, L, registry);
        script_task_.ref = lua::begin_script_task(L, *this,
            cmd.type == CommandType::Enhance ? lua::enhancement_params(cmd.blueprint_id)
                                             : cmd.script_params);
        if (!is_current_order(cmd)) return true; // settle_task ends it
        if (script_task_.ref < 0) return false;
    }
    if (script_task_.wait > 0 && --script_task_.wait > 0) return true;
    int status = 0;
    while (status == 0) {
        status = lua::tick_script_task(L, script_task_.ref);
        if (!is_current_order(cmd)) return true;
    }
    if (status == lua::kScriptTaskDone) {
        end_task(L, registry);
        return false;
    }
    script_task_.wait = status > 0 ? status : std::numeric_limits<i32>::max();
    return true;
}

void Unit::release_script_task(lua_State* L) {
    if (script_task_.ref >= 0) luaL_unref(L, LUA_REGISTRYINDEX, script_task_.ref);
    script_task_ = {};
}

void Unit::switch_repeat_build_queue(bool on, lua_State* L) {
    if (on != repeat_build_queue_)
        call_lua_method(L, on ? "OnStartRepeatQueue" : "OnStopRepeatQueue");
    repeat_build_queue_ = on;
    request_ui_refresh();
}

/// Is `next` a build of the same order? Retail's order for five is one with a count,
/// ours are five beside each other.
static bool same_builds(const UnitCommand& next, u32 command_id, const std::string& blueprint_id) {
    return next.type == CommandType::BuildFactory && next.command_id == command_id &&
           next.blueprint_id == blueprint_id;
}

/// A factory's product is done (exe 0x00598e80). With the last of an order the unit puts the
/// order behind the others if it repeats. The switch is read only now, so products finished
/// before it was turned on come back as well. `more` of the same order are left in the queue,
/// which this one is no longer in.
void Unit::one_made(const UnitCommand& finished, bool more) {
    auto& made = finished_products_;
    std::erase_if(made, [&](const auto& m) { // of orders that somebody took back
        return !same_builds(finished, m.command_id, m.blueprint_id) &&
               std::none_of(command_queue_.begin(), command_queue_.end(),
                            [&](const auto& c) { return same_builds(c, m.command_id, m.blueprint_id); });
    });
    auto entry = std::find_if(made.begin(), made.end(), [&](const auto& m) {
        return same_builds(finished, m.command_id, m.blueprint_id);
    });
    if (entry == made.end())
        entry = made.insert(made.end(), {finished.command_id, finished.blueprint_id, 0});
    ++entry->count;
    if (more) return;
    const int count = entry->count;
    made.erase(entry);
    if (!repeat_build_queue_) return;
    UnitCommand again = finished;
    again.factory_finish_pending = false;
    for (int i = 0; i < count; ++i) enqueue(again);
}

void Unit::switch_auto_mode(bool on, lua_State* L) {
    auto_mode_ = on;
    call_lua_method(L, on ? "OnAutoModeOn" : "OnAutoModeOff");
}

void Unit::clear_commands(const char* source) {
    finished_products_ = {};
    ++command_generation_;
    for (const auto& c : command_queue_) {
        if (c.type == CommandType::TransportLoad && c.target_id == entity_id() && c.shared)
            c.shared->taken_by = source;
        if (c.type == CommandType::BuildMobile) {
            // For the log: why orders to build end.
            auto& f = build_order_fate();
            f.cancelled++;
            f.cancel_by_source[source ? source : "?"]++;
            auto& af = build_order_fate(army());
            af.cancelled++;
            af.cancel_by_source[source ? source : "?"]++;
            spdlog::debug("[build-cancel] entity #{} lost build '{}' (source={})",
                          entity_id(), c.blueprint_id, source ? source : "?");
        }
        // The AI does not see that it has lost this production.
        else if (c.type == CommandType::BuildFactory)
            spdlog::warn("[ai-fac] factory #{} LOST queued build '{}' (source={})",
                         entity_id(), c.blueprint_id, source ? source : "?");
    }
    front_order_ends();
    command_queue_.clear();
    navigator_.abort_move();
}

void Unit::drop_front_order() {
    // A factory's order for five is over with the fifth, and one that is repeated goes
    // to the back instead: neither is an end (exe 0x0059f9c7, 0x0059fa05).
    const auto& order = command_queue_.front();
    const bool goes_on =
        order.type == CommandType::BuildFactory &&
        ((command_queue_.size() > 1 &&
          same_builds(command_queue_[1], order.command_id, order.blueprint_id)) ||
         (order.factory_finish_pending && repeat_build_queue_));
    if (!goes_on) front_order_ends();
    command_queue_.pop_front();
}

/// The first order goes. After these the interface looks at the unit again
/// (CUnitCommandQueue::NeedsUIRefresh, exe 0x006f4ce0).
void Unit::front_order_ends() {
    if (command_queue_.empty()) return;
    switch (command_queue_.front().type) {
    case CommandType::BuildSiloTactical:
    case CommandType::BuildSiloNuke:
    case CommandType::BuildFactory:
    case CommandType::Reclaim:
    case CommandType::Repair:
    case CommandType::Capture:
    case CommandType::TransportLoad:
    case CommandType::TransportReverseLoad:
    case CommandType::TransportUnload:
    case CommandType::TransportUnloadSpecific:
    case CommandType::Upgrade:
    case CommandType::Dock:
        request_ui_refresh();
        break;
    default:
        break;
    }
}

// builder:OnFailedToBuild(), as retail does whenever a build task has not finished, also for
// one that never began (Moho 0x101e25d0).
void Unit::dispatch_on_failed_to_build(lua_State* L) {
    if (!L || lua_table_ref() < 0) return;
    lua_rawgeti(L, LUA_REGISTRYINDEX, lua_table_ref());
    int builder_tbl = lua_gettop(L);
    lua_pushstring(L, "OnFailedToBuild");
    lua_gettable(L, builder_tbl);
    if (lua_isfunction(L, -1)) {
        spdlog::debug("[failed-build] entity #{}", entity_id());
        lua_pushvalue(L, builder_tbl);
        if (lua_pcall(L, 1, 0, 0) != 0) {
            spdlog::warn("OnFailedToBuild error: {}", lua_tostring(L, -1));
            lua_pop(L, 1);
        }
    } else {
        spdlog::debug("[failed-build] entity #{} HAS NO OnFailedToBuild", entity_id());
        lua_pop(L, 1);
    }
    lua_pop(L, 1); // builder_tbl
}

void Unit::begin_task(Work work, u32 target, lua_State* L, EntityRegistry& registry,
                      map::PathfindingGrid* grid) {
    const UnitCommand* front = command_queue_.empty() ? nullptr : &command_queue_.front();
    const u64 order = front ? front->queue_serial : 0;
    // A builder that walked up to its site has something to work on now.
    if (task_.work == work && task_.order == order && task_.target == 0 && !task_.ending) {
        task_.target = target;
        return;
    }
    end_task(L, registry, grid);
    task_ = {};
    task_.work = work;
    task_.order = order;
    task_.target = target;
    if (front) {
        task_.type = front->type;
        task_.command_id = front->command_id;
    }
    if (work == Work::Load) set_unit_state("TransportLoading", true);
}

void Unit::settle_task(lua_State* L, EntityRegistry& registry, map::PathfindingGrid* grid) {
    if (task_.work == Work::None) return;
    const bool owned = !command_queue_.empty() && command_queue_.front().queue_serial == task_.order;
    if (!owned) end_task(L, registry, grid);
}

void Unit::end_task(lua_State* L, EntityRegistry& registry, map::PathfindingGrid* grid) {
    // The scripts answer from inside and may clear the list. That is not a second end.
    if (task_.work == Work::None || task_.ending) return;
    task_.ending = true;
    const u32 target_id = task_.target;
    // What it was reclaiming is still there to be told of when it has just been
    // used up (every OnStopReclaim of 0x10208f00 ff. hands over the weak pointer).
    const auto target = [&]() -> Entity* {
        return target_id != 0 ? registry.find(target_id) : nullptr;
    };
    switch (task_.work) {
    case Work::None:
        break;
    case Work::Build:
        if (target_id != 0) {
            finish_build(registry, L, /*success=*/false, grid);
        } else if (!is_killed() && !destroy_begun()) {
            // Nothing was begun: the engineer was still on its way. That has failed all the
            // same, and FAF's engineers look for new work only on OnFailedToBuild. No
            // OnStopBuild, for there are no effects to stop. An order that was never in front
            // says nothing.
            dispatch_on_failed_to_build(L);
        }
        break;
    case Work::Assist:
    case Work::Repair:
        if (helps_ == Help::Enhance) call_lua_method(L, "ClearWork");
        helps_ = Help::Mend;
        // Leaving is no failure, neither of a repair nor of what it helped with (Moho
        // 0x101e497c): only its own script hears OnStopBuild.
        disengage(L, registry);
        break;
    case Work::Reclaim: {
        Entity* e = target();
        if (e && e->is_unit()) static_cast<Unit*>(e)->set_unit_state("BeingReclaimed", false);
        if (reclaim_.step != ReclaimWork::Step::Begin)
            call_lua_method_with_entity(L, "OnStopReclaim", e);
        break;
    }
    case Work::Capture:
        // If the captive is still there, it got away (0x0060b9ad).
        if (Entity* e = target(); e && !e->is_killed() && !e->destroy_begun()) {
            auto* captive = static_cast<Unit*>(e);
            --captive->captors_;
            captive->call_lua_method_with_entity(L, "OnFailedBeingCaptured", this);
            call_lua_method_with_entity(L, "OnFailedCapture", target());
        }
        break;
    case Work::Teleport:
        // The unit did not arrive, and the script stops charging (0x00611990).
        call_lua_method(L, "OnFailedTeleport");
        break;
    case Work::Script:
        if (script_task_.ref >= 0) lua::end_script_task(L, script_task_.ref);
        break;
    case Work::Sacrifice:
    case Work::Launch:
        break;
    case Work::Load:
        set_unit_state("TransportLoading", false);
        break;
    case Work::Transport:
        end_transport_order(L, registry);
        break;
    }
    clear_task();
}

/// The numbers that go with the work go with it.
void Unit::clear_task() {
    arm_aim_.reset(); // (0x005fd634, 0x005ff9b5, 0x00626e2d)
    switch (task_.work) {
    case Work::Build:
    case Work::Assist:
        build_time_ = build_cost_mass_ = build_cost_energy_ = 0;
        work_progress_ = 0;
        break;
    case Work::Repair:
        repair_build_time_ = repair_cost_mass_ = repair_cost_energy_ = 0;
        work_progress_ = 0; // (DLL 0x101e1461)
        break;
    case Work::Reclaim:
        reclaim_ = {};
        focus_entity_id_ = 0; // (0x00626e38)
        break;
    case Work::Capture:
        capture_.reset();
        work_progress_ = 0;
        if (focus_entity_id_ == task_.target) focus_entity_id_ = 0;
        break;
    case Work::Script:
        script_task_ = {};
        break;
    case Work::Launch:
        launch_ = {};
        busy_ = false; // (0x006122d0)
        break;
    default:
        break;
    }
    task_ = {};
}

/// The arm is got ready before the script hears that work begins (exe 0x005a60d0): to put up a
/// building, to repair and to reclaim, but not for a factory's work or an upgrade. The scripts
/// rely on it: OnPrepareArmToBuild switches the arm on and the gun off, and OnStopBuild puts
/// that back.
void Unit::prepare_arm(lua_State* L, const Vector3& at) {
    arm_aim_ = at;
    call_lua_method(L, "OnPrepareArmToBuild");
}

void Unit::engage(lua_State* L, Entity& target, const char* order) {
    task_.engaged = true;
    if (target.is_unit()) static_cast<Unit&>(target).set_unit_state("NoReclaim", true);
    task_.build_order = order;
    focus_entity_id_ = target.entity_id(); // (DLL 0x101e171f)
    trace_build_task(L, *this, true);
    dispatch_on_start_build(L, lua_table_ref(), &target, order);
}

void Unit::disengage(lua_State* L, EntityRegistry& registry) {
    if (!task_.engaged) return;
    task_.engaged = false;
    if (focus_entity_id_ == task_.target) focus_entity_id_ = 0;
    trace_build_task(L, *this, false);
    auto* target = registry.find(task_.target);
    if (target && target->is_unit()) static_cast<Unit*>(target)->set_unit_state("NoReclaim", false);
    if (is_killed() || destroy_begun())
        return count_build_callback_dispatch(L, &SimState::BuildCallbackCounts::of_the_dead);
    dispatch_on_stop_build(L, target);
}

// The production queue as the order panel shows it.
namespace {

/// Orders that the panel shows as something to build. Its icon is found by the blueprint, so
/// one without a blueprint is no row.
bool is_display_build(const UnitCommand& c) {
    return (c.type == CommandType::BuildFactory ||
            c.type == CommandType::BuildMobile ||
            c.type == CommandType::Upgrade) &&
           !c.blueprint_id.empty();
}

} // namespace

std::vector<BuildQueueEntry> Unit::display_build_queue() const {
    std::vector<BuildQueueEntry> rows;
    for (const auto& c : command_queue_) {
        if (!is_display_build(c)) continue;
        if (!rows.empty() && rows.back().blueprint_id == c.blueprint_id)
            rows.back().count++;
        else
            rows.push_back({c.blueprint_id, 1});
    }
    return rows;
}

/// The places in the queue that make up row `row`, counted from 1. Not a range: `Build A, Move,
/// Build A` is one icon.
static std::vector<size_t> locate_display_row(const std::deque<UnitCommand>& q,
                                              int row) {
    std::vector<size_t> hits;
    if (row < 1) return hits;
    int seen = 0;
    std::string current;
    bool in_run = false;
    for (size_t i = 0; i < q.size(); ++i) {
        if (!is_display_build(q[i])) continue;
        if (!in_run || q[i].blueprint_id != current) {
            if (seen == row) break;   // the row ended at the previous command
            ++seen;
            current = q[i].blueprint_id;
            in_run = true;
        }
        if (seen == row) hits.push_back(i);
    }
    return hits;
}

std::vector<Unit::RowBuild> Unit::builds_of_row(int row) const {
    std::vector<RowBuild> builds;
    for (size_t at : locate_display_row(command_queue_, row))
        builds.push_back({command_queue_[at].command_id, static_cast<u32>(command_queue_[at].queue_serial)});
    return builds;
}

const UnitCommand* Unit::order_of_number(u64 number) const {
    for (const auto& c : command_queue_)
        if (c.made == number) return &c;
    for (const auto& c : factory_orders_)
        if (c.made == number) return &c;
    return nullptr;
}

void Unit::set_order_target(u64 number, const UnitCommand& to, lua_State* L,
                            EntityRegistry& registry, map::PathfindingGrid* grid) {
    const auto aim = [&](UnitCommand& order) {
        if (order.made != number) return;
        order.target_pos = to.target_pos;
        order.target_id = to.target_id;
        order.blip = to.blip;
        order.blip_lost = order.unseen = order.out_of_view = false;
        if (order.formation) order.formation->move_to(to.target_pos);
    };
    const UnitCommand before = command_queue_.empty() ? UnitCommand{} : command_queue_.front();
    std::for_each(command_queue_.begin(), command_queue_.end(), aim);
    std::for_each(factory_orders_.begin(), factory_orders_.end(), aim);
    if (before.made != number || before.queue_serial != begun_order_) return;

    // Tasks that hear of the change begin again with the new target. A walk finds out by itself
    // (go_to).
    switch (before.type) {
    case CommandType::Move:
    case CommandType::Ferry: // reads its order at each step (0x00614a1e to 0x00615fd5)
        return;
    case CommandType::Patrol: // 0x00622eb0
    case CommandType::AggressiveMove:
        patrol_.leg.reset();
        return;
    case CommandType::Attack: // 0x005faad0
        end_air_attack();
        return;
    case CommandType::Overcharge:
        navigator_.abort_move();
        return;
    case CommandType::Guard: // 0x0061b280
        post_ = {};
        return;
    case CommandType::BuildMobile:
        // 0x005feb90: it hears OnStopBuild and not that it has failed, and what it has
        // begun stays. A reclaim that comes before it is a task of its own and ends first. The
        // wreck to build on is forgotten only once something is begun (0x005fec18), and its
        // share never: both count for the next site, too.
        if (site_.order == before.queue_serial && site_.clearing != 0) return;
        if (is_building()) site_.wreck = 0;
        task_.ending = true;
        disengage(L, registry);
        clear_task();
        work_walk_ = {};
        return;
    case CommandType::Repair:  // 0x00600830
    case CommandType::Reclaim: // 0x00626c30
    case CommandType::Capture: // 0x0060ba90
        end_task(L, registry, grid);
        work_walk_ = {};
        return;
    case CommandType::Sacrifice: // 0x00602300: until it stands there
        if (task_.work == Work::Sacrifice) break;
        work_walk_ = {};
        return;
    default:
        break;
    }
    if (held_aim_.order != before.queue_serial)
        held_aim_ = {before.queue_serial, before.target_pos, before.target_id, before.blip};
}

void Unit::withdraw_order(u64 number, lua_State* L, EntityRegistry& registry,
                          map::PathfindingGrid* grid) {
    const auto named = [&](const UnitCommand& c) { return c.made == number; };
    const auto at = std::find_if(command_queue_.begin(), command_queue_.end(), named);
    if (at == command_queue_.end()) {
        std::erase_if(factory_orders_, named);
        return;
    }
    const bool first = at == command_queue_.begin();
    if (first) front_order_ends(); // (0x006f497e)
    command_queue_.erase(at);
    if (!first) return;
    navigator_.abort_move();
    settle_task(L, registry, grid);
}

/// Each order at a blip, also one that waits: its target is the blip, and once that is
/// gone it is gone for good (a weak pointer in retail's CAiTarget).
void Unit::follow_blips(const SimState& sim) {
    for (auto& order : command_queue_) {
        // Work that has begun is on the unit itself (DLL 0x101efb90).
        if (order.blip == 0 || (&order == &command_queue_.front() && works_at_its_order()))
            continue;
        aim_at_blip(sim, army(), order);
    }
    for (auto& order : factory_orders_)
        if (order.blip != 0) aim_at_blip(sim, army(), order);
}

/// An attack on a blip whose unit has gone, or is dying, where the army does not see it.
/// Nothing is shot at any more: each shot asks for the unit behind the blip (exe 0x006da8b0,
/// 0x006dc277). But what can go there goes on until one of its weapons would reach the
/// place (0x005fa669, 0x005ddbb0), and there the order is over. Once the unit has gone no
/// weapon will do for it, and only what is DIRECTFIRE or in formation goes on without one
/// (0x005fa0c9); an Overcharge has its weapon, and is not begun then (0x0061018a).
bool Unit::goes_to_look(const UnitCommand& cmd, bool begins, const EntityRegistry& registry) const {
    if (!can_walk(*this)) return false; // 0x005faa09
    const auto* target = registry.find(cmd.blip);
    if (!target || target->destroyed()) {
        const bool goes = cmd.type == CommandType::Overcharge
                              ? !begins : has_category("DIRECTFIRE") || cmd.in_formation;
        if (!goes) return false;
    }
    const f32 away = maths::length(cmd.target_pos.x - position().x, cmd.target_pos.z - position().z);
    return std::none_of(weapons_.begin(), weapons_.end(), [&](const auto& w) {
        return w->enabled && w->max_range > away;
    });
}

void Unit::change_builds(RowBuild of, i32 more, EntityRegistry& registry, lua_State* L,
                         map::PathfindingGrid* grid) {
    std::vector<size_t> at;
    bool named = false;
    for (size_t i = 0; i < command_queue_.size(); ++i) {
        const auto& c = command_queue_[i];
        if (!is_display_build(c)) continue;
        // Without an id it is those beside it of the same kind, as the row shows them.
        if (of.order == 0 && !at.empty() &&
            (c.command_id != 0 || c.blueprint_id != command_queue_[at.back()].blueprint_id)) {
            if (named) break;
            at.clear();
        }
        if (c.command_id != of.order) continue;
        at.push_back(i);
        named = named || of.order != 0 || static_cast<u32>(c.queue_serial) == of.serial;
    }
    if (!named) return;
    if (more > 0) {
        // The whole command, for an engineer's build has a place. It keeps the id of
        // the order whose count it raises: that is what repeats.
        UnitCommand cmd = command_queue_[at.back()];
        cmd.factory_finish_pending = false; // that one may be rolling out
        for (; more > 0; --more) {
            cmd.queue_serial = ++last_queue_serial_;
            command_queue_.insert(command_queue_.begin() + static_cast<long>(at.back()) + 1, cmd);
        }
        return;
    }
    // From the end, so that what is on the pad goes last.
    if (more < 0 && static_cast<size_t>(-static_cast<i64>(more)) >= at.size() && at.front() == 0) front_order_ends();
    for (; more < 0 && !at.empty(); ++more, at.pop_back())
        command_queue_.erase(command_queue_.begin() + static_cast<long>(at.back()));
    settle_task(L, registry, grid);
}

void Unit::drop_commands(EntityRegistry& registry, lua_State* L,
                         map::PathfindingGrid* grid, const char* source) {
    // The scripts hear of the end while the orders are still there, and what they order from
    // inside goes with the rest (0x006f4d74, 0x006f4d94).
    end_task(L, registry, grid);
    clear_commands(source);
    settle_task(L, registry, grid);
}

namespace {

/// Which weapon fires out of a silo: one with CountedProjectile, and NukeWeapon says which of
/// the two magazines. Its index, or -1. Used for building the missile and for firing it.
i32 find_silo_weapon(const Unit& unit, bool nuke) {
    for (i32 i = 0; i < unit.weapon_count(); ++i) {
        const auto* w = unit.get_weapon(i);
        if (w->counted_projectile && w->nuke_weapon == nuke) return i;
    }
    return -1;
}

struct SkirtRect { f32 x0, z0, x1, z1; };

SkirtRect get_skirt_rect(const Unit& u) {
    f32 sx0 = u.position().x - u.footprint_size_x() * 0.5f + u.skirt_offset_x();
    f32 sz0 = u.position().z - u.footprint_size_z() * 0.5f + u.skirt_offset_z();
    return { sx0, sz0, sx0 + u.skirt_size_x(), sz0 + u.skirt_size_z() };
}

bool skirts_adjacent(const SkirtRect& a, const SkirtRect& b) {
    // Edges of skirts lie on whole or half ogrids; a little more than half a cell covers both.
    constexpr f32 eps = 0.6f;
    bool x_overlap = (a.x0 < b.x1 - eps) && (b.x0 < a.x1 - eps);
    bool z_overlap = (a.z0 < b.z1 - eps) && (b.z0 < a.z1 - eps);
    bool x_touching = std::abs(a.x1 - b.x0) < eps || std::abs(b.x1 - a.x0) < eps;
    bool z_touching = std::abs(a.z1 - b.z0) < eps || std::abs(b.z1 - a.z0) < eps;
    return (x_overlap && z_touching) || (z_overlap && x_touching);
}

/// False if the callback has destroyed `self`.
bool call_on_adjacent_to(lua_State* L, int self_ref, int other_ref, int trigger_ref,
                         u32 self_id, EntityRegistry& registry) {
    lua_rawgeti(L, LUA_REGISTRYINDEX, self_ref);
    int tbl = lua_gettop(L);
    lua_pushstring(L, "OnAdjacentTo");
    lua_gettable(L, tbl);
    if (lua_isfunction(L, -1)) {
        lua_pushvalue(L, tbl);
        lua_rawgeti(L, LUA_REGISTRYINDEX, other_ref);
        lua_rawgeti(L, LUA_REGISTRYINDEX, trigger_ref);
        if (lua_pcall(L, 3, 0, 0) != 0) {
            spdlog::warn("OnAdjacentTo error: {}", lua_tostring(L, -1));
            lua_pop(L, 1);
        }
    } else {
        lua_pop(L, 1);
    }
    lua_pop(L, 1); // tbl
    auto* e = registry.find(self_id);
    return e && !e->destroyed();
}

} // anonymous namespace

void Unit::fire_adjacency_callbacks(EntityRegistry& registry, lua_State* L) {
    if (!has_category("STRUCTURE")) return;
    if (skirt_size_x_ <= 0 || skirt_size_z_ <= 0) return;
    if (lua_table_ref() < 0) return;

    auto my_skirt = get_skirt_rect(*this);
    // Enough for the largest buildings: a factory's skirt ends 4 ogrids from its middle, an
    // experimental's further out.
    constexpr f32 expand = 12.0f;
    auto candidates = registry.units_in_rect(
        my_skirt.x0 - expand, my_skirt.z0 - expand,
        my_skirt.x1 + expand, my_skirt.z1 + expand);

    u32 my_id = entity_id();

    for (u32 cid : candidates) {
        if (cid == my_id) continue;
        auto* ce = registry.find(cid);
        if (!ce || ce->destroyed() || !ce->is_unit()) continue;
        auto* cu = static_cast<Unit*>(ce);
        if (cu->army() != army()) continue;
        if (!cu->has_category("STRUCTURE")) continue;
        if (cu->is_being_built()) continue;
        if (cu->skirt_size_x() <= 0 || cu->skirt_size_z() <= 0) continue;
        if (cu->lua_table_ref() < 0) continue;

        auto cand_skirt = get_skirt_rect(*cu);
        if (!skirts_adjacent(my_skirt, cand_skirt)) continue;
        if (adjacent_unit_ids_.count(cid)) continue; // already adjacent

        // On both sides.
        add_adjacent(cid);
        cu->add_adjacent(my_id);

        // self:OnAdjacentTo(neighbor, self).
        if (!call_on_adjacent_to(L, lua_table_ref(), cu->lua_table_ref(),
                                  lua_table_ref(), my_id, registry)) {
            return; // self destroyed
        }

        ce = registry.find(cid);
        if (!ce || ce->destroyed()) continue;
        cu = static_cast<Unit*>(ce);

        // neighbor:OnAdjacentTo(self, self), if this one is still there.
        auto* me = registry.find(my_id);
        if (!me || me->destroyed()) return;

        call_on_adjacent_to(L, cu->lua_table_ref(), lua_table_ref(),
                            lua_table_ref(), cid, registry);

        me = registry.find(my_id);
        if (!me || me->destroyed()) return;

        spdlog::debug("Adjacency: #{} and #{} are now adjacent", my_id, cid);
    }
}

void Unit::begin_work_walk(u64 order, u32 subject, std::optional<Vector3> to, const SimContext& ctx) {
    work_walk_ = {order, subject, to.has_value()};
    if (to)
        navigator_.set_goal(*to);
    else
        navigator_.abort_move();
}

bool Unit::has_room(const UnitCommand& cmd, const SimContext& ctx) {
    if (!ctx.sim) return true;
    if (waits_to_begin(cmd, ctx)) return false;
    if (lua::room_for_unit(ctx.L, army(), cmd.blueprint_id, /*tell=*/true)) return true;
    work_walk_.order = cmd.queue_serial;
    work_walk_.look_again = ctx.sim->tick_count() + 9;
    return false;
}

bool Unit::waits_to_begin(const UnitCommand& cmd, const SimContext& ctx) const {
    return ctx.sim && work_walk_.order == cmd.queue_serial && work_walk_.look_again > ctx.sim->tick_count();
}

bool Unit::lost_product(const UnitCommand& cmd, const SimContext& ctx) {
    const auto* product = ctx.registry.find(task_.target);
    if (product && !product->destroyed() && !product->is_killed()) return false;
    finish_build(ctx.registry, ctx.L, false, ctx.pathfinding_grid);
    if (ctx.sim && is_current_order(cmd)) {
        work_walk_.order = cmd.queue_serial;
        work_walk_.look_again = ctx.sim->tick_count() + 9;
    }
    return true;
}

bool Unit::walking_to_work() {
    if (work_walk_.under_way) work_walk_.under_way = go_on();
    return work_walk_.under_way;
}

void Unit::stand_guard(Unit& guarded, const UnitCommand& cmd, const SimContext& ctx) {
    const u32 now = ctx.sim ? ctx.sim->tick_count() : 0;
    const bool first = post_.order != cmd.queue_serial;
    if (first) post_ = {cmd.queue_serial, std::nullopt, true};
    const GroundRect ground = skirt_rect(ctx.L, guarded.blueprint_id(), guarded.position());
    if (has_category("ENGINEER")) {
        const auto v = guarded.tick_velocity();
        const bool moved = v.x != 0 || v.y != 0 || v.z != 0;
        const Vector3 from = moved && post_.place ? *post_.place : position();
        const f32 away = maths::length(from.x - guarded.position().x, from.z - guarded.position().z);
        if (first || away >= 2 * max_build_distance(ctx.L, *this)) {
            post_.place = beside(*this, guarded.position(), ground, 0, ctx);
            navigator_.set_goal(*post_.place);
        }
    } else if (auto* ring = guarded.guard_ring(*this, ctx)) {
        ring->advance(ctx);
        const auto slot = ring->moving_slot(entity_id());
        const f32 fx = footprint_size_x(), fz = footprint_size_z();
        // Not while the way to the last place is still being looked for
        // (0x101fe8ec).
        if (slot && (first || !navigator_.is_moving() ||
                     (!navigator_.waits_for_path() && now % 7 == entity_id() % 7))) {
            const Vector3 place = place_beside(*this, *slot, ground, ctx).value_or(*slot);
            const bool on_the_way = navigator_.is_under_way();
            if (!same_footprint_cell(position(), place, fx, fz) &&
                (!on_the_way || (guarded.max_speed() > 0 &&
                                 !same_footprint_cell(navigator_.goal(), place, fx, fz))))
                navigator_.set_goal_behind_leader(place, guarded.entity_id());
        }
        if (slot && navigator_.follows())
            navigator_.follow(guarded.entity_id(), slot, guarded.navigator().waits_for_path());
    }
    go_on();
    if (!navigator_.is_under_way()) post_.walks_up = false;
}

FormationInstance* Unit::guard_ring(const Unit& guard, const SimContext& ctx) {
    if (!ctx.sim) return nullptr;
    const u32 now = ctx.sim->tick_count();
    // Who guards says so every tick; the ring is made anew, once a tick at the
    // most, when it is not of those who said so on the last one.
    if (guards_.counted_on != now) {
        const bool changed = !guards_.ring || guards_.ring->members() != guards_.now;
        if (changed && !guards_.now.empty() && guards_.counted_on + 1 == now) {
            std::string name = "GuardFormation";
            read_blueprint_string(ctx.L, blueprint_id(), "AI", "GuardFormationName", name);
            const bool walks = max_speed_ > 0;
            guards_.ring = name.empty() ? nullptr : std::make_shared<FormationInstance>(
                guards_.now, name, position(), walks ? orientation() : Quaternion{}, entity_id());
        } else if (changed) {
            guards_.ring = nullptr;
        }
        guards_.now.clear();
        guards_.counted_on = now;
    }
    guards_.now.push_back(guard.entity_id());
    return guards_.ring.get();
}

void Unit::go_to(const Vector3& asked, const UnitCommand& cmd, const SimContext& ctx) {
    if (!navigator_.takes(asked)) return;
    // Without a formation it chooses a free place for itself when it sets out. In the original
    // only what a factory sends off does that (exe 0x0061f4d0). Ours: every move, or units sent
    // to one spot one by one push each other about there for minutes.
    Vector3 goal = asked;
    if (!cmd.formation && !is_air_unit()) {
        if (!navigator_.is_under_way() || own_place_.order != cmd.queue_serial ||
            own_place_.asked.x != asked.x || own_place_.asked.z != asked.z)
            own_place_ = {cmd.queue_serial, asked,
                          (cmd.from_factory && command_queue_.size() == 1
                               ? place_beside(*this, asked, GroundRect{}, ctx)
                               : navigator_.standing_place(*this, asked, std::max(footprint_size_x(),
                                                           footprint_size_z()), /*free=*/true))
                              .value_or(asked)};
        goal = own_place_.at;
    }
    const bool led = cmd.in_formation && cmd.formation && !is_air_unit();
    if (led) cmd.formation->advance(ctx);
    const bool under_way = navigator_.is_under_way() && navigator_.goal().x == goal.x &&
                           navigator_.goal().z == goal.z;
    const auto slot = led ? cmd.formation->moving_slot(entity_id()) : std::nullopt;
    const u32 leader = slot ? cmd.formation->leader() : 0;
    if (!under_way && leader && leader != entity_id())
        navigator_.set_goal_behind_leader(goal, leader);
    else if (!under_way)
        navigator_.set_goal(goal);
    if (!under_way && leader) {
        if (leader == entity_id()) navigator_.lead_formation();
        navigator_.wait_first(static_cast<u32>(
            cmd.formation->steering_priority(*this, ctx.registry).row));
    }
    if (!navigator_.follows()) return;
    const auto* e = leader ? ctx.registry.find(leader) : nullptr;
    navigator_.follow(e ? leader : 0, slot,
                      e && static_cast<const Unit*>(e)->navigator().waits_for_path());
}

f32 Unit::travel_speed() const {
    const f32 most = effective_speed();
    if (command_queue_.empty()) return most;
    const auto& cmd = command_queue_.front();
    if (cmd.type == CommandType::Guard && navigator_.follows() && navigator_.sim_state()) {
        const auto* e = navigator_.sim_state()->entity_registry().find(cmd.target_id);
        const auto* ring = e && e->is_unit() ? static_cast<const Unit*>(e)->guards_.ring.get() : nullptr;
        return ring ? ring->speed_of(*this, navigator_.in_slot(), most) : most;
    }
    if (!cmd.in_formation || !cmd.formation || is_air_unit()) return most;
    return cmd.formation->speed_of(*this, navigator_.in_slot(), most);
}

bool Unit::go_on() {
    // What cannot walk at all is there at once. One that is only held still goes on later.
    const bool held = is_stunned() || (immobile_ && !pushed_);
    if (navigator_.arrived() || !navigator_.is_moving() || (!is_air_unit() && !held && effective_speed() <= 0))
        return false;
    motion_ = {Motion::Way::Travel};
    return true;
}

bool Unit::advance_on_surface(f32 speed, f64 dt, const map::Terrain* terrain) {
    // What hovers does not steer (exe 0x006c8c4f): where the body looks is up to
    // turn_on_the_way.
    const bool hovers = motion_type_ == "RULEUMT_Hover";
    if (step_layer_change()) return navigator_.is_under_way();
    if (terrain) find_platform();
    const Quaternion body = level_orientation();
    if (hovers && on_course_) set_level_orientation(course_);
    const bool moving = navigator_.update(*this, speed, dt, terrain);
    if (hovers) {
        course_ = level_orientation();
        on_course_ = moving;
        set_level_orientation(body);
    }
    if (terrain) lie_on_ground(*terrain);
    return moving;
}

const Weapon* Unit::slaved_gun(const EntityRegistry& registry,
                               Vector3& there) const {
    // The first weapon slaved to the body that has a target speaks for the unit
    // (exe 0x005ddd80).
    for (const auto& w : weapons_) {
        if (!w->slaved_to_body) continue;
        const Entity* target = w->live_target(registry);
        if (!target && !w->target_ground) continue;
        there = target ? vanilla_bone_aim_point(*target, w->aim_bone_index)
                       : w->target_ground_position;
        return w.get();
    }
    return nullptr;
}

/// One tick's turn toward a bearing, in radians; false when it looks that way.
bool Unit::turn_body(f32 bearing, f64 dt) {
    constexpr f32 kRadians = 3.14159265f / 180.0f;
    const f32 left = std::remainder(bearing - heading(), 2.0f * 3.14159265f);
    if (maths::cos(left) >= 0.9999f) return false; // 0x006c8fe4
    const f32 rate = (motion_type_ == "RULEUMT_Hover" ? turn_facing_rate_
                                                      : surface_turn_rate_degrees_) *
                     kRadians * turn_mult_ * static_cast<f32>(dt);
    set_level_orientation(euler_to_quat(heading() + std::clamp(left, -rate, rate),
                                        0.0f, 0.0f));
    return true;
}

void Unit::turn_on_the_way(f64 dt, const EntityRegistry& registry) {
    // Under way a hovering unit looks at the target of its slaved gun, whatever
    // the arc, and without one where it goes (exe 0x006c8a66, 0x006c8c59).
    Vector3 there;
    const Weapon* gun = slaved_gun(registry, there);
    if (gun && (attack_angle_ > 0 || gun->slaved_to_body_arc < 180.0f)) {
        turn_body(maths::atan2(there.x - position().x, there.z - position().z), dt);
        return;
    }
    const Vector3 ahead = quat_rotate(course_, {0.0f, 0.0f, 1.0f});
    turn_body(maths::atan2(ahead.x, ahead.z), dt);
}

bool Unit::turn_to_aim(f64 dt, const EntityRegistry& registry) {
    Vector3 there;
    const Weapon* gun = slaved_gun(registry, there);
    if (!gun) {
        turning_to_aim_ = false;
        return false;
    }
    constexpr f32 kRadians = 3.14159265f / 180.0f;
    f32 bearing = maths::atan2(there.x - position().x, there.z - position().z);
    const f32 off = std::remainder(bearing - heading(), 2.0f * 3.14159265f);
    if (attack_angle_ > 0) {
        // Broadside: the target stays that far off the bow, on the side where
        // it is (0x006c8dd0).
        bearing += (off < 0 ? attack_angle_ : -attack_angle_) * kRadians;
    } else {
        // It begins to turn when the target leaves the arc and stops when it is
        // within half of it (0x006c8a10).
        if (gun->slaved_to_body_arc >= 180.0f) return false;
        const f32 arc = gun->slaved_to_body_arc * kRadians;
        turning_to_aim_ = turning_to_aim_ ? arc * 0.5f <= std::fabs(off)
                                          : arc < std::fabs(off);
        if (!turning_to_aim_) return false;
    }
    return turn_body(bearing, dt);
}

/// The shortest way from straight up to the normal (COORDS_Tilt, exe 0x00512320), after
/// the turn on level ground. There the turn alone, to the last bit.
static Quaternion tilted(const Vector3& normal, const Quaternion& level) {
    if (normal.x == 0 && normal.z == 0) return level;
    const f32 w = std::sqrt((1 + normal.y) * 2);
    return quat_multiply({normal.z / w, 0, -normal.x / w, w / 2}, level);
}

void Unit::set_level_orientation(const Quaternion& level) {
    if (!set_orientation(tilted(ground_normal_, level))) return; // it is no number
    level_orientation_ = level;
    laid_ = orientation();
}

/// The nearest building with platforms that it touches (exe 0x006c9980). What hangs on
/// something or is being pushed is left out (0x006bfb0f).
void Unit::find_platform() {
    platform_ = {};
    auto* sim = navigator_.sim_state();
    if (!sim || !is_mobile() || is_air_unit() || layer_ == "Sub" || is_being_built() || pushed() ||
        transport_id_ != 0 || parent_entity_id() != 0)
        return;
    std::optional<ContactBox> body;
    f32 nearest = std::numeric_limits<f32>::infinity();
    const Vector3 size = blueprint_size();
    // Most are far away. A factory that drives may have gone a little way since its place was noted.
    const f32 own = std::sqrt(size.x * size.x * 0.25f + size.y * size.y + size.z * size.z * 0.25f) + 1.0f;
    for (const auto& place : sim->platforms()) {
        const f32 far_x = position().x - place.x, far_z = position().z - place.z, near = own + place.reach;
        if (far_x * far_x + far_z * far_z > near * near) continue;
        const u32 id = place.building;
        const auto* e = sim->entity_registry().find(id);
        if (!e || e->destroyed() || e->is_killed()) continue;
        const auto& building = static_cast<const Unit&>(*e);
        const f32 x = position().x - building.position().x, y = position().y - building.position().y,
                  z = position().z - building.position().z;
        const f32 away = x * x + y * y + z * z;
        if (away >= nearest) continue;
        if (!body) body = movement_query_box(*this, position());
        const f32 reach = contact_box_bound(*body) + building.collision_reach();
        if (x * x + z * z > reach * reach ||
            !box_surface_contact(world_collision_box(building), *body).intersects)
            continue;
        nearest = away;
        platform_ = {id, building.position(), building.raised_platforms_};
    }
}

/// How high the platform is there, over the ground (exe 0x00631a40): the first that the point
/// lies in, evenly between its corners. They do not turn with the building.
f32 Unit::platform_height(f32 x, f32 z) const {
    if (!platform_.corners) return 0;
    x -= platform_.at.x;
    z -= platform_.at.z;
    const auto& c = *platform_.corners;
    for (size_t i = 0; i + 12 <= c.size(); i += 12) {
        if (x < c[i] || x > c[i + 9] || z < c[i + 1] || z > c[i + 10]) continue;
        const f32 u = (x - c[i]) / (c[i + 3] - c[i]), v = (z - c[i + 1]) / (c[i + 7] - c[i + 1]);
        const f32 left = c[i + 2] + (c[i + 8] - c[i + 2]) * v;
        const f32 right = c[i + 5] + (c[i + 11] - c[i + 5]) * v;
        return left + (right - left) * u;
    }
    return 0;
}

Unit::Ground Unit::ground_at(const map::Terrain& terrain, f32 x, f32 z) const {
    const bool hovers = is_hover();
    const auto height = [&](f32 px, f32 pz) {
        return (hovers ? terrain.get_surface_height(px, pz) : terrain.get_terrain_height(px, pz)) +
               platform_height(px, pz);
    };
    // Its four corners as it is turned, c0 opposite c2 and c1 opposite c3.
    const Vector3 r = quat_rotate(level_orientation(), {blueprint_size_x_ * 0.5f, 0, 0}),
                  f = quat_rotate(level_orientation(), {0, 0, blueprint_size_z_ * 0.5f});
    const auto corner = [&](f32 a, f32 b) {
        const f32 dx = r.x * a + f.x * b, dz = r.z * a + f.z * b;
        return Vector3{dx, height(x + dx, z + dz), dz};
    };
    const Vector3 c0 = corner(1, 1), c1 = corner(-1, 1), c2 = corner(-1, -1), c3 = corner(1, -1);
    Ground ground;
    ground.height = (c0.y + c1.y + c2.y + c3.y) * 0.25f;
    if (!stands_upright_) {
        const Vector3 a{c3.x - c1.x, c3.y - c1.y, c3.z - c1.z},
                      b{c2.x - c0.x, c2.y - c0.y, c2.z - c0.z};
        const Vector3 n{a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
        const f32 length = std::sqrt(n.x * n.x + n.y * n.y + n.z * n.z);
        if (length > 0) ground.normal = {n.x / length, n.y / length, n.z / length};
    }
    if (stands_upright_ || sinks_lower_) {
        const auto [low, high] = std::minmax({c0.y, c1.y, c2.y, c3.y,
                                              terrain.get_terrain_height(x, z)});
        ground.height -= (high - low) * 0.25f;
    }
    if (hovers)
        ground.height += has_elevation_override() ? elevation_override_ : elevation_target_;
    return ground;
}

void Unit::lie_on_ground(const map::Terrain& terrain) {
    if (!is_mobile() || is_air_unit()) return;
    // What hangs on something is where that has it, from the tick in which it got there.
    if (transport_id_ != 0 || parent_entity_id() != 0) return;
    const u64 ground_now = terrain.heightmap().revision();
    const bool laid = laid_ && orientation() == *laid_;
    if (laid && position() == laid_at_ && level_orientation_ == laid_level_ &&
        ground_now == laid_revision_ && platform_.of == laid_platform_)
        return;

    Quaternion level = level_orientation();
    if (level.x != 0 || level.z != 0) { // of a carrier or a script: its turn alone
        const f32 n = maths::length(level.y, level.w);
        level = n > 0 ? Quaternion{0, level.y / n, 0, level.w / n} : Quaternion{};
    }
    // Its corners are those of the way it looks, not of the way it lies.
    level_orientation_ = level;
    laid_ = orientation();
    if (!is_hover() && (layer_ == "Water" || layer_ == "Sub")) {
        ground_normal_ = {0, 1, 0}; // a boat is SnapToWater's, see standing_height
    } else {
        auto p = position();
        const Ground ground = ground_at(terrain, p.x, p.z);
        ground_normal_ = ground.normal;
        if (p.y != ground.height) {
            p.y = ground.height;
            set_position(p);
        }
    }
    if (const auto lies = tilted(ground_normal_, level); lies != orientation())
        set_orientation(lies);
    laid_ = orientation();
    laid_at_ = position();
    laid_level_ = level;
    laid_revision_ = ground_now;
    laid_platform_ = platform_.of;
}

f32 Unit::standing_height(const map::Terrain& terrain, f32 x, f32 z) {
    if (is_mobile() && (is_hover() || layer_ == "Land" || layer_ == "Seabed"))
        return ground_at(terrain, x, z).height;
    if (layer_ == "Seabed") return terrain.get_terrain_height(x, z);
    if (layer_ != "Water" && layer_ != "Sub")
        return terrain.get_surface_height(x, z);
    // CUnitMotion::SnapToWater, exe 0x006c8730 (Moho 0x102a01e0).
    const f32 water = terrain.has_water() ? terrain.water_elevation() : -10000.0f;
    f32 y = std::max(water + sub_elevation_, terrain.get_terrain_height(x, z) + 0.25f);
    if (sub_elevation_ < 0) {
        y = std::min(y, water);
        sub_elevation_ = y - water;
    }
    return y;
}

/// From how it lies to how it will lie: on land where it would be a second from now, afloat
/// right here (exe 0x006ca199, 0x006ca272).
void Unit::begin_layer_change(const map::Terrain& terrain, bool ashore) {
    if (layer_transition_duration_ <= 0) return;
    const Quaternion level = level_orientation();
    layer_change_ = {1, 0, position(), position(), orientation(), level};
    auto& to = layer_change_.to;
    if (ashore) {
        const Vector3 way = tick_velocity();
        to = {to.x + way.x * 10, 0, to.z + way.z * 10};
        const Ground ground = ground_at(terrain, to.x, to.z);
        to.y = ground.height;
        layer_change_.to_turn = tilted(ground.normal, level);
    } else {
        to.y = std::max(terrain.water_elevation(), terrain.get_terrain_height(to.x, to.z) + 0.25f);
    }
}

/// One tick of it, in which it does nothing else (0x006c88bf, 0x006c9af0). False when none is
/// under way.
bool Unit::step_layer_change() {
    auto& change = layer_change_;
    const auto* sim = navigator_.sim_state();
    if (change.tick == 0 || !sim) return false;
    if (change.done_on == sim->tick_count()) return true;
    change.done_on = sim->tick_count();
    const f32 ticks = layer_transition_duration_ * 10.0f, part = static_cast<f32>(change.tick) / ticks;
    set_position({change.from.x + (change.to.x - change.from.x) * part,
                  change.from.y + (change.to.y - change.from.y) * part,
                  change.from.z + (change.to.z - change.from.z) * part});
    set_orientation(quat_nlerp(change.from_turn, change.to_turn, part));
    laid_.reset();
    navigator_.note_placed();
    if (static_cast<f32>(++change.tick) >= ticks) change.tick = 0;
    return true;
}

void Unit::take_layer_of_place(const map::Terrain& terrain, lua_State* L, f32 edge) {
    // Exe 0x006ca040. What walks goes down to the Seabed, also a tank: on Land it would be a
    // target for guns that cannot hit it there. What hovers or floats is on the Water.
    const bool floats = motion_type_ == "RULEUMT_AmphibiousFloating";
    const char* wet = nullptr;
    if (floats || is_hover()) wet = "Water";
    else if (motion_type_ == "RULEUMT_Land" || is_amphibious()) wet = "Seabed";
    if (!wet) return;
    const f32 ground = terrain.get_terrain_height(position().x, position().z);
    edge += terrain.has_water() ? terrain.water_elevation() : -10000.0f;
    const bool ashore = ground > edge && layer_ == wet;
    if (!ashore && !(ground < edge && layer_ == "Land")) return;
    if (floats) begin_layer_change(terrain, ashore);
    set_layer_with_callback(ashore ? "Land" : wet, L);
}

void push_terrain_type(lua_State* L, i32 code) {
    lua_pushstring(L, kTerrainTypesKey);
    lua_rawget(L, LUA_REGISTRYINDEX);
    if (!lua_istable(L, -1)) {
        // Tests may have no table; nil then.
        lua_pop(L, 1);
        lua_pushnil(L);
        return;
    }
    lua_rawgeti(L, -1, code);
    lua_remove(L, -2);
}

void Unit::take_terrain_type_of_place(const map::Terrain& terrain, lua_State* L) {
    // The cell of its footprint's corner, rounded as fistp does; 1 off the map.
    const i32 code = terrain.terrain_type_code_at(
        std::nearbyint(position().x - 0.5f * footprint_size_x_),
        std::nearbyint(position().z - 0.5f * footprint_size_z_));
    const u8 before = terrain_type_;
    terrain_type_ = code < 0 ? u8{1} : static_cast<u8>(code);
    if (terrain_type_ == before || !L || lua_table_ref() < 0) return;
    lua_rawgeti(L, LUA_REGISTRYINDEX, lua_table_ref());
    const int tbl = lua_gettop(L);
    lua_pushstring(L, "OnTerrainTypeChange");
    lua_gettable(L, tbl);
    if (lua_isfunction(L, -1)) {
        lua_pushvalue(L, tbl);
        push_terrain_type(L, terrain_type_);
        push_terrain_type(L, before);
        if (lua_pcall(L, 3, 0, 0) != 0)
            spdlog::warn("OnTerrainTypeChange error: {}", lua_tostring(L, -1));
    }
    lua_settop(L, tbl - 1);
}

void Unit::put_by_script(const map::Terrain& terrain, lua_State* L) {
    // Unit::Warp, Moho 0x10289940: the height it was given counts for nothing,
    // it is IUnit::CalcSpawnElevation's (0x1012eef0) for the layer there.
    take_layer_of_place(terrain, L);
    auto p = position();
    if (layer_ == "Air") {
        p.y = terrain.get_surface_height(p.x, p.z) + elevation_target_;
        current_altitude_ = p.y - terrain.get_terrain_height(p.x, p.z);
    } else {
        p.y = standing_height(terrain, p.x, p.z);
    }
    set_position(p);
    take_terrain_type_of_place(terrain, L);
}

void Unit::stand_on_new_ground(const map::Terrain& terrain, lua_State* L) {
    // Unit::Warp to its own place (Moho 0x10289940), with the layer of 0x10214aa0 when none is
    // asked for. What hangs on something is where that has it.
    if (parent_entity_id() != 0) return;
    const map::Footprint body = footprint();
    LayerFootprint needs;
    needs.size_x = body.size_x;
    needs.size_z = body.size_z;
    needs.max_slope = body.max_slope;
    needs.min_water_depth = body.min_water_depth;
    needs.max_water_depth = body.max_water_depth;
    needs.occupancy_caps = body.caps;
    needs.experimental = has_category("EXPERIMENTAL");
    needs.ferry_beacon = has_category("FERRYBEACON");
    auto p = position();
    if (const auto there = starting_layer(needs, 0, p.x, p.z, terrain); there != layer_)
        set_layer_with_callback(there, L);
    p.y = layer_ == "Land" || layer_ == "Seabed" ? terrain.get_terrain_height(p.x, p.z)
                                                 : terrain.water_elevation();
    if (p.y == position().y || !set_position(p)) return;
    snap_sim_position(); // it has not moved there, for the picture nor for what aims at it
    snap_presentation_transform();
}

void Unit::start_on_layer(const std::string& layer) {
    set_layer(layer);
    sub_elevation_ = layer == "Sub" && is_naval() ? elevation_target_ : 0.0f;
}

void Unit::hear_depth(lua_State* L) {
    if (layer_ == "Sub" && motion_type_ == "RULEUMT_SurfacingSub")
        set_vert_event(MotionVertEvent::Bottom, L);
}

void Unit::begin_dive_or_surface(lua_State* L) {
    // Exe 0x006bf3a0. The layer it is on decides, so a second order on the way
    // down does not turn it round.
    if (layer_ == "Sub") {
        set_unit_state("MovingUp", true);
        set_vert_event(MotionVertEvent::Up, L);
    } else if (layer_ == "Water") {
        set_unit_state("MovingDown", true);
        set_vert_event(MotionVertEvent::Down, L);
    }
}

void Unit::tick_depth(const map::Terrain& terrain, lua_State* L) {
    if ((layer_ != "Water" && layer_ != "Sub") || layer_change_.tick != 0) return;
    auto p = position();
    // CUnitMotion::HandleDivingAndSurfacing, exe 0x006c9ca0 (Moho 0x102a1880).
    const bool up = has_unit_state("MovingUp"), down = has_unit_state("MovingDown");
    if (elevation_target_ != 0 && (up || down)) {
        const f32 water = terrain.has_water() ? terrain.water_elevation() : -10000.0f;
        const f32 bottom = std::max(
            elevation_target_,
            std::min(0.0f, terrain.get_terrain_height(p.x, p.z) + 0.25f - water));
        constexpr f32 kDiveSurfaceSpeed = 1.0f; // Physics.DiveSurfaceSpeed, 0x00525bcf; no blueprint states it
        constexpr f32 per_tick = kDiveSurfaceSpeed * 0.1f;
        f32 way = bottom != 0 ? std::fabs(sub_elevation_ / bottom) : 0.0f;
        if (way > 0.5f) way = 1.0f - way;
        const f32 step = std::max(per_tick * 0.1f, maths::sin(way * 3.14159274f) * per_tick);
        if (up) {
            sub_elevation_ = std::min(sub_elevation_ + step, 0.0f);
            if (sub_elevation_ == 0) {
                set_layer_with_callback("Water", L);
                set_unit_state("MovingUp", false);
                set_vert_event(MotionVertEvent::Top, L);
            }
        } else {
            sub_elevation_ = std::max(sub_elevation_ - step, bottom);
            if (sub_elevation_ <= bottom) {
                set_layer_with_callback("Sub", L);
                set_unit_state("MovingDown", false);
                set_vert_event(MotionVertEvent::Bottom, L);
            }
        }
    }
    const f32 y = standing_height(terrain, p.x, p.z);
    if (y != p.y) {
        p.y = y;
        set_position(p);
    }
}

void Unit::set_vert_event(MotionVertEvent next, lua_State* L) {
    if (next == vert_event_) return;
    static constexpr const char* kNames[] = {"Top", "Bottom", "Up", "Down", "Hover"};
    const char* was = kNames[static_cast<u8>(vert_event_)];
    vert_event_ = next;
    if (!L || lua_table_ref() < 0) return;
    lua_rawgeti(L, LUA_REGISTRYINDEX, lua_table_ref());
    const int self_tbl = lua_gettop(L);
    lua_pushstring(L, "OnMotionVertEventChange");
    lua_gettable(L, self_tbl);
    if (lua_isfunction(L, -1)) {
        lua_pushvalue(L, self_tbl);
        lua_pushstring(L, kNames[static_cast<u8>(next)]);
        lua_pushstring(L, was);
        if (lua_pcall(L, 3, 0, 0) != 0)
            spdlog::warn("OnMotionVertEventChange error: {}", lua_tostring(L, -1));
    }
    lua_settop(L, self_tbl - 1);
}

/// The words for the end of a tick in the air (exe 0x006c65a0): "Down" while it leaves its
/// height, "Bottom" on the ground or "Hover" above it to load, "Up" for one tick when it
/// leaves, then "Top".
void Unit::hear_flight(bool landed, bool coming_down, lua_State* L) {
    using Event = MotionVertEvent;
    const bool below = vert_event_ == Event::Bottom || vert_event_ == Event::Hover;
    const Event next = landed        ? (hovers_to_land() ? Event::Hover : Event::Bottom)
                       : coming_down ? Event::Down
                       : below       ? Event::Up
                                     : Event::Top;
    if (next == vert_event_) return;
    set_unit_state("MovingDown", next == Event::Down);
    set_unit_state("MovingUp", next == Event::Up);
    set_vert_event(next, L);
}

/// CUnitMotion::NotifyAttached (exe 0x006bff20), of all that can move.
void Unit::hear_attached(lua_State* L) {
    if (!is_mobile()) return;
    set_motion_state(MotionHorzState::Stopped, L); // also an aircraft high up
    set_vert_event(MotionVertEvent::Bottom, L);
}

/// One tick of an attack (CUnitAttackTargetTask), be it an order or what a patrol
/// ran into. False when it is over.
bool Unit::attack(u32 target_id, const Vector3& place, const Vector3* offset,
                  SimContext& ctx, bool* enough) {
    // An attack goes no closer than its weapon needs. A place is a target like any other.
    Vector3 aim = place;
    const Entity* target = nullptr;
    if (target_id != 0) {
        target = ctx.registry.find(target_id);
        if (!target || target->destroyed()) return false;
        aim = target->position();
    }

    // The first weapon that can hit the target leads, in the blueprint's order (exe
    // 0x005dd890). The unit closes until that one is in range, whatever the others reach. With
    // none the order ends.
    const Weapon* lead = nullptr;
    for (const auto& w : weapons_) {
        if (target ? w->is_valid_target(*target, ctx.L)
                   : w->is_valid_ground(aim, ctx.terrain)) {
            lead = w.get();
            break;
        }
    }
    if (!lead) return false;
    // The ground has been shot at often enough, and there is more to do
    // (exe 0x005dfba4). Without another order it goes on.
    if (!target && command_queue_.size() > 1 && lead->target_ground &&
        lead->target_ground_position == aim &&
        lead->shots_at_target >= lead->attack_ground_tries) {
        navigator_.abort_move();
        if (enough) *enough = true;
        return false;
    }

    // Aircraft fly their attacks: with wings there and away again, without wings in circles.
    // Stopping would also keep a bomber from dropping anything.
    const WeaponTarget what = target ? WeaponTarget(target_id) : WeaponTarget(place);
    const auto close_in = [&] {
        closed_in_order_ = command_queue_.front().queue_serial;
        closed_in_target_ = what;
    };
    if (is_air_unit()) {
        fly_attack(command_queue_.front().queue_serial, target, aim, *lead, ctx);
        if (air_engaged_) close_in();
        return true;
    }

    // Once it stands and attacks, only the leading weapon's own look at the target sends it on,
    // and one that is switched off does not look (exe 0x005df99e). The scripts switch a gun off
    // while it unpacks, and a step would make it pack again.
    if (!lead->enabled && has_closed_in_on(what) && !navigator_.is_under_way()) return true;

    // Inside MinRadius retail backs away; this unit stands.
    const auto status = lead->range_status(*this, aim);
    // What cannot walk there has failed (exe 0x005fa9fd, 0x005faa1f).
    if (status != Weapon::RangeStatus::InRange && !can_walk(*this)) return false;
    // It has closed in when the weapon could shoot, so not with one that is switched
    // off (0x005ddb77). Whether an arc reaches the target is not asked: without one it stands and
    // holds its fire (0x005fa4a9, 0x005fa533). What cannot walk does not ask (0x005fa14a).
    const bool here = status == Weapon::RangeStatus::TooClose ||
                      (status == Weapon::RangeStatus::InRange && (lead->enabled || !can_walk(*this)));
    if (here) {
        close_in();
        navigator_.abort_move();
    } else {
        // Out of range, so go nearer. The check above ends the approach.
        const Vector3 approach =
            offset ? Vector3{aim.x + offset->x, aim.y, aim.z + offset->z} : aim;
        if (!navigator_.is_moving() ||
            navigator_.goal().x != approach.x ||
            navigator_.goal().z != approach.z) {
            navigator_.set_goal(approach);
        }
        go_on();
    }
    // An attack lasts until it is cancelled or the target dies.
    return true;
}

/// A missile out of a silo, at a unit or a place (exe 0x00611e60). It goes to where the weapon
/// reaches it from, has a missile built if there is none, and is over when the launcher has
/// closed again. False when it is over.
bool Unit::launch(const UnitCommand& cmd, SimContext& ctx) {
    const bool nuke = cmd.type == CommandType::Nuke;
    const i32 index = find_silo_weapon(*this, nuke);
    Weapon* silo = index >= 0 ? get_weapon(index) : nullptr;
    if (!silo || !silo->enabled) return false;
    if (task_.work != Work::Launch)
        begin_task(Work::Launch, cmd.target_id, ctx.L, ctx.registry, ctx.pathfinding_grid);
    const u32 now = ctx.registry.current_tick();
    if (now < launch_.again) return true;

    // From here on the missile is on its way, whatever becomes of the target.
    if (launch_.step == LaunchTask::Step::Opening) {
        launch_.again = now + 2;
        // The scripts are Busy while the launcher opens and closes, and the exe asks for
        // nothing else. Ours: that the script has taken the missile will do as well, for
        // vanilla's submarines are Busy for less than a tick.
        if (busy() || launch_.fired)
            launch_.step = LaunchTask::Step::Closing;
        return true;
    }
    if (launch_.step == LaunchTask::Step::Closing) {
        launch_.again = now + 2;
        return busy();
    }

    Vector3 at = cmd.target_pos;
    if (cmd.target_id != 0) {
        const auto* target = ctx.registry.find(cmd.target_id);
        if (!target || target->destroyed()) return false;
        at = target->position();
    }
    if (launch_.step == LaunchTask::Step::Approach) {
        const Vector3 from = position();
        const f32 distance = maths::length(from.x - at.x, from.z - at.z);
        const auto go = [&](const Vector3& to) {
            if (!can_walk(*this)) return false;
            if (!navigator_.is_moving()) navigator_.set_goal(to);
            go_on();
            return true;
        };
        if (distance < silo->min_range) {
            const f32 out = distance > 0 ? silo->min_range * 1.1f / distance : 0.0f;
            return go({at.x + (from.x - at.x) * out, at.y, at.z + (from.z - at.z) * out});
        }
        if (distance > silo->max_range) return go(at);
        navigator_.abort_move();
        launch_.step = LaunchTask::Step::Launch;
        if (!silo->has_ammo(*this)) {
            const bool on_order = !silo_builds_.empty() && silo_builds_.front() == nuke;
            if (!on_order && !add_silo_build(nuke, ctx.L)) return false;
            launch_.step = LaunchTask::Step::Wait;
            return true;
        }
    }
    if (launch_.step == LaunchTask::Step::Wait) {
        launch_.again = now + 9;
        if (silo->has_ammo(*this)) launch_.step = LaunchTask::Step::Launch;
        return true;
    }
    launch_.again = now + 2;
    if (busy() || is_stunned()) return true;
    launch_.step = LaunchTask::Step::Opening;
    launch_.fired = false;
    if (nuke) call_script(ctx.L, *this, "OnNukeLaunched");
    silo->fire_cooldown_ticks = 0;
    silo->set_target(cmd.target_id != 0 ? WeaponTarget(cmd.target_id) : WeaponTarget(at),
                     *this, ctx.registry, ctx.L);
    // The script makes the missile, with its damage, and takes it off the magazine.
    silo->request_fire(*this, ctx.L);
    return !destroyed();
}

void Unit::end_air_attack() {
    air_attack_order_ = 0;
    air_engaged_ = false;
    air_combat_ = {};
    set_unit_state("MakingAttackRun", false);
}

void Unit::fly_attack(u64 order, const Entity* target, const Vector3& aim,
                      const Weapon& lead, const SimContext& ctx) {
    if (air_attack_order_ != order) {
        end_air_attack();
        air_attack_order_ = order;
    }
    const Vector3 pos = position();
    if (!air_engaged_)
        air_engaged_ = lead.range_status(*this, aim) == Weapon::RangeStatus::InRange ||
                       maths::length(aim.x - pos.x, aim.z - pos.z) < engage_distance_;
    const f32 gx = navigator_.goal().x - aim.x, gz = navigator_.goal().z - aim.z;
    if (!navigator_.is_moving() || gx * gx + gz * gz > 1.0f) navigator_.set_goal(aim);
    // HoverOverAttack leaves it to the ordinary flight: it goes on to the target
    // and stays over it (Moho 0x1029d0dc).
    if (!air_engaged_ || !ctx.sim || (!air_winged_ && hover_over_attack_)) {
        go_on();
        return;
    }

    AirCombatBlueprint bp = air_combat_blueprint_;
    bp.max_speed = max_airspeed_ * speed_mult_;
    bp.min_speed = min_airspeed_;
    bp.elevation = elevation_target_;
    bp.attack_elevation = attack_elevation_;
    bp.break_off_trigger = break_off_trigger_ * break_off_trigger_mult_;
    bp.break_off_distance = break_off_distance_ * break_off_distance_mult_;
    AirCombatInput in;
    in.tick = ctx.sim->tick_count();
    in.position = pos;
    in.forward = quat_rotate(orientation(), {0, 0, 1});
    in.target = aim;
    if (target) {
        in.target_velocity = Unit::tick_velocity_of(*target);
        in.target_forward = quat_rotate(target->orientation(), {0, 0, 1});
        if (const Unit* u = taken_for(*target)) {
            in.target_in_air = u->layer() == "Air";
            in.target_elevation = u->elevation_target();
        }
    }
    const auto* terrain = ctx.terrain;
    const bool low = air_can_fly_low_;
    if (terrain)
        in.ground = [terrain, low](f32 x, f32 z) {
            const f32 h = terrain->get_terrain_height(x, z);
            return !low && terrain->has_water() ? std::max(h, terrain->water_elevation()) : h;
        };
    const SimState* sim = ctx.sim;
    if (terrain) {
        const f32 width = static_cast<f32>(terrain->map_width()),
                  height = static_cast<f32>(terrain->map_height());
        in.on_the_map = [this, sim, pos](f32 margin) { return sim->on_army_ground(army(), pos, margin); };
        in.map_centre = {width * 0.5f, 0, height * 0.5f};
    }
    auto& random = ctx.registry.sim_random();
    if (air_winged_) {
        const Vector3 way = winged_combat(bp, air_combat_, in, random);
        set_unit_state("MakingAttackRun", making_attack_run(air_combat_.phase));
        motion_ = {Motion::Way::Combat, way, {}, air_combat_.phase};
    } else {
        Vector3 facing;
        const Vector3 way = circling_flight(bp, air_combat_, in, lead.max_range, random, facing);
        motion_ = {Motion::Way::Combat, way, facing, AirCombatPhase::None};
    }
}

void Unit::fly_round(const Vector3& at, f32 range) {
    if (!is_air_unit()) return;
    if (air_attack_order_ != 0) end_air_attack();
    const Vector3 pos = position();
    const f32 dx = at.x - pos.x, dz = at.z - pos.z;
    const f32 min_ratio = std::max(0.1f, circling_radius_min_ratio_);
    const f32 max_ratio = std::max(min_ratio, circling_radius_max_ratio_);
    const f32 radius = std::max(4.0f, (range > 0 ? range : 12.0f) * (min_ratio + max_ratio) * 0.5f);
    Vector3 goal = at;
    if (std::sqrt(dx * dx + dz * dz) <= radius * 1.35f) {
        const f32 direction = (entity_id() & 1u) ? 1.0f : -1.0f;
        const f32 lookahead = maths::atan2(-dx, -dz) + direction * 0.75f;
        const auto [sine, cosine] = maths::sincos(lookahead);
        goal.x = at.x + sine * radius;
        goal.z = at.z + cosine * radius;
    }
    const f32 gx = navigator_.goal().x - goal.x, gz = navigator_.goal().z - goal.z;
    if (!navigator_.is_moving() || gx * gx + gz * gz > 1.0f) navigator_.set_goal(goal);
    // At its ordinary rate; CirclingTurnMult is for what hovers round an enemy (Moho
    // 0x1029d15a).
    go_on();
}

void Unit::destroy_through_lua(lua_State* L, EntityRegistry& registry) {
    retire_through_lua(L, *this, registry);
}

void Unit::dispatch_on_impact(lua_State* L, EntityRegistry& registry,
                              const char* with) {
    // Only once, whether the shield collider has told the script already or not.
    if (ground_impact_dispatched_) return;
    ground_impact_dispatched_ = true;

    // If the script has an OnImpact, the death is the script's from here on. Without one
    // nothing would ever remove the wreck, so it is destroyed here, by the script's Destroy.
    bool lua_owns_the_death = false;
    if (L && lua_table_ref() >= 0) {
        lua_rawgeti(L, LUA_REGISTRYINDEX, lua_table_ref());
        const int tbl = lua_gettop(L);
        lua_pushstring(L, "OnImpact");
        lua_gettable(L, tbl);
        if (lua_isfunction(L, -1)) {
            lua_pushvalue(L, tbl);   // self
            lua_pushstring(L, with); // 'Terrain' | 'Water'
            if (lua_pcall(L, 2, 0, 0) != 0) {
                spdlog::warn("Unit OnImpact error ({} {}): {}", blueprint_id(),
                             with, lua_tostring(L, -1));
                lua_pop(L, 1);
            } else {
                lua_owns_the_death = true;
            }
        } else {
            lua_pop(L, 1);
        }
        lua_pop(L, 1); // tbl
    }
    // Only an aircraft's death waits for this. What a transport dropped dead has
    // its own under way, and no script hears of its fall.
    if (!lua_owns_the_death && is_air_unit()) destroy_through_lua(L, registry);
}

ResourceRequest* Unit::staging_repair_request(const EntityRegistry& registry) {
    auto* p=registry.find(repair_platform_);
    if (destroyed() || is_killed() || army()!=repair_army_ ||
        (transport_id_!=repair_platform_ && parent_entity_id()!=repair_platform_) ||
        !p || p->destroyed() || p->is_killed() || p->army()!=army()) {
        // FAF 0x005cfa20. What was granted and not used is lost.
        staging_repair_request_.reset();
    }
    return staging_repair_request_ ? &*staging_repair_request_ : nullptr;
}

/// A dead aircraft in the air keeps its speed and tumbles down (exe 0x006c5bb6). One on the
/// ground dies there like a tank. One that something holds has no motion of its own until it is
/// let go, and what is not finished has none at all (Moho 0x102986e9).
void Unit::fall_if_flying(SimContext& ctx) {
    if (!is_air_unit() || is_being_built() || motion_ballistic_ || ground_impact_dispatched_ ||
        destroyed() || transport_id_ != 0 || parent_entity_id() != 0 || (layer() != "Air" && !hovers_to_land()))
        return;
    motion_ballistic_ = true;
    if (layer() != "Air") set_layer_with_callback("Air", ctx.L);
    const f32 span = std::min(2.0f, std::max(mesh_extent_x(), mesh_extent_z()) * 0.2f);
    if (span <= 0) return;
    auto& random = ctx.registry.sim_random();
    const f32 x = random.range(-span, span), y = random.range(-span, span);
    set_angular_velocity(x, y, random.range(-span, span));
}

void Unit::update_fuel(f32 dt, EntityRegistry& registry, lua_State* L) {
    if (!is_air_unit() || fuel_ratio_ < 0 || fuel_use_time_ <= 0 ||
        is_being_built() || dt <= 0) return;

    Unit* platform = nullptr;
    const u32 parent = transport_id_ ? transport_id_ : parent_entity_id();
    if (parent) {
        auto* e = registry.find(parent);
        if (e && e->is_unit() && !e->destroyed() && !e->is_killed()) {
            auto* u = static_cast<Unit*>(e);
            // FAF 0x0062ee00: by the categories.
            if (u->has_transport_controller() && (u->has_category("AIRSTAGINGPLATFORM") ||
                                      u->has_category("PODSTAGINGPLATFORM")))
                platform = u;
        }
        // On another transport or on a factory it is not refuelled.
        if (!platform) {
            refueling_engaged_ = false;
            staging_repair_request_.reset();
            return;
        }
    }

    staging_repair_request(registry); // invalidate ownership before consuming credit
    if (!platform) staging_repair_request_.reset();
    if (platform && health()<max_health()) {
        if (!staging_repair_request_) {
            staging_repair_request_=ResourceRequest{rounded(platform->staging_repair_cost_),{}};
            repair_platform_=platform->entity_id();
            repair_army_=army();
        } else if (staging_repair_request_->funded()) {
            // The packet that was paid, then one tick of repair (FAF 0x006b9b9f). Fuel does not
            // depend on it.
            staging_repair_request_->credit={};
            adjust_health(platform->staging_repair_amount_*dt, L);
        }
    }
    if (fuel_ratio_>.99f && health()>=max_health()) staging_repair_request_.reset();

    const f32 old = fuel_ratio_;
    // On the ground or on a pad the fuel comes back, in the air it goes (FAF 0x006b9940).
    if (platform || navigator_.air_landed() || current_altitude_ <= 0.0f) {
        f32 gain = (fuel_recharge_rate_ / fuel_use_time_) * dt;
        gain *= platform ? platform->refueling_multiplier_ : 0.1f;
        if (platform && !refueling_engaged_ && old < 1.0f) {
            refueling_engaged_ = true;
            call_lua_method(L, "OnStartRefueling");
        }
        if (old > 0.99f && health() >= max_health())
            refueling_engaged_ = false;
        fuel_ratio_ = std::min(1.0f, old + gain);
        // Repair is paid for on its own; fuel costs nothing.
    } else {
        refueling_engaged_ = false;
        fuel_ratio_ = std::max(0.0f, old - dt / fuel_use_time_);
    }
    if (fuel_ratio_ <= 0 && !fuel_empty_) {
        fuel_empty_ = true;
        call_lua_method(L, "OnRunOutOfFuel");
    } else if (fuel_ratio_ > 0 && (fuel_empty_ || old == 0)) {
        fuel_empty_ = false;
        call_lua_method(L, "OnGotFuel");
    }
}

bool Unit::start_staging(SimContext& ctx) {
    // FAF 0x0062f030, for a patrol and for a guard. In the order of the army's units, not the
    // nearest.
    if (!is_air_unit() || is_being_built() || fuel_ratio_<0 ||
        !has_command_cap("RULEUCC_Dock") || transport_id_ || parent_entity_id() ||
        !(fuel_ratio_<.2f || health()<max_health()*.75f)) return false;
    // Carriers and laden aircraft are not done here.
    if (!cargo_ids_.empty()) return false;
    for (u32 id : ctx.registry.ordered_unit_ids(army())) {
        auto* entity=ctx.registry.find(id);
        if (!entity || entity==this || entity->destroyed() || entity->is_killed()) continue;
        auto& pad=*static_cast<Unit*>(entity);
        if (!pad.has_category("AIRSTAGINGPLATFORM") || !pad.has_transport_controller() ||
            !pad.has_category("STRUCTURE") || pad.is_being_built() || pad.busy() ||
            !pad.command_queue().empty() || pad.layer()=="Seabed" || pad.layer()=="Sub" ||
            !pad.has_attach_point_bones()) continue;
        const auto& pp=pad.position();
        if (ctx.sim && !ctx.sim->on_army_ground(army(), pp, 1)) continue;
        const f32 dx=pp.x-position().x, dz=pp.z-position().z;
        if (dx*dx+dz*dz>pad.staging_scan_radius()*pad.staging_scan_radius()) continue;
        if (start_staging_on(pad,ctx)) return true;
    }
    return false;
}

bool Unit::start_staging_on(Unit& pad, SimContext& ctx) {
    if (pad.is_being_built() || pad.busy() || !pad.command_queue().empty() ||
        !reserve_transport_slot(pad,ctx.registry)) return false;
    const u32 id=pad.entity_id();
    staging_platform_=id;
    staging_phase_=StagingPhase::Approach;
    staging_army_=army();
    staging_command_id_=command_queue_.front().command_id;
    staging_command_generation_=command_generation_;
    navigator_.abort_move();
    set_unit_state("Refueling",true);
    spdlog::info("[staging] aircraft={} platform={} phase=approach bone={} fuel={:.3f}",
                 entity_id(),id,reserved_slot_.anchor,fuel_ratio_);
    return true;
}

void Unit::cancel_staging(SimContext& ctx) {
    staging_repair_request_.reset();
    auto* platform=ctx.registry.find(staging_platform_);
    if (transport_id_==staging_platform_ && platform && platform->is_unit())
        static_cast<Unit*>(platform)->detach_cargo(entity_id(),ctx.registry,ctx.L);
    release_transport_reservation(ctx.registry);
    staging_phase_=StagingPhase::None;
    staging_platform_=0;
    set_unit_state("Refueling",false);
    set_unit_state("MovingDown",false);
    set_unit_state("MovingUp",false);
    navigator_.rise(); // it is not to land there any more, nor to stay down
    if (is_air_unit() && !destroyed() && !is_killed() && !transport_id_ && !parent_entity_id())
        set_layer_with_callback("Air",ctx.L);
}

bool Unit::update_staging(SimContext& ctx) {
    if (staging_phase_==StagingPhase::None) return false;
    auto* entity=ctx.registry.find(staging_platform_);
    auto* pad=entity && entity->is_unit() ? static_cast<Unit*>(entity) : nullptr;
    // An order to unload is the pad's to carry out: it says who is to go, and where. Till
    // then all stay, also those who are picked out and have the same order themselves.
    if (staging_phase_==StagingPhase::Docked && pad && transport_id_==staging_platform_ &&
        !pad->destroyed() && !pad->is_killed() && pad->army()==army() && !pad->busy() &&
        !pad->command_queue().empty()) {
        const auto order=pad->command_queue().front().type;
        if (order==CommandType::TransportUnload || order==CommandType::TransportUnloadSpecific)
            return false;
    }
    const bool owned=army()==staging_army_ && !command_queue_.empty() &&
        (command_queue_.front().type==CommandType::Patrol ||
         command_queue_.front().type==CommandType::Guard ||
         command_queue_.front().type==CommandType::Dock) &&
        command_queue_.front().command_id==staging_command_id_ &&
        command_generation_==staging_command_generation_;
    if (!owned || !pad || pad->destroyed() || pad->is_killed() ||
        pad->army()!=army() || pad->is_being_built() || pad->busy() ||
        !pad->command_queue().empty()) {
        cancel_staging(ctx);
        return false;
    }
    if (staging_phase_==StagingPhase::Depart && layer()=="Air") {
        // It is sent to the air over where it is and goes on with its patrol; its ordinary
        // flight sees to the rest of the climb.
        spdlog::info("[staging] aircraft={} platform={} phase=resume",entity_id(),staging_platform_);
        const UnitCommand order=command_queue_.front();
        cancel_staging(ctx);
        if (order.type==CommandType::Dock && is_current_order(order))
            drop_front_order(); // that was all of it
        return false;
    }
    if (staging_phase_==StagingPhase::Docked) {
        if (transport_id_!=staging_platform_) { cancel_staging(ctx); return false; }
        if (!(fuel_ratio_>.99f && health()>=max_health())) return false;
        pad->detach_cargo(entity_id(),ctx.registry,ctx.L);
        navigator_.set_goal(position());  // as retail does, over the place where it is (FAF 0x00621e13)
        staging_phase_=StagingPhase::Depart;
        spdlog::info("[staging] aircraft={} platform={} phase=depart fuel={:.3f}",
                     entity_id(),staging_platform_,fuel_ratio_);
    }
    if (staging_phase_==StagingPhase::Approach) {
        if (reserved_transport_!=staging_platform_ || reserved_slot_.anchor<0) {
            cancel_staging(ctx); return false;
        }
        const auto target=entity_bone_world_position(*pad,reserved_slot_.anchor);
        auto forward=entity_bone_world_axis(*pad,reserved_slot_.anchor,2);
        forward.y=0;
        const f32 n=maths::length(forward.x,forward.z);
        if (n>0) { forward.x/=n; forward.z/=n; }
        // A flight like any other, at its own height, and down onto the place when it
        // is near (exe 0x00621bec: a move to the layer Land). It is on when it is down.
        if (!navigator_.arrived()) {
            navigator_.land_at(target,forward,target.y);
            go_on();
        } else {
            attach_to_transport(pad,ctx.registry,ctx.L);
            if (transport_id_==staging_platform_) {
                staging_phase_=StagingPhase::Docked;
                spdlog::info("[staging] aircraft={} platform={} phase=docked fuel={:.3f}",
                             entity_id(),staging_platform_,fuel_ratio_);
            } else cancel_staging(ctx);
        }
        return true;
    }
    if (staging_phase_==StagingPhase::Depart) {
        go_on();
        return true;
    }
    return false;
}

bool Unit::hangs_on(const EntityRegistry& registry) const {
    const auto* parent = parent_entity_id() != 0 ? registry.find(parent_entity_id()) : nullptr;
    return parent && !parent->destroyed();
}

/// What hangs on something is where that has it, with the whole transform of the bone (Moho
/// 0x1025e960). So a product turns with the pad and faces the way it will roll off. False if it
/// hangs on nothing.
bool Unit::follow_parent(const SimContext& ctx) {
    if (parent_entity_id() == 0) return false;
    auto* pe = ctx.registry.find(parent_entity_id());
    if (!pe || pe->destroyed()) {
        // The one it hung on is dead.
        clear_parent();
        return false;
    }
    const auto [p, turn] = attached_place(*pe, *this);
    set_position(p);
    set_orientation(turn);
    set_velocity({0.0f, 0.0f, 0.0f});
    // The altitude of an aircraft starts at its cruise height: one that is let go would be
    // up there at once, instead of climbing off the pad.
    if (is_air_unit() && ctx.terrain)
        set_current_altitude(std::max(0.0f, p.y - ctx.terrain->get_terrain_height(p.x, p.z)));
    return true;
}

void Unit::take_orders(f64 dt, SimContext& ctx) {
    navigator_.set_sim_state(ctx.sim);
    economy_.reclaim_mass = economy_.reclaim_energy = 0;
    navigator_.begin_motion_tick();
    motion_ = {};
    if (ctx.sim) follow_blips(*ctx.sim);
    if ((destroyed() || is_killed()) && staging_phase_!=StagingPhase::None)
        cancel_staging(ctx);
    if (destroyed() || is_killed() || motion_ballistic_) return;

    const bool on_its_way_to_a_pad = update_staging(ctx);
    settle_pod(ctx);
    if (is_killed() || destroyed()) return;
    // On a transport it carries out none, but at home a drone goes on looking for something to do.
    if (transport_id_ != 0) {
        if (pod_.order != 0 && transport_id_ == pod_.home && !assist_commander(dt, 0, ctx)) {
            drop_front_order();
            settle_pod(ctx);
        }
        return;
    }
    // Nor does what hangs on a bone: a product on its factory, a victim in the Colossus's claw.
    // Only what can move (exe 0x006b1ea0): a factory that FAF hangs on its Fatboy goes on working.
    if (is_mobile() && hangs_on(ctx.registry)) return;
    carry_out_orders(dt, on_its_way_to_a_pad, ctx);
    // A unit that has to pack before it can go lets go of its target when it is
    // sent somewhere (exe 0x0061fed1, FAF 0x00619401; to attack 0x005f9b36). That is
    // what makes its script pack the weapon and set it free.
    const bool travels = navigator_.is_under_way();
    if (travels && !travelled_ && need_unpack_ && immobile_)
        for (auto& weapon : weapons_) {
            weapon->set_target({}, *this, ctx.registry, ctx.L);
            weapon->target_check_countdown = weapon->look_interval();
        }
    travelled_ = travels;
    // Whoever looks for a place after it has to know where this one is going to stand.
    sync_reservation(ctx.pathfinding_grid);
}

void Unit::move(f64 dt, SimContext& ctx) {
    const f32 dtf = static_cast<f32>(dt);
    navigator_.set_sim_state(ctx.sim); // what was begun in this tick had no orders before
    // For the lead in FAF: has the target already moved this tick?
    set_last_update_tick(ctx.registry.current_tick());
    // A falling aircraft only falls. When it meets the ground the engine has to tell the
    // script, OnImpact, because everything that ends it begins there.
    if (is_killed()) fall_if_flying(ctx);
    if (motion_ballistic_) return fall(dt, ctx);
    if (destroyed()) return;
    if (is_killed()) return lie_dead(dt, ctx);
    economy_.silo_spent = {};
    if (transport_id_ == 0 && !(is_mobile() && hangs_on(ctx.registry))) tick_silo(ctx);
    if (is_being_built() && !decay(ctx.registry.current_tick(), ctx.L)) return;

    // Fuel comes before the return for what is carried (exe 0x006b9e83).
    update_fuel(dtf, ctx.registry, ctx.L);
    // Only a finished unit heals (0x006afb86), and whoever carries it: the same
    // function has just noted that it is carried (0x006afb8d) and does not ask.
    if (!is_being_built() && regen_rate() > 0 && health() > 0)
        adjust_health(regen_rate() * dtf, ctx.L);
    if (is_killed() || destroyed()) return;

    if (transport_id_ != 0) return be_carried(dt, ctx);
    // It is where that has it, and has no motion of its own. The scripts attach and detach it.
    if (follow_parent(ctx) && is_mobile()) {
        // What a factory builds comes out of its pool, or is folded, by these.
        tick_manipulators(dtf, ctx.L);
        return;
    }

    move_body(dt, ctx);
    for (auto& weapon : weapons_) weapon->aim(*this, ctx.registry, ctx.L);
    tick_manipulators(dtf, ctx.L);
    for (size_t i = 0; i < weapons_.size() && !destroyed(); ++i) weapons_[i]->tell_of_turrets(*this, ctx.L);
    sync_reservation(ctx.pathfinding_grid);
}

void Unit::fall(f64 dt, SimContext& ctx) {
    const f32 dtf = static_cast<f32>(dt);
    velocity_.y -= 4.9f * dtf;
    auto p = position();
    p.x += velocity_.x * dtf;
    p.y += velocity_.y * dtf;
    p.z += velocity_.z * dtf;
    // Whether it is ground or water decides if the wreck sinks, so the two heights are
    // looked up apart.
    const f32 terrain_h =
        ctx.terrain ? ctx.terrain->get_terrain_height(p.x, p.z) : 0.0f;
    const bool over_water =
        ctx.terrain && ctx.terrain->has_water() &&
        ctx.terrain->water_elevation() > terrain_h;
    // What walks on the bottom falls to it (DLL 0x1029ed31).
    const f32 ground = over_water && motion_type_ != "RULEUMT_Amphibious"
                           ? ctx.terrain->water_elevation() : terrain_h;
    if (p.y <= ground) {
        p.y = ground;
        velocity_ = {0, 0, 0};
        motion_ballistic_ = false;
        // First put it where it fell: OnImpact does its damage around that place.
        set_position(p);
        if (!is_killed()) {
            touch_down(over_water, ctx);
            return;
        }
        dispatch_on_impact(ctx.L, ctx.registry,
                           over_water ? "Water" : "Terrain");
        return;
    }
    if (!set_position(p)) {
        // It would hang there for ever. Without that speed it falls.
        velocity_ = {};
        angular_velocity_ = {};
        return;
    }
    if (angular_velocity_.x != 0 || angular_velocity_.y != 0 ||
        angular_velocity_.z != 0) {
        set_orientation(euler_to_quat(angular_velocity_.y * dtf,
                                      angular_velocity_.x * dtf,
                                      angular_velocity_.z * dtf));
    }
    tick_manipulators(dtf, ctx.L);
}

/// Of a dead unit only the bones move. The rest, to the wreck and to Destroy, is the scripts'.
void Unit::lie_dead(f64 dt, SimContext& ctx) {
    // Nothing moves it any more, and this speed is read by others.
    velocity_ = {0, 0, 0};
    if (transport_id_ != 0 && !storage_engaged_) {
        const auto* t = ctx.registry.find(transport_id_);
        const bool there = t && t->is_unit() && !t->gone();
        if (!there) drop_from_transport(ctx.registry, ctx.L);
        else if (static_cast<const Unit*>(t)->is_air_transport())
            ride(static_cast<const Unit&>(*t), ctx);
    }
    follow_parent(ctx); // FAF's dead hang on a projectile that sinks (Unit.StartSinking)
    tick_manipulators(static_cast<f32>(dt), ctx.L);
}

/// On a transport it does nothing else.
void Unit::be_carried(f64 dt, SimContext& ctx) {
    auto& registry = ctx.registry;
    auto* L = ctx.L;
    auto* transport_entity = registry.find(transport_id_);
    // One that has been destroyed this tick still has its cargo: they part when it
    // goes, and both hear of it (Unit::OnDestroy, DLL 0x10287f80).
    if (transport_entity && !transport_entity->gone()) {
        // Pads place it exactly; transports and carriers as before.
        const auto* transport = transport_entity->is_unit()
            ? static_cast<const Unit*>(transport_entity) : nullptr;
        const bool on_bone = !storage_engaged_ && transport &&
            ((transport->has_category("AIRSTAGINGPLATFORM") &&
              transport->has_category("STRUCTURE")) ||
             transport->has_category("PODSTAGINGPLATFORM"));
        if (!storage_engaged_ && transport && transport->is_air_transport()) {
            ride(*transport, ctx);
        } else if (!on_bone) {
            set_position(transport_entity->position());
        } else {
            const auto* bones = transport_entity->bone_data();
            const i32 bone = bones ? bones->find_bone(attach_bone_) : -1;
            set_position(entity_bone_world_position(*transport_entity, bone));
            set_velocity({});
            const f32 ground=ctx.terrain ? ctx.terrain->get_terrain_height(position().x,position().z) : 0;
            set_current_altitude(position().y-ground);
            if (bone >= 0) {
                const auto right = entity_bone_world_axis(*transport_entity, bone, 0);
                const auto up = entity_bone_world_axis(*transport_entity, bone, 1);
                const auto forward = entity_bone_world_axis(*transport_entity, bone, 2);
                const f32 matrix[9] = {right.x, up.x, forward.x,
                                       right.y, up.y, forward.y,
                                       right.z, up.z, forward.z};
                set_orientation(rot_matrix_to_quat(matrix));
            }
        }
    } else {
        // Gone without having let go of it, which its end sees to. Without a
        // carrier there is nobody to name to a script.
        transport_id_ = 0;
        storage_engaged_ = false;
        set_unit_state("Attached", false);
        restore_layer_after_transport(L);
    }
    tick_manipulators(static_cast<f32>(dt), L); // whoever carries it (DLL 0x10288756)
}

/// Its work and its orders.
void Unit::carry_out_orders(f64 dt, bool on_its_way_to_a_pad, SimContext& ctx) {
    auto& registry = ctx.registry;
    auto* L = ctx.L;

    // What it works with: its own share. A unit without a script asks for nothing.
    const f32 econ_eff = lua_table_ref() >= 0 ? economy_.share : 1.0f;

    // The work ends with its order. A queue that was replaced without a word to the scripts is
    // found out here, before a pause could hide it.
    settle_task(L, registry, ctx.pathfinding_grid);

    // Whoever is at work on something keeps it from decaying, also while paused
    // or without the means: no work is work too (exe 0x005fc6fa, 0x006b0a22).
    if (task_.engaged && (task_.work == Work::Build || task_.work == Work::Assist ||
                          task_.work == Work::Repair))
        if (auto* target = registry.find(task_.target); target && target->is_unit())
            static_cast<Unit*>(target)->worked_on(registry.current_tick());

    bool queue_replaced = false;
    /// The order is over, and what is left of its work with it. The scripts hear of that while
    /// it is still in the list (0x004092d5, then 0x0059fa37).
    const auto drop_order = [&](const UnitCommand& order) {
        if (is_current_order(order) && task_.order == order.queue_serial)
            end_task(L, registry, ctx.pathfinding_grid);
        if (is_current_order(order)) drop_front_order();
        else queue_replaced = true;
        settle_task(L, registry, ctx.pathfinding_grid);
    };
    if (on_its_way_to_a_pad) return;
    // A pause holds work, not orders (exe 0x0059f950). It is asked for right before something
    // is begun (0x005fe687, 0x0060131b, 0x005ff409, 0x00600623) and in the work itself
    // (0x005fc6e7), so a paused engineer walks up to its site and waits there.

    // motion_state_ is what the script was last told, not the state at the beginning of this
    // tick: another unit may have set this one in motion since, and the scripts need both ends
    // of every change.

    // `cmd` is a copy, for nearly every order calls scripts, and they may clear the queue. An
    // order is dropped only while it is still the current one, and a new queue waits for the
    // next tick. What is being built begins no order (exe 0x0059fa3c).
    while (!queue_replaced && !is_being_built() && !command_queue_.empty()) {
        UnitCommand cmd = command_queue_.front();
        if (held_aim_.order == cmd.queue_serial) {
            cmd.target_pos = held_aim_.place;
            cmd.target_id = held_aim_.target;
            cmd.blip = held_aim_.blip;
        }

        // Nor does it begin one while a script holds the queue: a factory whose
        // product is still on the pad, a commander that is arriving. What is
        // under way goes on (exe 0x0059fa70, state 0x2A).
        const bool begins = cmd.queue_serial != begun_order_;
        if (begins) {
            if (block_command_queue_) break;
            begun_order_ = cmd.queue_serial;
            if (cmd.type == CommandType::Guard) guard_begins(cmd, registry);
        }

        const bool nobody_there = cmd.blip != 0 && cmd.target_id == 0 && !works_at_its_order();
        const bool attacks = cmd.type == CommandType::Attack || cmd.type == CommandType::Overcharge;
        if (cmd.blip_lost || (cmd.unseen && attacks && !nobody_there && !can_walk(*this)) ||
            (nobody_there && attacks && !goes_to_look(cmd, begins, registry))) {
            navigator_.abort_move();
            drop_order(cmd);
            continue;
        }
        CommandType doing = cmd.type;
        if (nobody_there && (attacks || cmd.type == CommandType::Reclaim ||
                             cmd.type == CommandType::Capture))
            doing = CommandType::Move;

        const Vector3 move_destination = cmd.formation
            ? cmd.formation->destination(*this, ctx) : cmd.target_pos;
        switch (doing) {
        case CommandType::Stop:
            navigator_.abort_move();
            end_air_attack();
            if (!cmd.only_clears) stop_silo_build(L);
            drop_order(cmd);
            continue;

        case CommandType::AggressiveMove:
            // The same task as a patrol, which ends where it arrives (exe
            // 0x006102f9): it stops to fight and to work.
            if (patrols_on(cmd, move_destination, dt, econ_eff, ctx)) return;
            drop_order(cmd);
            continue;

        case CommandType::Move:
            end_air_attack();
            if (!travels_on(cmd, move_destination, ctx)) {
                drop_order(cmd);
                continue;
            }
            return; // still moving

        case CommandType::Attack: {
            const Vector3 offset{move_destination.x - cmd.target_pos.x, 0,
                                 move_destination.z - cmd.target_pos.z};
            bool enough = false;
            if (!attack(cmd.target_id, cmd.target_pos, cmd.formation ? &offset : nullptr, ctx, &enough)) {
                // A place that has been shot at often enough goes to the back, as
                // a point of a patrol does, while there is another order (exe
                // 0x0059faab, FAF's WayPointArrive.cpp). An attack in formation and
                // one that failed are over (0x0059fa1f, 0x0059f99e).
                const bool goes_round = enough && cmd.formation_name.empty() && is_current_order(cmd);
                drop_order(cmd);
                if (!goes_round) continue;
                enqueue(cmd);
            }
            return;
        }

        case CommandType::BuildMobile: {
            if (!is_building()) {
                // The walk is decided once. A builder begins from where it is if it may stand
                // there, reaches the site and does not touch it (exe 0x005fdfbc). Otherwise it
                // walks to a place beside the site and begins there. When the walk is over it
                // reaches the site, or the order has failed (0x005fe303, 0x005feb44).
                if (!work_walk_decided(cmd.queue_serial, 0)) {
                    // On the middle of the deposit, if it needs one.
                    if (ctx.sim) {
                        ctx.sim->snap_to_deposit(cmd.blueprint_id, cmd.target_pos.x,
                                                 cmd.target_pos.z);
                        if (is_current_order(cmd))
                            command_queue_.front().target_pos = cmd.target_pos;
                    }
                    if (clears_site(cmd, ctx)) return;
                    const GroundRect site = skirt_rect(L, cmd.blueprint_id, cmd.target_pos);
                    std::optional<Vector3> to;
                    if (can_walk(*this) &&
                        (!may_stand_here(*this, ctx) ||
                         !builder_in_build_range(L, *this, cmd.blueprint_id, cmd.target_pos) ||
                         touch(skirt_rect(L, blueprint_id(), position()), site)))
                        to = beside(*this, cmd.target_pos, site, 1, ctx);
                    begin_work_walk(cmd.queue_serial, 0, to, ctx);
                    begin_task(Work::Build, 0, L, registry, ctx.pathfinding_grid);
                }
                if (walking_to_work()) return;
                if (!builder_in_build_range(L, *this, cmd.blueprint_id, cmd.target_pos)) {
                    drop_order(cmd);
                    continue;
                }
                build_order_fate().reached_range++;
                build_order_fate(army()).reached_range++;
                if (!arm_aim_) { // (0x005fe32f)
                    f32 height = 0;
                    read_blueprint_number(L, cmd.blueprint_id, nullptr, "SizeY", height);
                    Vector3 middle = cmd.target_pos;
                    if (ctx.sim) middle.y = ctx.sim->build_height(cmd.blueprint_id, middle.x, middle.z);
                    middle.y += height * 0.5f;
                    prepare_arm(L, middle);
                    if (!is_current_order(cmd)) return;
                }

                // Now it is begun.
                if (build_blocked_by_lobby_rules(*this, cmd, ctx)) {
                    drop_order(cmd);
                    continue;
                }
                // Nothing is begun on top of anybody (exe 0x005fe4db). Those of its own army
                // who stand there are sent off, and the builder looks again after 50 ticks; the
                // twelfth time the order has failed.
                const bool anew = ctx.sim && !unfinished_at(registry, cmd);
                if (anew) {
                    if (work_walk_.look_again > ctx.sim->tick_count()) return;
                    const GroundRect site =
                        skirt_rect(L, cmd.blueprint_id, cmd.target_pos, /*foot_only=*/true);
                    const auto there = walkers_in(registry, site);
                    if (work_walk_.asked > 10) {
                        drop_order(cmd);
                        continue;
                    }
                    if (std::any_of(there.begin(), there.end(),
                                    [&](const Unit* u) { return u != this; })) {
                        // One ogrid more to the north and to the east only, as in retail.
                        send_off({site.x0, site.z0 - 1, site.x1 + 1, site.z1}, army(), ctx);
                        ++work_walk_.asked;
                        work_walk_.look_again = ctx.sim->tick_count() + 50;
                        return;
                    }
                }
                // What is new it begins when its arm points there (0x005fe66b).
                if (anew && !builder_ready_) return;
                if (paused_ || (anew && !has_room(cmd, ctx))) return;
                const bool started = start_build(cmd, registry, L);
                if (!started) {
                    build_order_fate().start_failed++;
                    build_order_fate(army()).start_failed++;
                }
                if (!started) {
                    drop_order(cmd);
                    continue;
                }
                if (!is_current_order(cmd)) return;
            }
            // And goes on until it is done.
            if (!progress_build(dt, registry, L, ctx.pathfinding_grid, econ_eff)) {
                // Only a build that had begun and stopped short.
                if (is_building()) {
                    build_order_fate().progress_failed++;
                    build_order_fate(army()).progress_failed++;
                }
                drop_order(cmd);
                continue;
            }
            return;
        }

        case CommandType::BuildFactory: {
            // One tick to finish, and then as long as the script is Busy with rolling the
            // product off the pad (Moho 0x101e63e7). Beginning the next one earlier would take
            // the pad from it.
            if (cmd.factory_finish_pending) {
                if (busy()) return;
                const bool still_current = is_current_order(cmd);
                drop_order(cmd);
                if (still_current)
                    one_made(cmd, !command_queue_.empty() &&
                                      same_builds(command_queue_.front(), cmd.command_id, cmd.blueprint_id));
                continue;
            }
            if (!is_building()) {
                if (build_blocked_by_lobby_rules(*this, cmd, ctx)) {
                    spdlog::warn("[ai-fac] lobby rules blocked factory #{} '{}' "
                                 "building '{}' — order dropped",
                                 entity_id(), blueprint_id(), cmd.blueprint_id);
                    drop_order(cmd);
                    continue;
                }
                if (paused_ || !has_room(cmd, ctx)) return;
                if (!start_build(cmd, registry, L)) {
                    spdlog::warn("[ai-fac] start_build FAILED for factory #{} "
                                 "'{}' building '{}' — order dropped",
                                 entity_id(), blueprint_id(), cmd.blueprint_id);
                    drop_order(cmd);
                    continue;
                }
                if (!is_current_order(cmd)) return;
            }
            if (lost_product(cmd, ctx)) return;
            if (!progress_build(dt, registry, L, ctx.pathfinding_grid, econ_eff)) {
                if (is_current_order(cmd))
                    command_queue_.front().factory_finish_pending = true;
                return;
            }
            return;
        }

        case CommandType::Patrol: {
            // The orders go round: a point that is reached goes to the back and the
            // next one begins a tick later (exe 0x0059fabc; after any other order
            // the next begins at once, 0x0059fa36). When it is all there is left
            // the patrol is over (0x0059fae1). A player's first click makes two
            // of them, here and there.
            if (start_staging(ctx)) {
                update_staging(ctx);
                return;
            }
            if (!patrols_on(cmd, move_destination, dt, econ_eff, ctx)) {
                const bool goes_round = is_current_order(cmd) && command_queue_.size() > 1;
                drop_order(cmd);
                if (!goes_round) continue;
                enqueue(cmd);
            }
            return;
        }

        case CommandType::Reclaim:
            if (!reclaim(cmd.target_id, ctx)) {
                drop_order(cmd);
                continue;
            }
            return;

        case CommandType::Upgrade: {
            if (!is_building()) {
                if (paused_ || waits_to_begin(cmd, ctx)) return;
                if (build_blocked_by_lobby_rules(*this, cmd, ctx)) {
                    drop_order(cmd);
                    continue;
                }
                if (!start_build(cmd, registry, L)) {
                    drop_order(cmd);
                    continue;
                }
                if (!is_current_order(cmd)) return;
            }
            if (lost_product(cmd, ctx)) return;
            if (!progress_build(dt, registry, L, ctx.pathfinding_grid, econ_eff)) {
                drop_order(cmd);
                continue;
            }
            return;
        }

        case CommandType::Repair:
            if (!repair(cmd.target_id, dt, econ_eff, ctx)) {
                drop_order(cmd);
                continue;
            }
            return;

        case CommandType::Capture:
            if (!capture(cmd.target_id, ctx)) {
                drop_order(cmd);
                continue;
            }
            return;

        case CommandType::Guard: {
            if (start_staging(ctx)) {
                update_staging(ctx);
                return;
            }
            if (cmd.target_id == 0 && guard_is_over(cmd, nullptr, ctx)) {
                navigator_.abort_move(); // (0x0061843b)
                drop_order(cmd);
                continue;
            }
            // At a place it keeps watch for as long as the order stands (exe 0x006f764f).
            if (cmd.target_id == 0 && is_mobile()) {
                if (is_air_unit()) {
                    fly_round(cmd.target_pos, 2.0f);
                    return;
                }
                if (post_.order != cmd.queue_serial) {
                    post_ = {cmd.queue_serial, cmd.target_pos, true};
                    go_to(cmd.target_pos, cmd, ctx);
                }
                go_on();
                if (!navigator_.is_under_way()) post_.walks_up = false;
                return;
            }
            // It guards itself: dropped, like an order whose target is dead. The unit that was
            // clicked is often in the selection.
            auto* target = cmd.target_id != 0 && cmd.target_id != entity_id()
                ? registry.find(cmd.target_id) : nullptr;
            const bool gone = !target || target->destroyed() || !target->is_unit();
            // A factory that stands still helps with the other's list. What it builds is a task
            // on top of this one, which does not ask after the other before that is done
            // (0x0061ae57).
            if (has_category("FACTORY") && !is_mobile() &&
                help_factory(cmd, !gone, dt, econ_eff, ctx))
                return;
            if (gone) {
                drop_order(cmd);
                continue;
            }
            auto* target_unit = static_cast<Unit*>(target);

            // It looks round, and what it finds to do is a task of its own that runs to its
            // end. An engineer with another one or with a factory is there to help: it looks on
            // every tick instead of every seventh, and does not go for enemies (exe
            // 0x0061b23a).
            const bool helper = has_category("ENGINEER") && (target_unit->has_category("ENGINEER") ||
                                                             target_unit->has_category("FACTORY"));
            const bool looked = looks_round(cmd.queue_serial, helper ? 1 : 7, ctx);
            if (looked && !helper) find_guard_work(*target_unit, helper, ctx);
            const u32 errand = errand_.target;
            const bool busy = run_errand(dt, econ_eff, ctx);
            if (!is_current_order(cmd)) return;
            if (busy && errand_.type == CommandType::Attack) return;
            // Who is there to help looks round in the tick its last work ends, too, and begins
            // with what it finds on the next one (0x0061b20d). So does any other whose guard
            // may be over then.
            const bool work_ended = errand != 0 && !busy;
            const bool looks_again = !busy && (helper || (work_ended && guard_may_end(target_unit)));
            if (looks_again) {
                find_guard_work(*target_unit, helper, ctx);
                if (errand_.target != 0 && !is_air_unit()) {
                    navigator_.abort_move(); // (0x0061ac40)
                    post_ = {cmd.queue_serial, std::nullopt};
                    return;
                }
            }
            // It has looked and there is nothing: now the guard may be over, and the next order
            // begins in this very tick (0x0061b21b).
            if (!busy && errand_.target == 0 && (looked || looks_again) &&
                guard_is_over(cmd, target_unit, ctx)) {
                navigator_.abort_move(); // (0x0061843b)
                drop_order(cmd);
                continue;
            }
            // Its place is taken up again only when it is too far off.
            if (busy) post_ = {cmd.queue_serial, std::nullopt};
            // Aircraft on guard circle, so the navigator is not stopped.
            if (is_air_unit()) {
                const auto* work = busy ? registry.find(errand) : nullptr;
                const Entity& about = !work ? *target : work->is_unit()
                    ? static_cast<const Entity&>(work_place(static_cast<const Unit&>(*work), registry))
                    : *work;
                fly_round(about.position(), footprint_side(L, about) * 0.5f + 2.0f);
            } else if (!busy) {
                stand_guard(*target_unit, cmd, ctx);
            }
            return;
        }

        case CommandType::Dive: {
            begin_dive_or_surface(L);
            drop_order(cmd);
            continue;
        }

        case CommandType::Pause: { // exe 0x0060fa80
            set_paused(!paused_);
            drop_order(cmd);
            if (paused_) return;
            continue;
        }

        case CommandType::KillSelf: // by its own hand and of no kind of damage (exe 0x00612320)
            lua::kill_entity_through_lua(L, *this, this, "");
            if (is_killed() || destroyed()) return;
            drop_order(cmd);
            continue;

        case CommandType::DestroySelf: // what the scripts' Destroy does (exe 0x00610e94)
            if (ctx.sim) ctx.sim->queue_destroy(*this);
            return;

        case CommandType::AssistCommander:
            if (assist_commander(dt, econ_eff, ctx)) return;
            drop_order(cmd);
            settle_pod(ctx);
            if (is_killed() || destroyed()) return;
            continue;

        // The upgrade of a commander is a task of the scripts, EnhanceTask.lua.
        case CommandType::Enhance:
        case CommandType::Script: {
            if (!progress_script_task(cmd, registry, L)) {
                drop_order(cmd);
                continue;
            }
            return;
        }

        case CommandType::Dock: {
            // A carrier takes it into its storage, as when it is told to load.
            const auto* pad = registry.find(cmd.target_id);
            if (!pad || !pad->is_unit() || static_cast<const Unit*>(pad)->storage_slots() <= 0) {
                if (progress_dock(cmd, ctx)) return;
                drop_order(cmd);
                continue;
            }
            [[fallthrough]];
        }

        case CommandType::TransportLoad: {
            if (cmd.target_id == 0 || transport_id_ != 0) {
                drop_order(cmd);
                continue;
            }
            auto* target = registry.find(cmd.target_id);
            if (!target || target->destroyed() || !target->is_unit()) {
                drop_order(cmd);
                continue;
            }
            auto* transport = static_cast<Unit*>(target);
            if (transport->is_air_transport() || transport->has_category("FERRYBEACON") ||
                (transport->has_category("FACTORY") && !transport->has_category("AIRSTAGINGPLATFORM"))) {
                if (progress_transport_order(cmd, ctx)) return;
                drop_order(cmd);
                continue;
            }

            // Is there a free bone for a unit of this class? Asked before it sets out, and by
            // the same rule as when it is attached. A carrier takes aircraft into its storage.
            {
                TransportSlot probe;
                const bool full =
                    transport->has_attach_point_bones()
                        ? !find_transport_slot(*transport, registry, probe)
                        : (transport->transport_capacity() > 0 &&
                           static_cast<i32>(transport->cargo_ids().size()) >=
                               transport->transport_capacity());
                if (full) {
                    drop_order(cmd);
                    continue;
                }
            }

            if (task_.work != Work::Load)
                begin_task(Work::Load, cmd.target_id, L, registry, ctx.pathfinding_grid);
            constexpr f32 load_range = 5.0f;
            f32 ldx = transport->position().x - position().x;
            f32 ldz = transport->position().z - position().z;
            f32 ldist2 = ldx * ldx + ldz * ldz;
            if (ldist2 > load_range * load_range) {
                if (!navigator_.is_moving() ||
                    navigator_.goal().x != transport->position().x ||
                    navigator_.goal().z != transport->position().z) {
                    navigator_.set_goal(transport->position());
                }
                go_on();
                return;
            }
            navigator_.abort_move();

            attach_to_transport(transport, registry, L);
            drop_order(cmd);
            continue;
        }

        case CommandType::Nuke:
        case CommandType::Tactical:
            if (!launch(cmd, ctx)) {
                drop_order(cmd);
                continue;
            }
            return;

        case CommandType::BuildSiloNuke:
        case CommandType::BuildSiloTactical:
            add_silo_build(cmd.type == CommandType::BuildSiloNuke, L);
            drop_order(cmd);
            continue;

        case CommandType::Overcharge: {
            if (cmd.target_id == 0) {
                drop_order(cmd);
                continue;
            }
            auto* target = registry.find(cmd.target_id);
            if (!target || target->destroyed()) {
                drop_order(cmd);
                continue;
            }
            // The weapon with OverChargeWeapon in its blueprint. The first one may be a dummy.
            sim::Weapon* oc = nullptr;
            for (auto& w : weapons_) {
                if (w->overcharge_weapon) { oc = w.get(); break; }
            }
            if (!oc) {
                // No weapon for it, so the order is dropped.
                spdlog::debug("[overcharge] entity #{} '{}' has no weapon with "
                              "OverChargeWeapon — order dropped",
                              entity_id(), blueprint_id());
                drop_order(cmd);
                continue;
            }

            f32 range = oc->max_range > 0 ? oc->max_range : 22.0f;
            f32 dx = target->position().x - position().x;
            f32 dz = target->position().z - position().z;
            f32 dist2 = dx * dx + dz * dz;
            if (dist2 > range * range) {
                if (!navigator_.is_moving()) {
                    navigator_.set_goal(target->position());
                }
                go_on();
                return;
            }
            navigator_.abort_move();
            // The script fires it: it checks the energy, puts the damage in and starts the
            // cooldown. The weapon is ManualFire, so nothing else fires it.
            oc->set_target(cmd.target_id, *this, registry, L);
            oc->fire_cooldown_ticks = 0;
            oc->request_fire(*this, L);
            drop_order(cmd);
            continue;
        }

        case CommandType::Sacrifice: {
            // CUnitSacrificeTask (exe 0x00601c50). It walks up like a repairer, stands there
            // for a second, and is gone; what it was worth goes into what is being built. An
            // order that is taken away in time costs nothing.
            auto* found = cmd.target_id != 0 ? registry.find(cmd.target_id) : nullptr;
            if (!found || found->destroyed() || found->is_killed() || !found->is_unit() ||
                static_cast<Unit*>(found)->layer() == "Air") {
                drop_order(cmd);
                continue;
            }
            auto* target = static_cast<Unit*>(found);
            if (task_.work != Work::Sacrifice) {
                const Unit* at = target;
                if (const auto* by = registry.find(target->creator_id());
                    target->is_being_built() && by && by->has_category("FACTORY"))
                    at = static_cast<const Unit*>(by);
                const auto gap = [&] {
                    return work_gap(L, *this, at->position(), footprint_side(L, *at));
                };
                if (!work_walk_decided(cmd.queue_serial, cmd.target_id)) {
                    std::optional<Vector3> to;
                    if (can_walk(*this))
                        to = beside(*this, at->position(),
                                    skirt_rect(L, at->blueprint_id(), at->position()), 1, ctx);
                    begin_work_walk(cmd.queue_serial, cmd.target_id, to, ctx);
                }
                if (walking_to_work()) return;
                if (gap() > max_build_distance(L, *this)) {
                    drop_order(cmd);
                    continue;
                }
                begin_task(Work::Sacrifice, cmd.target_id, L, registry, ctx.pathfinding_grid);
                sacrifice_ticks_ = 10;
                call_lua_method_with_entity(L, "OnStartSacrifice", target);
                return;
            }
            if (--sacrifice_ticks_ > 0) return;
            sacrifice_to(*target, registry, L, ctx.pathfinding_grid);
            call_script(L, *this, "OnStopSacrifice", target);
            retire_through_lua(L, *this, registry);
            return;
        }

        case CommandType::Teleport: {
            // The unit's script does the teleport. The order picks the place, calls it, and
            // lasts for as long as the script keeps the unit immobile (exe 0x006116d0).
            if (!is_teleporting()) {
                navigator_.abort_move();
                const auto place = navigator_.standing_place(*this, cmd.target_pos,
                    std::max(footprint_size_x(), footprint_size_z()));
                if (!place) {
                    call_lua_method(L, "OnFailedTeleport");
                    drop_order(cmd);
                    continue;
                }
                begin_task(Work::Teleport, 0, L, registry, ctx.pathfinding_grid);
                osc::lua::call_on_teleport_unit(L, *this, place->x, place->z);
                return;
            }
            if (immobile_) return;
            clear_task(); // it has arrived
            drop_order(cmd);
            continue;
        }

        case CommandType::Ferry:
        case CommandType::TransportReverseLoad:
        case CommandType::TransportUnload:
        case CommandType::TransportUnloadSpecific:
        case CommandType::AssistMove:
            if (progress_transport_order(cmd, ctx)) return;
            drop_order(cmd);
            continue;

        default:
            drop_order(cmd);
            continue;
        }
    }
}

/// Goes where its orders want it, or what its body does by itself, and what follows from where it is
/// then.
void Unit::move_body(f64 dt, SimContext& ctx) {
    auto& registry = ctx.registry;
    auto* L = ctx.L;

    if (motion_.way == Motion::Way::Combat)
        navigator_.update_air_combat(*this, motion_.towards, motion_.phase, motion_.facing, dt, ctx.terrain);
    else if (motion_.way == Motion::Way::Travel && is_air_unit())
        navigator_.update_air(*this, dt, ctx.terrain);
    else if (motion_.way == Motion::Way::Travel)
        advance_on_surface(travel_speed(), dt, ctx.terrain);

    // Without an order an aircraft comes down after its AutoLandTime; a move is gone from the
    // list as soon as it has arrived. One that is not finished does not fly, though its layer
    // says Air.
    if (is_air_unit() && !is_being_built() && !navigator_.updated_this_tick()) {
        if (air_attack_order_ != 0) end_air_attack();
        if (navigator_.is_moving()) navigator_.update_air(*this,dt,ctx.terrain);
        else {
            // One that comes down of itself looks for a free place and keeps it
            // until it is there (CalcMoveAir, exe 0x006c5ffe).
            const auto find = [&](const Vector3& near) {
                const auto place = place_to_land(near, ctx);
                if (place) {
                    const map::Footprint body = footprint();
                    landing_claim_ = body.rect(body.origin(place->x, place->z));
                }
                return place;
            };
            navigator_.update_air_idle(*this,dt,ctx.terrain,command_queue_.empty(),find);
        }
    }
    if (landing_claim_ && is_air_unit() && task_.work != Work::Transport &&
        (!command_queue_.empty() || navigator_.air_landed()))
        landing_claim_.reset();

    // Motion goes on without an order as well (Moho 0x102986d0): sliding after a push, steps
    // aside, braking. Not twice in a tick.
    if (!is_air_unit() && !is_being_built() && !is_lifted() && !navigator_.updated_this_tick())
        advance_on_surface(effective_speed(), dt, ctx.terrain);
    // For what can move: a building is where it was put, or where its script takes it.
    // FAF's HARMS hangs on a projectile that sinks.
    if (!is_air_unit() && is_mobile() && !is_being_built() && ctx.terrain) tick_depth(*ctx.terrain, L);

    if (is_amphibious() && !is_killed() && ctx.terrain) take_layer_of_place(*ctx.terrain, L);
    // CUnitMotion asks for it on every beat a surface unit moved (exe
    // 0x006c09ef, squared speed over 1e-6).
    if (!is_air_unit() && !is_being_built() && !is_killed() && ctx.terrain) {
        const Vector3 before = published_position();
        const f32 dx = position().x - before.x, dy = position().y - before.y,
                  dz = position().z - before.z;
        if (dx * dx + dy * dy + dz * dz > 1e-6f) {
            if (!is_amphibious() && transport_id_ == 0 && parent_entity_id() == 0)
                take_layer_of_place(*ctx.terrain, L, layer_change_offset_height_);
            take_terrain_type_of_place(*ctx.terrain, L);
        }
    }

    // Without fuel an aircraft is slower, and that is the script's doing (OnRunOutOfFuel). See
    // update_fuel.

    // A stun halts the unit without ending its order, and the navigator still says that it is
    // under way. The script has to hear that it stands.
    bool step_alive = navigator_.is_moving();
    if (!is_air_unit() && (is_stunned() || immobile_)) step_alive = false;
    // The body turns for a gun that cannot, whenever the unit has no step to take: at rest, in
    // range of its target, or held in place, by a stun as well (exe 0x006c893d, 0x006c0a8d).
    // Turning is motion, so a walker steps. Only what hovers can go and turn at once.
    if (!is_air_unit() && is_mobile() && !is_being_built() && !is_killed() &&
        !pushed_ && parent_entity_id() == 0) {
        if (!navigator_.is_moving() || is_stunned() || immobile_)
            step_alive = turn_to_aim(dt, registry) || step_alive;
        else if (on_course_)
            turn_on_the_way(dt, registry);
    }
    dispatch_motion_state(L, step_alive);

    // By here the unit has moved, so this tick's motion is known.
    if (is_air_unit()) update_air_turn_event(L);
}

void Unit::use_weapons(f64 dt, SimContext& ctx) {
    // Neither what is carried nor what hangs on a bone.
    if (weapons_.empty() || destroyed() || is_killed() || motion_ballistic_ || transport_id_ != 0 ||
        (is_mobile() && hangs_on(ctx.registry)))
        return;
    for (auto& weapon : weapons_) weapon->update(dt, *this, ctx.registry, ctx.L, ctx.terrain, ctx.sim);
}

void Unit::dispatch_motion_state(lua_State* L, bool step_alive) {
    // The four words of retail (Moho 0x102a10a0). Without a step it is Stopped. Above 0.08 of
    // MaxSpeed it is TopSpeed; one that stood says Cruise first. Within one second of travel
    // from its goal it is Stopping, else Cruise. A unit that waits for its way does not count
    // as stopped.
    // Aircraft report on this axis too; up and down is another one, see hear_flight.
    MotionHorzState next = MotionHorzState::Stopped;
    if (is_air_unit())
        step_alive = step_alive || current_airspeed_ > 0.0f ||
                     current_altitude_ > 0.01f;
    if (step_alive) {
        const f32 top_speed = is_air_unit() && max_airspeed_ > 0.0f
                                  ? max_airspeed_
                                  : max_speed_;
        const f32 speed = is_air_unit()
                              ? current_airspeed_
                              : std::max(navigator_.current_speed(),
                                         Unit::speed());
        if (speed > top_speed * 0.08f) {
            next = MotionHorzState::TopSpeed;
        } else if (motion_state_ == MotionHorzState::Stopped) {
            next = MotionHorzState::Cruise;
        } else {
            const Vector3& g = navigator_.goal();
            const f32 dx = g.x - position().x;
            const f32 dz = g.z - position().z;
            const f32 dist_goal = std::sqrt(dx * dx + dz * dz);
            const f32 limit = speed_mult_ * top_speed;
            next = limit > dist_goal ? MotionHorzState::Stopping
                                     : MotionHorzState::Cruise;
        }
    }
    set_motion_state(next, L);
}

void Unit::set_motion_state(MotionHorzState next, lua_State* L) {
    if (next == motion_state_) return;

    const char* new_state = motion_state_name(next);
    const char* old_state = motion_state_name(motion_state_);
    motion_state_ = next;
    if (!L || lua_table_ref() < 0) return;

    lua_rawgeti(L, LUA_REGISTRYINDEX, lua_table_ref());
    const int self_tbl = lua_gettop(L);
    lua_pushstring(L, "OnMotionHorzEventChange");
    lua_gettable(L, self_tbl);
    if (lua_isfunction(L, -1)) {
        lua_pushvalue(L, self_tbl);
        lua_pushstring(L, new_state);
        lua_pushstring(L, old_state);
        if (lua_pcall(L, 3, 0, 0) != 0) {
            spdlog::warn("OnMotionHorzEventChange error: {}",
                         lua_tostring(L, -1));
            lua_pop(L, 1);
        } else {
            spdlog::debug("OnMotionHorzEventChange #{}: {} -> {}", entity_id(),
                          old_state, new_state);
        }
    } else {
        lua_pop(L, 1);
    }
    lua_pop(L, 1);
}

void Unit::update_air_turn_event(lua_State* L) {
    // Exe 0x006c58d0: by the cosine between this tick's way over the ground and the last one's.
    // Below 0.5 a SharpTurn, up to 0.95 a Turn, else Straight, told only when it changes. FAF's
    // exe never does it.
    if (faf_air_turn_events_suppressed()) return;
    if (transport_id() != 0) {
        // On a transport it has no motion of its own.
        prev_air_dir_valid_ = false;
        return;
    }

    static constexpr const char* kNames[] = {"Straight", "Turn", "SharpTurn"};
    const AirTurnEvent old = air_turn_event_;

    // prev_tick_position_ is from the beginning of this tick.
    const Vector3 cur{position().x - prev_tick_position_.x, 0.0f,
                      position().z - prev_tick_position_.z};
    const f32 cur2 = cur.x * cur.x + cur.z * cur.z;

    AirTurnEvent next = old;
    if (cur2 <= 1e-6f) {
        // It does not move, which counts as Straight.
        next = AirTurnEvent::Straight;
        prev_air_dir_valid_ = false;
    } else {
        const f32 inv = 1.0f / std::sqrt(cur2);
        const Vector3 cur_dir{cur.x * inv, 0.0f, cur.z * inv};
        if (prev_air_dir_valid_) {
            const f32 dot = prev_air_dir_.x * cur_dir.x +
                            prev_air_dir_.z * cur_dir.z;
            if (dot < 0.5f)        next = AirTurnEvent::SharpTurn;
            else if (dot <= 0.95f) next = AirTurnEvent::Turn;
            else                   next = AirTurnEvent::Straight;
        }
        prev_air_dir_ = cur_dir;
        prev_air_dir_valid_ = true;
    }

    if (next == old) return;
    air_turn_event_ = next;

    if (!L || lua_table_ref() < 0) return;
    lua_rawgeti(L, LUA_REGISTRYINDEX, lua_table_ref());
    const int self_tbl = lua_gettop(L);
    lua_pushstring(L, "OnMotionTurnEventChange");
    lua_gettable(L, self_tbl);
    if (lua_isfunction(L, -1)) {
        lua_pushvalue(L, self_tbl);
        lua_pushstring(L, kNames[static_cast<u8>(next)]);
        lua_pushstring(L, kNames[static_cast<u8>(old)]);
        if (lua_pcall(L, 3, 0, 0) != 0) {
            spdlog::warn("OnMotionTurnEventChange error: {}",
                         lua_tostring(L, -1));
            lua_pop(L, 1);
        }
    } else {
        lua_pop(L, 1);
    }
    lua_pop(L, 1);
}

// Where a unit means to stop, its footprint is claimed until it arrives or goes elsewhere, so
// that others choose another place (Moho 0x1028ad60). Routes do not ask. Only what cannot move
// takes the ground it stands on.
void Unit::sync_reservation(map::PathfindingGrid* grid) {
    if (!grid) return;
    std::optional<map::OgridRect> want;
    if (!destroyed() && !is_killed() && !is_air_unit() && transport_id_ == 0 &&
        max_speed_ > 0 && navigator_.status() == Navigator::Status::Moving) {
        const map::Footprint body = footprint();
        const Vector3 goal = navigator_.path_endpoint();
        want = body.rect(body.origin(goal.x, goal.z));
    }
    if (landing_claim_ && !destroyed() && !is_killed()) want = landing_claim_;
    if (want == reservation_) return;
    if (reservation_) grid->release(*reservation_);
    if (want) grid->reserve(*want);
    reservation_ = want;
}

void Unit::release_reservation(map::PathfindingGrid* grid) {
    if (grid && reservation_) grid->release(*reservation_);
    reservation_.reset();
}

map::Footprint Unit::footprint() const {
    if (on_alt_footprint_ && alt_footprint_) return *alt_footprint_;
    map::Footprint body;
    const auto side = [](f32 v) { return static_cast<u8>(std::clamp(std::ceil(v), 1.f, 255.f)); };
    body.size_x = side(footprint_size_x_);
    body.size_z = side(footprint_size_z_);
    body.caps = ground_caps_;
    body.flags = footprint_flags_;
    body.max_slope = ground_max_slope_;
    body.min_water_depth = ground_min_depth_;
    body.max_water_depth = ground_max_depth_;
    if (body.caps == 0) { // a unit made without a blueprint, or one with no entry to match
        body.caps = map::walked_layers(motion_type_);
        if (body.caps == 0)
            body.caps = layer_ == "Water" ? map::kLayerWater
                      : layer_ == "Sub"   ? map::kLayerSub | map::kLayerWater
                      : layer_ == "Seabed" ? map::kLayerLand | map::kLayerSeabed
                      : layer_ == "Air"   ? map::kLayerAir
                                          : map::kLayerLand;
    }
    if (layer_ == "Water") body.caps &= static_cast<u8>(~map::kLayerSub);
    if ((body.caps & map::kLayerSeabed) && body.max_water_depth == 0)
        body.max_water_depth = std::numeric_limits<f32>::max(); // DLL 0x1010de78
    return body;
}

bool Unit::formation_terrain_available(const map::PathfindingGrid& grid, Vector3 point) const {
    const map::Footprint body = footprint();
    return grid.may_stand(body, body.origin(point.x, point.z));
}

bool Unit::claimed_by_another(const map::PathfindingGrid& grid, Vector3 place) const {
    return claimed_by_another(grid, place, footprint());
}

bool Unit::claimed_by_another(const map::PathfindingGrid& grid, Vector3 place,
                              const map::Footprint& body) const {
    const map::OgridRect stand = body.rect(body.origin(place.x, place.z));
    for (i32 z = stand.z0; z < stand.z1; ++z)
        for (i32 x = stand.x0; x < stand.x1; ++x) // its own claim does not count
            if (grid.reservation_count({x, z}) > (reservation_ && reservation_->contains({x, z}) ? 1 : 0))
                return true;
    return false;
}

Unit* Unit::unfinished_at(EntityRegistry& registry, const UnitCommand& cmd) const {
    constexpr f32 SITE_TOLERANCE = 1.0f;
    for (u32 id : registry.collect_in_radius(cmd.target_pos.x, cmd.target_pos.z, SITE_TOLERANCE,
                                             EntityRegistry::Among::Units)) {
        auto* e = registry.find(id);
        // Nothing dead (exe 0x005fd842): a script may leave an aircraft lying there that
        // was killed before it was finished, vanilla's CZAR for one.
        if (!e || e->destroyed() || e->is_killed() || !e->is_unit()) continue;
        auto* u = static_cast<Unit*>(e);
        if (u->army() == army() && u->is_being_built() && u->unit_id() == cmd.blueprint_id) return u;
    }
    return nullptr;
}

bool Unit::start_build(const UnitCommand& cmd, EntityRegistry& registry,
                       lua_State* L) {
    // Go on with an unfinished building of the same kind that is there already, as retail does
    // when a builder reaches its site. That is also how several engineers build one thing.
    // For the tests: how many builds begin out of reach.
    if (cmd.type == CommandType::BuildMobile) {
        auto& rc = build_start_range_census();
        rc.starts++;
        f32 gap = 0.0f, reach = 0.0f;
        if (!builder_in_build_range(L, *this, cmd.blueprint_id, cmd.target_pos,
                                    &gap, &reach)) {
            rc.out_of_range++;
            const f64 excess = static_cast<f64>(gap) - static_cast<f64>(reach);
            if (excess > rc.worst_excess) {
                rc.worst_excess = excess;
                rc.worst_distance = gap;
                rc.worst_reach = reach;
                rc.worst_builder = entity_id();
                rc.worst_builder_bp = blueprint_id();
                rc.worst_target_bp = cmd.blueprint_id;
            }
        }
    }

    if (cmd.type == CommandType::BuildMobile) {
        Unit* found_unit = unfinished_at(registry, cmd);
        const u32 found = found_unit ? found_unit->entity_id() : 0;
        if (found != 0 && found_unit) {
            // What it takes comes from the building's own blueprint. A claim without a build
            // time would fail and be made again on every tick.
            f64 resume_build_time = 0.0;
            f64 resume_build_mass = 0.0;
            f64 resume_build_energy = 0.0;
            read_build_params_from_blueprint(L, found_unit->blueprint_id(),
                                             &resume_build_time,
                                             &resume_build_mass,
                                             &resume_build_energy);
            if (resume_build_time > 0 && build_rate_ > 0) {
                spdlog::debug("start_build: entity #{} resumes existing '{}' #{}",
                              entity_id(), cmd.blueprint_id, found);
                build_resume_census().succeeded++;
                begin_task(Work::Build, found, L, registry);
                build_time_ = resume_build_time;
                build_cost_mass_ = resume_build_mass;
                build_cost_energy_ = resume_build_energy;
                work_progress_ = found_unit->fraction_complete();
                // The script has to hear of it as of any other start.
                engage(L, *found_unit, "MobileBuild");
                return true;
            }
            // Refused, or it would be tried again and again. Such a building is itself a fault.
            build_resume_census().refused++;
            spdlog::warn("start_build: entity #{} cannot resume '{}' #{} — "
                         "target build_time={} build_rate={}",
                         entity_id(), cmd.blueprint_id, found,
                         resume_build_time, build_rate_);
            return false;
        }
    }

    // The site was good when the order was given. Somebody may have built on
    // it since (exe 0x005fe5bc).
    if (cmd.type == CommandType::BuildMobile && navigator_.sim_state() &&
        !navigator_.sim_state()->can_build_at(cmd.blueprint_id, cmd.target_pos.x, cmd.target_pos.z))
        return false;

    lua_pushstring(L, "__osc_create_building_unit");
    lua_rawget(L, LUA_REGISTRYINDEX);
    if (!lua_isfunction(L, -1)) {
        spdlog::warn("start_build: __osc_create_building_unit not registered");
        lua_pop(L, 1);
        return false;
    }

    lua_pushstring(L, cmd.blueprint_id.c_str());
    lua_pushnumber(L, army() + 1); // 1-based for Lua
    bool build_at_self = (cmd.type == CommandType::BuildFactory ||
                          cmd.type == CommandType::Upgrade);
    f32 bx = build_at_self ? position().x : cmd.target_pos.x;
    f32 bz = build_at_self ? position().z : cmd.target_pos.z;
    // On the ground, or it would sink in and count as under water.
    f32 by = 0.0f;
    {
        lua_pushstring(L, "osc_sim_state");
        lua_rawget(L, LUA_REGISTRYINDEX);
        auto* sim = static_cast<sim::SimState*>(lua_touserdata(L, -1));
        lua_pop(L, 1);
        if (sim && sim->terrain())
            by = sim->terrain()->get_terrain_height(bx, bz);
    }
    lua_pushnumber(L, bx);
    lua_pushnumber(L, by);
    lua_pushnumber(L, bz);
    lua_pushstring(L, layer().c_str());
    lua_pushnumber(L, entity_id());

    if (lua_pcall(L, 7, 2, 0) != 0) {
        spdlog::warn("start_build pcall failed: {}", lua_tostring(L, -1));
        lua_pop(L, 1);
        return false;
    }

    // Returns the entity's id and its table.
    if (lua_isnil(L, -2)) {
        // The AI does not see that it has lost this building.
        spdlog::debug("[build-fail] entity #{} could not create '{}' at "
                      "({:.0f},{:.0f})", entity_id(), cmd.blueprint_id,
                      cmd.target_pos.x, cmd.target_pos.z);
        lua_pop(L, 2);
        return false;
    }

    const u32 target_id = static_cast<u32>(lua_tonumber(L, -2));
    int target_tbl = lua_gettop(L); // target Lua table
    auto* target = registry.find(target_id);
    if (!target || target->destroyed()) {
        lua_pop(L, 2);
        return false;
    }
    begin_task(Work::Build, target_id, L, registry);
    task_.type = cmd.type; // the order in front may be to help another factory
    if (cmd.type == CommandType::BuildMobile && navigator_.sim_state())
        take_wreck(cmd, *navigator_.sim_state());
    // Its fire state is its maker's (exe 0x00601412, Moho 0x101e450b).
    if (build_at_self) static_cast<Unit*>(target)->set_fire_state(fire_state_);
    // (exe 0x005fef54, 0x005ff493, 0x005ff5aa)
    if (cmd.type == CommandType::Upgrade) {
        set_unit_state("Upgrading", true);
        set_unit_state("NoCost", true);
        static_cast<Unit*>(target)->set_unit_state("BeingUpgraded", true);
    }

    lua_pushstring(L, "__blueprints");
    lua_rawget(L, LUA_GLOBALSINDEX);
    if (lua_istable(L, -1)) {
        lua_pushstring(L, cmd.blueprint_id.c_str());
        lua_gettable(L, -2);
        if (lua_istable(L, -1)) {
            lua_pushstring(L, "Economy");
            lua_gettable(L, -2);
            if (lua_istable(L, -1)) {
                lua_pushstring(L, "BuildTime");
                lua_gettable(L, -2);
                if (lua_isnumber(L, -1))
                    build_time_ = lua_tonumber(L, -1);
                lua_pop(L, 1);

                lua_pushstring(L, "BuildCostMass");
                lua_gettable(L, -2);
                if (lua_isnumber(L, -1))
                    build_cost_mass_ = lua_tonumber(L, -1);
                lua_pop(L, 1);

                lua_pushstring(L, "BuildCostEnergy");
                lua_gettable(L, -2);
                if (lua_isnumber(L, -1))
                    build_cost_energy_ = lua_tonumber(L, -1);
                lua_pop(L, 1);
            }
            lua_pop(L, 1); // Economy
        }
        lua_pop(L, 1); // blueprint entry
    }
    lua_pop(L, 1); // __blueprints

    spdlog::debug("start_build: entity #{} building {} (target #{}) at "
                 "({:.1f},{:.1f}), "
                 "BuildTime={:.0f} BuildRate={:.1f} CostMass={:.0f} CostEnergy={:.0f}",
                 entity_id(), cmd.blueprint_id, target_id, bx, bz,
                 build_time_, build_rate_, build_cost_mass_, build_cost_energy_);

    // Retail has these four words, one for each kind of task (Moho 0x101e5898).
    const char* build_order = cmd.type == CommandType::BuildFactory ? "FactoryBuild"
                              : cmd.type == CommandType::Upgrade    ? "Upgrade"
                                                                    : "MobileBuild";
    if (lua_table_ref() >= 0) {
        lua_rawgeti(L, LUA_REGISTRYINDEX, lua_table_ref());
        int btbl = lua_gettop(L);
        lua_pushstring(L, "UnitBeingBuilt");
        lua_pushvalue(L, target_tbl);
        lua_rawset(L, btbl);
        lua_pushstring(L, "UnitBuildOrder");
        lua_pushstring(L, build_order);
        lua_rawset(L, btbl);
        lua_pop(L, 1); // btbl
    }

    engage(L, *target, build_order);

    lua_pushstring(L, "OnStartBeingBuilt");
    lua_gettable(L, target_tbl);
    if (lua_isfunction(L, -1)) {
        lua_pushvalue(L, target_tbl); // self
        if (lua_table_ref() >= 0) {
            lua_rawgeti(L, LUA_REGISTRYINDEX, lua_table_ref());
        } else {
            lua_pushnil(L);
        }
        lua_pushstring(L, layer().c_str());
        if (lua_pcall(L, 3, 0, 0) != 0) {
            spdlog::warn("OnStartBeingBuilt error: {}", lua_tostring(L, -1));
            lua_pop(L, 1);
        }
    } else {
        lua_pop(L, 1);
    }

    lua_pop(L, 2); // pop entity_id + target_tbl from create_building_unit
    work_progress_ = 0.0f;
    // The part of it that the wreck was good for counts as work done (0x005fc673).
    auto* begun = registry.find(target_id);
    if (cmd.type == CommandType::BuildMobile && site_.order == cmd.queue_serial &&
        site_.share > 0 && begun && !begun->destroyed()) {
        static_cast<Unit*>(begun)->worked_on(registry.current_tick());
        static_cast<Unit*>(begun)->take_work(site_.share, L);
        work_progress_ = begun->fraction_complete();
    }
    return true;
}

// Exe 0x006b09d0, FAF 0x006a9f40. The work goes into health as well, so damage
// done meanwhile stays, also when it is finished; what has more health than it
// was built to counts as built that far.
bool Unit::take_work(f32 work, lua_State* L) {
    if (work <= 0) return true;
    set_fraction_complete(std::max(std::min(1.0f, fraction_complete() + work),
                                   health() / max_health()));
    adjust_health(max_health() * work, L);
    return !destroyed();
}

// 0.1 / max(BuildCostEnergy, BuildCostMass, BuildTime) of the whole a tick, off
// the share built and off the health, from the second tick without work on (exe
// 0x006afb9f, FAF's FastDecayUnitComponent.lua says the same). The script does
// away with what has no health left, whatever took the rest of it.
bool Unit::decay(u32 tick, lua_State* L) {
    if (tick <= last_work_tick_ + 1) return true;
    f32 time = 0;
    read_blueprint_number(L, blueprint_id(), "Economy", "BuildTime", time);
    const f32 most = std::max({static_cast<f32>(own_build_cost_energy_),
                               static_cast<f32>(own_build_cost_mass_), time});
    if (most <= 0) return true;
    const f32 lost = 0.1f / most;
    set_fraction_complete(std::max(0.0f, fraction_complete() - lost));
    adjust_health(-max_health() * lost, L);
    if (health() <= 0) {
        spdlog::info("decayed: #{} '{}' of army {}", entity_id(), blueprint_id(), army());
        call_script(L, *this, "OnDecayed");
    }
    return !destroyed();
}

bool Unit::progress_build(f64 dt, EntityRegistry& registry, lua_State* L,
                          map::PathfindingGrid* grid, f32 efficiency) {
    auto* target = registry.find(task_.target);
    if (!target || target->destroyed() || target->is_killed()) { // 0x005fc100
        finish_build(registry, L, false, grid);
        return false;
    }

    // Somebody else has done the last bit already.
    if (target->fraction_complete() >= 1.0f) {
        finish_build(registry, L, true, grid);
        return false;
    }

    // At a rate of 0 it gets no further, and that is all (exe 0x005fc9fc): FAF holds an
    // upgrade that is given away like that for three ticks.
    if (build_time_ <= 0) {
        finish_build(registry, L, false, grid);
        return false;
    }

    if (paused_) return true;
    // A paused builder does no work: the scripts pause by setting its consumption to nothing.
    // The order stays, for the work goes on later. Without a script there is nothing that could
    // switch it on.
    if (lua_table_ref() >= 0 && !economy_.consumption_active) return true;

    const f32 work = build_rate_ / static_cast<f32>(build_time_) *
                     static_cast<f32>(dt) * efficiency;
    if (!static_cast<Unit*>(target)->take_work(work, L)) {
        finish_build(registry, L, false, grid);
        return false;
    }
    work_progress_ = target->fraction_complete();

    if (work_progress_ >= 1.0f) {
        finish_build(registry, L, true, grid);
        return false; // command done
    }
    return true; // still building
}

void Unit::complete_build_target(u32 target_id, EntityRegistry& registry,
                                 lua_State* L, map::PathfindingGrid* grid) {
    auto* target = registry.find(target_id);
    // Only once, whoever does the last bit (exe 0x006b0af0). The builder then ends its own task
    // and has nothing to complete.
    if (target && target->is_unit() &&
        !static_cast<Unit*>(target)->is_being_built())
        return;
    if (target && target->is_unit()) {
        build_order_fate().completed++;
        build_order_fate(army()).completed++;
        auto* target_unit = static_cast<Unit*>(target);
        target_unit->set_is_being_built(false);
        target_unit->set_fraction_complete(1.0f);

        spdlog::debug("finish_build: entity #{} completed building target #{}",
                     entity_id(), target_id);

        // Units_Built counts for whom it is, not for the one who did the last bit.
        lua_pushstring(L, "osc_sim_state");
        lua_rawget(L, LUA_REGISTRYINDEX);
        auto* sim_for_stat = static_cast<sim::SimState*>(lua_touserdata(L, -1));
        lua_pop(L, 1);
        if (sim_for_stat) {
            if (auto* owner = sim_for_stat->get_army(target_unit->army()))
                owner->add_stat("Units_Built", 1.0);
        }

        // Call target:OnStopBeingBuilt(builder, layer). The builder is its creator, who
        // began it, whoever finishes it, and nil when that one is gone (exe 0x006b0b52,
        // FAF 0x006aa0c2: unit+0x4b8). FAF's script works on the health of whom it is given.
        if (target->lua_table_ref() >= 0) {
            const auto* maker = registry.find(target_unit->creator_id());
            lua_rawgeti(L, LUA_REGISTRYINDEX, target->lua_table_ref());
            int target_tbl = lua_gettop(L);
            lua_pushstring(L, "OnStopBeingBuilt");
            lua_gettable(L, target_tbl);
            if (lua_isfunction(L, -1)) {
                lua_pushvalue(L, target_tbl); // self
                if (maker && !maker->destroyed() && maker->lua_table_ref() >= 0) {
                    lua_rawgeti(L, LUA_REGISTRYINDEX, maker->lua_table_ref());
                } else {
                    lua_pushnil(L);
                }
                lua_pushstring(L, target_unit->layer().c_str());
                if (lua_pcall(L, 3, 0, 0) != 0) {
                    spdlog::warn("OnStopBeingBuilt error: {}",
                                 lua_tostring(L, -1));
                    lua_pop(L, 1);
                }
            } else {
                lua_pop(L, 1);
            }
            lua_pop(L, 1); // target_tbl
        }
    }

    target = registry.find(target_id);

    // Counted after OnStopBeingBuilt, as in retail (Moho 0x1028970d).
    if (target && !target->destroyed() && target->is_unit()) {
        lua_pushstring(L, "osc_sim_state");
        lua_rawget(L, LUA_REGISTRYINDEX);
        auto* sim_for_stat = static_cast<sim::SimState*>(lua_touserdata(L, -1));
        lua_pop(L, 1);
        if (sim_for_stat) {
            auto* tu = static_cast<Unit*>(target);
            // For the army of the product, not the builder's.
            if (auto* target_brain = sim_for_stat->get_army(tu->army()))
                target_brain->on_unit_materialized(*tu);
        }
    }

    target = registry.find(target_id);
    if (target && !target->destroyed() && target->is_unit()) {
        static_cast<Unit*>(target)->fire_adjacency_callbacks(registry, L);
    }

    // A finished unit joins the army's pool; the AI's managers take it from there.
    target = registry.find(target_id);
    if (target && !target->destroyed() && target->is_unit()) {
        auto* completed = static_cast<Unit*>(target);
        lua_pushstring(L, "osc_sim_state");
        lua_rawget(L, LUA_REGISTRYINDEX);
        auto* sim = static_cast<SimState*>(lua_touserdata(L, -1));
        lua_pop(L, 1);
        if (sim) {
            auto* brain = sim->get_army(completed->army());
            if (brain) {
                auto* pool = brain->find_platoon_by_name("ArmyPool");
                if (pool && !pool->has_unit(target_id)) {
                    pool->add_unit(target_id);
                }
            }
        }
    }

}

void Unit::finish_build(EntityRegistry& registry, lua_State* L, bool success,
                        map::PathfindingGrid* grid) {
    // A script that clears the queue from inside these calls does not break off a build that
    // has just been done.
    task_.ending = true;
    const u32 target_id = task_.target;
    if (task_.type == CommandType::Upgrade) { // before any script hears (0x005ff014)
        set_unit_state("Upgrading", false);
        set_unit_state("NoCost", false);
        if (auto* e = success ? registry.find(target_id) : nullptr; e && e->is_unit())
            static_cast<Unit*>(e)->set_unit_state("BeingUpgraded", false);
    }
    if (success && target_id != 0) {
        complete_build_target(target_id, registry, L, grid);
        disengage(L, registry);
        if (auto* done = registry.find(target_id); done && done->is_unit())
            static_cast<Unit*>(done)->set_unit_state("BeingUpgraded", false);
    } else if (target_id != 0) {
        spdlog::debug("finish_build: entity #{} failed/cancelled build of target #{}",
                      entity_id(), target_id);
        // Both are owed, and the order depends on the task. An engineer's stops first and has
        // failed second, and what it began stays (0x005fd674). A factory's (0x00600b63) and an
        // upgrade's (0x005ff0ce) have failed first, because FactoryUnit has to know that before
        // OnStopBuild. Those two tell the product as well, which destroys it; an upgrade the
        // engine destroys itself (0x005ff0bb).
        const auto failed = [&] {
            if (!is_killed() && !destroy_begun()) dispatch_on_failed_to_build(L);
        };
        if (task_.type == CommandType::BuildMobile) {
            disengage(L, registry);
            failed();
        } else {
            failed();
            const auto product = [&]() -> Unit* {
                auto* e = registry.find(target_id);
                return e && e->is_unit() && !e->destroyed() ? static_cast<Unit*>(e) : nullptr;
            };
            if (Unit* unit = product(); unit && !is_killed() && !destroy_begun())
                unit->call_lua_method(L, "OnFailedToBeBuilt");
            disengage(L, registry);
            if (Unit* unit = product(); unit && task_.type == CommandType::Upgrade)
                retire_through_lua(L, *unit, registry);
        }
    }

    // A script may have destroyed the builder.
    if (destroyed()) return;

    if (success) hand_over_factory_orders(registry);

    // UnitBeingBuilt in the table is left alone: the factory's script still reads it after
    // OnStopBuild.
    clear_task();
}

// The product gets the factory's orders, each behind the other (exe 0x00600fcf). After
// OnStopBuild, because the script's roll-off is issued there: vanilla's appends its move, and
// FAF's clears the queue first. A factory that can move hands nothing over (Moho 0x101e5b8a).
// What it took from the list of another gets the other's orders (0x101e5bb4).
void Unit::hand_over_factory_orders(EntityRegistry& registry) {
    const auto* other = task_.order == factory_help_.guard ? registry.find(factory_help_.of) : nullptr;
    const auto& orders = other && !other->destroyed() && other->is_unit()
                             ? static_cast<const Unit*>(other)->factory_orders_ : factory_orders_;
    if (orders.empty() || is_mobile()) return;
    // A script may have destroyed it.
    auto* product = registry.find(task_.target);
    if (!product || product->destroyed() || !product->is_unit()) return;
    auto* unit = static_cast<Unit*>(product);
    if (!unit->is_mobile()) return;
    for (const auto& order : orders) {
        // To be carried off is not for what flies or swims (exe 0x00600eea).
        if (order.type == CommandType::TransportLoad &&
            (unit->has_category("AIR") || unit->has_category("NAVAL")))
            continue;
        unit->push_command(order, /*clear_existing=*/false);
    }
    spdlog::debug("rally: factory #{} gives new unit #{} its {} order(s)",
                  entity_id(), unit->entity_id(), orders.size());
}

/// What a building leaves to the one it became (exe 0x006d3a14): its orders but for the upgrade
/// itself, those for its products, its place in its platoon, the repeat switch, its share of
/// health, and those who guard it, of any army.
void Unit::hand_over_to(Unit& next, SimState& sim, lua_State* L) {
    const auto orders = command_queue_;
    for (const auto& order : orders)
        if (order.type != CommandType::Upgrade || order.blueprint_id != next.blueprint_id())
            next.push_command(order, /*clear_existing=*/false);
    next.factory_orders_ = factory_orders_;

    if (auto* brain = sim.get_army(army())) {
        for (size_t i = 0; i < brain->platoon_count(); ++i) {
            auto* platoon = brain->platoon_at(i);
            if (!platoon || platoon->destroyed() || !platoon->has_unit(entity_id())) continue;
            const std::string squad = platoon->get_unit_squad(entity_id());
            platoon->remove_unit(entity_id());
            brain->move_unit_to_platoon(platoon, next.entity_id());
            if (!squad.empty()) platoon->set_unit_squad(next.entity_id(), squad);
            break;
        }
    }

    next.switch_repeat_build_queue(repeat_build_queue_, L);
    if (max_health() > 0) next.set_health(next.max_health() * health() / max_health(), L);

    auto& registry = sim.entity_registry();
    for (size_t side = 0; side < sim.army_count(); ++side) { // allies guard it too
        for (u32 id : registry.ordered_unit_ids(static_cast<i32>(side))) {
            auto* e = registry.find(id);
            if (!e || e->destroyed()) continue;
            auto& queue = static_cast<Unit*>(e)->command_queue_;
            if (queue.empty() || queue.front().type != CommandType::Guard ||
                queue.front().target_id != entity_id())
                continue;
            queue.front().target_id = next.entity_id();
            // An ally's click was at its army's blip, and there is one of the new one.
            if (queue.front().blip != 0) queue.front().blip = next.entity_id();
        }
    }
}

/// builder:OnStopBuild(target, order) (0x00603200): the order is the one that
/// OnStartBuild named.
void Unit::dispatch_on_stop_build(lua_State* L, Entity* target) {
    if (!L || lua_table_ref() < 0) return;
    if (!target || target->lua_table_ref() < 0) return;
    count_build_callback_dispatch(L, &SimState::BuildCallbackCounts::on_stop_build);
    lua_rawgeti(L, LUA_REGISTRYINDEX, lua_table_ref());
    const int builder_tbl = lua_gettop(L);
    lua_pushstring(L, "OnStopBuild");
    lua_gettable(L, builder_tbl);
    if (lua_isfunction(L, -1)) {
        lua_pushvalue(L, builder_tbl);
        lua_rawgeti(L, LUA_REGISTRYINDEX, target->lua_table_ref());
        lua_pushstring(L, task_.build_order);
        if (lua_pcall(L, 3, 0, 0) != 0) {
            spdlog::warn("OnStopBuild error: {}", lua_tostring(L, -1));
            lua_pop(L, 1);
        }
    } else {
        lua_pop(L, 1);
    }
    lua_pop(L, 1);
}

void Unit::begin_assist(Entity& target, f64 time, f64 mass, f64 energy, lua_State* L,
                        EntityRegistry& registry) {
    begin_task(Work::Assist, target.entity_id(), L, registry);
    build_time_ = time;
    build_cost_mass_ = mass;
    build_cost_energy_ = energy;
    work_progress_ = target.fraction_complete();
    // It does not wait for its arm, unlike who begins a new one (exe 0x005fe506).
    prepare_arm(L, middle_of(target));
    if (task_.target != target.entity_id()) return; // the script took the order away
    // What it costs is up to the script.
    engage(L, target, "MobileBuild");
}

bool Unit::progress_build_assist(f64 dt, EntityRegistry& registry,
                                  lua_State* L, f32 efficiency) {
    auto* target = registry.find(build_target_id());
    if (!target || target->destroyed() || target->is_killed())
        return false;

    if (build_time_ <= 0) // at a rate of 0 it gets no further, and that is all
        return false;

    if (target->fraction_complete() >= 1.0f)
        return false;
    if (paused_) return true;

    // Paused, as in progress_build.
    if (lua_table_ref() >= 0 && !economy_.consumption_active) return true;

    const f32 work = build_rate_ / static_cast<f32>(build_time_) *
                     static_cast<f32>(dt) * efficiency;
    if (!static_cast<Unit*>(target)->take_work(work, L)) return false;
    work_progress_ = target->fraction_complete();

    return work_progress_ < 1.0f;
}

// Missiles (retail's CAiSiloBuildImpl).

namespace {

/// unit:OnSiloBuildStart(weapon) and unit:OnSiloBuildEnd(weapon). The argument is the weapon.
void dispatch_silo_build_callback(lua_State* L, int unit_ref, const char* name,
                                  int weapon_ref) {
    if (!L || unit_ref < 0 || weapon_ref < 0) return;
    lua_rawgeti(L, LUA_REGISTRYINDEX, unit_ref);
    const int tbl = lua_gettop(L);
    if (!lua_istable(L, tbl)) { lua_pop(L, 1); return; }
    lua_pushstring(L, name);
    lua_gettable(L, tbl);
    if (lua_isfunction(L, -1)) {
        lua_pushvalue(L, tbl);                            // self
        lua_rawgeti(L, LUA_REGISTRYINDEX, weapon_ref);    // weapon
        if (lua_pcall(L, 2, 0, 0) != 0) {
            spdlog::warn("{} error: {}", name, lua_tostring(L, -1));
            lua_pop(L, 1);
        }
    } else {
        lua_pop(L, 1);
    }
    lua_pop(L, 1); // tbl
}

} // namespace

void Unit::begin_silo_build(lua_State* L, i32 weapon_index) {
    // The same weapon again is no second start.
    if (silo_build_dispatch_.engaged &&
        silo_build_dispatch_.weapon_index == weapon_index)
        return;
    // Another weapon ends the old one first.
    if (silo_build_dispatch_.engaged) end_silo_build(L);

    Weapon* w = weapon_index >= 0 ? get_weapon(weapon_index) : nullptr;
    // Nobody hears of a unit that is gone, and without a script nothing is owed.
    if (destroyed() || lua_table_ref() < 0 || !w || w->lua_table_ref < 0) return;

    silo_build_dispatch_.weapon_index = weapon_index;
    silo_build_dispatch_.engaged = true;
    set_unit_state("SiloBuildingAmmo", true); // (DLL 0x101bcc91)
    dispatch_silo_build_callback(L, lua_table_ref(), "OnSiloBuildStart",
                                 w->lua_table_ref);
}

void Unit::end_silo_build(lua_State* L) {
    if (!silo_build_dispatch_.engaged) return;
    set_unit_state("SiloBuildingAmmo", false);

    // A dead unit tells nobody.
    if (destroyed()) {
        silo_build_dispatch_ = {};
        return;
    }

    Weapon* w = get_weapon(silo_build_dispatch_.weapon_index);
    if (w && w->lua_table_ref >= 0)
        dispatch_silo_build_callback(L, lua_table_ref(), "OnSiloBuildEnd",
                                     w->lua_table_ref);
    silo_build_dispatch_ = {};
}

i32 Unit::nuke_silo_max() const {
    i32 max = 0;
    for (const auto& w : weapons_)
        if (w->counted_projectile && w->nuke_weapon)
            max = std::max(max, w->max_projectile_storage);
    return max;
}

i32 Unit::tactical_silo_max() const {
    i32 max = 0;
    for (const auto& w : weapons_)
        if (w->counted_projectile && !w->nuke_weapon)
            max = std::max(max, w->max_projectile_storage);
    return max;
}

int Unit::silo_builds(bool nuke) const {
    return static_cast<int>(std::count(silo_builds_.begin(), silo_builds_.end(), nuke));
}

// CAiSiloBuildImpl::SiloAddBuild (exe 0x005d5a90): one missile more to build,
// unless the magazine has no room for it beside those already ordered, or its weapon is
// switched off (0x005d5aa2): a commander that has not bought its launcher.
bool Unit::add_silo_build(bool nuke, lua_State* L) {
    const i32 have = nuke ? nuke_silo_ammo() : tactical_silo_ammo();
    const i32 cap = nuke ? nuke_silo_max() : tactical_silo_max();
    const i32 wi = find_silo_weapon(*this, nuke);
    const Weapon* w = wi >= 0 ? get_weapon(wi) : nullptr;
    f64 build_time = 0, cost_mass = 0, cost_energy = 0;
    if (!w || !read_build_params_from_blueprint(L, w->projectile_bp_id, &build_time,
                                                &cost_mass, &cost_energy)) {
        spdlog::debug("[silo-build] {} has no {} missile it can build", blueprint_id(),
                      nuke ? "nuclear" : "tactical");
        return false;
    }
    if (!w->enabled || have + silo_builds(nuke) >= cap) return false;
    silo_builds_.push_back(nuke);
    return true;
}

/// The first missile of the list is begun (exe 0x005d5d8d): so many blocks, each at its
/// part of the price, and a request of the silo's own for one block at its army's economy.
/// False if it cannot be built.
bool Unit::begin_missile(bool nuke, lua_State* L) {
    const i32 wi = find_silo_weapon(*this, nuke);
    const Weapon* w = wi >= 0 ? get_weapon(wi) : nullptr;
    f64 build_time = 0, mass = 0, energy = 0;
    if (!w || !read_build_params_from_blueprint(L, w->projectile_bp_id, &build_time, &mass, &energy) ||
        build_time <= 0) {
        spdlog::warn("[silo-build] {} has no {} missile it can build", blueprint_id(),
                     nuke ? "nuclear" : "tactical");
        return false;
    }
    const f64 rate = std::max(0.1, ask_script_number(L, *this, "GetEconomyBuildRate", build_rate_));
    energy *= ask_script_number(L, *this, "GetEnergyBuildAdjMod", 1);
    mass *= ask_script_number(L, *this, "GetMassBuildAdjMod", 1);
    auto& missile = silo_build_impl_;
    missile.segments = static_cast<f32>(build_time * 10 / rate);
    // The blocks that are there already stay: FAF gives them for a missile that somebody
    // else began (GiveNukeSiloAmmo with a third argument). So does what is in the bank.
    // What the last request was still granted goes with it.
    missile.request = ResourceRequest{rounded({energy / missile.segments, mass / missile.segments}), {}};
    missile.step = SiloBuildImpl::Step::Build;
    spdlog::info("Missile begun: entity #{} ({}), {:.0f} blocks, CostMass={:.0f} CostEnergy={:.0f}",
                 entity_id(), blueprint_id(), missile.segments, mass, energy);
    begin_silo_build(L, wi);
    return true;
}

/// How many blocks can be had for `means`, by the thing there is less of.
static f32 blocks_for(const GrantPair& means, const GrantPair& block) {
    const auto of = [&](int r) { return block[r] > 0 ? means[r] / block[r] : 1.0f; };
    return std::min(of(0), of(1));
}

/// The silo takes what its request was granted: a block when it has been paid for in
/// full, one a tick (exe 0x005d5efa); in FAF whatever there is, and that part of a block.
void Unit::take_missile_grant() {
    auto& missile = silo_build_impl_;
    auto& [block, credit] = *missile.request;
    if (faf_fractional_silo_progress()) {
        missile.cur_segments += blocks_for(credit, block);
        set_work_progress(missile.cur_segments / missile.segments);
    } else {
        if (!missile.request->funded()) return;
        set_work_progress(missile.cur_segments / missile.segments); // without this one
        missile.cur_segments += 1;
    }
    for (int r = 0; r < 2; ++r) economy_.silo_spent[r] += std::exchange(credit[r], 0.0f);
    if (missile.cur_segments >= missile.segments) missile.step = SiloBuildImpl::Step::Done;
}

/// CAiSiloBuildImpl::SiloAssistWithResource (exe 0x005d5b00; FAF's own is at 0x012916f7):
/// what somebody who helps brings goes into a bank, and blocks are bought out of that.
void Unit::fund_silo(f64 energy, f64 mass) {
    auto& missile = silo_build_impl_;
    if (missile.step < SiloBuildImpl::Step::Build) return;
    const GrantPair block = missile.request->desired;
    if (block[0] <= 0 && block[1] <= 0) return;
    missile.bank[0] += static_cast<f32>(energy);
    missile.bank[1] += static_cast<f32>(mass);
    const auto buy = [&](f32 blocks) {
        for (int r = 0; r < 2; ++r) {
            missile.bank[r] = std::max(0.0f, missile.bank[r] - block[r] * blocks);
            economy_.silo_spent[r] += block[r] * blocks;
        }
    };
    if (faf_fractional_silo_progress()) {
        const f32 part = std::min(blocks_for(missile.bank, block),
                                  std::max(0.0f, missile.segments - missile.cur_segments));
        buy(part);
        missile.cur_segments += part;
        set_work_progress(missile.cur_segments / missile.segments);
    } else {
        for (; missile.bank[0] >= block[0] && missile.bank[1] >= block[1]; missile.cur_segments += 1) {
            buy(1);
            set_work_progress(missile.cur_segments / missile.segments);
        }
    }
    if (missile.cur_segments >= missile.segments) missile.step = SiloBuildImpl::Step::Done;
}

/// The missile is ready (exe 0x005d5fad). The request stays as it is until another
/// missile replaces it, so the army pays for one block more that nobody uses.
void Unit::finish_missile(lua_State* L) {
    const bool nuke = !silo_builds_.empty() && silo_builds_.front();
    const Weapon* w = get_weapon(silo_build_dispatch_.weapon_index);
    const int weapon = w ? w->lua_table_ref : -1;
    set_work_progress(0.0f);
    end_silo_build(L);
    // Of a tactical one as well.
    if (!destroyed()) dispatch_silo_build_callback(L, lua_table_ref(), "OnNukeArmed", weapon);
    if (nuke) give_nuke_silo_ammo(1);
    else give_tactical_silo_ammo(1);
    spdlog::info("Missile ready: entity #{} ({}) has {} nuclear and {} tactical", entity_id(),
                 blueprint_id(), nuke_silo_ammo(), tactical_silo_ammo());
    if (!silo_builds_.empty()) silo_builds_.erase(silo_builds_.begin());
    silo_build_impl_.cur_segments = 0;
    silo_build_impl_.step = SiloBuildImpl::Step::Idle;
}

// CAiSiloBuildImpl::SiloTick (exe 0x005d5cb0), one step a tick. The missiles to build
// are the silo's own list, not orders of the unit: it runs beside those, whatever
// they are, and not while the unit is paused or unfinished. With nothing to
// build and auto mode on it adds a tactical missile, or a nuclear one if that
// magazine is missing or full.
void Unit::tick_silo(const SimContext& ctx) {
    if (paused_ || is_being_built_ || is_killed()) return;
    using Step = SiloBuildImpl::Step;
    auto& missile = silo_build_impl_;
    switch (missile.step) {
    case Step::Idle:
        if (!silo_builds_.empty()) missile.step = Step::Begin;
        else if (auto_mode_ && !(tactical_silo_ammo() < tactical_silo_max() && add_silo_build(false, ctx.L)) &&
                 nuke_silo_ammo() < nuke_silo_max())
            add_silo_build(true, ctx.L);
        break;
    case Step::Begin:
        if (begin_missile(silo_builds_.front(), ctx.L)) break;
        silo_builds_.erase(silo_builds_.begin());
        missile.step = Step::Idle;
        break;
    case Step::Build: take_missile_grant(); break;
    case Step::Done: finish_missile(ctx.L); break;
    }
}

void Unit::stop_silo_build(lua_State* L) {
    // Every missile that was to be built, the one begun, and auto mode with it. The
    // original tells no script (exe 0x005d5c00 to 0x005d5ca7): OnSiloBuildEnd is for a
    // missile that is ready, and the Yolona Oss shows one from then on.
    if (auto_mode_) switch_auto_mode(false, L);
    silo_build_impl_.cur_segments = 0;
    if (silo_builds_.empty()) return;
    request_ui_refresh();
    silo_builds_.clear();
    silo_build_impl_.step = SiloBuildImpl::Step::Idle;
    set_unit_state("SiloBuildingAmmo", false);
    silo_build_dispatch_ = {};
    set_work_progress(0.0f);
}

/// One tick of a reclaim, from the walk to the end (exe 0x00625ad0): of an order,
/// or of what a guard or a patrol found to do. False when it is over.
bool Unit::reclaim(u32 target_id, SimContext& ctx) {
    lua_State* L = ctx.L;
    const u64 order = command_queue_.front().queue_serial;
    // First the unit it was sent to, and then what that leaves behind.
    const bool at_work = is_reclaiming();
    if (at_work) target_id = task_.target;
    auto* target = target_id != 0 ? ctx.registry.find(target_id) : nullptr;
    if (!target || !may_reclaim(*target)) return false;

    // The walk is decided once, and it also steps off what it stands on (exe 0x00625eb2). A
    // unit that gets away while it is being reclaimed is let go.
    const auto out_of_reach = [&] {
        return work_gap(L, *this, target->position(), footprint_side(L, *target)) >
               max_build_distance(L, *this);
    };
    if (!at_work && !work_walk_decided(order, target_id)) {
        std::optional<Vector3> to;
        if (can_walk(*this) &&
            (out_of_reach() || work_gap(L, *this, target->position(), 0) + footprint_side(L, *this) < 1))
            to = beside(*this, target->position(),
                        skirt_rect(L, target->blueprint_id(), target->position(), true), 0, ctx);
        begin_work_walk(order, target_id, to, ctx);
    }
    if (!at_work && walking_to_work()) return true;
    if ((!at_work || target->is_unit()) && out_of_reach()) return false;

    if (!at_work) begin_task(Work::Reclaim, target_id, L, ctx.registry, ctx.pathfinding_grid);
    return progress_reclaim(ctx, L);
}

/// What somebody is building at the moment cannot be reclaimed, nor what flies
/// (exe 0x00625bba, 0x00625c65). And only what is RECLAIMABLE, unit or prop, but for a
/// unit that is not finished: the task asks that itself (0x00625df0, 0x00625df9; FAF
/// 0x0061f329). No commander is.
bool Unit::may_reclaim(const Entity& target) const {
    if (target.destroyed() || !target.reclaimable() || &target == this) return false;
    if (!target.is_unit()) return target.has_category("RECLAIMABLE");
    const auto& unit = static_cast<const Unit&>(target);
    if (unit.is_killed()) return false;
    return unit.is_being_built() ? !unit.has_unit_state("NoReclaim")
                                 : unit.layer() != "Air" && unit.has_category("RECLAIMABLE");
}

/// One tick of CUnitReclaimTask (exe 0x00625ad0) for a unit that is in its place.
/// False when it is over. The scripts say what the target is worth and how long
/// it takes. A finished unit is taken apart first, which brings in nothing: the
/// value is in the wreck. Everything else shrinks at a fixed rate, and the army
/// gets the part of the value that really went, so that several reclaimers get
/// all of it between them, whoever was first.
bool Unit::progress_reclaim(SimContext& ctx, lua_State* L) {
    using Step = ReclaimWork::Step;
    EntityRegistry& registry = ctx.registry;
    Entity* target = registry.find(task_.target);
    if (!target || !may_reclaim(*target)) return false;
    auto* unit = target->is_unit() ? static_cast<Unit*>(target) : nullptr;
    switch (reclaim_.step) {
    case Step::Begin:
        prepare_arm(L, target->position());
        if (!is_reclaiming()) return true; // the script took the order away
        reclaim_.step = Step::TakeApart;
        call_lua_method_with_entity(L, "OnStartReclaim", target);
        return true;

    case Step::TakeApart: {
        if (!unit || unit->is_being_built()) {
            reclaim_.step = Step::Price;
            return true;
        }
        WorkCosts costs;
        if (!ask_costs(L, "GetReclaimCosts", *target, costs)) return false;
        unit->set_unit_state("BeingReclaimed", true);
        focus_entity_id_ = unit->entity_id(); // (0x006262dd; of a wreck only FAF's scripts say so)
        call_lua_method(L, "OnAssignedFocusEntity");
        const f32 ticks = std::max(1.0f, static_cast<f32>(costs.seconds) * 10.0f);
        const f32 damage = unit->max_health() / ticks + std::max(0.0f, unit->regen_rate()) * 0.1f;
        if (unit->health() > damage) {
            unit->adjust_health(-damage, L);
            return true;
        }
        // Somebody who only helps leaves the end to whoever it helps.
        if (helps(task_.type)) return true;
        // Retail's Destroy is carried out at the end of the tick, so there the
        // script can say OnReclaimed, which destroys the unit, before it makes
        // the wreck. Ours is carried out at once, so the wreck comes first.
        const u32 wreck = leave_wreckage(L, *unit);
        call_script(L, *unit, "OnReclaimed", this);
        retire_through_lua(L, *unit, registry);
        task_.target = focus_entity_id_ = wreck; // (0x006264ea)
        if (wreck) call_lua_method(L, "OnAssignedFocusEntity");
        reclaim_.step = Step::Price;
        return true;
    }

    case Step::Price: {
        WorkCosts costs;
        if (!ask_costs(L, "GetReclaimCosts", *target, costs)) return false;
        if (costs.energy < 0 || costs.mass < 0) {
            spdlog::warn("{}: its price for being reclaimed is negative", target->blueprint_id());
            return false;
        }
        reclaim_.rate = 1.0f / std::max(1.0f, static_cast<f32>(costs.seconds) * 10.0f);
        reclaim_.energy = costs.energy;
        reclaim_.mass = costs.mass;
        reclaim_.step = Step::Take;
        if (unit) unit->set_unit_state("BeingReclaimed", true);
        // What has been shot at is worth less.
        if (target->max_health() > 0)
            target->set_fraction_complete(std::min(target->fraction_complete(),
                                                   target->health() / target->max_health()));
        spdlog::debug("Reclaim start: entity #{} reclaiming #{} (mass={:.0f}, energy={:.0f}, "
                     "time={:.1f}s)", entity_id(), task_.target, costs.mass, costs.energy,
                     costs.seconds);
        return true;
    }

    case Step::Take:
        break;
    }

    if (paused_ && faf_pause_stops_reclaim()) return true;
    const f32 before = target->fraction_complete();
    const f32 after = std::max(0.0f, before - reclaim_.rate);
    target->set_fraction_complete(after);
    const f64 part = static_cast<f64>(before - after);
    economy_.reclaim_energy = part * reclaim_.energy / SimState::SECONDS_PER_TICK;
    economy_.reclaim_mass = part * reclaim_.mass / SimState::SECONDS_PER_TICK;
    // The army's account of it goes up here (exe 0x00626b14), and its income on its next turn.
    if (auto* brain = ctx.sim ? ctx.sim->get_army(army()) : nullptr) {
        brain->economy().energy.reclaimed += part * reclaim_.energy;
        brain->economy().mass.reclaimed += part * reclaim_.mass;
    }
    work_progress_ = 1.0f - after;
    if (unit) {
        unit->adjust_health(std::min(0.0f, unit->max_health() * after - unit->health()), L);
        // An unfinished building with nothing left of it has decayed (0x006afb5e).
        if (after <= 0 && !unit->destroyed()) {
            call_script(L, *unit, "OnDecayed");
            retire_through_lua(L, *unit, registry);
        }
    } else {
        // (0x00700ccd)
        call_script(L, *target, "BeingReclaimed");
        if (after <= 0) {
            spdlog::debug("Reclaim complete: entity #{} finished reclaiming #{}", entity_id(),
                         task_.target);
            call_script(L, *target, "OnReclaimed");
            retire_through_lua(L, *target, registry);
        }
    }
    // The next tick finds out that it is gone, as in retail: OnStopReclaim then has nothing to
    // name.
    return true;
}

/// What it gives up is worth SacrificeMassMult and SacrificeEnergyMult of what it
/// cost itself, and that is the scarcer of the two in the target's own price
/// (exe 0x00601c50, from +0x1ee on; FAF's Unit.lua states the same).
void Unit::sacrifice_to(Unit& target, EntityRegistry& registry, lua_State* L,
                        map::PathfindingGrid* grid) {
    f64 mass = 0, energy = 0;
    read_build_params_from_blueprint(L, blueprint_id(), nullptr, &mass, &energy);
    f32 mass_mult = 0, energy_mult = 0;
    read_blueprint_number(L, blueprint_id(), "Economy", "SacrificeMassMult", mass_mult);
    read_blueprint_number(L, blueprint_id(), "Economy", "SacrificeEnergyMult", energy_mult);
    const auto part = [&](f64 cost_mass, f64 cost_energy) {
        return static_cast<f32>(std::min(cost_mass > 0 ? mass * mass_mult / cost_mass : 0.5,
                                         cost_energy > 0 ? energy * energy_mult / cost_energy : 0.5));
    };
    if (target.is_enhancing()) {
        const auto number = [&](const char* key) { return script_number(L, target, key); };
        set_script_number(L, target, "WorkProgress",
                          std::min(1.0, number("WorkProgress") +
                                            part(number("WorkItemBuildCostMass"),
                                                 number("WorkItemBuildCostEnergy"))));
        return;
    }
    f64 cost_mass = 0, cost_energy = 0;
    read_build_params_from_blueprint(L, target.blueprint_id(), nullptr, &cost_mass, &cost_energy);
    const f32 work = part(cost_mass, cost_energy);
    target.worked_on(registry.current_tick());
    if (!target.take_work(work, L)) return;
    if (target.is_being_built() && target.fraction_complete() >= 1.0f)
        complete_build_target(target.entity_id(), registry, L, grid);
}

/// One tick of CUnitRepairTask, from the walk to the end (exe 0x005ffe40): of an
/// order, or for a guard or a patrol. It repairs, goes on with what nobody has
/// finished, and helps: with the upgrade of a commander and with the missile of
/// a silo. False when it is over.
bool Unit::repair(u32 target_id, f64 dt, f32 efficiency, SimContext& ctx) {
    lua_State* L = ctx.L;
    auto& registry = ctx.registry;
    const u64 order = command_queue_.front().queue_serial;
    const bool under_way = task_.work == Work::Repair;
    if (under_way) target_id = task_.target;
    auto* found = target_id != 0 && target_id != entity_id() ? registry.find(target_id) : nullptr;
    if (!found || found->destroyed() || found->is_killed() || !found->is_unit()) return false;
    auto* target = static_cast<Unit*>(found);
    // It lets go of what has moved, and of an aircraft in the air (exe 0x005fff1f). The scripts
    // send their beams to where the target was when the work began.
    if (target->is_air_unit() && !target->is_being_built() ? target->layer() == "Air"
                                                           : target->has_moved())
        return false;
    // A helper goes to what a building is becoming (0x0060010f).
    if (helps(command_queue_.front().type) && !under_way &&
        target->has_unit_state("Upgrading") && target->is_building())
        return repair(target->build_target_id(), dt, efficiency, ctx);
    if (!needs_work(*target, registry, L)) return false;

    if (!under_way || task_.engaged)
        if (const auto there = walk_up(*target, ctx)) return *there;
    if (!task_.engaged) {
        const auto called_off = [&] {
            return command_queue_.empty() || command_queue_.front().queue_serial != order ||
                   task_.work != Work::Repair;
        };
        if (!under_way) {
            begin_task(Work::Repair, target->entity_id(), L, registry, ctx.pathfinding_grid);
            prepare_arm(L, middle_of(*target));
            if (called_off()) return true;
        }
        // It begins when its arm points there, and not while it is paused (0x00600604,
        // 0x00600623).
        if (!builder_ready_ || paused_) return true;
        UnitCommand work;
        work.type = CommandType::Repair;
        work.target_id = target->entity_id();
        if (!start_repair(work, registry, L)) return false;
        if (called_off()) return true;
    }
    return progress_repair(dt, registry, L, efficiency, ctx.pathfinding_grid);
}

/// A tick of the walk to a unit there is something to do for. Nothing when this
/// one may work; otherwise whether it is still on its way, or has failed.
std::optional<bool> Unit::walk_up(const Unit& target, const SimContext& ctx) {
    const UnitCommand& order = command_queue_.front();
    const Unit& at = work_place(target, ctx.registry);
    // The walk is decided once (exe 0x00600150). What it works on may then go no farther off
    // than twice its reach (0x0060078e).
    const bool at_work = task_.engaged;
    const auto out_of_reach = [&] {
        return work_gap(ctx.L, *this, at.position(), skirt_side(at)) >
               max_build_distance(ctx.L, *this) * (at_work ? 2 : 1);
    };
    if (!at_work && order.type == CommandType::Guard && is_air_unit()) {
        // The drones of a guard circle over the work, and join in from there.
        if (out_of_reach()) return true;
    } else if (!at_work) {
        if (!work_walk_decided(order.queue_serial, target.entity_id())) {
            std::optional<Vector3> to;
            if (can_walk(*this) && (out_of_reach() || !may_stand_here(*this, ctx)))
                to = beside(*this, at.position(),
                            skirt_rect(ctx.L, at.blueprint_id(), at.position()), 1, ctx);
            begin_work_walk(order.queue_serial, target.entity_id(), to, ctx);
        }
        if (walking_to_work()) return true;
    }
    if (out_of_reach()) return false;
    return std::nullopt;
}

/// Where a unit is worked on: what a factory has on its pad is reached at the
/// factory (exe 0x005fff7b, DLL 0x101e4eb2).
const Unit& Unit::work_place(const Unit& target, const EntityRegistry& registry) const {
    if (!target.is_being_built()) return target;
    const auto* by = registry.find(target.parent_entity_id());
    if (!by && command_queue_.front().type == CommandType::Guard) {
        const auto* guarded = registry.find(command_queue_.front().target_id);
        if (guarded && guarded->is_unit() &&
            static_cast<const Unit*>(guarded)->build_target_id() == target.entity_id())
            by = guarded;
    }
    return by && by->is_unit() && !by->destroyed() && by->has_category("FACTORY")
               ? static_cast<const Unit&>(*by) : target;
}

/// One tick of helping another unit with what it builds, from the walk to the
/// end. It has the same task as the builder, and goes on without it (exe
/// 0x00619680). False when it is over.
bool Unit::assist(u32 target_id, f64 dt, f32 efficiency, SimContext& ctx) {
    lua_State* L = ctx.L;
    auto& registry = ctx.registry;
    auto* found = target_id != 0 ? registry.find(target_id) : nullptr;
    if (!found || found->destroyed() || found->is_killed() || !found->is_unit() ||
        found->fraction_complete() >= 1.0f)
        return false;
    if (const auto there = walk_up(static_cast<Unit&>(*found), ctx)) return *there;
    if (task_.work != Work::Assist) {
        if (paused_) return true;
        // What its own blueprint says; its fields are about what it would build itself.
        f64 time = 0, mass = 0, energy = 0;
        read_build_params_from_blueprint(L, found->blueprint_id(), &time, &mass, &energy);
        // Without a build time the claim would fail and be made again on every tick.
        if (time <= 0) return false;
        const u64 order = command_queue_.front().queue_serial;
        begin_assist(*found, time, mass, energy, L, registry);
        if (command_queue_.empty() || command_queue_.front().queue_serial != order) return true;
    }
    if (progress_build_assist(dt, registry, L, efficiency)) return true;
    const auto* done = registry.find(target_id);
    if (!done || done->destroyed() || done->fraction_complete() < 1.0f ||
        !static_cast<const Unit*>(done)->is_being_built())
        return false;
    // Its builder completes it on its next tick, unless there is none at work.
    const auto units = registry.ordered_unit_ids(army());
    if (std::none_of(units.begin(), units.end(), [&](u32 id) {
            const auto* e = registry.find(id);
            if (!e || !e->is_unit() || e->destroyed() || e->is_killed()) return false;
            const auto& unit = static_cast<const Unit&>(*e);
            return unit.task().work == Work::Build && unit.task().target == target_id &&
                   !unit.is_paused();
        }))
        finish_build(registry, L, true, ctx.pathfinding_grid);
    return false;
}

/// What a guard or somebody on patrol has found to do.
bool Unit::run_errand(f64 dt, f32 efficiency, SimContext& ctx) {
    if (errand_.target == 0) return false;
    bool going = false;
    switch (errand_.type) {
    case CommandType::BuildMobile: going = assist(errand_.target, dt, efficiency, ctx); break;
    case CommandType::Repair:      going = repair(errand_.target, dt, efficiency, ctx); break;
    case CommandType::Reclaim:     going = reclaim(errand_.target, ctx); break;
    case CommandType::Capture:     going = capture(errand_.target, ctx); break;
    case CommandType::Attack: {
        // It does not let itself be lured away: from the unit it guards, or
        // from where it left its patrol (GuardReturnRadius, exe 0x005df5a0).
        f32 leash = 50; // (DLL 0x1010e240)
        read_blueprint_number(ctx.L, blueprint_id(), "AI", "GuardReturnRadius", leash);
        const auto* guarded = command_queue_.front().type == CommandType::Guard
                                  ? ctx.registry.find(command_queue_.front().target_id) : nullptr;
        const Vector3 home = guarded ? guarded->position() : errand_.from;
        const f32 dx = position().x - home.x, dy = position().y - home.y, dz = position().z - home.z;
        const auto* enemy = ctx.registry.find(errand_.target);
        going = enemy && !enemy->destroyed() && !enemy->is_killed() &&
                dx * dx + dy * dy + dz * dz <= leash * leash &&
                attack(errand_.target, {}, nullptr, ctx);
        if (!going) end_air_attack();
        break;
    }
    default: break;
    }
    if (going) return true;
    end_task(ctx.L, ctx.registry, ctx.pathfinding_grid);
    errand_.target = 0;
    work_walk_ = {};
    navigator_.abort_move();
    return false;
}

/// Has the group arrived in which it carries out this order? Nothing if it goes by itself.
std::optional<bool> Unit::group_arrived(const UnitCommand& cmd, const SimContext& ctx) const {
    if (!cmd.in_formation || !cmd.formation || is_air_unit()) return std::nullopt;
    cmd.formation->advance(ctx);
    return cmd.formation->arrived(entity_id());
}

/// The order is over for the whole group (an event of the formation in the original, sent
/// at 0x005a27e9), also for one who is a step short of its place.
void Unit::arrive_with_group() {
    const bool goes_on = command_queue_.size() > 1 &&
                         (command_queue_[1].type == CommandType::Move ||
                          command_queue_[1].type == CommandType::Patrol ||
                          command_queue_[1].type == CommandType::AggressiveMove);
    if (navigator_.is_under_way() && !goes_on) navigator_.abort_move();
}

/// One tick of an order to move. False when it is over: where its own way ends, or for a group
/// when they are all there. Who comes first waits in its place until then (exe 0x00620120).
/// Ours: whose way has ended farther off does not stay on the order. In the original it does,
/// and the others wait for it (0x00620150, 0x00570dd0).
bool Unit::travels_on(const UnitCommand& cmd, const Vector3& to, const SimContext& ctx) {
    const auto group = group_arrived(cmd, ctx);
    if (group && *group) {
        arrive_with_group();
        return false;
    }
    if (in_place_.order == cmd.queue_serial && in_place_.at.x == to.x && in_place_.at.z == to.z)
        return true;
    const bool there = navigator_.arrived() && sent_.order == cmd.queue_serial && sent_.to.x == to.x && sent_.to.z == to.z;
    if (!there) {
        go_to(to, cmd, ctx);
        sent_ = {cmd.queue_serial, to};
        if (go_on()) return true;
    }
    if (group && cmd.formation->near_place(*this, ctx)) {
        in_place_ = {cmd.queue_serial, to};
        return true;
    }
    if (!navigator_.takes(to)) return true;
    if (group) cmd.formation->leave(entity_id());
    return false;
}

/// One tick of a patrol or of an attack-move (exe 0x00622c00). False when it is where it was
/// sent and has nothing left to do there. An enemy comes first, then work, and only a look that
/// finds neither asks whether it has arrived. When something it did is over, it looks again in
/// the same tick, so nothing is left behind at a point. Aircraft do not wait for the look.
/// In formation it goes on when the group has arrived, and does not look first (0x00622c41).
bool Unit::patrols_on(const UnitCommand& cmd, const Vector3& to, f64 dt, f32 efficiency,
                      SimContext& ctx) {
    if (patrol_.to.x != to.x || patrol_.to.z != to.z) {
        patrol_.to = to;
        patrol_.at_end = patrol_.under_way = false;
    }
    const auto group = group_arrived(cmd, ctx);
    if (group && *group && patrol_.order == cmd.queue_serial && patrol_.under_way) {
        arrive_with_group();
        return false;
    }
    bool looked = looks_round(cmd.queue_serial, 7, ctx);
    if (looked) find_patrol_work(cmd, ctx);
    while (errand_.target != 0) {
        if (run_errand(dt, efficiency, ctx) || !is_current_order(cmd)) return true;
        if (looked) break; // nothing came of it, and it goes on till the next look
        errand_.look_again = 0;
        looked = looks_round(cmd.queue_serial, 7, ctx);
        find_patrol_work(cmd, ctx);
    }
    if (!patrol_.at_end) {
        if (!patrol_.under_way || !navigator_.arrived()) {
            if (cmd.type == CommandType::AggressiveMove) end_air_attack();
            go_to(to, cmd, ctx);
            patrol_.under_way = true;
            if (go_on()) return true;
        }
        if (is_air_unit()) return false;
        patrol_.at_end = true;
    }
    if (!looked) return true;
    if (group && cmd.formation->near_place(*this, ctx)) {
        if (!navigator_.ended_short()) patrol_.at_end = false;
        return true;
    }
    if (!navigator_.takes(to)) return true;
    if (group) cmd.formation->leave(entity_id());
    return false;
}

bool Unit::has_move_task() const {
    // Who is sent aside has a goal and no task (0x006353e6).
    // And who has just arrived has it until the orders have their turn again.
    const bool goes = navigator_.is_under_way() || motion_.way == Motion::Way::Travel;
    if (!goes || command_queue_.empty()) return false;
    const auto& order = command_queue_.front();
    // The state goes with the order that made it (Moho 0x10202fa4); the next has not begun.
    if (order.queue_serial != begun_order_) return false;
    const bool errand = errand_.order == order.queue_serial && errand_.target != 0;
    switch (order.type) {
    case CommandType::Attack: return false;
    case CommandType::Guard: if (post_.order == order.queue_serial && post_.walks_up) return true;
        [[fallthrough]];
    case CommandType::Patrol:
    case CommandType::AssistCommander:
    case CommandType::AggressiveMove: return errand && errand_.type != CommandType::Attack;
    default: return true;
    }
}

/// Is it time to look round again?
bool Unit::looks_round(u64 order, u32 every, const SimContext& ctx) {
    if (errand_.order != order) {
        if (errand_.type == CommandType::Attack && errand_.target != 0) end_air_attack();
        errand_ = {};
        errand_.order = order;
    }
    const u32 now = ctx.sim ? ctx.sim->tick_count() : 0;
    if (errand_.target != 0 || now < errand_.look_again) return false;
    errand_.look_again = now + every;
    return true;
}

void Unit::set_out(CommandType type, u32 target) {
    patrol_.at_end = patrol_.under_way = false;
    errand_.type = type;
    errand_.target = target;
    errand_.from = position();
    work_walk_ = {};
}

/// Whoever this one helps, if its first order is to build; else none. The line of guards is
/// followed to the end (exe 0x00619680, 0x0061982a).
const Unit* Unit::leading_builder(const Unit& guarded, const SimContext& ctx) const {
    std::vector<const Unit*> seen;
    const Unit* leader = &guarded;
    while (leader->command_queue_.empty() || leader->command_queue_.front().type != CommandType::BuildMobile) {
        if (leader->command_queue_.empty() || leader->command_queue_.front().type != CommandType::Guard ||
            std::find(seen.begin(), seen.end(), leader) != seen.end())
            return nullptr;
        seen.push_back(leader);
        const auto* next = ctx.registry.find(leader->command_queue_.front().target_id);
        if (!next || next->destroyed() || !next->is_unit()) return nullptr;
        leader = static_cast<const Unit*>(next);
    }
    return leader;
}

/// Is it a building, and one that this one could put up? An experimental is none, since it moves
/// (exe 0x006198c2, 0x006198d2).
bool Unit::puts_up(const std::string& blueprint, lua_State* L) const {
    std::string motion;
    read_blueprint_string(L, blueprint, "Physics", "MotionType", motion);
    return (motion.empty() || motion == "RULEUMT_None") && lua::unit_can_build(L, *this, blueprint.c_str());
}

u32 Unit::shared_building(const Unit& guarded, const SimContext& ctx) const {
    const Unit* leader = leading_builder(guarded, ctx);
    const auto* building = leader ? ctx.registry.find(leader->build_target_id()) : nullptr;
    return building && !building->destroyed() && building->is_unit() &&
                   puts_up(building->blueprint_id(), ctx.L) ? building->entity_id() : 0;
}

/// What the task of a guard keeps from its beginning (its constructor, exe 0x00617ea2 to
/// 0x00618068): whether it is there for one job, a building that is not finished yet or is
/// being upgraded. A factory, a shield and a silo have more to do for it afterwards.
void Unit::guard_begins(const UnitCommand& guard, const EntityRegistry& registry) {
    const auto* e = registry.find(guard.target_id);
    const auto* guarded = e && !e->destroyed() && e->is_unit() ? static_cast<const Unit*>(e) : nullptr;
    guards_for_one_job_ = guarded && (guarded->is_being_built() || guarded->has_unit_state("Upgrading")) &&
                          !guarded->has_category("FACTORY") && !guarded->has_category("SHIELD") &&
                          !guarded->has_category("SILO") && !guarded->is_mobile();
}

/// Would a guard be over if there was nothing to do (exe 0x006190d0)? Only an engineer's or a
/// drone's: when another order waits behind it, or when its one job is done and whom it guards has
/// no orders. It does not go round with the list, as a patrol does (0x0059fa16).
bool Unit::guard_may_end(const Unit* guarded) const {
    if (command_queue_.size() < 2 &&
        !(guards_for_one_job_ && guarded && guarded->command_queue_.empty()))
        return false;
    return (has_category("ENGINEER") || has_category("POD")) && !has_category("REBUILDER");
}

/// Is a guard over that has found nothing to do?
bool Unit::guard_is_over(const UnitCommand& guard, const Unit* guarded, const SimContext& ctx) const {
    if (!guard_may_end(guarded)) return false;
    if (!guarded) return true;
    // It goes up to a factory before it looks what there is to do (0x006182fe, 0x0061afda).
    if (guarded->has_category("FACTORY") && !guarded->has_category("ENGINEER")) {
        if (is_air_unit()) {
            if (work_gap(ctx.L, *this, guarded->position(), skirt_side(*guarded)) > max_build_distance(ctx.L, *this))
                return false;
        } else if (post_.order != guard.queue_serial || post_.walks_up) {
            return false;
        }
    }
    // A building that waits for its leader is something to do.
    const Unit* leader = leading_builder(*guarded, ctx);
    return !leader || !puts_up(leader->command_queue_.front().blueprint_id, ctx.L);
}

/// What a guard does for the unit it guards (CUnitGuardTask, exe 0x0061b0b6 on):
/// shoot at who comes near, help it build, reclaim or repair, and mend it.
void Unit::find_guard_work(Unit& guarded, bool helper, const SimContext& ctx) {
    const auto& registry = ctx.registry;
    if (const u32 enemy = helper ? 0 : find_enemy(nullptr, ctx))
        return set_out(CommandType::Attack, enemy);
    // Its builder's own task, only for what an engineer was told to put up. Help with anything else
    // that is being made, an upgrade, a unit on a pad, somebody unfinished, is a repair (below), and
    // the scripts tell the two apart: FAF's Hive does away with an upgrade that it hears it is to build.
    if (!has_category("FACTORY"))
        if (const u32 building = shared_building(guarded, ctx))
            return set_out(CommandType::BuildMobile, building);
    // 0x00619950. Vanilla's build bots have a rate of 0 and mend all the same: that is when
    // they draw their beams.
    if (guarded.is_reclaiming() && has_category("RECLAIM") && has_builder(ctx.L, *this)) {
        const auto* what = registry.find(guarded.reclaim_target_id());
        if (what && may_reclaim(*what)) set_out(CommandType::Reclaim, what->entity_id());
        return;
    }
    // 0x00619be0. The unit itself comes before what it is busy with, and only
    // while it stands still.
    if (!has_category("REPAIR") && !has_category("REBUILDER")) return;
    if (guarded.has_moved()) return;
    if (guarded.health() < guarded.max_health() ||
        (guarded.hurt_shield(registry) && guarded.script_says(ctx.L, "ShieldIsOn")) || // (0x00619dc5)
        (!guarded.is_paused() && guarded.is_enhancing()))
        return set_out(CommandType::Repair, guarded.entity_id());
    const auto* focus = guarded.is_reclaiming() ? nullptr : registry.find(guarded.focus_entity_id());
    if (focus && !focus->destroyed() && focus->is_unit() && focus != this) {
        const auto& unit = static_cast<const Unit&>(*focus);
        if (unit.army() != army() && !(ctx.sim && ctx.sim->is_ally(unit.army(), army())))
            return set_out(CommandType::Capture, unit.entity_id());
        if (unit.health() < unit.max_health() ||
            (!unit.is_paused() && (unit.is_enhancing() || unit.has_unit_state("SiloBuildingAmmo"))))
            return set_out(CommandType::Repair, unit.entity_id());
    }
    if (!guarded.is_paused() && guarded.has_unit_state("SiloBuildingAmmo"))
        set_out(CommandType::Repair, guarded.entity_id());
}

/// An order for several of a kind is one command with a count in the original and
/// that many beside each other here.
struct BuildOrder {
    size_t at, count;
};
static std::vector<BuildOrder> build_orders(const std::deque<UnitCommand>& queue) {
    std::vector<BuildOrder> orders;
    for (size_t i = 0; i < queue.size(); ++i) {
        if (queue[i].type != CommandType::BuildFactory) continue;
        if (!orders.empty() && orders.back().at + orders.back().count == i &&
            same_builds(queue[i - 1], queue[i].command_id, queue[i].blueprint_id))
            ++orders.back().count;
        else
            orders.push_back({i, 1});
    }
    return orders;
}

/// One of a build order that is not in front is made, or a helper has taken it. The
/// interface does not look at the unit again for it, also when it was the last of the
/// order: only the order in front asks for that (exe 0x00619532..0x0061958a, 0x006f4971).
void Unit::strike_off(size_t at) {
    const UnitCommand order = command_queue_[at];
    const auto same = [&](size_t i) {
        return i < command_queue_.size() && same_builds(command_queue_[i], order.command_id, order.blueprint_id);
    };
    const bool more = same(at + 1) || (at > 0 && same(at - 1));
    command_queue_.erase(command_queue_.begin() + static_cast<std::ptrdiff_t>(at));
    one_made(order, more);
}

/// Along the line of factories that help each other, the first with something to
/// spare (exe 0x006187a0).
Unit* Unit::factory_to_help(const EntityRegistry& registry) {
    std::vector<const Unit*> seen;
    Unit* unit = this;
    while (std::find(seen.begin(), seen.end(), unit) == seen.end()) {
        seen.push_back(unit);
        const auto& queue = unit->command_queue_;
        if (queue.empty() || queue.front().type != CommandType::Guard) return nullptr;
        auto* next = registry.find(queue.front().target_id);
        if (!next || next->destroyed() || !next->is_unit()) return nullptr;
        unit = static_cast<Unit*>(next);
        size_t units = 0;
        for (const auto& o : build_orders(unit->command_queue_)) units += o.count;
        if (units > 1 || (units == 1 && unit->repeat_build_queue_)) return unit;
    }
    return nullptr;
}

/// What a factory that helps another builds next (exe 0x006192c0): from its own list,
/// where it stays until it is made, or from the other's, where it goes at once.
bool Unit::find_factory_work(const UnitCommand& guard, const SimContext& ctx) {
    auto& help = factory_help_;
    const auto begin = [&](const UnitCommand& order) {
        help.build = order;
        help.build.queue_serial = guard.queue_serial;
    };
    for (const auto& order : command_queue_) {
        if (order.type != CommandType::BuildFactory && order.type != CommandType::Upgrade) continue;
        begin(order);
        help.own = order.queue_serial;
        return true;
    }
    Unit* other = factory_to_help(ctx.registry);
    if (!other) return false;
    auto& queue = other->command_queue_;
    for (const auto& o : build_orders(queue)) {
        // The one it has on its pad is not to spare, unless there is nothing else and
        // it begins again (0x0061947a..0x006194af).
        const bool on_its_pad = o.at == 0 && o.count == 1;
        if (on_its_pad && !(queue.size() == 1 && other->repeat_build_queue_)) continue;
        const UnitCommand order = queue[o.at];
        if (!lua::unit_can_build(ctx.L, *this, order.blueprint_id.c_str())) continue;
        begin(order);
        help.of = other->entity_id();
        if (on_its_pad) { // the whole order again, with the one on the pad (0x0061956a)
            auto& made = other->finished_products_;
            const auto entry = std::find_if(made.begin(), made.end(), [&](const auto& m) {
                return same_builds(order, m.command_id, m.blueprint_id);
            });
            const int again = entry == made.end() ? 0 : entry->count;
            if (entry != made.end()) made.erase(entry);
            UnitCommand next = order;
            next.factory_finish_pending = false;
            for (int i = 0; i < again; ++i) other->enqueue(next);
        } else {
            other->strike_off(o.at + o.count - 1);
        }
        spdlog::debug("[factory-help] #{} builds '{}' from the list of #{}", entity_id(),
                      order.blueprint_id, help.of);
        return true;
    }
    return false;
}

/// A factory whose order is to help another. The order stays in front (0x0061b14c).
/// False when the other is `there` no more and nothing is under way.
bool Unit::help_factory(const UnitCommand& guard, bool there, f64 dt, f32 efficiency, SimContext& ctx) {
    auto& help = factory_help_;
    const auto over = [&] {
        help = {};
        help.guard = guard.queue_serial;
    };
    if (help.guard != guard.queue_serial) over();
    const auto own_entry = [&] {
        return std::find_if(command_queue_.begin(), command_queue_.end(), [&](const auto& c) {
            return help.own != 0 && c.queue_serial == help.own;
        });
    };
    const auto done = [&] {
        if (const auto entry = own_entry(); entry != command_queue_.end())
            strike_off(static_cast<size_t>(entry - command_queue_.begin()));
        over();
        errand_.look_again = 0;
    };
    if (help.rolls_out) {
        if (busy()) return true;
        done();
    }
    if (help.own != 0 && own_entry() == command_queue_.end()) {
        // The order was taken back, and what it began goes with it (0x0060128d).
        end_task(ctx.L, ctx.registry, ctx.pathfinding_grid);
        if (!is_current_order(guard)) return true;
        over();
    }
    if (help.build.blueprint_id.empty()) {
        if (!there) return false;
        if (!looks_round(guard.queue_serial, 7, ctx) || !find_factory_work(guard, ctx)) return true;
    }
    const UnitCommand build = help.build; // a script may put an end to it from inside
    const bool upgrade = build.type == CommandType::Upgrade;
    if (!is_building()) {
        if (paused_ || (upgrade ? waits_to_begin(build, ctx) : !has_room(build, ctx))) return true;
        if (build_blocked_by_lobby_rules(*this, build, ctx) || !start_build(build, ctx.registry, ctx.L)) {
            if (!is_current_order(guard)) return true;
            if (const auto entry = own_entry(); entry != command_queue_.end()) command_queue_.erase(entry);
            over();
            return true;
        }
        if (!is_current_order(guard)) return true;
    }
    if (lost_product(build, ctx)) {
        if (help.own == 0 && is_current_order(guard)) over(); // its own it begins again
        return true;
    }
    if (progress_build(dt, ctx.registry, ctx.L, ctx.pathfinding_grid, efficiency) || !is_current_order(guard))
        return true;
    if (upgrade) done();
    else help.rolls_out = true;
    return true;
}

f32 Unit::lookout(lua_State* L) const {
    f32 radius = 25; // (DLL 0x1010e234)
    read_blueprint_number(L, blueprint_id(), "AI", "GuardScanRadius", radius);
    for (const auto& w : weapons_) radius = std::max(radius, w->sweep_radius());
    return radius;
}

/// The enemy that its first weapon would choose, as far as it looks out for
/// one, or 0 (exe 0x006221e0, 0x006195c0).
u32 Unit::find_enemy(const ContactBox* within, const SimContext& ctx) {
    Weapon* weapon = get_weapon(0);
    if (!weapon || is_being_built()) return 0;
    f32 reach = 25; // (DLL 0x1010e234)
    read_blueprint_number(ctx.L, blueprint_id(), "AI", "GuardScanRadius", reach);
    // FAF's units look no farther than they shoot, unless they patrol
    // (HGuardFix.cpp, FAF 0x006acc95).
    if (!within && faf_guards_look_as_far_as_they_shoot()) {
        f32 shoots = 0;
        for (const auto& w : weapons_) shoots = std::max(shoots, w->max_range);
        reach = std::min(reach, shoots);
    }
    const Weapon::Scan scan{reach, within};
    return weapon->pick_unit(*this, ctx.registry, ctx.L, ctx.terrain, ctx.sim, &scan);
}

/// What there is to do beside the way of a patrol or of an attack-move
/// (CUnitPatrolTask, exe 0x00622c00): an enemy before anything else, and then
/// work for whoever helps on patrol.
void Unit::find_patrol_work(const UnitCommand& cmd, const SimContext& ctx) {
    if (patrol_.order != cmd.queue_serial) patrol_ = {cmd.queue_serial, std::nullopt, {}};
    if (!patrol_.leg) {
        // As wide as it looks out, from where the last patrol order ends, or
        // from here, to where this one does (exe 0x00621dc0).
        f32 reach = 25;
        read_blueprint_number(ctx.L, blueprint_id(), "AI", "GuardScanRadius", reach);
        const auto& last = command_queue_.back();
        const Vector3 from = last.type == CommandType::Patrol && last.queue_serial != cmd.queue_serial
                                 ? last.target_pos : position();
        const Vector3& to = cmd.target_pos;
        Vector3 way{to.x - from.x, 0, to.z - from.z};
        const f32 length = maths::length(way.x, way.z);
        way = length < 0.001f ? Vector3{0, 0, 1} : Vector3{way.x / length, 0, way.z / length};
        patrol_.leg = ContactBox{{(from.x + to.x) * 0.5f, position().y, (from.z + to.z) * 0.5f},
                                 {{{way.z, 0, -way.x}, {0, 1, 0}, way}},
                                 {reach, 100, length * 0.5f + reach}};
    }
    const ContactBox& leg = *patrol_.leg;
    if (const u32 enemy = find_enemy(&leg, ctx)) return set_out(CommandType::Attack, enemy);

    // 0x00622490. A commander does not stop for work on an attack-move.
    if (!has_category("PATROLHELPER") || !ctx.sim || army() < 0 ||
        (cmd.type == CommandType::AggressiveMove &&
         (has_category("COMMAND") || has_category("SUBCOMMANDER"))))
        return;
    const auto* brain = ctx.sim->get_army(army());
    if (!brain) return;
    // It reclaims what there is room for, and mends while there is none for
    // either (three quarters of a store, 0x0062266d, 0x006226bc, 0x006226cb).
    const auto& eco = brain->economy();
    const bool energy_full = eco.energy.stored > eco.energy.max_storage * 0.75;
    const bool mass_full = eco.mass.stored > eco.mass.max_storage * 0.75;
    const auto has_room_for = [&](const Entity& prop) { // 0x006229f3 to 0x00622a3a
        if (!energy_full && !mass_full) return true;
        f32 energy = 0, mass = 0;
        read_blueprint_number(ctx.L, prop.blueprint_id(), "Economy", "ReclaimEnergyMax", energy);
        read_blueprint_number(ctx.L, prop.blueprint_id(), "Economy", "ReclaimMassMax", mass);
        return (!energy_full && energy > 0) || (!mass_full && mass > 0);
    };
    const bool reclaims = has_category("RECLAIM");
    u32 best = 0;
    bool mends = false;
    f32 nearest = std::numeric_limits<f32>::infinity();
    const f32 bound = maths::length(leg.extent[0], leg.extent[2]);
    // Beside the leg or beyond its ends by more than any corner of its body.
    const auto out_of_leg = [&](const Entity& e) {
        const f32 x = e.position().x - leg.center.x, z = e.position().z - leg.center.z;
        const f32 body = 2 * e.collision_reach();
        return std::abs(x * leg.axis[0].x + z * leg.axis[0].z) > leg.extent[0] + body ||
               std::abs(x * leg.axis[2].x + z * leg.axis[2].z) > leg.extent[2] + body;
    };
    for (u32 id : ctx.registry.collect_in_radius(leg.center.x, leg.center.z,
             bound + ctx.registry.max_unit_collision_bound())) {
        const auto* e = ctx.registry.find(id);
        if (!e || e == this || e->destroyed()) continue;
        const Vector3& at = e->position();
        const f32 dx = at.x - position().x, dy = at.y - position().y, dz = at.z - position().z;
        const f32 away = dx * dx + dy * dy + dz * dz;
        // First what costs nothing: in a wood there are thousands. No weight below is
        // less than a half, and a tree's is one.
        if (away * (e->is_prop() ? 1.0f : 0.5f) >= nearest || out_of_leg(*e)) continue;
        f32 weight = 1;
        bool mend = false;
        if (e->is_unit()) {
            const auto& unit = static_cast<const Unit&>(*e);
            // Not what is on the move, nor what flies (0x0062281b, 0x00622828).
            if (unit.is_killed() || unit.army() < 0 || unit.layer() == "Air" || unit.has_moved())
                continue;
            if (unit.army() == army() || ctx.sim->is_ally(unit.army(), army())) {
                if (!energy_full || !mass_full || unit.has_unit_state("BeingReclaimed") ||
                    unit.health() >= unit.max_health() * 0.9f || build_rate_ <= 0)
                    continue;
                weight = 2; // 0x006228fd
                mend = true;
            } else if (ctx.sim->is_enemy(army(), unit.army())) {
                // Nobody asks whether the army knows of it.
                // Here a unit that is not finished has to be RECLAIMABLE too (0x00622861).
                if (!reclaims || !unit.has_category("RECLAIMABLE") || !may_reclaim(unit)) continue;
                weight = 0.5f; // 0x006228a0
            } else {
                continue;
            }
        } else if (!e->is_prop() || (energy_full && mass_full) || !reclaims || !may_reclaim(*e) ||
                   std::find(patrol_.tried.begin(), patrol_.tried.end(), id) != patrol_.tried.end()) {
            continue;
        }
        if (ctx.sim->no_rush_active()) {
            const Vector3 allowed = ctx.sim->clamp_to_no_rush(*this, at);
            if (allowed.x != at.x || allowed.z != at.z) continue;
        }
        if (!ctx.sim->on_army_ground(army(), at)) continue;
        const f32 distance = away * weight;
        if (distance >= nearest || !box_surface_contact(world_collision_box(*e), leg).intersects ||
            (e->is_prop() && !has_room_for(*e)))
            continue;
        nearest = distance;
        best = id;
        mends = mend;
    }
    if (best == 0) return;
    if (!mends) patrol_.tried.push_back(best);
    set_out(mends ? CommandType::Repair : CommandType::Reclaim, best);
}

std::optional<WeaponTarget> Unit::attacked() const {
    if (command_queue_.empty()) return std::nullopt;
    const auto& order = command_queue_.front();
    if (order.blip_lost) return std::nullopt; // it only waits to be taken away
    if (order.type == CommandType::Attack)
        return order.target_id != 0 ? WeaponTarget(order.target_id) : WeaponTarget(order.target_pos);
    if (errand_.order == order.queue_serial && errand_.type == CommandType::Attack &&
        errand_.target != 0)
        return WeaponTarget(errand_.target);
    return std::nullopt;
}

bool Unit::has_closed_in_on(const WeaponTarget& target) const {
    return !command_queue_.empty() && closed_in_order_ == command_queue_.front().queue_serial &&
           closed_in_target_ == target;
}

/// Is there anything a repairer could do for this unit?
bool Unit::needs_work(const Unit& unit, const EntityRegistry& registry, lua_State* L) const {
    return unit.is_being_built() || unit.health() < unit.max_health() || unit.is_enhancing() ||
           unit.has_unit_state("SiloBuildingAmmo") || unit.hurt_shield(registry) || unit.takes_fuel(L);
}

std::optional<f32> Unit::takes_fuel(lua_State* L) const {
    f32 lasts = 0, rate = 0;
    if (fuel_ratio_ >= 1 || !is_air_unit() ||
        !read_blueprint_number(L, blueprint_id(), "Physics", "FuelUseTime", lasts) || lasts <= 0)
        return std::nullopt;
    read_blueprint_number(L, blueprint_id(), "Physics", "FuelRechargeRate", rate);
    return rate / lasts * 0.1f;
}

Entity* Unit::hurt_shield(const EntityRegistry& registry) const {
    if (!has_category("SHIELD")) return nullptr;
    Entity* shield = registry.find(focus_entity_id_);
    return shield && !shield->destroyed() && shield->health() < shield->max_health() ? shield : nullptr;
}

// Exe 0x005fca59 to 0x005fcb9e, FAF 0x005f5f89 with its patches ShieldRepairEfficiency and
// ShieldRepairRegenFix.
bool Unit::mend_shield(Unit& target, f32 efficiency, f32& work, EntityRegistry& registry, lua_State* L) {
    if (!target.has_category("SHIELD") || !registry.find(target.focus_entity_id())) return true;
    const bool hurt = target.health() < target.max_health();
    if (!target.script_says(L, "ShieldIsOn")) {
        if (!hurt) return false;
        // The original asks only for a whole unit, and so mends the shield of a hurt one also while it
        // is off or down.
        if (faf_mends_no_shield_that_is_off()) return true;
    }
    Entity* shield = target.hurt_shield(registry);
    if (!shield) return true;
    f32 divisor = 1;
    read_blueprint_number(L, target.blueprint_id(), {"Defense", "Shield", "RegenAssistMult"}, divisor);
    if (divisor == 0) return true;
    if (hurt) {
        work *= 0.5f;
        divisor *= 2;
    }
    f32 health = static_cast<f32>(script_number(L, *shield, "RegenRate")) * 0.1f * build_rate_;
    // An army that can pay for a hundredth of the work gets the whole of this in the original.
    if (faf_mends_shields_as_paid()) health *= efficiency;
    shield->adjust_health(health / divisor, L);
    return true;
}

bool Unit::start_repair(const UnitCommand& cmd, EntityRegistry& registry,
                        lua_State* L) {
    auto* target = registry.find(cmd.target_id);
    if (!target || target->destroyed() || !target->is_unit()) return false;
    auto* target_unit = static_cast<Unit*>(target);

    // A unit that is not finished stays a target at full health: the work raises both together
    // (FAF 0x005f9419).
    if (!needs_work(*target_unit, registry, L)) return false;
    // A guard helps with a missile when there is nothing else to do for the silo
    // (exe 0x0061a6b8).
    const bool silo = target->health() >= target->max_health() && !target_unit->is_being_built() &&
                      !target_unit->is_enhancing() && !target_unit->hurt_shield(registry) &&
                      !target_unit->takes_fuel(L);
    if (silo && (command_queue_.empty() || !helps(command_queue_.front().type)))
        return false;

    repair_build_time_ = 0;
    repair_cost_mass_ = 0;
    repair_cost_energy_ = 0;

    lua_pushstring(L, "__blueprints");
    lua_rawget(L, LUA_GLOBALSINDEX);
    if (lua_istable(L, -1)) {
        lua_pushstring(L, target_unit->unit_id().c_str());
        lua_gettable(L, -2);
        if (lua_istable(L, -1)) {
            lua_pushstring(L, "Economy");
            lua_gettable(L, -2);
            if (lua_istable(L, -1)) {
                lua_pushstring(L, "BuildTime");
                lua_gettable(L, -2);
                if (lua_isnumber(L, -1))
                    repair_build_time_ = lua_tonumber(L, -1);
                lua_pop(L, 1);

                lua_pushstring(L, "BuildCostMass");
                lua_gettable(L, -2);
                if (lua_isnumber(L, -1))
                    repair_cost_mass_ = lua_tonumber(L, -1);
                lua_pop(L, 1);

                lua_pushstring(L, "BuildCostEnergy");
                lua_gettable(L, -2);
                if (lua_isnumber(L, -1))
                    repair_cost_energy_ = lua_tonumber(L, -1);
                lua_pop(L, 1);
            }
            lua_pop(L, 1); // Economy
        }
        lua_pop(L, 1); // blueprint entry
    }
    lua_pop(L, 1); // __blueprints

    if (repair_build_time_ <= 0) return false;

    if (task_.work != Work::Repair || task_.target != cmd.target_id)
        begin_task(Work::Repair, cmd.target_id, L, registry);
    helps_ = target_unit->is_enhancing() ? Help::Enhance : silo ? Help::Missile : Help::Mend;
    // It has the target's work item as its own meanwhile (exe 0x005ff8f1).
    if (helps_ == Help::Enhance) call_lua_method_with_entity(L, "InheritWork", target);
    spdlog::debug("start_repair: entity #{} repairing #{} "
                 "(BuildTime={:.0f} BuildRate={:.1f})",
                 entity_id(), cmd.target_id, repair_build_time_, build_rate_);

    // The scripts know the order "Repair".
    engage(L, *target, "Repair");

    target = registry.find(cmd.target_id);
    if (!target || target->destroyed()) {
        end_task(L, registry);
        return false;
    }

    return true;
}

bool Unit::progress_repair(f64 dt, EntityRegistry& registry, lua_State* L,
                            f32 efficiency, map::PathfindingGrid* grid) {
    const u32 target_id = repair_target_id();
    auto* target = registry.find(target_id);
    if (!target || target->destroyed() || repair_build_time_ <= 0) {
        end_task(L, registry, grid);
        return false;
    }

    // No work, no change at all, not even a rounding.
    if (paused_ || dt <= 0 || efficiency <= 0) return true;

    auto* helped = static_cast<Unit*>(target);
    if (helps_ == Help::Missile) { // (DLL 0x101e1866)
        if (!helped->has_unit_state("SiloBuildingAmmo") || helped->is_paused()) return false;
        if (economy_.consumption_active)
            helped->fund_silo(economy_.consumption_energy * dt * efficiency,
                              economy_.consumption_mass * dt * efficiency);
        work_progress_ = helped->work_progress();
        return true;
    }
    if (helps_ == Help::Enhance) { // (DLL 0x101e198e)
        f64 done = script_number(L, *helped, "WorkProgress");
        if (!helped->is_enhancing() || done >= 1) return false;
        const f64 time = script_number(L, *helped, "WorkItemBuildTime");
        if (time > 0) done = std::min(1.0, done + build_rate_ / time * dt * efficiency);
        set_script_number(L, *helped, "WorkProgress", done);
        work_progress_ = static_cast<f32>(done);
        return true;
    }

    f32 work = build_rate_ / static_cast<f32>(repair_build_time_) * static_cast<f32>(dt) * efficiency;
    const bool hurt = helped->health() < helped->max_health();
    const bool works_on = mend_shield(*helped, efficiency, work, registry, L);
    // An aircraft on the ground gets fuel as well, the same from everyone and whatever the army pays (exe
    // 0x005fcba8 to 0x005fcc41).
    if (const auto fuel = works_on ? helped->takes_fuel(L) : std::nullopt) {
        if (hurt) work *= 0.5f;
        helped->fuel_ratio_ = std::min(1.0f, helped->fuel_ratio_ + (hurt ? *fuel * 0.5f : *fuel));
    }
    if (!works_on || !helped->take_work(work, L)) {
        end_task(L, registry, grid);
        return false;
    }
    // Of what is finished the health (exe 0x005fccee): the bar over the engineer, and the percentage in
    // the panel of the unit.
    work_progress_ = helped->is_being_built() ? helped->fraction_complete() // (DLL 0x101e1f73)
                                              : helped->health() / helped->max_health();
    if (helped->is_being_built() && helped->fraction_complete() >= 1.0f) {
        // Whoever did the last bit, the unit is finished here. The repair ends as its own task.
        complete_build_target(target_id, registry, L, grid);
        if (destroyed()) return false;
    }

    target = registry.find(target_id);
    if (!target || target->destroyed() ||
        (target->health() >= target->max_health() && static_cast<Unit*>(target)->fraction_complete() >= 1.0f &&
         !static_cast<Unit*>(target)->hurt_shield(registry) && !static_cast<Unit*>(target)->takes_fuel(L))) { // (0x005fcd0f)
        spdlog::debug("repair complete: entity #{} finished repairing #{}",
                     entity_id(), target_id);
        end_task(L, registry, grid);
        return false; // repair done
    }
    return true; // still repairing
}

bool Unit::ask_costs(lua_State* L, const char* method, Entity& target, WorkCosts& costs) {
    if (!L || lua_table_ref() < 0 || target.lua_table_ref() < 0) return false;
    const int top = lua_gettop(L);
    lua_rawgeti(L, LUA_REGISTRYINDEX, lua_table_ref());
    lua_pushstring(L, method);
    lua_gettable(L, top + 1);
    lua_insert(L, top + 1);
    lua_rawgeti(L, LUA_REGISTRYINDEX, target.lua_table_ref());
    bool answered = lua_isfunction(L, top + 1);
    if (answered && lua_pcall(L, 2, LUA_MULTRET, 0) != 0) {
        spdlog::warn("{} error: {}", method, lua_tostring(L, -1));
        answered = false;
    }
    if (answered && lua_gettop(L) == top + 3) {
        costs = {lua_tonumber(L, top + 1), lua_tonumber(L, top + 2), lua_tonumber(L, top + 3)};
    } else {
        if (answered) spdlog::warn("{}: no valid costs from {}", method, blueprint_id());
        answered = false;
    }
    lua_settop(L, top);
    return answered;
}

/// One tick of a capture, from the walk to the end (exe 0x0060aeb0). False when
/// it is over.
bool Unit::capture(u32 target_id, SimContext& ctx) {
    lua_State* L = ctx.L;
    auto& registry = ctx.registry;
    const u64 order = command_queue_.front().queue_serial;
    auto* ctarget = target_id != 0 ? registry.find(target_id) : nullptr;
    if (!ctarget || ctarget->destroyed() || ctarget->is_killed() || !ctarget->is_unit()) {
        // Not a failure, when somebody destroys it (0x0060b896).
        if (is_capturing()) call_lua_method(L, "OnStopCapture");
        return false;
    }
    // Somebody else had it first; what flies cannot be taken.
    if (ctarget->army() == army() || (ctx.sim && ctx.sim->is_ally(ctarget->army(), army())) ||
        static_cast<Unit*>(ctarget)->layer() == "Air") {
        return false;
    }

    // It walks when it is more than 5 from the target, decided once, and gives up beyond 10,
    // whatever the builder's own reach (exe 0x0060b0dc, 0x0060b277).
    const bool at_work = is_capturing();
    const auto gap = [&] {
        return work_gap(L, *this, ctarget->position(), footprint_side(L, *ctarget));
    };
    if (!at_work && !work_walk_decided(order, target_id)) {
        std::optional<Vector3> to;
        if (can_walk(*this) && gap() > 5)
            to = beside(*this, ctarget->position(),
                        skirt_rect(L, ctarget->blueprint_id(), ctarget->position()), 0, ctx);
        begin_work_walk(order, target_id, to, ctx);
    }
    if (!at_work && walking_to_work()) return true;
    if (gap() > 10) {
        return false;
    }

    if (!at_work) {
        if (!start_capture(target_id, registry, L)) {
            return false;
        }
        if (command_queue_.empty() || command_queue_.front().queue_serial != order) return true;
    }

    return progress_capture(registry, L);
}

/// CUnitCaptureTask (exe 0x0060b094 to 0x0060b8b3). The captor's script says what
/// it costs, for the unit and for everything it carries; the engine asks the
/// army for an equal part of that every tick, and no part that is not paid in
/// full moves the capture on.
bool Unit::start_capture(u32 target_id, EntityRegistry& registry, lua_State* L) {
    auto* target = registry.find(target_id);
    if (!target || target->destroyed() || !target->is_unit()) return false;
    auto* captive = static_cast<Unit*>(target);
    if (captive->is_being_built() || !captive->capturable()) return false;

    CaptureWork work;
    f64 energy = 0, mass = 0;
    const auto add = [&](Entity& of) {
        WorkCosts costs;
        if (!ask_costs(L, "GetCaptureCosts", of, costs)) return false;
        work.ticks = static_cast<i32>(static_cast<f32>(work.ticks) +
                                      std::max(1.0f, static_cast<f32>(costs.seconds) * 10.0f));
        energy += costs.energy;
        mass += costs.mass;
        return true;
    };
    if (!add(*captive)) return false;
    for (u32 id : std::vector<u32>(captive->cargo_ids()))
        if (auto* cargo = registry.find(id); cargo && !cargo->destroyed() && !cargo->is_killed())
            add(*cargo);
    work.request.desired = rounded({std::max(0.0, energy) / work.ticks, std::max(0.0, mass) / work.ticks});

    begin_task(Work::Capture, target_id, L, registry);
    focus_entity_id_ = target_id; // (DLL 0x101ef47e)
    capture_ = work;
    ++captive->captors_;
    spdlog::info("start_capture: entity #{} capturing #{} ({} ticks, energy={:.0f} mass={:.0f})",
                 entity_id(), target_id, work.ticks, energy, mass);
    captive->call_lua_method_with_entity(L, "OnStartBeingCaptured", this);
    call_lua_method_with_entity(L, "OnStartCapture", registry.find(target_id));
    return true;
}

bool Unit::progress_capture(EntityRegistry& registry, lua_State* L) {
    auto* target = registry.find(capture_target_id());
    if (!target || target->destroyed() || !capture_) return false;
    auto* captive = static_cast<Unit*>(target);
    if (capture_->request.funded()) {
        // Every captor pays for itself, and all of them together go as many
        // times as fast (0x0060b7d0).
        capture_->request.credit = {};
        capture_->done = std::min(capture_->done + captive->captors_, capture_->ticks);
        work_progress_ = static_cast<f32>(capture_->done) / static_cast<f32>(capture_->ticks);
    }
    if (capture_->done < capture_->ticks) return true;

    // Whose it is now, the script decides: OnCaptured hands it over, which ends
    // this unit and makes a new one. If it does not, the capture has failed
    // after all, and end_task says so.
    const u32 target_id = target->entity_id();
    spdlog::info("capture complete: entity #{} captured #{}", entity_id(), target_id);
    // A script that clears the queue from in here has not broken it off.
    task_.ending = true;
    call_lua_method_with_entity(L, "OnStopCapture", target);
    for (const char* event : {"OnStopBeingCaptured", "OnCaptured"}) {
        target = registry.find(target_id);
        if (!target || target->destroyed() || destroyed()) break;
        static_cast<Unit*>(target)->call_lua_method_with_entity(L, event, this);
    }
    task_.ending = false;
    return false;
}

void Unit::set_stat(const std::string& key, f64 value) {
    stats_[key] = value;
}

f64 Unit::get_stat(const std::string& key, f64 default_val) const {
    auto it = stats_.find(key);
    return (it != stats_.end()) ? it->second : default_val;
}

bool Unit::has_stat(const std::string& key) const {
    return stats_.count(key) > 0;
}

// Entity does the rest; a unit adds cloak and stealth.

void Unit::init_intel(const std::string& type, f32 radius) {
    // Declaring is not switching on: the scripts call EnableIntel for that.
    Entity::init_intel(type, radius);
}

void Unit::enable_intel(const std::string& type) {
    // Asked first, because the call below records it.
    const bool declared = intel_states().count(type) > 0;
    Entity::enable_intel(type);
    if (!declared) return;
    if (type == "Cloak") {
        set_cloaked(true);
    } else if (type == "RadarStealth") {
        set_radar_stealth(true);
    } else if (type == "SonarStealth") {
        set_sonar_stealth(true);
    }
}

void Unit::disable_intel(const std::string& type) {
    Entity::disable_intel(type);
    if (type == "Cloak") {
        set_cloaked(false);
    } else if (type == "RadarStealth") {
        set_radar_stealth(false);
    } else if (type == "SonarStealth") {
        set_sonar_stealth(false);
    }
}

// -- Transports --

void Unit::remove_cargo(u32 id) {
    cargo_ids_.erase(std::remove(cargo_ids_.begin(), cargo_ids_.end(), id),
                     cargo_ids_.end());
}

i32 Unit::class_attach_size(i32 cls) const {
    if (cls < 0 || cls >= static_cast<i32>(class_attach_size_.size())) return 0;
    return class_attach_size_[static_cast<size_t>(cls)];
}

void Unit::set_class_attach_size(i32 cls, i32 v) {
    if (cls < 0 || cls >= static_cast<i32>(class_attach_size_.size())) return;
    class_attach_size_[static_cast<size_t>(cls)] = v;
}

namespace {

/// Which class of cargo a bone takes, by its name; 0 for none (Moho 0x101d11d0). The order
/// matters, since "Attachpoint_Lrg_02" contains "Attachpoint" too, and so does the case:
/// "AttachPoint" is the place on the cargo itself. A Launchpoint is never a place for cargo.
i32 attach_point_class(const std::string& n) {
    if (n.find("Launchpoint") != std::string::npos) return 0;
    if (n.find("Attachpoint_Spr") != std::string::npos) return 4;
    if (n.find("Attachpoint_Lrg") != std::string::npos) return 3;
    if (n.find("Attachpoint_Med") != std::string::npos) return 2;
    if (n.find("Attachpoint") != std::string::npos) return 1;
    if (n.find("AttachSpecial") != std::string::npos) return 5;
    return 0;
}

/// The bones of a transport by class, and one list for all classes up to its ClassGenericUpTo.
struct AttachLists {
    std::vector<i32> generic;
    std::array<std::vector<i32>, 6> by_class; // [1..5]
    bool any() const {
        if (!generic.empty()) return true;
        for (const auto& l : by_class)
            if (!l.empty()) return true;
        return false;
    }
};

AttachLists bin_attach_points(const BoneData& bd, i32 generic_up_to) {
    AttachLists out;
    for (i32 i = 0; i < bd.bone_count(); ++i) {
        const i32 c = attach_point_class(bd.bones[static_cast<size_t>(i)].name);
        if (c == 0) continue;
        // In the order of the skeleton.
        if (generic_up_to >= c) out.generic.push_back(i);
        else out.by_class[static_cast<size_t>(c)].push_back(i);
    }
    return out;
}

} // namespace

bool Unit::has_attach_point_bones() const {
    const BoneData* bd = bone_data();
    if (!bd) return false;
    return bin_attach_points(*bd, class_generic_up_to_).any();
}

/// Where aircraft leave from, in turn: the bones called Launchpoint, or where there
/// is none those of the generic list (Moho 0x101d45aa).
std::vector<i32> Unit::launch_points() const {
    const BoneData* bd = bone_data();
    if (!bd) return {};
    std::vector<i32> out;
    for (i32 i = 0; i < bd->bone_count(); ++i)
        if (bd->bones[static_cast<size_t>(i)].name.find("Launchpoint") != std::string::npos) out.push_back(i);
    return out.empty() ? bin_attach_points(*bd, class_generic_up_to_).generic : out;
}

i32 Unit::attach_point_bone_count() const {
    const BoneData* bd = bone_data();
    if (!bd) return 0;
    const AttachLists lists = bin_attach_points(*bd, class_generic_up_to_);
    i32 n = static_cast<i32>(lists.generic.size());
    for (const auto& l : lists.by_class)
        n += static_cast<i32>(l.size());
    return n;
}

bool Unit::find_transport_slot(const Unit& transport,
                               const EntityRegistry& registry,
                               TransportSlot& out) const {
    out.anchor = -1;
    out.reserved.clear();

    const BoneData* bd = transport.bone_data();
    if (!bd) return false;

    const AttachLists lists =
        bin_attach_points(*bd, transport.class_generic_up_to());
    if (!lists.any()) return false;

    // Moho 0x101d3420. Two lists: the bones this cargo may hang on, and the small bones it is
    // charged. A class 3 unit hangs on one large bone and takes four small ones with it.
    const i32 cls = transport_class_;
    const std::vector<i32>* primary = nullptr;
    i32 size = 1;
    if (cls <= transport.class_generic_up_to()) {
        primary = &lists.generic;
    } else {
        switch (cls) {
        case 1: primary = &lists.by_class[1]; break;
        case 2:
            primary = &lists.by_class[2];
            size = transport.class_attach_size(2);
            break;
        case 3:
            primary = &lists.by_class[3];
            size = transport.class_attach_size(3);
            break;
        case 4:
            primary = &lists.by_class[4];
            size = transport.class_attach_size(4);
            // Retail has no break here: class 4 goes on into the special case. No shipped
            // transport has such a bone.
            [[fallthrough]];
        case 5:
            primary = &lists.by_class[5];
            size = transport.class_attach_size(5);
            break;
        default:
            // Class 10: transports, carriers and experimentals. Nothing carries them.
            return false;
        }
    }
    if (!primary || primary->empty()) return false;

    const std::vector<i32>* secondary =
        (size == 0) ? primary
                    : (!lists.by_class[1].empty() ? &lists.by_class[1]
                                                  : &lists.generic);
    // At least the bone it hangs on.
    if (size < 1) size = 1;

    std::unordered_set<i32> reserved;
    for (u32 cid : transport.cargo_ids()) {
        if (cid == entity_id()) continue;
        const auto* ce = registry.find(cid);
        if (!ce || !ce->is_unit()) continue;
        const auto* c = static_cast<const Unit*>(ce);
        if (!c->transport_slot_bones().empty()) {
            reserved.insert(c->transport_slot_bones().begin(),
                            c->transport_slot_bones().end());
        } else if (!c->attach_bone().empty()) {
            // Cargo without a list of bones still holds the one it hangs on.
            const i32 b = bd->find_bone(c->attach_bone());
            if (b >= 0) reserved.insert(b);
        }
    }

    // Units on their way to it count as well (Moho 0x101d3730). By id, for one may have gone.
    for (u32 id : transport.approaching_cargo_) {
        if (id == entity_id()) continue;
        const auto* e = registry.find(id);
        if (!e || !e->is_unit() || e->destroyed() || e->is_killed()) continue;
        const auto& cargo = static_cast<const Unit&>(*e);
        if (cargo.reserved_transport_ != transport.entity_id() ||
            cargo.army() != transport.army()) continue;
        reserved.insert(cargo.reserved_slot_.reserved.begin(),
                        cargo.reserved_slot_.reserved.end());
    }
    // The first bone whose charge is free altogether (Moho 0x101d15f0). The charge is the small
    // bones nearest to it, for size 1 the bone itself.
    for (i32 anchor : *primary) {
        std::vector<i32> charge;
        if (size == 1) {
            charge.push_back(anchor);
        } else {
            if (static_cast<size_t>(size) > secondary->size()) return false;
            const Vector3 ap = bd->bone_offset(anchor);
            std::vector<std::pair<f32, i32>> ranked;
            ranked.reserve(secondary->size());
            for (i32 b : *secondary) {
                const Vector3 bp = bd->bone_offset(b);
                const f32 dx = bp.x - ap.x, dy = bp.y - ap.y, dz = bp.z - ap.z;
                ranked.emplace_back(dx * dx + dy * dy + dz * dz, b);
            }
            // Equal distances are decided by the bone's number, so that every machine chooses
            // the same.
            std::sort(ranked.begin(), ranked.end());
            for (i32 i = 0; i < size; ++i)
                charge.push_back(ranked[static_cast<size_t>(i)].second);
        }

        bool free = true;
        for (i32 b : charge) {
            if (reserved.count(b)) { free = false; break; }
        }
        if (!free) continue;

        out.anchor = anchor;
        out.reserved = std::move(charge);
        return true;
    }
    return false;
}

bool Unit::reserve_transport_slot(Unit& transport, EntityRegistry& registry) {
    std::erase_if(transport.approaching_cargo_, [&](u32 id) {
        auto* e=registry.find(id);
        if (!e || e->destroyed() || e->is_killed() || !e->is_unit()) return true;
        const auto& u=*static_cast<Unit*>(e);
        return u.reserved_transport_!=transport.entity_id() || u.army()!=transport.army();
    });
    if (reserved_transport_ == transport.entity_id()) return true;
    TransportSlot slot;
    if (!find_transport_slot(transport, registry, slot)) return false;
    release_transport_reservation(registry);
    reserved_transport_ = transport.entity_id();
    reserved_slot_ = std::move(slot);
    transport.approaching_cargo_.push_back(entity_id());
    return true;
}

void Unit::release_transport_reservation(EntityRegistry& registry) {
    auto* e = registry.find(reserved_transport_);
    if (e && e->is_unit()) {
        auto& ids = static_cast<Unit*>(e)->approaching_cargo_;
        std::erase(ids, entity_id());
    }
    reserved_transport_ = 0;
    reserved_slot_ = {};
}

void Unit::attach_to_transport(Unit* transport, EntityRegistry& registry,
                               lua_State* L, bool storage) {
    // A transport inside itself, by however many steps, would send FlagCargo of the scripts
    // round for ever, and nothing in there can stop it. So it is refused here.
    for (const Unit* p = transport; p;) {
        if (p == this) {
            spdlog::warn("Transport: refusing to attach #{} to #{} — would "
                         "close a cycle in the cargo graph", entity_id(),
                         transport->entity_id());
            ++transport_cycles_refused();
            return;
        }
        auto* next = registry.find(p->transport_id());
        p = (next && next->is_unit()) ? static_cast<const Unit*>(next) : nullptr;
    }

    // Is there a place? Decided before anything is changed, or a refusal would leave the unit
    // half attached. By the bones, not by a count (Moho 0x101d3730). For a carrier's storage
    // the answer has been given already (exe 0x006d4450), and the bone does not matter.
    TransportSlot slot;
    const bool reserved = !storage && reserved_transport_ == transport->entity_id();
    if (reserved) {
        slot = reserved_slot_; // TransportAttachUnit -> existing reservation
    } else if (transport->has_attach_point_bones()) {
        if (!find_transport_slot(*transport, registry, slot) && !storage) {
            spdlog::warn("Transport #{} has no free class-{} slot, cannot "
                         "attach #{}", transport->entity_id(),
                         transport_class_, entity_id());
            ++transport_slots_refused();
            return;
        }
    } else if (!storage && transport->transport_capacity() > 0 &&
               static_cast<i32>(transport->cargo_ids().size()) >=
                   transport->transport_capacity()) {
        // Without a model there are no bones, so it goes by the count.
        spdlog::warn("Transport #{} is full (capacity {}), cannot attach #{}",
                     transport->entity_id(), transport->transport_capacity(),
                     entity_id());
        return;
    }

    // Out of the old transport first, now that it has a new place.
    if (transport_id_ != 0 && transport_id_ != transport->entity_id()) {
        auto* old = registry.find(transport_id_);
        if (old && old->is_unit()) {
            auto* old_transport = static_cast<Unit*>(old);
            old_transport->remove_cargo(entity_id());
            // A stored unit still has to hear that it left.
            leave_storage(*old_transport, L);
            // Back to its own layer before it takes that of the new carrier.
            restore_layer_after_transport(L);
        }
    }

    transport_id_ = transport->entity_id();
    transport->add_cargo(entity_id());
    set_unit_state("Attached", true);
    navigator_.abort_move();
    // A carried unit is not updated, so its walk has to end here.
    hear_attached(L);
    // What a beam has lifted moves on to its bone; a jump is for the others.
    if (!transport->is_air_transport()) {
        set_position(reserved ? entity_bone_world_position(*transport, slot.anchor)
                              : transport->position());
        snap_presentation_transform();
    }

    // The real name of the bone: the scripts look for it among the transport's bones and
    // remember the number.
    std::string bone_name = "Attachpoint";
    if (slot.anchor >= 0) {
        bone_name = transport->bone_data()
                        ->bones[static_cast<size_t>(slot.anchor)]
                        .name;
        transport_slot_bones_ = slot.reserved;
    } else {
        transport_slot_bones_.clear();
    }
    attach_bone_ = bone_name;
    if (reserved) {
        release_transport_reservation(registry);
    }

    spdlog::debug("Transport: entity #{} (class {}) loaded onto transport #{} "
                 "(bone '{}', charges {} slot(s))",
                 entity_id(), transport_class_, transport->entity_id(),
                 bone_name, transport_slot_bones_.size());

    // Into storage the stored unit hears OnAddToStorage(carrier) (Moho 0x101d4420), and nothing
    // is said about bones.
    if (storage) {
        storage_engaged_ = true;
        if (lua_table_ref() >= 0 && transport->lua_table_ref() >= 0) {
            lua_rawgeti(L, LUA_REGISTRYINDEX, lua_table_ref());
            int cargo_tbl = lua_gettop(L);
            lua_pushstring(L, "OnAddToStorage");
            lua_gettable(L, cargo_tbl);
            if (lua_isfunction(L, -1)) {
                lua_pushvalue(L, cargo_tbl); // self (stored unit)
                lua_rawgeti(L, LUA_REGISTRYINDEX,
                            transport->lua_table_ref()); // carrier
                if (lua_pcall(L, 2, 0, 0) != 0) {
                    spdlog::warn("OnAddToStorage error: {}",
                                 lua_tostring(L, -1));
                    lua_pop(L, 1);
                }
            } else {
                lua_pop(L, 1); // non-function
            }
            lua_pop(L, 1); // cargo_tbl
        }
    } else if (transport->lua_table_ref() >= 0 && lua_table_ref() >= 0) {
        // transport:OnTransportAttach(bone, cargo), which tells the cargo as well.
        lua_rawgeti(L, LUA_REGISTRYINDEX, transport->lua_table_ref());
        int transport_tbl = lua_gettop(L);
        lua_pushstring(L, "OnTransportAttach");
        lua_gettable(L, transport_tbl);
        if (lua_isfunction(L, -1)) {
            lua_pushvalue(L, transport_tbl); // self (transport)
            lua_pushstring(L, bone_name.c_str());
            lua_rawgeti(L, LUA_REGISTRYINDEX, lua_table_ref()); // cargo
            if (lua_pcall(L, 3, 0, 0) != 0) {
                spdlog::warn("OnTransportAttach error: {}",
                             lua_tostring(L, -1));
                lua_pop(L, 1);
            }
        } else {
            lua_pop(L, 1); // non-function
        }
        lua_pop(L, 1); // transport_tbl
    }

    // A carried unit is in its carrier's layer. The scripts need that change: they put a wreck
    // on the ground only if the unit was in the air, and OnLayerChange on the way down makes a
    // dropped unit mobile again. In retail it comes when the transport takes off; ours are in
    // the air already, so it is here. After OnTransportAttach, and only if the layers differ.
    if (transport->layer() != layer_) {
        // Off a transport it falls, and its layer is the one it falls onto.
        if (storage || !transport->is_air_transport()) pre_transport_layer_ = layer_;
        set_layer_with_callback(transport->layer(), L);
    }
}

/// The stored unit hears OnRemoveFromStorage(carrier) (exe 0x005ee7d5): its script
/// shows it again and lets it take damage.
void Unit::leave_storage(Unit& carrier, lua_State* L) {
    if (!storage_engaged_) return;
    storage_engaged_ = false;
    call_script(L, *this, "OnRemoveFromStorage", &carrier);
}

void Unit::restore_layer_after_transport(lua_State* L) {
    if (pre_transport_layer_.empty()) return;
    const std::string back = pre_transport_layer_;
    // First, because the script may come back here.
    pre_transport_layer_.clear();
    if (back != layer_) set_layer_with_callback(back, L);
}

void Unit::detach_cargo(u32 cargo_id, EntityRegistry& registry, lua_State* L) {
        auto* cargo_entity = registry.find(cargo_id);
        if (!cargo_entity || !cargo_entity->is_unit())
            return;
        auto* cargo = static_cast<Unit*>(cargo_entity);
        if (cargo->transport_id() != entity_id()) return;
        remove_cargo(cargo_id);

        cargo->set_transport_id(0);
        cargo->set_unit_state("Attached", false);
        cargo->snap_presentation_transform();
        // A dead one still holds its place until it is taken out.
        if (cargo->destroyed()) return;

        spdlog::debug("Transport: entity #{} unloaded from transport #{} "
                     "(bone '{}')", cargo_id, entity_id(), cargo->attach_bone());

        // A stored unit hears OnRemoveFromStorage(carrier) instead (Moho 0x101d4530), and only
        // once.
        if (cargo->storage_engaged()) {
            cargo->leave_storage(*this, L);
            // It may have reserved bones all the same.
        } else if (cargo->lua_table_ref() >= 0 && lua_table_ref() >= 0) {
            // The same bone as when it was attached.
            const std::string bone_name = cargo->attach_bone();

            lua_rawgeti(L, LUA_REGISTRYINDEX, lua_table_ref());
            int transport_tbl = lua_gettop(L);
            lua_pushstring(L, "OnTransportDetach");
            lua_gettable(L, transport_tbl);
            if (lua_isfunction(L, -1)) {
                lua_pushvalue(L, transport_tbl); // self (transport)
                lua_pushstring(L, bone_name.c_str());
                lua_rawgeti(L, LUA_REGISTRYINDEX, cargo->lua_table_ref());
                if (lua_pcall(L, 3, 0, 0) != 0) {
                    spdlog::warn("OnTransportDetach error: {}",
                                 lua_tostring(L, -1));
                    lua_pop(L, 1);
                }
            } else {
                lua_pop(L, 1); // non-function
            }
            lua_pop(L, 1); // transport_tbl
        }

        cargo->clear_attach_bone();
        // After OnTransportDetach, which makes the unit immobile; OnLayerChange makes it mobile
        // again.
        cargo->restore_layer_after_transport(L);
}

void Unit::set_layer_with_callback(const std::string& new_layer, lua_State* L) {
    std::string old_layer = layer_;
    set_layer(new_layer);

    if (lua_table_ref() >= 0) {
        lua_rawgeti(L, LUA_REGISTRYINDEX, lua_table_ref());
        int tbl = lua_gettop(L);

        lua_pushstring(L, "Layer");
        lua_pushstring(L, new_layer.c_str());
        lua_rawset(L, tbl);

        lua_pushstring(L, "OnLayerChange");
        lua_gettable(L, tbl);
        if (lua_isfunction(L, -1)) {
            lua_pushvalue(L, tbl); // self
            lua_pushstring(L, new_layer.c_str());
            lua_pushstring(L, old_layer.c_str());
            if (lua_pcall(L, 3, 0, 0) != 0) {
                spdlog::warn("OnLayerChange error: {}", lua_tostring(L, -1));
                lua_pop(L, 1);
            }
        } else {
            lua_pop(L, 1); // non-function
        }
        lua_pop(L, 1); // tbl
    }
}

void Unit::set_paused(bool p) {
    // Exe 0x006ade80: what the blueprint allows, then the callback, then the flag.
    if (!original_command_caps_.count("RULEUCC_Pause") &&
        !original_toggle_caps_.count("RULEUTC_GenericToggle"))
        return;
    auto* sim = navigator_.sim_state();
    if (p != paused_ && sim && sim->lua_state())
        call_lua_method(sim->lua_state(), p ? "OnPaused" : "OnUnpaused");
    paused_ = p;
    request_ui_refresh();
}

bool Unit::script_says(lua_State* L, const char* question) const {
    if (!L || lua_table_ref() < 0) return false;
    const int top = lua_gettop(L);
    lua_rawgeti(L, LUA_REGISTRYINDEX, lua_table_ref());
    lua_pushstring(L, question);
    lua_gettable(L, -2);
    bool yes = false;
    if (lua_isfunction(L, -1)) {
        lua_pushvalue(L, -2);
        if (lua_pcall(L, 1, 1, 0) != 0) spdlog::warn("{} error: {}", question, lua_tostring(L, -1));
        else yes = lua_toboolean(L, -1) != 0;
    }
    lua_settop(L, top);
    return yes;
}

void Unit::call_lua_method(lua_State* L, const char* method_name) {
    if (lua_table_ref() < 0) return;
    lua_rawgeti(L, LUA_REGISTRYINDEX, lua_table_ref());
    int tbl = lua_gettop(L);
    lua_pushstring(L, method_name);
    lua_gettable(L, tbl);
    if (lua_isfunction(L, -1)) {
        lua_pushvalue(L, tbl); // self
        if (lua_pcall(L, 1, 0, 0) != 0) {
            spdlog::warn("{} error: {}", method_name, lua_tostring(L, -1));
            lua_pop(L, 1);
        }
    } else {
        lua_pop(L, 1); // non-function
    }
    lua_pop(L, 1); // tbl
}

void Unit::call_lua_method_with_entity(lua_State* L, const char* method_name,
                                        Entity* arg_entity) {
    if (lua_table_ref() < 0) return;
    lua_rawgeti(L, LUA_REGISTRYINDEX, lua_table_ref());
    int tbl = lua_gettop(L);
    lua_pushstring(L, method_name);
    lua_gettable(L, tbl);
    if (lua_isfunction(L, -1)) {
        lua_pushvalue(L, tbl); // self
        if (arg_entity && arg_entity->lua_table_ref() >= 0) {
            lua_rawgeti(L, LUA_REGISTRYINDEX, arg_entity->lua_table_ref());
        } else {
            lua_pushnil(L);
        }
        if (lua_pcall(L, 2, 0, 0) != 0) {
            spdlog::warn("{} error: {}", method_name, lua_tostring(L, -1));
            lua_pop(L, 1);
        }
    } else {
        lua_pop(L, 1); // non-function
    }
    lua_pop(L, 1); // tbl
}

void Unit::call_lua_method_bone_xyz(lua_State* L, const char* method_name,
                                     const std::string& bone_name, f32 x, f32 y,
                                     f32 z) {
    if (lua_table_ref() < 0) return;
    lua_rawgeti(L, LUA_REGISTRYINDEX, lua_table_ref());
    int tbl = lua_gettop(L);
    lua_pushstring(L, method_name);
    lua_gettable(L, tbl);
    if (lua_isfunction(L, -1)) {
        lua_pushvalue(L, tbl); // self
        lua_pushstring(L, bone_name.c_str());
        lua_pushnumber(L, x);
        lua_pushnumber(L, y);
        lua_pushnumber(L, z);
        if (lua_pcall(L, 5, 0, 0) != 0) {
            spdlog::warn("{} error: {}", method_name, lua_tostring(L, -1));
            lua_pop(L, 1);
        }
    } else {
        lua_pop(L, 1); // non-function
    }
    lua_pop(L, 1); // tbl
}

Manipulator* Unit::add_manipulator(std::unique_ptr<Manipulator> m) {
    m->set_owner(this);
    auto* raw = m.get();
    manipulators_.insert(
        std::upper_bound(manipulators_.begin(), manipulators_.end(),
                         raw->precedence(),
                         [](i32 p, const auto& o) { return p < o->precedence(); }),
        std::move(m));
    return raw;
}

void Unit::set_manipulator_precedence(Manipulator* m, i32 precedence) {
    const auto at = std::find_if(manipulators_.begin(), manipulators_.end(),
                                 [m](const auto& o) { return o.get() == m; });
    if (at == manipulators_.end()) return;
    auto held = std::move(*at);
    manipulators_.erase(at);
    held->set_precedence(precedence);
    add_manipulator(std::move(held));
}

// Weapons point to their turret's manipulator, and manipulators go first.
void Unit::forget_manipulator_in_weapons(const Manipulator* m) {
    if (const auto* aim = dynamic_cast<const AimManipulator*>(m)) {
        for (i32 i = 0; i < weapon_count(); ++i) {
            if (auto* w = get_weapon(i)) w->forget_aim_controller(aim);
        }
    }
}

void Unit::remove_manipulator(Manipulator* m) {
    for (auto it = manipulators_.begin(); it != manipulators_.end(); ++it) {
        if (it->get() == m) {
            forget_manipulator_in_weapons(m);
            manipulators_.erase(it);
            return;
        }
    }
}

// The arm turns to the unit's work by itself, and home when there is none (exe 0x0063d060). The
// scripts only set its arc.
void Unit::drive_builder_arm() {
    for (auto& m : manipulators_) {
        auto* arm = dynamic_cast<AimManipulator*>(m.get());
        if (!arm || !arm->is_builder_arm() || arm->is_destroyed() || !arm->enabled()) continue;
        if (!arm_aim_) {
            arm->go_home();
            continue;
        }
        const Vector3 from = entity_bone_world_position(*this, arm->muzzle_bone());
        arm->aim_along({arm_aim_->x - from.x, arm_aim_->y - from.y, arm_aim_->z - from.z});
    }
}

void Unit::tick_manipulators(f32 dt, lua_State* L) {
    // Back to the rest pose, then every manipulator writes its part, and at the end the bones
    // are put together once. A unit without manipulators keeps its pose; it is set once more
    // when the last one goes.
    bool have_manips = !manipulators_.empty();
    bool do_pose = have_manips || pose_dirty_;
    if (!do_pose) return;
    PROFILE_ZONE("Sim::pose");
    // If no manipulator has moved, the pose is the one of the last tick.
    static std::vector<std::array<f32, 16>> before; // one unit at a time
    before.clear();
    if (do_pose && !pose_local_.empty() && pose_local_.size() == rest_local_.size()) {
        if (!recompose_) before = pose_local_;
        pose_local_ = rest_local_;
        first_jumped_bone_ = kNoBoneJumped;
    }

    if (!is_killed()) drive_builder_arm();
    static const bool wait_trace = std::getenv("OSC_WAIT_TRACE") != nullptr;
    for (auto& m : manipulators_) {
        if (m->is_destroyed() || !(m->enabled() || m->ticks_disabled())) {
            // One that is switched off never arrives, so whoever waits for it waits for ever.
            if (wait_trace && m->waiting_thread_ref() >= 0) {
                spdlog::warn("WAITFOR stuck: a thread waits on a {} manipulator"
                             " — {}",
                             m->is_destroyed() ? "DESTROYED" : "DISABLED",
                             m->describe());
            }
            continue;
        }
        bool was_at_goal = m->is_at_goal();
        m->tick(dt);
        if (do_pose) m->apply_pose(); // write local delta(s) into pose_local_
        if (!was_at_goal && m->is_at_goal() && m->waiting_thread_ref() >= 0) {
            lua_pushstring(L, "osc_thread_mgr");
            lua_rawget(L, LUA_REGISTRYINDEX);
            auto* tmgr = static_cast<ThreadManager*>(lua_touserdata(L, -1));
            lua_pop(L, 1);
            if (tmgr) {
                if (wait_trace) {
                    spdlog::info("WAITFOR wake: {}", m->describe());
                }
                tmgr->wake_thread(m->waiting_thread_ref());
            }
            m->set_waiting_thread_ref(-2); // LUA_NOREF
        }
    }

    if (do_pose) {
        const bool same_pose =
            !before.empty() && std::memcmp(before.data(), pose_local_.data(),
                                           before.size() * sizeof(before[0])) == 0;
        if (!same_pose) compose_pose();
        pose_dirty_ = have_manips; // stays dirty while manipulators exist
    }

    // Those that call scripts come after the pose, because they read where the bones are. By
    // index, since a script may add one, and only while the unit is there.
    for (size_t i = 0; i < manipulators_.size(); ++i) {
        auto* m = manipulators_[i].get();
        if (!m || m->is_destroyed() || !m->enabled()) continue;
        m->tick_lua(dt, L);
        if (destroyed()) return;
    }

    // Clear the scripts' handles before they are freed.
    for (auto& m : manipulators_) {
        if (!m->is_destroyed()) continue;
        forget_manipulator_in_weapons(m.get());
        int ref = m->lua_wrapper_ref();
        if (ref >= 0) {
            lua_rawgeti(L, LUA_REGISTRYINDEX, ref);
            if (lua_istable(L, -1)) {
                lua_pushstring(L, "_c_object");
                lua_pushlightuserdata(L, nullptr);
                lua_rawset(L, -3);
            }
            lua_pop(L, 1);
            luaL_unref(L, LUA_REGISTRYINDEX, ref);
            m->set_lua_wrapper_ref(-2); // LUA_NOREF
        }
    }
    manipulators_.erase(
        std::remove_if(manipulators_.begin(), manipulators_.end(),
                        [](const auto& m) { return m->is_destroyed(); }),
        manipulators_.end());
}

void Unit::destroy_all_manipulators() {
    for (auto& m : manipulators_) forget_manipulator_in_weapons(m.get());
    manipulators_.clear();
}

void Unit::init_animated_bones() {
    if (!bone_data()) return;
    i32 count = bone_data()->bone_count();
    if (count <= 0) return;
    static constexpr std::array<f32, 16> IDENTITY = {
        1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    animated_bone_matrices_.assign(static_cast<size_t>(count), IDENTITY);
    world_pose_.assign(static_cast<size_t>(count), IDENTITY);

    // The rest pose of each bone relative to its parent, from the inverse bind matrices:
    // rest_local[i] = inverse(bind_world[parent]) * bind_world[i].
    const auto& bones = bone_data()->bones;
    std::vector<std::array<f32, 16>> bind_world(static_cast<size_t>(count));
    for (i32 i = 0; i < count; i++) {
        mat4_affine_inverse(bind_world[i].data(), bones[i].inverse_bind_pose.data());
    }
    rest_local_.assign(static_cast<size_t>(count), IDENTITY);
    for (i32 i = 0; i < count; i++) {
        i32 p = bones[i].parent_index;
        // As in compose_pose: only a parent that comes before.
        if (p >= 0 && p < i) {
            std::array<f32, 16> inv_parent;
            mat4_affine_inverse(inv_parent.data(), bind_world[p].data());
            mat4_mul(rest_local_[i].data(), inv_parent.data(), bind_world[i].data());
        } else {
            rest_local_[i] = bind_world[i];
        }
    }
    pose_local_ = rest_local_;
    compose_pose();
}

Vector3 Unit::direction_in_bone(const Vector3& world_dir, i32 bone) const {
    const auto& q = orientation();
    const Vector3 v = quat_rotate({-q.x, -q.y, -q.z, q.w}, world_dir);
    if (!bone_data() || bone < 0 ||
        static_cast<size_t>(bone) >= pose_local_.size())
        return v;
    const auto& bones = bone_data()->bones;
    auto m = pose_local_[static_cast<size_t>(bone)];
    for (i32 b = bone, p = bones[static_cast<size_t>(b)].parent_index;
         p >= 0 && p < b; b = p, p = bones[static_cast<size_t>(b)].parent_index) {
        std::array<f32, 16> up;
        mat4_mul(up.data(), pose_local_[static_cast<size_t>(p)].data(), m.data());
        m = up;
    }
    const auto along = [&](int axis) {
        const f32 x = m[axis * 4], y = m[axis * 4 + 1], z = m[axis * 4 + 2];
        const f32 len = std::sqrt(x * x + y * y + z * z);
        return len > 0 ? (v.x * x + v.y * y + v.z * z) / len : 0.0f;
    };
    return {along(0), along(1), along(2)};
}

bool Unit::bone_points_up_or_down(i32 bone) const {
    const auto* bd = bone_data();
    if (!bd || !bd->is_valid(bone)) return false;
    const auto& rest = bd->bones[static_cast<size_t>(bone)].world_rotation;
    return std::abs(quat_rotate(rest, {0, 0, 1}).y) > 0.707f;
}

void Unit::compose_pose() {
    auto* bd = bone_data();
    if (!bd || pose_local_.empty()) return;
    const auto& bones = bd->bones;
    size_t n = std::min({pose_local_.size(), animated_bone_matrices_.size(),
                         world_pose_.size(), bones.size()});
    for (size_t i = 0; i < n; i++) {
        i32 p = bones[i].parent_index;
        // Parents come before children; without one it is a root.
        if (p >= 0 && static_cast<size_t>(p) < i) {
            mat4_mul(world_pose_[i].data(), world_pose_[static_cast<size_t>(p)].data(),
                     pose_local_[i].data());
        } else {
            world_pose_[i] = pose_local_[i];
        }
    }
    palette_stale_ = true;
    recompose_ = false;
    ++pose_revision_;
}

void Unit::make_palette() const {
    palette_stale_ = false;
    const auto* bd = bone_data();
    if (!bd) return;
    const auto& bones = bd->bones;
    const size_t n = std::min({pose_local_.size(), animated_bone_matrices_.size(),
                               world_pose_.size(), bones.size()});
    for (size_t i = 0; i < n; i++) {
        mat4_mul(animated_bone_matrices_[i].data(), world_pose_[i].data(),
                 bones[i].inverse_bind_pose.data());
        // A hidden bone has no size, so what hangs on it is not seen. Its children keep their
        // own.
        if (!hidden_bones_.empty() && is_bone_hidden(static_cast<i32>(i))) {
            auto& sk = animated_bone_matrices_[i];
            sk[0] = sk[1] = sk[2] = 0.0f;
            sk[4] = sk[5] = sk[6] = 0.0f;
            sk[8] = sk[9] = sk[10] = 0.0f;
        }
    }
}

void Unit::record_damage(u32 attacker_id, f32 amount) {
    for (auto& [id, dmg] : damage_contributions_) {
        if (id == attacker_id) { dmg += amount; return; }
    }
    damage_contributions_.emplace_back(attacker_id, amount);
}

} // namespace osc::sim
