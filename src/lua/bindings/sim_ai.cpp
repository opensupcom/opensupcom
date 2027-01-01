/// The army's brain (66 methods) and the platoon (49). One file, because a platoon answers much
/// of what its brain answers with the same functions.
#include "lua/bindings/moho_internal.hpp"

#include <cctype>
#include <cmath>
#include <cstring>
#include <limits>

#include "core/same_word.hpp"
#include "sim/army_brain.hpp"
#include "sim/platoon.hpp"
#include "sim/unit.hpp"
#include "sim/sim_state.hpp"
#include "sim/entity_registry.hpp"
#include "sim/unit_command.hpp"
#include "sim/economy_event.hpp"
#include "sim/weapon.hpp"
#include "lua/category_utils.hpp"
#include "lua/enum_word.hpp"
#include "map/terrain.hpp"
#include "map/pathfinder.hpp"
#include "map/pathfinding_grid.hpp"
#include "map/visibility_grid.hpp"
#include "lua/moho_bindings.hpp"

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <map>
#include <optional>
#include <string_view>
#include <utility>
#include <vector>

namespace osc::lua {

/// How long GetCurrentUnits takes, for the log. OSC_GCU_SHADOW=1 also runs a scan over all
/// units beside it and compares; what the script gets is the same either way.
GetCurrentUnitsStats& get_current_units_stats() {
    static GetCurrentUnitsStats s;
    return s;
}

static bool gcu_shadow_enabled() {
    static const bool on = [] {
        const char* e = std::getenv("OSC_GCU_SHADOW");
        return e && e[0] != '\0' && std::strcmp(e, "0") != 0 &&
               std::strcmp(e, "false") != 0;
    }();
    return on;
}

/// For the log: with which plan data platoons gave up at once.
static std::map<std::string, u64> g_disband_fast;
const std::map<std::string, u64>& disband_fast_census() { return g_disband_fast; }

static int brain_GetArmyIndex(lua_State* L) {
    auto* brain = check_brain(L);
    lua_pushnumber(L, brain ? brain->index() + 1 : 0); // 1-based for Lua
    return 1;
}

static int brain_GetFactionIndex(lua_State* L) {
    auto* brain = check_brain(L);
    lua_pushnumber(L, brain ? brain->faction() : 1);
    return 1;
}

static int brain_GetArmyStartPos(lua_State* L) {
    auto* brain = check_brain(L);
    if (!brain) {
        lua_pushnumber(L, 0);
        lua_pushnumber(L, 0);
        return 2;
    }
    // x and z, without the height.
    const auto& pos = brain->start_position();
    lua_pushnumber(L, pos.x);
    lua_pushnumber(L, pos.z);
    return 2;
}

// Scripts get rates per tick, as in retail; ours are per second. The AI compares them with
// fixed numbers. What is stored is no rate and stays as it is.
static constexpr f64 kEconomyRatePerTick = sim::SimState::SECONDS_PER_TICK;

static int brain_GetEconomyIncome(lua_State* L) {
    auto* brain = check_brain(L);
    const char* res = luaL_checkstring(L, 2);
    lua_pushnumber(
        L, brain ? brain->get_economy_income(res) * kEconomyRatePerTick : 0.0);
    return 1;
}

static int brain_GetEconomyRequested(lua_State* L) {
    auto* brain = check_brain(L);
    const char* res = luaL_checkstring(L, 2);
    lua_pushnumber(
        L,
        brain ? brain->get_economy_requested(res) * kEconomyRatePerTick : 0.0);
    return 1;
}

// What was used, as the original reckons it (exe 0x00596536).
static int brain_GetEconomyUsage(lua_State* L) {
    auto* brain = check_brain(L);
    const char* res = luaL_checkstring(L, 2);
    lua_pushnumber(
        L, brain ? brain->get_economy_usage(res) * kEconomyRatePerTick : 0.0);
    return 1;
}

static int brain_GetEconomyTrend(lua_State* L) {
    auto* brain = check_brain(L);
    const char* res = luaL_checkstring(L, 2);
    lua_pushnumber(
        L, brain ? brain->get_economy_trend(res) * kEconomyRatePerTick : 0.0);
    return 1;
}

static int brain_GetEconomyStored(lua_State* L) {
    auto* brain = check_brain(L);
    const char* res = luaL_checkstring(L, 2);
    lua_pushnumber(L, brain ? brain->get_economy_stored(res) : 0.0);
    return 1;
}

static int brain_GetEconomyStoredRatio(lua_State* L) {
    auto* brain = check_brain(L);
    const char* res = luaL_checkstring(L, 2);
    lua_pushnumber(L, brain ? brain->get_economy_stored_ratio(res) : 1.0);
    return 1;
}

static int brain_GiveResource(lua_State* L) {
    auto* brain = check_brain(L);
    if (!brain) return 0;
    const char* res = luaL_checkstring(L, 2);
    f64 amount = luaL_checknumber(L, 3);
    if (std::strcmp(res, "ENERGY") == 0 || std::strcmp(res, "Energy") == 0)
        brain->give_resources(0, amount);
    else if (std::strcmp(res, "MASS") == 0 || std::strcmp(res, "Mass") == 0)
        brain->give_resources(amount, 0);
    return 0;
}

static int brain_TakeResource(lua_State* L) {
    auto* brain = check_brain(L);
    const char* resource = luaL_checkstring(L, 2);
    const f64 wanted = std::max(0.0, static_cast<f64>(luaL_checknumber(L, 3)));
    f64 taken = 0.0;
    if (brain) {
        auto& economy = brain->economy();
        auto take = [&](auto& state) {
            taken = std::min(wanted, state.stored);
            state.stored -= taken;
        };
        if (std::strcmp(resource, "ENERGY") == 0 ||
            std::strcmp(resource, "Energy") == 0)
            take(economy.energy);
        else if (std::strcmp(resource, "MASS") == 0 ||
                 std::strcmp(resource, "Mass") == 0)
            take(economy.mass);
    }
    lua_pushnumber(L, taken);
    return 1;
}

/// True when there is an enemy army that is neither defeated nor civilian.
static int brain_IsOpponentAIRunning(lua_State* L) {
    auto* brain = check_brain(L);
    auto* sim = get_sim(L);
    if (!brain || !sim) { lua_pushboolean(L, 0); return 1; }
    i32 my_army = brain->index();
    for (size_t i = 0; i < sim->army_count(); ++i) {
        if (static_cast<i32>(i) == my_army) continue;
        auto* other = sim->get_army(static_cast<i32>(i));
        if (!other) continue;
        if (other->is_civilian()) continue;
        if (other->is_out_of_game()) continue;
        lua_pushboolean(L, 1);
        return 1;
    }
    lua_pushboolean(L, 0);
    return 1;
}

static int brain_GetCurrentUnits(lua_State* L) {
    // Exactly self and a category, as in retail (Moho 0x1017941c).
    if (lua_gettop(L) != 2)
        return luaL_error(L, "GetCurrentUnits: expected (self, category)");

    auto* brain = check_brain(L);
    auto* sim = get_sim(L);
    if (!brain || !sim) { lua_pushnumber(L, 0); return 1; }

    if (osc::lua::is_category(L, 2)) {
        int cat_idx = 2;
        i32 count = 0;
        // From the table of counts by blueprint, not from a scan (Moho 0x101793f0). Unfinished
        // units are not in that table.
        auto& stats = get_current_units_stats();
        using clock = std::chrono::steady_clock;
        const auto t0 = clock::now();
        for (const auto& [bp, row] : brain->blueprint_stats()) {
            const f64 n = row.get("Units_Active");
            if (n == 0) continue;
            if (osc::lua::unit_matches_category(L, cat_idx, row.categories))
                count += static_cast<i32>(n);
        }
        const auto t1 = clock::now();
        stats.calls++;
        stats.map_ns += static_cast<u64>(
            std::chrono::duration_cast<std::chrono::nanoseconds>(t1 - t0)
                .count());

        // The scan, for the comparison only.
        if (gcu_shadow_enabled()) {
            i32 scan_count = 0;
            const auto s0 = clock::now();
            sim->entity_registry().for_each([&](const sim::Entity& e) {
                if (e.army() == brain->index() && !e.destroyed() && e.is_unit()) {
                    auto* u = static_cast<const sim::Unit*>(&e);
                    if (u->is_being_built()) return;
                    if (osc::lua::unit_matches_category(L, cat_idx,
                                                        u->categories()))
                        scan_count++;
                }
            });
            const auto s1 = clock::now();
            stats.shadow_calls++;
            stats.scan_ns += static_cast<u64>(
                std::chrono::duration_cast<std::chrono::nanoseconds>(s1 - s0)
                    .count());
            if (scan_count != count) {
                stats.mismatches++;
                stats.mismatch_sum += static_cast<i64>(count) - scan_count;
            }
        }
        lua_pushnumber(L, count);
        return 1;
    }
    return luaL_error(L, "GetCurrentUnits: argument 2 must be a category");
}

// brain:NumCurrentlyBuilding(unitCat, builderCat): how many of this army's units of
// builderCat are Building or Upgrading and have a unit of unitCat in focus. It counts who
// builds, so two at one building are two, and who only repairs is none (exe 0x005926bc to
// 0x00592703).
static int brain_NumCurrentlyBuilding(lua_State* L) {
    auto* brain = check_brain(L);
    auto* sim = get_sim(L);
    i32 count = 0;
    if (brain && sim && osc::lua::is_category(L, 2) &&
        osc::lua::is_category(L, 3)) {
        sim->entity_registry().for_each_unit([&](const sim::Entity& e) {
            if (e.dead_or_going() || !e.is_unit() || e.army() != brain->index())
                return;
            auto* builder = static_cast<const sim::Unit*>(&e);
            if (!builder->is_building()) return;
            if (!osc::lua::unit_matches_category(L, 3, builder->categories()))
                return;
            auto* te = sim->entity_registry().find(builder->build_target_id());
            if (!te || !te->is_unit()) return;
            auto* target = static_cast<sim::Unit*>(te);
            if (osc::lua::unit_matches_category(L, 2, target->categories()))
                count++;
        });
    }
    lua_pushnumber(L, count);
    return 1;
}

static int brain_GetListOfUnits(lua_State* L) {
    auto* brain = check_brain(L);
    auto* sim = get_sim(L);
    if (!brain || !sim) {
        lua_newtable(L);
        return 1;
    }

    // Retail's order: category, idle, built.
    if (!osc::lua::is_category(L, 2))
        return luaL_error(L, "GetListOfUnits: argument 2 must be a category");
    const bool need_idle = lua_toboolean(L, 3) != 0;
    const bool require_built =
        lua_gettop(L) >= 4 && lua_toboolean(L, 4) != 0;

    auto entities = brain->get_units(sim->entity_registry());

    lua_newtable(L);
    int idx = 1;
    for (auto* entity : entities) {
        if (!entity || entity->dead_or_going()) continue;
        if (entity->lua_table_ref() < 0) continue;
        if (!entity->is_unit()) continue;
        auto* unit = static_cast<sim::Unit*>(entity);
        if (require_built && unit->is_being_built()) continue;
        if (need_idle &&
            (!unit->command_queue().empty() || unit->is_building() ||
             unit->is_being_built() || unit->is_repairing() ||
             unit->is_capturing()))
            continue;
        if (!osc::lua::unit_matches_category(L, 2, unit->categories()))
            continue;

        lua_pushnumber(L, idx++);
        lua_rawgeti(L, LUA_REGISTRYINDEX, entity->lua_table_ref());
        lua_rawset(L, -3);
    }
    return 1;
}

static sim::Vector3 read_position(lua_State* L, int index) {
    sim::Vector3 result{};
    if (!lua_istable(L, index)) return result;
    lua_rawgeti(L, index, 1);
    result.x = static_cast<f32>(lua_tonumber(L, -1));
    lua_pop(L, 1);
    lua_rawgeti(L, index, 2);
    result.y = static_cast<f32>(lua_tonumber(L, -1));
    lua_pop(L, 1);
    lua_rawgeti(L, index, 3);
    result.z = static_cast<f32>(lua_tonumber(L, -1));
    lua_pop(L, 1);
    return result;
}

static bool unit_is_idle(const sim::Unit& unit) {
    return unit.command_queue().empty() && !unit.is_building() &&
           !unit.is_being_built() && !unit.is_repairing() &&
           !unit.is_capturing();
}

// brain:FindUnit(category, needToBeIdle) -> the first by entity id, or nil.
static int brain_FindUnit(lua_State* L) {
    auto* brain = check_brain(L);
    auto* sim = get_sim(L);
    if (!brain || !sim || !osc::lua::is_category(L, 2)) {
        lua_pushnil(L);
        return 1;
    }
    const bool need_idle = lua_toboolean(L, 3) != 0;
    for (auto* entity : brain->get_units(sim->entity_registry())) {
        if (!entity || entity->dead_or_going() || !entity->is_unit() ||
            entity->lua_table_ref() < 0)
            continue;
        auto* unit = static_cast<sim::Unit*>(entity);
        if (unit->is_being_built()) continue;
        if (need_idle && !unit_is_idle(*unit)) continue;
        if (!osc::lua::unit_matches_category(L, 2, unit->categories()))
            continue;
        lua_rawgeti(L, LUA_REGISTRYINDEX, unit->lua_table_ref());
        return 1;
    }
    lua_pushnil(L);
    return 1;
}

/// It is on its way (exe 0x006ae7a0), or its first order builds something or is one of a script
/// (0x005a5f50). One that only helps another factory is free.
static bool factory_at_work(const sim::Unit& factory) {
    if (factory.is_mobile() && factory.navigator().is_under_way()) return true;
    if (factory.command_queue().empty()) return false;
    switch (factory.command_queue().front().type) {
    case sim::CommandType::BuildFactory:
    case sim::CommandType::BuildMobile:
    case sim::CommandType::Upgrade:
    case sim::CommandType::Enhance:
    case sim::CommandType::Script: return true;
    default: return false;
    }
}

// brain:GetAvailableFactories([position, radius]): the finished ones that stand and have nothing
// to build (exe 0x00581990). A radius of 0 is the whole map.
static int brain_GetAvailableFactories(lua_State* L) {
    auto* brain = check_brain(L);
    auto* sim = get_sim(L);
    const int arg_count = lua_gettop(L);
    const bool spatial = arg_count == 3 && lua_istable(L, 2);
    const sim::Vector3 centre = spatial ? read_position(L, 2) : sim::Vector3{};
    const f32 radius = spatial ? std::max(0.0f, static_cast<f32>(lua_tonumber(L, 3)))
                               : 0.0f;
    lua_newtable(L);
    if (!brain || !sim) return 1;

    const f32 radius_sq = radius * radius;
    int out = 1;
    for (auto* entity : brain->get_units(sim->entity_registry())) {
        if (!entity || entity->dead_or_going() || !entity->is_unit() ||
            entity->lua_table_ref() < 0)
            continue;
        auto* unit = static_cast<sim::Unit*>(entity);
        if (!unit->has_category("FACTORY") || unit->has_category("MOBILE") ||
            unit->is_being_built() || factory_at_work(*unit))
            continue;
        if (radius > 0) {
            const f32 dx = unit->position().x - centre.x;
            const f32 dz = unit->position().z - centre.z;
            if (dx * dx + dz * dz > radius_sq) continue;
        }
        lua_rawgeti(L, LUA_REGISTRYINDEX, unit->lua_table_ref());
        lua_rawseti(L, -2, out++);
    }
    return 1;
}

static int create_complete_unit(lua_State* L, sim::ArmyBrain* brain,
                                const char* blueprint, f32 x, f32 z) {
    auto* sim = get_sim(L);
    if (!sim || !brain || !blueprint) {
        lua_pushnil(L);
        return 1;
    }
    const f32 y = sim->terrain() ? sim->terrain()->get_surface_height(x, z) : 0.0f;
    lua_getglobal(L, "CreateUnitHPR");
    lua_pushstring(L, blueprint);
    lua_pushnumber(L, brain->index() + 1);
    lua_pushnumber(L, x);
    lua_pushnumber(L, y);
    lua_pushnumber(L, z);
    lua_pushnumber(L, 0.0);
    lua_pushnumber(L, 0.0);
    lua_pushnumber(L, 0.0);
    if (lua_pcall(L, 8, 1, 0) != 0) return lua_error(L);
    return 1;
}

// For armies that begin with buildings.
static int brain_CreateResourceBuildingNearest(lua_State* L) {
    auto* brain = check_brain(L);
    auto* sim = get_sim(L);
    const char* blueprint = lua_isstring(L, 2) ? lua_tostring(L, 2) : nullptr;
    if (!brain || !sim || !blueprint) { lua_pushnil(L); return 1; }
    const f32 x = static_cast<f32>(lua_tonumber(L, 3));
    const f32 z = static_cast<f32>(lua_tonumber(L, 4));
    const sim::ResourceDeposit* best = nullptr;
    f32 best_d2 = std::numeric_limits<f32>::infinity();
    for (const auto& deposit : sim->resource_deposits()) {
        if (!sim->can_build_at(blueprint, deposit.x, deposit.z, 0,
                               brain->index()))
            continue;
        const f32 dx = deposit.x - x, dz = deposit.z - z;
        const f32 d2 = dx * dx + dz * dz;
        if (d2 < best_d2) {
            best_d2 = d2;
            best = &deposit;
        }
    }
    if (!best) { lua_pushnil(L); return 1; }
    return create_complete_unit(L, brain, blueprint, best->x, best->z);
}

static int brain_CreateUnitNearSpot(lua_State* L) {
    auto* brain = check_brain(L);
    auto* sim = get_sim(L);
    const char* blueprint = lua_isstring(L, 2) ? lua_tostring(L, 2) : nullptr;
    if (!brain || !sim || !blueprint) { lua_pushnil(L); return 1; }
    f32 x = static_cast<f32>(lua_tonumber(L, 3));
    f32 z = static_cast<f32>(lua_tonumber(L, 4));
    if (!sim->find_valid_build_site(blueprint, x, z, brain->index(), 0,
                                    &x, &z, 16.0f, 1)) {
        lua_pushnil(L);
        return 1;
    }
    return create_complete_unit(L, brain, blueprint, x, z);
}

/// What an army is to ours. One's own counts as an ally, and who has no army is neutral
/// (exe 0x0057ff00).
static sim::Alliance alliance_with(const sim::ArmyBrain& ours, i32 army) {
    if (army < 0) return sim::Alliance::Neutral;
    return army == ours.index() ? sim::Alliance::Ally : ours.get_alliance(army);
}

/// The units that GetUnitsAroundPoint and GetNumUnitsAroundPoint(category, position, radius [,
/// alliance]) speak of, by ascending id. Without the word they are everybody's (exe 0x005951ae,
/// 0x00594e46): the storm of a dying Ythotha picks its target from that. Raises for a wrong
/// word.
static std::vector<const sim::Unit*> units_around_point(lua_State* L,
                                                        const sim::ArmyBrain& brain,
                                                        const sim::SimState& sim) {
    const int args = lua_gettop(L);
    // The category is the first category, the position the next table after it.
    int cat_arg = 0;
    for (int i = 2; i <= args && cat_arg == 0; i++)
        if (osc::lua::is_category(L, i)) cat_arg = i;
    int pos_arg = 0;
    for (int i = cat_arg > 0 ? cat_arg + 1 : 2; i <= args && pos_arg == 0; i++)
        if (lua_istable(L, i)) pos_arg = i;

    f32 px = 0, pz = 0;
    if (pos_arg > 0) {
        lua_rawgeti(L, pos_arg, 1);
        lua_rawgeti(L, pos_arg, 3);
        if (lua_isnumber(L, -2)) {
            px = static_cast<f32>(lua_tonumber(L, -2));
            pz = static_cast<f32>(lua_tonumber(L, -1));
        } else {
            pos_arg = 0; // some other table
        }
        lua_pop(L, 2);
    }
    const int radius_arg = pos_arg > 0 ? pos_arg + 1 : 4;
    f32 radius = static_cast<f32>(lua_tonumber(L, radius_arg));
    if (radius <= 0) radius = 1.0f;

    // A nil that is handed over is a wrong word and not a missing one.
    const bool everybody = args <= radius_arg;
    const sim::Alliance wanted = everybody ? sim::Alliance::Neutral
                                           : osc::lua::alliance_word(L, radius_arg + 1);

    std::vector<const sim::Unit*> units;
    for (u32 id : sim.entity_registry().collect_in_radius(
             px, pz, radius, sim::EntityRegistry::Among::Units)) {
        const auto* entity = sim.entity_registry().find(id);
        if (!entity || !entity->is_unit() || entity->dead_or_going()) continue;
        const auto& unit = static_cast<const sim::Unit&>(*entity);
        if (!everybody && alliance_with(brain, unit.army()) != wanted) continue;
        // Another army's unit is found by its blip, in sight or not (FAF 0x0057b2e4).
        if (!sim.knows_of(unit, static_cast<u32>(brain.index()))) continue;
        if (unit.lua_table_ref() < 0) continue;
        if (cat_arg > 0 &&
            !osc::lua::unit_matches_category(L, cat_arg, unit.categories()))
            continue;
        units.push_back(&unit);
    }
    return units;
}

static int brain_GetUnitsAroundPoint(lua_State* L) {
    const auto* brain = check_brain(L);
    const auto* sim = get_sim(L);
    if (!brain || !sim) {
        lua_newtable(L);
        return 1;
    }
    const auto units = units_around_point(L, *brain, *sim);
    lua_newtable(L);
    int n = 0;
    for (const auto* unit : units) {
        lua_rawgeti(L, LUA_REGISTRYINDEX, unit->lua_table_ref());
        lua_rawseti(L, -2, ++n);
    }
    return 1;
}

static int brain_GetArmyStat(lua_State* L) {
    auto* brain = check_brain(L);
    if (!brain) {
        lua_newtable(L);
        lua_pushstring(L, "Value"); lua_pushnumber(L, 0); lua_rawset(L, -3);
        return 1;
    }
    const char* stat_name = luaL_checkstring(L, 2);
    f64 def_val = 0;
    if (lua_isnumber(L, 3)) {
        def_val = lua_tonumber(L, 3);
    }
    f64 val = brain->get_stat(stat_name, def_val);
    lua_newtable(L);
    lua_pushstring(L, "Value"); lua_pushnumber(L, val); lua_rawset(L, -3);
    return 1;
}

static int brain_SetArmyStat(lua_State* L) {
    auto* brain = check_brain(L);
    if (!brain) return 0;
    const char* stat_name = luaL_checkstring(L, 2);
    f64 value = luaL_checknumber(L, 3);
    brain->set_stat(stat_name, value);
    return 0;
}

// GetBlueprintStat(self, statName, category) -> number, summed over the blueprints of the
// category (Moho 0x10179240). 0 for a stat that nobody has written.
static int brain_GetBlueprintStat(lua_State* L) {
    if (lua_gettop(L) != 3)
        return luaL_error(
            L, "GetBlueprintStat: expected (self, statName, category)");
    auto* brain = check_brain(L);
    if (!brain) { lua_pushnumber(L, 0); return 1; }
    const char* stat_name = luaL_checkstring(L, 2);
    if (!osc::lua::is_category(L, 3))
        return luaL_error(L, "GetBlueprintStat: argument 3 must be a category");
    const std::string stat = stat_name;
    f64 val = 0;
    for (const auto& [bp, row] : brain->blueprint_stats()) {
        const f64 n = row.get(stat);
        if (n == 0) continue;
        if (osc::lua::unit_matches_category(L, 3, row.categories)) val += n;
    }
    lua_pushnumber(L, val);
    return 1;
}

namespace {

bool push_average_joe_template(lua_State* L) {
    lua_getglobal(L, "AIPersonalityTemplate");
    if (!lua_istable(L, -1)) {
        lua_pop(L, 1);
        return false;
    }
    const int templates = lua_gettop(L);
    const int count = luaL_getn(L, templates);
    for (int i = 1; i <= count; ++i) {
        lua_rawgeti(L, templates, i);
        if (!lua_istable(L, -1)) {
            lua_pop(L, 1);
            continue;
        }
        lua_rawgeti(L, -1, 1);
        const bool match = lua_isstring(L, -1) &&
                           std::strcmp(lua_tostring(L, -1), "AverageJoe") == 0;
        lua_pop(L, 1);
        if (match) {
            lua_remove(L, templates);
            return true;
        }
        lua_pop(L, 1);
    }
    lua_pop(L, 1);
    return false;
}

constexpr f64 kPersonalityDifficulty = 0.5;

f64 personality_pair_average(lua_State* L, int template_index) {
    lua_pushstring(L, "__template");
    lua_rawget(L, 1);
    if (!lua_istable(L, -1)) {
        lua_pop(L, 1);
        return 0.0;
    }
    lua_rawgeti(L, -1, template_index);
    lua_remove(L, -2);
    if (!lua_istable(L, -1)) {
        lua_pop(L, 1);
        return 0.0;
    }
    lua_rawgeti(L, -1, 1);
    const f64 low = lua_tonumber(L, -1);
    lua_pop(L, 1);
    lua_rawgeti(L, -1, 2);
    const f64 high = lua_tonumber(L, -1);
    lua_pop(L, 2);
    // Every number of a personality is the middle of its range (exe 0x005bdb8f).
    return (1.0 - kPersonalityDifficulty) * low +
           kPersonalityDifficulty * high;
}

int personality_AdjustDelay(lua_State* L) {
    const i32 base = static_cast<i32>(lua_tonumber(L, 2));
    const i32 divisor = static_cast<i32>(lua_tonumber(L, 3));
    const f32 adjustment =
        (1.0f - static_cast<f32>(kPersonalityDifficulty)) *
        static_cast<f32>(base * divisor);
    lua_pushnumber(L, base + static_cast<i32>(std::nearbyint(adjustment)));
    return 1;
}

template <int TemplateIndex>
int personality_AveragePair(lua_State* L) {
    lua_pushnumber(L, personality_pair_average(L, TemplateIndex));
    return 1;
}

template <int TemplateIndex>
int personality_TemplateString(lua_State* L) {
    lua_pushstring(L, "__template");
    lua_rawget(L, 1);
    if (!lua_istable(L, -1)) {
        lua_pop(L, 1);
        lua_pushnil(L);
        return 1;
    }
    lua_rawgeti(L, -1, TemplateIndex);
    lua_remove(L, -2);
    return 1;
}

template <int TemplateIndex>
int personality_TemplateList(lua_State* L) {
    lua_pushstring(L, "__template");
    lua_rawget(L, 1);
    if (!lua_istable(L, -1)) {
        lua_pop(L, 1);
        lua_newtable(L);
        return 1;
    }
    lua_rawgeti(L, -1, TemplateIndex);
    lua_remove(L, -2);
    const int source = lua_gettop(L);

    lua_newtable(L);
    const int result = lua_gettop(L);
    if (lua_istable(L, source)) {
        const int count = luaL_getn(L, source);
        for (int i = 1; i <= count; ++i) {
            lua_rawgeti(L, source, i);
            lua_rawseti(L, result, i);
        }
    }
    lua_remove(L, source);
    return 1;
}

int personality_GetDifficulty(lua_State* L) {
    (void)L;
    lua_pushnumber(L, kPersonalityDifficulty);
    return 1;
}

} // namespace

namespace {

constexpr u64 personality_stack_count(int count) { return u64{1} << count; }

} // namespace

// All 35 rows of CAiPersonality. The indices are those of the scripts' AIPersonalityTemplate.
// The two lists are new tables on every call (exe 0x005c2950).
// clang-format off
const MethodEntry aipersonality_methods[] = {
    {"AdjustDelay", personality_AdjustDelay, personality_stack_count(3), "0x5c14c0: base + rounded (1-difficulty)*base*divisor"},
    {"GetAirUnitsEmphasis", personality_AveragePair<19>, personality_stack_count(1), "0x5c2b20: interpolate template pair 19"},
    {"GetArmySize", personality_AveragePair<3>, personality_stack_count(1), "0x5c1690: interpolate template pair 3"},
    {"GetAttackFrequency", personality_AveragePair<5>, personality_stack_count(1), "0x5c1910: interpolate template pair 5"},
    {"GetBotUnitsEmphasis", personality_AveragePair<21>, personality_stack_count(1), "0x5c2da0: interpolate template pair 21"},
    {"GetChatFrequency", personality_AveragePair<33>, personality_stack_count(1), "0x5c3d30: interpolate template pair 33"},
    {"GetChatPersonality", personality_TemplateString<2>, personality_stack_count(1), "0x5c1280: template string 2"},
    {"GetCoordinatedAttacks", personality_AveragePair<9>, personality_stack_count(1), "0x5c1e10: interpolate template pair 9"},
    {"GetCounterForces", personality_AveragePair<7>, personality_stack_count(1), "0x5c1b90: interpolate template pair 7"},
    {"GetDefenseDriven", personality_AveragePair<13>, personality_stack_count(1), "0x5c2310: interpolate template pair 13"},
    {"GetDifficulty", personality_GetDifficulty, personality_stack_count(1), "0x5c13a0: shared interpolation factor at personality+0x178"},
    {"GetDirectDamageEmphasis", personality_AveragePair<25>, personality_stack_count(1), "0x5c32a0: interpolate template pair 25"},
    {"GetEconomyDriven", personality_AveragePair<14>, personality_stack_count(1), "0x5c2450: interpolate template pair 14"},
    {"GetExpansionDriven", personality_AveragePair<10>, personality_stack_count(1), "0x5c1f50: interpolate template pair 10"},
    {"GetFactoryTycoon", personality_AveragePair<15>, personality_stack_count(1), "0x5c2590: interpolate template pair 15"},
    {"GetFavouriteStructures", personality_TemplateList<18>, personality_stack_count(1), "0x5c2950: fresh 1-based copy of template list 18"},
    {"GetFavouriteUnits", personality_TemplateList<27>, personality_stack_count(1), "0x5c3520: fresh 1-based copy of template list 27"},
    {"GetFormationUse", personality_AveragePair<30>, personality_stack_count(1), "0x5c3970: interpolate template pair 30"},
    {"GetInDirectDamageEmphasis", personality_AveragePair<26>, personality_stack_count(1), "0x5c33e0: interpolate template pair 26"},
    {"GetIntelBuildingTycoon", personality_AveragePair<16>, personality_stack_count(1), "0x5c26d0: interpolate template pair 16"},
    {"GetIntelGathering", personality_AveragePair<8>, personality_stack_count(1), "0x5c1cd0: interpolate template pair 8"},
    {"GetPersonalityName", personality_TemplateString<1>, personality_stack_count(1), "0x5c1160: template string 1"},
    {"GetPlatoonSize", personality_AveragePair<4>, personality_stack_count(1), "0x5c17d0: interpolate template pair 4; scalar return"},
    {"GetQuittingTendency", personality_AveragePair<32>, personality_stack_count(1), "0x5c3bf0: interpolate template pair 32"},
    {"GetRepeatAttackFrequency", personality_AveragePair<6>, personality_stack_count(1), "0x5c1a50: interpolate template pair 6"},
    {"GetSeaUnitsEmphasis", personality_AveragePair<22>, personality_stack_count(1), "0x5c2ee0: interpolate template pair 22"},
    {"GetSpecialtyForcesEmphasis", personality_AveragePair<23>, personality_stack_count(1), "0x5c3020: interpolate template pair 23"},
    {"GetSuperWeaponTendency", personality_AveragePair<17>, personality_stack_count(1), "0x5c2810: interpolate template pair 17"},
    {"GetSupportUnitsEmphasis", personality_AveragePair<24>, personality_stack_count(1), "0x5c3160: interpolate template pair 24"},
    {"GetSurvivalEmphasis", personality_AveragePair<28>, personality_stack_count(1), "0x5c36f0: interpolate template pair 28"},
    {"GetTankUnitsEmphasis", personality_AveragePair<20>, personality_stack_count(1), "0x5c2c60: interpolate template pair 20"},
    {"GetTargetSpread", personality_AveragePair<31>, personality_stack_count(1), "0x5c3ab0: interpolate template pair 31"},
    {"GetTeamSupport", personality_AveragePair<29>, personality_stack_count(1), "0x5c3830: interpolate template pair 29"},
    {"GetTechAdvancement", personality_AveragePair<11>, personality_stack_count(1), "0x5c2090: interpolate template pair 11"},
    {"GetUpgradesDriven", personality_AveragePair<12>, personality_stack_count(1), "0x5c21d0: interpolate template pair 12"},
    {nullptr, nullptr},
};
// clang-format on

// brain:GetPersonality(): always the template's "AverageJoe", whatever AI the lobby chose (exe
// 0x005bde10).
static int brain_GetPersonality(lua_State* L) {
    if (!lua_istable(L, 1)) {
        lua_pushnil(L);
        return 1;
    }
    lua_pushstring(L, "__osc_personality");
    lua_rawget(L, 1);
    if (lua_istable(L, -1)) return 1;
    lua_pop(L, 1);

    if (!push_average_joe_template(L))
        return luaL_error(
            L, "GetPersonality: AIPersonalityTemplate has no AverageJoe row");
    const int source = lua_gettop(L);
    lua_newtable(L);
    const int personality = lua_gettop(L);
    lua_pushstring(L, "__template");
    lua_pushvalue(L, source);
    lua_rawset(L, personality);
    osc::lua::set_instance_metatable(L, personality,
                                     "aipersonality_methods", nullptr);

    lua_pushstring(L, "__osc_personality");
    lua_pushvalue(L, personality);
    lua_rawset(L, 1);
    lua_remove(L, source);
    return 1;
}

// brain:GetMapWaterRatio(): the part of the map that is water, 0 to 1.
static int brain_GetMapWaterRatio(lua_State* L) {
    auto* sim = get_sim(L);
    const auto* terrain = sim ? sim->terrain() : nullptr;
    lua_pushnumber(L, terrain ? terrain->water_ratio() : 0.0);
    return 1;
}

// In ticks, 0 when it is over.
static int brain_GetNoRushTicks(lua_State* L) {
    auto* sim = get_sim(L);
    f64 remaining = 0.0;
    if (sim) {
        remaining =
            static_cast<f64>(sim->no_rush_seconds()) - sim->game_time();
        if (remaining < 0.0) remaining = 0.0;
    }
    lua_pushnumber(L, remaining / sim::SimState::SECONDS_PER_TICK);
    return 1;
}

// The threat type at `index`.

static sim::Threat threat_type_at(lua_State* L, int index) {
    return lua_type(L, index) == LUA_TSTRING ? sim::threat_named(lua_tostring(L, index))
                                             : sim::Threat::Overall;
}

// brain:AssignThreatAtPosition(position, amount [, decay [, threatType]]) (exe 0x00596ad0).
// Without a decay it is -1, a given one is limited to 0..1.
static int brain_AssignThreatAtPosition(lua_State* L) {
    auto* brain = check_brain(L);
    if (!brain) return 0;
    const sim::Vector3 position = read_position(L, 2);
    const f32 amount = static_cast<f32>(lua_tonumber(L, 3));
    f32 decay = -1.0f;
    if (lua_isnumber(L, 4))
        decay = std::clamp(static_cast<f32>(lua_tonumber(L, 4)), 0.0f, 1.0f);
    if (auto* sim = get_sim(L))
        sim->influence(*brain).assign(position, amount, decay, threat_type_at(L, 5));
    return 0;
}

/// What a threat question asks for: `restricted` at `first`, then the threat type
/// and the army, which may be left out (exe 0x00596db0).
struct ThreatQuestion {
    bool restricted;
    sim::Threat type;
    i32 army;
    ThreatQuestion(lua_State* L, int first)
        : restricted(lua_toboolean(L, first) != 0), type(threat_type_at(L, first + 1)),
          army(lua_type(L, first + 2) == LUA_TNUMBER
                   ? static_cast<i32>(lua_tonumber(L, first + 2)) - 1 : -1) {}
};

// brain:GetThreatAtPosition(position, rings, restricted[, threatType[, army]])
static int brain_GetThreatAtPosition(lua_State* L) {
    auto* brain = check_brain(L);
    auto* sim = get_sim(L);
    f32 total = 0;
    if (brain && sim && lua_istable(L, 2)) {
        const ThreatQuestion q(L, 4);
        total = sim->influence(*brain).around(*sim, read_position(L, 2),
                                              static_cast<i32>(lua_tonumber(L, 3)), q.restricted,
                                              q.type, q.army);
    }
    lua_pushnumber(L, total);
    return 1;
}

// brain:GetThreatsAroundPosition(position, rings, restricted[, threatType[, army]])
static int brain_GetThreatsAroundPosition(lua_State* L) {
    auto* brain = check_brain(L);
    auto* sim = get_sim(L);
    lua_newtable(L);
    if (!brain || !sim || !lua_istable(L, 2)) return 1;
    const int result = lua_gettop(L);
    const ThreatQuestion q(L, 4);
    int index = 1;
    for (const auto& square : sim->influence(*brain).squares_around(
             *sim, read_position(L, 2), static_cast<i32>(lua_tonumber(L, 3)), q.restricted,
             q.type, q.army)) {
        lua_newtable(L);
        int field = 1;
        for (const f32 value : {square.middle.x, square.middle.z, square.threat}) {
            lua_pushnumber(L, value);
            lua_rawseti(L, -2, field++);
        }
        lua_rawseti(L, result, index++);
    }
    return 1;
}

// brain:GetHighestThreatPosition(rings, restricted[, threatType[, army]])
static int brain_GetHighestThreatPosition(lua_State* L) {
    auto* brain = check_brain(L);
    auto* sim = get_sim(L);
    sim::InfluenceMap::Square best;
    if (brain && sim) {
        const ThreatQuestion q(L, 3);
        best = sim->influence(*brain).highest(*sim, static_cast<i32>(lua_tonumber(L, 2)),
                                              q.restricted, q.type, q.army,
                                              brain->start_position());
    }
    push_vector3(L, best.middle);
    lua_pushnumber(L, best.threat);
    return 2;
}

// brain:GetThreatBetweenPositions(from, to, restricted[, threatType[, army]])
static int brain_GetThreatBetweenPositions(lua_State* L) {
    auto* brain = check_brain(L);
    auto* sim = get_sim(L);
    f32 total = 0;
    if (brain && sim) {
        const ThreatQuestion q(L, 4);
        total = sim->influence(*brain).between(*sim, read_position(L, 2), read_position(L, 3),
                                               q.restricted, q.type, q.army);
    }
    lua_pushnumber(L, total);
    return 1;
}

static int brain_GetCurrentEnemy(lua_State* L) {
    auto* brain = check_brain(L);
    auto* sim = get_sim(L);
    if (!brain || !sim || brain->current_enemy_index() < 0) {
        lua_pushnil(L);
        return 1;
    }

    auto* enemy = sim->get_army(brain->current_enemy_index());
    if (!enemy || enemy->lua_table_ref() < 0) {
        lua_pushnil(L);
        return 1;
    }

    lua_rawgeti(L, LUA_REGISTRYINDEX, enemy->lua_table_ref());
    return 1;
}

static int brain_SetCurrentEnemy(lua_State* L) {
    auto* brain = check_brain(L);
    if (!brain) return 0;

    if (lua_isnil(L, 2) || !lua_istable(L, 2)) {
        brain->set_current_enemy_index(-1);
        return 0;
    }

    auto* enemy = check_brain(L, 2);
    if (enemy) {
        brain->set_current_enemy_index(enemy->index());
    } else {
        brain->set_current_enemy_index(-1);
    }
    return 0;
}

// Attack vectors.

static std::string canonical_squad(lua_State* L, int index);
static bool platoon_unit_in_squad(const sim::Platoon& platoon, u32 id,
                                  const std::string& requested);  // for the attack vectors: retail's own, not patched by FAF
// The map in cells of 32 ogrids. A cell is occupied when a unit of the current enemy that
// matches the category is in it; a position on the border counts for both sides. For every
// empty cell one record for each occupied neighbour: the centre of the cell and the way there
// (exe 0x00582880). Without a current enemy the old ones stay. The category is MOBILE and
// STRUCTURE if none is given.

static int brain_SetUpAttackVectorsToArmy(lua_State* L) {
    auto* brain = check_brain(L);
    auto* sim = get_sim(L);
    if (!brain || !sim) return 1;

    // Without a current enemy nothing changes.
    auto* enemy = brain->current_enemy_index() >= 0
                      ? sim->get_army(brain->current_enemy_index())
                      : nullptr;
    if (!enemy) return 1;

    brain->clear_attack_vectors();
    const auto* terrain = sim->terrain();
    if (!terrain) return 1;
    const u32 cols = (terrain->map_width() - 1) >> 5;
    const u32 rows = (terrain->map_height() - 1) >> 5;
    if (cols == 0 || rows == 0) return 1;

    const bool use_default = !osc::lua::is_category(L, 2);
    auto category_match = [&](const sim::Unit& u) {
        if (use_default)
            return u.has_category("MOBILE") || u.has_category("STRUCTURE");
        return osc::lua::unit_matches_category(L, 2, u.categories());
    };

    // By the cell, and the one before for a position exactly on the border.
    std::vector<bool> occupied(static_cast<size_t>(rows) * cols, false);
    auto mark = [&](i64 c, i64 r) {
        if (c >= 0 && c < cols && r >= 0 && r < rows)
            occupied[static_cast<size_t>(r) * cols + c] = true;
    };
    for (auto* entity : enemy->get_units(sim->entity_registry())) {
        if (!entity || entity->destroyed() || !entity->is_unit()) continue;
        auto* unit = static_cast<sim::Unit*>(entity);
        if (!category_match(*unit)) continue;
        const f32 x = unit->position().x;
        const f32 z = unit->position().z;
        const i64 c = static_cast<i64>(std::floor(x / 32.0f));
        const i64 r = static_cast<i64>(std::floor(z / 32.0f));
        mark(c, r);
        if (x == static_cast<f32>(c) * 32.0f) mark(c - 1, r);
        if (z == static_cast<f32>(r) * 32.0f) mark(c, r - 1);
    }

    auto& out = brain->attack_vectors();
    for (u32 r = 0; r < rows; ++r) {
        for (u32 c = 0; c < cols; ++c) {
            if (occupied[static_cast<size_t>(r) * cols + c]) continue;
            const u32 r0 = r > 0 ? r - 1 : 0;
            const u32 c0 = c > 0 ? c - 1 : 0;
            const u32 r1 = std::min(r + 1, rows - 1);
            const u32 c1 = std::min(c + 1, cols - 1);
            for (u32 nr = r0; nr <= r1; ++nr) {
                for (u32 nc = c0; nc <= c1; ++nc) {
                    if (!occupied[static_cast<size_t>(nr) * cols + nc])
                        continue;
                    sim::ArmyBrain::AttackVector av;
                    av.p = {static_cast<f32>(c) * 32.0f + 16.0f, 0.0f,
                            static_cast<f32>(r) * 32.0f + 16.0f};
                    av.v = {static_cast<f32>(nc) * 32.0f - (av.p.x - 16.0f),
                            0.0f,
                            static_cast<f32>(nr) * 32.0f - (av.p.z - 16.0f)};
                    out.push_back(av);
                }
            }
        }
    }
    return 1;
}

// brain:GetAttackVectors() -> {{px,py,pz,vx,vy,vz}, ...}, or nil when there are none (Moho
// 0x101801a0).
static int brain_GetAttackVectors(lua_State* L) {
    auto* brain = check_brain(L);
    if (!brain || brain->attack_vectors().empty()) {
        lua_pushnil(L);
        return 1;
    }
    lua_newtable(L);
    const int result = lua_gettop(L);
    int idx = 1;
    for (const auto& av : brain->attack_vectors()) {
        lua_newtable(L);
        lua_pushstring(L, "px"); lua_pushnumber(L, av.p.x); lua_rawset(L, -3);
        lua_pushstring(L, "py"); lua_pushnumber(L, av.p.y); lua_rawset(L, -3);
        lua_pushstring(L, "pz"); lua_pushnumber(L, av.p.z); lua_rawset(L, -3);
        lua_pushstring(L, "vx"); lua_pushnumber(L, av.v.x); lua_rawset(L, -3);
        lua_pushstring(L, "vy"); lua_pushnumber(L, av.v.y); lua_rawset(L, -3);
        lua_pushstring(L, "vz"); lua_pushnumber(L, av.v.z); lua_rawset(L, -3);
        lua_rawseti(L, result, idx++);
    }
    return 1;
}

// brain:PickBestAttackVector(platoon, squad, alliance, compareType, category [, importPath,
// field]), exe 0x00595ab0 and 0x00582d60. 6 or 8 arguments. Nil without a current enemy,
// without units in the squad, or when nothing is left.
// The target of a vector is p + v, and every unit of the squad must be able to stand there.
// Closest and Furthest go by the distance from the target to the matching unit nearest or
// furthest from the squad, or to the squad itself without a category. HighestValue sums the
// build cost of the matching units within 32 of the target; equal ones are decided by the
// distance to the squad. LeastDefended takes the smallest count above 0. If either ends at 0,
// it is done again as Closest.
// A unit counts when it is alive, matches, and is ours or visible to us. Without a category
// nothing matches.
static int brain_PickBestAttackVector(lua_State* L) {
    auto* brain = check_brain(L);
    auto* sim = get_sim(L);
    if (!brain || !sim || brain->current_enemy_index() < 0) {
        lua_pushnil(L);
        return 1;
    }
    auto* platoon = check_platoon(L, 2);
    if (!platoon) {
        lua_pushnil(L);
        return 1;
    }

    const sim::Alliance alliance = osc::lua::alliance_word(L, 4);
    // Retail's ECompareType: 0 Closest, 1 Furthest, 2 HighestValue, 4 LeastDefended.
    constexpr int compare_types[] = {0, 1, 2, 4};
    const int compare = compare_types[osc::lua::enum_word(
        L, 5, "COMPARE_", {"Closest", "Furthest", "HighestValue", "LeastDefended"})];

    const std::string squad = canonical_squad(L, 3);
    std::vector<sim::Unit*> squad_units;
    for (u32 id : platoon->unit_ids()) {
        auto* e = sim->entity_registry().find(id);
        if (!e || !e->is_unit()) continue;
        if (!platoon_unit_in_squad(*platoon, id, squad)) continue;
        squad_units.push_back(static_cast<sim::Unit*>(e));
    }
    if (squad_units.empty()) { // retail: no such squad, or an empty one
        lua_pushnil(L);
        return 1;
    }
    sim::Vector3 squad_pos{};
    for (const auto* u : squad_units) {
        squad_pos.x += u->position().x;
        squad_pos.y += u->position().y;
        squad_pos.z += u->position().z;
    }
    const f32 inv = 1.0f / static_cast<f32>(squad_units.size());
    squad_pos.x *= inv;
    squad_pos.y *= inv;
    squad_pos.z *= inv;

    const bool has_category = osc::lua::is_category(L, 6);
    const i32 my_army = brain->index();
    auto& registry = sim->entity_registry();
    auto unit_eligible = [&](const sim::Unit& u) {
        if (u.dead_or_going()) return false; // Moho 0x1016b780
        if (alliance_with(*brain, u.army()) != alliance) return false;
        if (!osc::lua::unit_matches_category(L, 6, u.categories()))
            return false;
        return sim->knows_of(u, static_cast<u32>(my_army));
    };

    // By entity id, because a sum of floats and the choice among equals depend on the order.
    std::vector<const sim::Unit*> eligible;
    if (has_category) {
        registry.for_each_unit([&](const sim::Entity& e) {
            if (!e.is_unit()) return;
            const auto& u = static_cast<const sim::Unit&>(e);
            if (unit_eligible(u)) eligible.push_back(&u);
        });
        std::sort(eligible.begin(), eligible.end(),
                  [](const sim::Unit* a, const sim::Unit* b) {
                      return a->entity_id() < b->entity_id();
                  });
    }

    // import(arg7)[arg8](squadX, squadZ, targetX, targetZ): a false answer rules the vector out
    // (exe 0x004d9d50).
    int veto_ref = LUA_NOREF;
    if (lua_gettop(L) == 8) {
        const char* module = luaL_checkstring(L, 7);
        const char* field = luaL_checkstring(L, 8);
        lua_getglobal(L, "import");
        if (!lua_isfunction(L, -1))
            return luaL_error(L, "PickBestAttackVector: no global import");
        lua_pushstring(L, module);
        if (lua_pcall(L, 1, 1, 0) != 0) return lua_error(L);
        if (!lua_istable(L, -1))
            return luaL_error(L, "PickBestAttackVector: '%s' is not a module",
                              module);
        lua_pushstring(L, field);
        lua_rawget(L, -2);
        lua_remove(L, -2); // drop the module
        if (!lua_isfunction(L, -1)) {
            lua_pushstring(L, "call");
            lua_rawget(L, -2);
            lua_remove(L, -2);
        }
        if (!lua_isfunction(L, -1))
            return luaL_error(
                L, "PickBestAttackVector: '%s' has no callable '%s'", module,
                field);
        veto_ref = luaL_ref(L, LUA_REGISTRYINDEX);
    }

    auto occupancy_ok = [&](f32 tx, f32 tz) {
        const auto* grid = sim->pathfinding_grid();
        if (!grid) return true;
        for (const auto* u : squad_units) {
            if (!u->is_air_unit() && !u->formation_terrain_available(*grid, {tx, 0, tz}))
                return false;
        }
        return true;
    };

    auto dist2 = [&](const sim::Vector3& a, const sim::Vector3& b) {
        const f32 dx = a.x - b.x, dy = a.y - b.y, dz = a.z - b.z;
        return dx * dx + dy * dy + dz * dz;
    };

    const auto& vectors = brain->attack_vectors();
    auto select = [&](auto&& self, int mode,
                      const sim::ArmyBrain::AttackVector*& best_out,
                      f32& best_score_out) -> void {
        const sim::ArmyBrain::AttackVector* best = nullptr;
        f32 best_score = -1.0f;
        for (const auto& av : vectors) {
            const sim::Vector3 target{av.p.x + av.v.x, av.p.y + av.v.y,
                                      av.p.z + av.v.z};
            if (!occupancy_ok(target.x, target.z)) continue;
            if (veto_ref != LUA_NOREF) {
                lua_rawgeti(L, LUA_REGISTRYINDEX, veto_ref);
                lua_pushnumber(L, squad_pos.x);
                lua_pushnumber(L, squad_pos.z);
                lua_pushnumber(L, target.x);
                lua_pushnumber(L, target.z);
                if (lua_pcall(L, 4, 1, 0) != 0) {
                    luaL_unref(L, LUA_REGISTRYINDEX, veto_ref);
                    lua_error(L);
                }
                const bool keep = lua_toboolean(L, -1) != 0;
                lua_pop(L, 1);
                if (!keep) continue;
            }

            f32 score = 0.0f;
            switch (mode) {
            case 0: // Closest
            case 1: { // Furthest
                if (has_category) {
                    const sim::Unit* ref = nullptr;
                    f32 ref_d2 = mode == 0 ? std::numeric_limits<f32>::max()
                                           : -1.0f;
                    for (const auto* u : eligible) {
                        const f32 d2 = dist2(u->position(), squad_pos);
                        if (mode == 0 ? d2 < ref_d2 : d2 > ref_d2) {
                            ref_d2 = d2;
                            ref = u;
                        }
                    }
                    score = ref ? dist2(target, ref->position())
                                : std::numeric_limits<f32>::max();
                } else {
                    score = dist2(target, squad_pos);
                }
                const bool better =
                    best_score < 0.0f ||
                    (mode == 0 ? score < best_score : score > best_score);
                if (better) {
                    best = &av;
                    best_score = score;
                }
                break;
            }
            case 2:
            case 4: { // HighestValue / LeastDefended
                f32 threat = 0.0f;
                i32 count = 0;
                for (const auto* u : eligible) {
                    const f32 dx = u->position().x - target.x;
                    const f32 dz = u->position().z - target.z;
                    if (dx * dx + dz * dz > 32.0f * 32.0f) continue;
                    ++count;
                    threat += static_cast<f32>(u->own_build_cost_mass() +
                                               u->own_build_cost_energy());
                }
                score = mode == 2 ? threat : static_cast<f32>(count);
                bool take = false;
                if (mode == 2) {
                    if (best_score < 0.0f || score > best_score)
                        take = true;
                    else if (score == best_score)
                        // Between equals the one nearer to the squad (exe 0x00583246).
                        take = dist2(best->p, squad_pos) >
                               dist2(target, squad_pos);
                } else {
                    take = score > 0.0f &&
                           (best_score < 0.0f || score < best_score);
                }
                if (take) {
                    best = &av;
                    best_score = score;
                }
                break;
            }
            default:
                break; // compareType 3 has no case in retail either: no winner
            }
        }
        // Nothing was found, so Closest decides, as in retail.
        if ((mode == 2 || mode == 4) && best_score == 0.0f)
            return self(self, 0, best_out, best_score_out);
        best_out = best;
        best_score_out = best_score;
    };

    const sim::ArmyBrain::AttackVector* best = nullptr;
    f32 best_score = -1.0f;
    select(select, compare, best, best_score);
    if (veto_ref != LUA_NOREF) luaL_unref(L, LUA_REGISTRYINDEX, veto_ref);

    if (!best) {
        lua_pushnil(L);
        return 1;
    }
    lua_newtable(L);
    lua_pushstring(L, "px"); lua_pushnumber(L, best->p.x); lua_rawset(L, -3);
    lua_pushstring(L, "py"); lua_pushnumber(L, best->p.y); lua_rawset(L, -3);
    lua_pushstring(L, "pz"); lua_pushnumber(L, best->p.z); lua_rawset(L, -3);
    lua_pushstring(L, "vx"); lua_pushnumber(L, best->v.x); lua_rawset(L, -3);
    lua_pushstring(L, "vy"); lua_pushnumber(L, best->v.y); lua_rawset(L, -3);
    lua_pushstring(L, "vz"); lua_pushnumber(L, best->v.z); lua_rawset(L, -3);
    return 1;
}

static int brain_GetNumUnitsAroundPoint(lua_State* L) {
    const auto* brain = check_brain(L);
    const auto* sim = get_sim(L);
    lua_pushnumber(L, brain && sim ? static_cast<lua_Number>(
                                         units_around_point(L, *brain, *sim).size())
                                   : 0);
    return 1;
}

static int brain_GetPlatoonsList(lua_State* L) {
    auto* brain = check_brain(L);
    if (!brain) {
        lua_newtable(L);
        return 1;
    }

    lua_newtable(L);
    int idx = 1;
    for (size_t i = 0; i < brain->platoon_count(); i++) {
        auto* p = brain->platoon_at(i);
        if (!p || p->destroyed() || p->lua_table_ref() < 0) continue;
        lua_pushnumber(L, idx++);
        lua_rawgeti(L, LUA_REGISTRYINDEX, p->lua_table_ref());
        lua_rawset(L, -3);
    }
    return 1;
}

// FindPlaceToBuild(type, structureName, buildingTypes, relative, builder, optIgnoreAlliance,
// optOverridePosX, optOverridePosZ, optIgnoreThreatOver) -> {x, z, dist}, relative to the
// reference point when `relative` is set.
// How many places were refused because of the threat, for the log.
u64& find_place_threat_rejects() {
    static u64 n = 0;
    return n;
}

u64& find_place_threat_rejects(i32 army) {
    static std::map<i32, u64> by_army;
    return by_army[army];
}

/// The threat to a building there: against the surface, in the square the place
/// is in (exe 0x005916cd, 0x00591d15).
static f32 site_threat(sim::SimState& sim, sim::ArmyBrain& brain, f32 x, f32 z) {
    return sim.influence(brain).around(sim, {x, 0, z}, 0, true, sim::Threat::AntiSurface, -1);
}

/// Where a building goes that needs no deposit (exe 0x00591834-0x00591e08): of
/// the places the template lists for its type, the nearest where it can stand,
/// counted from the position given, else from the builder, else from where the
/// army started. The answer is the template's own entry, or nil.
static int find_template_place(lua_State* L, sim::ArmyBrain& brain, f32 ref_x, f32 ref_z,
                               bool relative) {
    if (!lua_istable(L, 4))
        return luaL_error(L, "the list of building types must be a table");
    auto* sim = get_sim(L);
    const std::string type = lua_isstring(L, 2) ? lua_tostring(L, 2) : "";
    const std::string what = lua_isstring(L, 3) ? lua_tostring(L, 3) : "";
    f32 from_x = ref_x, from_z = ref_z;
    if (!(lua_isnumber(L, 8) && lua_isnumber(L, 9)) && lua_istable(L, 6)) {
        const auto* builder = check_entity(L, 6);
        if (builder) {
            from_x = builder->position().x;
            from_z = builder->position().z;
        }
    }
    const f32 ceiling = lua_isnumber(L, 10) ? static_cast<f32>(lua_tonumber(L, 10)) : 0.0f;

    struct Place { f32 d2; sim::Vector3 at; int group, entry; };
    std::vector<Place> places;
    const int top = lua_gettop(L);
    const auto number = [&](int table, int index) {
        lua_rawgeti(L, table, index);
        const f32 v = static_cast<f32>(lua_tonumber(L, -1));
        lua_pop(L, 1);
        return v;
    };
    for (int group = 1;; ++group) {
        lua_settop(L, top);
        lua_rawgeti(L, 4, group);
        if (!lua_istable(L, -1)) break;
        lua_rawgeti(L, top + 1, 1);
        bool listed = false;
        for (int i = 1; lua_istable(L, top + 2) && !listed; ++i) {
            lua_rawgeti(L, top + 2, i);
            const char* name = lua_tostring(L, -1);
            if (!name) break;
            const std::string_view of{name};
            listed = std::equal(of.begin(), of.end(), type.begin(), type.end(), [](char a, char b) {
                return std::tolower(static_cast<unsigned char>(a)) ==
                       std::tolower(static_cast<unsigned char>(b));
            });
            lua_pop(L, 1);
        }
        for (int entry = 2; listed; ++entry) {
            lua_settop(L, top + 1);
            lua_rawgeti(L, top + 1, entry);
            if (!lua_istable(L, -1)) break;
            sim::Vector3 at{number(top + 2, 1), 0.0f, number(top + 2, 2)};
            if (relative) {
                at.x += ref_x;
                at.z += ref_z;
            }
            const f32 dx = at.x - from_x, dz = at.z - from_z;
            places.push_back({dx * dx + dz * dz, at, group, entry});
        }
    }
    lua_settop(L, top);
    std::stable_sort(places.begin(), places.end(),
                     [](const Place& a, const Place& b) { return a.d2 < b.d2; });
    if (ceiling > 0.0f && sim)
        std::erase_if(places, [&](const Place& p) {
            return site_threat(*sim, brain, p.at.x, p.at.z) >= ceiling;
        });
    std::vector<sim::Vector3> spots;
    spots.reserve(places.size());
    for (const auto& p : places) spots.push_back(p.at);
    const i32 found = sim ? sim->first_free_place(what, brain.index(), spots) : -1;
    if (found < 0) {
        sim::ai_build_site_census().no_slot++;
        lua_pushnil(L);
        return 1;
    }
    lua_rawgeti(L, 4, places[static_cast<size_t>(found)].group);
    lua_rawgeti(L, -1, places[static_cast<size_t>(found)].entry);
    return 1;
}

static int brain_FindPlaceToBuild(lua_State* L) {
    auto* brain = check_brain(L);
    if (!brain) { lua_pushboolean(L, 0); return 1; }
    spdlog::debug("[ai-build] army {} asks where to put {}", brain->index() + 1,
                  lua_isstring(L, 3) ? lua_tostring(L, 3) : "?");

    bool relative = lua_toboolean(L, 5) != 0;

    // Arguments 8 and 9, else the army's start.
    f32 ref_x, ref_z;
    if (lua_isnumber(L, 8) && lua_isnumber(L, 9)) {
        ref_x = static_cast<f32>(lua_tonumber(L, 8));
        ref_z = static_cast<f32>(lua_tonumber(L, 9));
    } else {
        ref_x = brain->start_position().x;
        ref_z = brain->start_position().z;
    }

    // For what goes on a deposit, the engine has to know where the deposits are. Whether a
    // place is free is can_build_at's answer, which also counts what this army has ordered.
    {
        const char* build_type = lua_isstring(L, 2) ? lua_tostring(L, 2) : "";
        const bool is_resource =
            std::strcmp(build_type, "Resource") == 0 ||
            std::strcmp(build_type, "T1Resource") == 0 ||
            std::strcmp(build_type, "T2Resource") == 0 ||
            std::strcmp(build_type, "T3Resource") == 0 ||
            std::strcmp(build_type, "T1HydroCarbon") == 0;
        const char* what = lua_isstring(L, 3) ? lua_tostring(L, 3) : nullptr;
        auto* sim = get_sim(L);
        if (is_resource && what && sim) {
            // Argument 10: not where the threat is higher. Only resource buildings are asked
            // for with it. That argument 7 says whose threat counts is taken from the name in
            // the function list and not proven.
            const bool has_ceiling = lua_isnumber(L, 10);
            const f32 threat_ceiling =
                has_ceiling ? static_cast<f32>(lua_tonumber(L, 10)) : 0.0f;
            f32 best_d2 = std::numeric_limits<f32>::max();
            const sim::ResourceDeposit* best = nullptr;
            // Why each deposit was refused, for the log.
            std::map<std::string, int> why;
            // Only deposits of the right kind.
            const bool hydrocarbon = std::strstr(build_type, "HydroCarbon") != nullptr;
            int eligible = 0;
            for (const auto& dep : sim->resource_deposits()) {
                if ((dep.type == sim::ResourceDeposit::Mass) == hydrocarbon) continue;
                ++eligible;
                std::string reason;
                const bool ok = sim->can_build_at(what, dep.x, dep.z, 0,
                                                  brain->index(), &reason);
                if (!ok) {
                    why[reason]++;
                    continue;
                }
                // None at all for a ceiling of 0 (exe 0x00591632, 0x005916e3).
                if (threat_ceiling > 0 &&
                    site_threat(*sim, *brain, dep.x, dep.z) >= threat_ceiling) {
                    find_place_threat_rejects()++;
                    find_place_threat_rejects(brain->index())++;
                    why["threat-over-ceiling"]++;
                    continue;
                }
                const f32 dx = dep.x - ref_x, dz = dep.z - ref_z;
                const f32 d2 = dx * dx + dz * dz;
                if (d2 < best_d2) { best_d2 = d2; best = &dep; }
            }
            if (!best) {
                // False when there is no place; the AI has other plans for that. The log says
                // once for each army whether the map has no deposits at all or none is free.
                static std::map<i32, int> complained;
                if (complained[brain->index()]++ < 5) {
                    size_t total = sim->resource_deposits().size();
                    std::string breakdown;
                    // Taken, ordered or too dangerous is normal in the middle of a match. Only
                    // another reason is worth a warning.
                    int unexplained = 0;
                    for (const auto& [reason, n] : why) {
                        if (!breakdown.empty()) breakdown += ", ";
                        breakdown += reason + "=" + std::to_string(n);
                        if (reason != "building" && reason != "occupied" &&
                            reason != "pending-build" &&
                            reason != "threat-over-ceiling" &&
                            reason != "needs-deposit")
                            unexplained += n;
                    }
                    const bool saturated = unexplained == 0;
                    spdlog::log(saturated ? spdlog::level::debug
                                          : spdlog::level::warn,
                                "[ai-build] army {} found NO site for '{}' "
                                "({}): {} deposit(s) on the map, {} of the "
                                "right type, none passed can_build_at{} [{}]",
                                brain->index() + 1, build_type, what, total,
                                eligible, saturated ? " (SATURATED, expected)"
                                                    : " (UNEXPLAINED)",
                                breakdown);
                }
                lua_pushboolean(L, 0);
                return 1;
            }
            spdlog::debug("[ai-build] army {} -> deposit ({:.1f},{:.1f}) "
                          "dist={:.1f} for '{}'",
                          brain->index() + 1, best->x, best->z,
                          std::sqrt(best_d2), build_type);
            lua_newtable(L);
            lua_pushnumber(L, relative ? (best->x - ref_x) : best->x);
            lua_rawseti(L, -2, 1);
            lua_pushnumber(L, relative ? (best->z - ref_z) : best->z);
            lua_rawseti(L, -2, 2);
            lua_pushnumber(L, std::sqrt(best_d2));
            lua_rawseti(L, -2, 3);
            return 1;
        }
    }

    return find_template_place(L, *brain, ref_x, ref_z, relative);
}

// brain:BuildStructure(unit, blueprint, {x, z, dist}, relative)
static int brain_BuildStructure(lua_State* L) {
    if (!lua_istable(L, 2)) {
        spdlog::debug("brain_BuildStructure: arg2 not table");
        return 0;
    }
    auto* e = check_entity(L, 2);
    if (!e || !e->is_unit()) {
        spdlog::debug("brain_BuildStructure: no valid unit");
        return 0;
    }
    auto* unit = static_cast<sim::Unit*>(e);

    const char* bp_id = luaL_checkstring(L, 3);

    sim::Vector3 pos;
    if (lua_istable(L, 4)) {
        lua_rawgeti(L, 4, 1);
        pos.x = static_cast<f32>(lua_tonumber(L, -1));
        lua_pop(L, 1);
        lua_rawgeti(L, 4, 2);
        pos.z = static_cast<f32>(lua_tonumber(L, -1));
        lua_pop(L, 1);
    }

    // Nothing is built outside the map.
    if (auto* sim = get_sim(L)) {
        if (auto* terrain = sim->terrain()) {
            f32 mw = static_cast<f32>(terrain->map_width());
            f32 mh = static_cast<f32>(terrain->map_height());
            f32 cx = std::max(1.0f, std::min(pos.x, mw - 1.0f));
            f32 cz = std::max(1.0f, std::min(pos.z, mh - 1.0f));
            if (cx != pos.x || cz != pos.z) {
                spdlog::warn("BuildStructure: clamped off-map site "
                             "({:.1f},{:.1f}) -> ({:.1f},{:.1f}) for {}",
                             pos.x, pos.z, cx, cz, bp_id);
                pos.x = cx;
                pos.z = cz;
            }
        }
    }

    // The nearest place where it can stand, as in retail (exe 0x00592160). Without one the
    // order is refused.
    auto* sim_for_site = get_sim(L);
    if (sim_for_site) {
        f32 sx = pos.x, sz = pos.z;
        if (!sim_for_site->find_valid_build_site(bp_id, pos.x, pos.z,
                                                 unit->army(), 0, &sx, &sz)) {
            std::string why;
            sim_for_site->can_build_at(bp_id, pos.x, pos.z, 0, unit->army(),
                                       &why);
            sim::ai_build_site_census().refused++;
            sim::ai_build_site_census().refused_by_rule[why]++;
            spdlog::debug("[ai-build] army {} REFUSED site ({:.1f},{:.1f}) for "
                          "{}: {} — and no valid position within the search "
                          "radius",
                          unit->army() + 1, pos.x, pos.z, bp_id, why);
            return 0;
        }
        if (sx != pos.x || sz != pos.z) {
            sim::ai_build_site_census().snapped++;
            spdlog::debug("[ai-build] army {} snapped {} ({:.1f},{:.1f}) -> "
                          "({:.1f},{:.1f})",
                          unit->army() + 1, bp_id, pos.x, pos.z, sx, sz);
            pos.x = sx;
            pos.z = sz;
        } else {
            sim::ai_build_site_census().accepted_as_asked++;
        }
    }

    sim::UnitCommand cmd;
    cmd.type = sim::CommandType::BuildMobile;
    cmd.target_pos = pos;
    cmd.blueprint_id = bp_id;
    // Not counted among the army's commands: this does not go through route_command.
    spdlog::debug("[ai-build] army {} engineer #{} -> {} at ({:.0f},{:.0f})",
                  unit->army() + 1, unit->entity_id(), bp_id, pos.x, pos.z);
    if (auto* sim = get_sim(L)) sim->give_order(*unit, cmd);
    sim::build_order_fate().issued++;
    sim::build_order_fate(unit->army()).issued++;  // for the log

    return 0;
}

// brain:BuildUnit(factory, blueprint)
static int brain_BuildUnit(lua_State* L) {
    if (!lua_istable(L, 2)) return 0;
    auto* e = check_entity(L, 2);
    if (!e || !e->is_unit()) return 0;
    auto* unit = static_cast<sim::Unit*>(e);

    const char* bp_id = luaL_checkstring(L, 3);

    sim::UnitCommand cmd;
    cmd.type = sim::CommandType::BuildFactory;
    cmd.blueprint_id = bp_id;
    if (auto* sim = get_sim(L)) sim->give_order(*unit, cmd);
    return 0;
}

// brain:CanBuildPlatoon(template, factories) -> factories, or false. template = {name, plan,
// {blueprint, min, max, squad, formation}, ...}
static int brain_CanBuildPlatoon(lua_State* L) {
    auto* brain = check_brain(L);
    if (!brain || !lua_istable(L, 2) || !lua_istable(L, 3)) {
        lua_pushboolean(L, 0);
        return 1;
    }

    int tmpl = 2;
    int facs = 3;

    for (int i = 3; ; i++) {
        lua_rawgeti(L, tmpl, i);
        if (lua_isnil(L, -1)) { lua_pop(L, 1); break; }
        if (!lua_istable(L, -1)) { lua_pop(L, 1); continue; }
        int sub = lua_gettop(L);

        lua_rawgeti(L, sub, 1);
        if (!lua_isstring(L, -1)) { lua_pop(L, 2); continue; }
        std::string bp_id = lua_tostring(L, -1);
        lua_pop(L, 1);

        const auto bp_cats = osc::lua::blueprint_categories(L, bp_id);

        if (bp_cats.empty()) {
            lua_pop(L, 1); // sub
            lua_pushboolean(L, 0);
            return 1;
        }

        bool found = false;
        for (int f = 1; !found; f++) {
            lua_rawgeti(L, facs, f);
            if (lua_isnil(L, -1)) { lua_pop(L, 1); break; }
            if (!lua_istable(L, -1)) { lua_pop(L, 1); continue; }

            auto* e = check_entity(L, -1);

            const auto* factory = e && e->is_unit() ? static_cast<const sim::Unit*>(e) : nullptr;
            // Nor one that is not finished, or that has something to do (exe 0x00581700). The AI
            // asks from inside OnStopBuild, where the order is still there, gets a no, and asks
            // again two seconds later.
            if (!factory || factory->dead_or_going() || factory->is_being_built() ||
                factory_at_work(*factory)) {
                lua_pop(L, 1); // factory table
                continue;
            }

            found = osc::lua::blueprint_builds(L, e->blueprint_id(), bp_cats);
            lua_pop(L, 1); // factory table
        }

        lua_pop(L, 1); // sub

        if (!found) {
            lua_pushboolean(L, 0);
            return 1;
        }
    }

    // All of it can be built.
    lua_pushvalue(L, facs);
    return 1;
}

// brain:BuildPlatoon(template, factories, count): of each squad's unit the number in its third
// field, the maximum, `count` times (exe 0x0059316f). The second, the minimum, is only for
// CanFormPlatoon, and the campaign has -1 there.
static int brain_BuildPlatoon(lua_State* L) {
    auto* brain = check_brain(L);
    if (!brain || !lua_istable(L, 2) || !lua_istable(L, 3)) return 0;

    int tmpl = 2;
    int facs = 3;
    int count = lua_isnumber(L, 4) ? static_cast<int>(lua_tonumber(L, 4)) : 1;
    if (count < 1) count = 1;

    std::vector<sim::Unit*> factories;
    for (int f = 1; ; f++) {
        lua_rawgeti(L, facs, f);
        if (lua_isnil(L, -1)) { lua_pop(L, 1); break; }
        if (!lua_istable(L, -1)) { lua_pop(L, 1); continue; }
        auto* e = check_entity(L, -1);
        lua_pop(L, 1); // factory table
        if (e && e->is_unit())
            factories.push_back(static_cast<sim::Unit*>(e));
    }

    // The AI asks a factory again only when it has finished something, so every early return
    // here leaves a factory idle. Counted for the log.
    if (factories.empty()) {
        spdlog::warn("[ai-fac] BuildPlatoon DROPPED: no live factory in the "
                     "factory list — caller's factory is parked");
        return 0;
    }

    int queued = 0, subtables = 0;

    for (int i = 3; ; i++) {
        lua_rawgeti(L, tmpl, i);
        if (lua_isnil(L, -1)) { lua_pop(L, 1); break; }
        if (!lua_istable(L, -1)) { lua_pop(L, 1); continue; }
        int sub = lua_gettop(L);
        subtables++;

        lua_rawgeti(L, sub, 1);
        if (!lua_isstring(L, -1)) { lua_pop(L, 2); continue; }
        std::string bp_id = lua_tostring(L, -1);
        lua_pop(L, 1);

        lua_rawgeti(L, sub, 3);
        int num = lua_isnumber(L, -1)
                      ? static_cast<int>(lua_tonumber(L, -1)) * count
                      : count;
        lua_pop(L, 1);

        lua_pop(L, 1); // sub

        // In turn.
        auto* factory = factories[(i - 3) % factories.size()];
        for (int n = 0; n < num; n++) {
            sim::UnitCommand cmd;
            cmd.type = sim::CommandType::BuildFactory;
            cmd.blueprint_id = bp_id;
            if (auto* sim = get_sim(L)) sim->give_order(*factory, cmd);
            queued++;
        }
    }

    if (queued == 0) {
        spdlog::warn("[ai-fac] BuildPlatoon DROPPED: {} factory/ies, {} template "
                     "sub-table(s) at index>=3, 0 commands queued — parked",
                     factories.size(), subtables);
    } else {
        auto* s = get_sim(L);
        spdlog::debug("[ai-fac] tick={} BuildPlatoon queued {} cmd(s) for #{} '{}' "
                      "(queue now {})",
                      s ? s->tick_count() : 0, queued, factories[0]->entity_id(),
                      factories[0]->blueprint_id(),
                      factories[0]->command_queue().size());
    }

    return 0;
}

// brain:DecideWhatToBuild(builder, type, template) -> blueprint or nil. The template is a list
// of {type, id, id...}: the first id in an entry of that type that the builder can build (exe
// 0x0058fed0).
static int brain_DecideWhatToBuild(lua_State* L) {
    const auto* builder = check_unit(L, 2);
    const char* type = luaL_checkstring(L, 3);
    const int entries = builder && lua_istable(L, 4) ? luaL_getn(L, 4) : 0;
    for (int i = 1; i <= entries; ++i) {
        lua_settop(L, 4);
        lua_rawgeti(L, 4, i);
        if (!lua_istable(L, 5)) continue;
        lua_rawgeti(L, 5, 1);
        const char* name = lua_tostring(L, -1);
        if (!name || !same_word(name, type)) continue;
        for (int k = 2, n = luaL_getn(L, 5); k <= n; ++k) {
            lua_rawgeti(L, 5, k);
            const char* id = lua_tostring(L, -1);
            if (id && unit_can_build(L, *builder, id)) return 1;
            lua_pop(L, 1);
        }
    }
    // The log says whose fault an answer of nil is (tests/data/shipped-script-faults.tsv).
    if (const auto* brain = check_brain(L); brain && builder) {
        constexpr const char* kSides[] = {"UEF", "AEON", "CYBRAN", "SERAPHIM"};
        const i32 side = brain->faction() - 1;
        const bool own = side >= 0 && side < 4 && builder->has_category(kSides[side]);
        spdlog::debug("[ai-build] army {}: #{} ({}) {} and can build nothing of its list for '{}'", brain->index() + 1,
                      builder->entity_id(), builder->blueprint_id(), own ? "is of its side" : "is of another side", type);
    }
    lua_pushnil(L);
    return 1;
}

// brain:FindUpgradeBP(blueprint, {{from, to}, ...}) -> to, or nil.
static int brain_FindUpgradeBP(lua_State* L) {
    const char* unit_bp = luaL_checkstring(L, 2);
    spdlog::debug("[ai-upgrade] FindUpgradeBP({})", unit_bp);
    if (!lua_istable(L, 3)) { lua_pushnil(L); return 1; }

    int len = luaL_getn(L, 3);
    for (int i = 1; i <= len; i++) {
        lua_rawgeti(L, 3, i); // pair table
        if (lua_istable(L, -1)) {
            lua_rawgeti(L, -1, 1); // fromBP
            const char* from = lua_tostring(L, -1);
            if (from && std::strcmp(from, unit_bp) == 0) {
                lua_pop(L, 1); // pop fromBP
                lua_rawgeti(L, -1, 2); // toBP
                lua_remove(L, -2); // remove pair table
                return 1;
            }
            lua_pop(L, 1); // pop fromBP
        }
        lua_pop(L, 1); // pop pair table
    }
    lua_pushnil(L);
    return 1;
}

static int brain_GetUnitBlueprint(lua_State* L) {
    const char* bp_id = luaL_checkstring(L, 2);
    // The keys of __blueprints are in lower case, and scripts also ask with capitals.
    std::string bp_key(bp_id);
    std::transform(bp_key.begin(), bp_key.end(), bp_key.begin(),
                   [](unsigned char c) { return std::tolower(c); });
    lua_pushstring(L, "__blueprints");
    lua_rawget(L, LUA_GLOBALSINDEX);
    if (!lua_istable(L, -1)) {
        lua_pop(L, 1);
        lua_pushnil(L);
        return 1;
    }
    lua_pushstring(L, bp_key.c_str());
    lua_rawget(L, -2);
    lua_remove(L, -2); // remove __blueprints table
    return 1;
}

static int brain_MakePlatoon(lua_State* L) {
    auto* brain = check_brain(L);
    auto* sim = get_sim(L);
    if (!brain || !sim) { lua_pushnil(L); return 1; }

    const char* name = lua_isstring(L, 2) ? lua_tostring(L, 2) : "";
    const char* plan = lua_isstring(L, 3) ? lua_tostring(L, 3) : "";

    auto* platoon = brain->create_platoon(name);
    platoon->set_plan_name(plan);
    platoon->set_created_tick(sim->tick_count());
    sim->note_platoon_made();
    spdlog::debug("[ai-platoon] tick={} army {} MAKE name='{}' plan='{}'",
                  sim->tick_count(), brain->index() + 1, name, plan);

    lua_newtable(L);
    int plat_tbl = lua_gettop(L);

    lua_pushstring(L, "_c_object");
    lua_pushlightuserdata(L, platoon);
    lua_rawset(L, plat_tbl);

    lua_pushstring(L, "PlanName");
    lua_pushstring(L, plan);
    lua_rawset(L, plat_tbl);

    // The platoon's script class if platoon.lua has been loaded, else the engine's methods
    // only.
    osc::lua::set_instance_metatable(L, plat_tbl, "platoon_methods",
                                     "__platoon_class");

    lua_pushvalue(L, plat_tbl);
    platoon->set_lua_table_ref(luaL_ref(L, LUA_REGISTRYINDEX));

    lua_pushstring(L, "OnCreate");
    lua_gettable(L, plat_tbl);
    if (lua_isfunction(L, -1)) {
        lua_pushvalue(L, plat_tbl); // self
        lua_pushstring(L, plan);
        if (lua_pcall(L, 2, 0, 0) != 0) {
            spdlog::warn("Platoon OnCreate error: {}", lua_tostring(L, -1));
            lua_pop(L, 1);
        }
    } else {
        lua_pop(L, 1);
    }

    spdlog::debug("MakePlatoon: id={} army={} name='{}' plan='{}'",
                 platoon->platoon_id(), brain->index(), name, plan);

    lua_pushvalue(L, plat_tbl);
    return 1;
}

// For the log: which line of a script handed a unit over. Only a platoon that ends by its
// script gives an engineer new work.
static void log_ai_owner_source(lua_State* L, const char* what) {
    lua_Debug ar;
    for (int level = 1; level <= 4; ++level) {
        if (!lua_getstack(L, level, &ar)) break;
        lua_getinfo(L, "Sl", &ar);
        if (ar.source && ar.currentline > 0) {
            spdlog::debug("[eng-park] {} from {}:{}", what, ar.source,
                          ar.currentline);
            return;
        }
    }
    spdlog::debug("[eng-park] {} from <no lua frame>", what);
}

static int brain_AssignUnitsToPlatoon(lua_State* L) {
    auto* brain = check_brain(L);
    // Argument 2: the platoon itself, or its unique name (Moho 0x1017f130).
    auto* platoon = check_platoon(L, 2);
    if (!platoon && brain && lua_isstring(L, 2))
        platoon = brain->find_platoon_by_name(lua_tostring(L, 2));
    if (!platoon || platoon->destroyed()) return 0;

    if (platoon->name() == "ArmyPool")
        log_ai_owner_source(L, "AssignUnitsToPlatoon->ArmyPool");

    const char* squad = lua_isstring(L, 4) ? lua_tostring(L, 4) : "Unassigned";

    if (!lua_istable(L, 3)) return 0;
    platoon->ensure_squad(squad, lua_isstring(L, 5) ? lua_tostring(L, 5) : "");
    int units_tbl = 3;
    int n = luaL_getn(L, units_tbl);

    for (int i = 1; i <= n; i++) {
        lua_rawgeti(L, units_tbl, i);
        int unit_tbl = lua_gettop(L);

        auto* e = check_entity(L, unit_tbl);

        if (e && e->is_unit()) {
            // A unit is in one platoon only, so it leaves the others.
            if (!brain) platoon->add_unit(e->entity_id());
            else if (const auto* emptied = brain->move_unit_to_platoon(platoon, e->entity_id()))
                spdlog::debug("Platoon {} of army {}: a script gives its last unit, #{}, to platoon {} in tick {}",
                              emptied->platoon_id(), brain->index() + 1, e->entity_id(), platoon->platoon_id(),
                              get_sim(L)->tick_count());
            platoon->set_unit_squad(e->entity_id(), squad);

            // unit.PlatoonHandle is the scripts' own field and is not touched here. The scripts
            // clear it when a platoon ends, and a thread of the unit relies on that.
        }
        lua_pop(L, 1); // pop unit_tbl
    }

    if (platoon->lua_table_ref() >= 0) {
        lua_rawgeti(L, LUA_REGISTRYINDEX, platoon->lua_table_ref());
        int ptbl = lua_gettop(L);
        lua_pushstring(L, "OnUnitsAddedToPlatoon");
        lua_gettable(L, ptbl);
        if (lua_isfunction(L, -1)) {
            lua_pushvalue(L, ptbl);
            if (lua_pcall(L, 1, 0, 0) != 0) {
                spdlog::warn("OnUnitsAddedToPlatoon error: {}",
                             lua_tostring(L, -1));
                lua_pop(L, 1);
            }
        } else {
            lua_pop(L, 1);
        }
        lua_pop(L, 1); // ptbl
    }

    return 0;
}

static int brain_PlatoonExists(lua_State* L) {
    // True for one without units, too.
    auto* platoon = check_platoon(L, 2);
    lua_pushboolean(L, platoon ? 1 : 0);
    return 1;
}

static int brain_DisbandPlatoon(lua_State* L) {
    auto* platoon = check_platoon(L, 2);
    if (!platoon) {
        // For the log: a platoon that was already gone is told from none at all.
        if (lua_istable(L, 2)) {
            lua_pushstring(L, "_c_platoon_id");
            lua_rawget(L, 2);
            lua_pushstring(L, "_c_object");
            lua_rawget(L, 2);
            if (lua_isnumber(L, -2) && lua_touserdata(L, -1) != nullptr)
                osc::sim::platoon_disband_throttle().already_destroyed++;
            lua_pop(L, 2);
        }
        return 0;
    }

    log_ai_owner_source(L, "DisbandPlatoon");

    // The army pool is never ended, as in retail.
    if (platoon->name() == "ArmyPool") {
        // For the log: the script has called TaskFinished for every unit of the pool by now.
        osc::sim::platoon_disband_throttle().army_pool_disbands++;
        {
            // Level 1 is PlatoonDisband itself, level 2 whoever called it.
            static std::map<std::string, osc::u64> sites;
            std::string key;
            for (int level = 1; level <= 3; level++) {
                lua_Debug ar;
                if (!lua_getstack(L, level, &ar)) break;
                lua_getinfo(L, "Sl", &ar);
                if (ar.source && ar.currentline > 0)
                    key += (key.empty() ? "" : " <- ") + std::string(ar.source) +
                           ":" + std::to_string(ar.currentline);
            }
            if (++sites[key] % 200 == 1)
                spdlog::debug("ArmyPool PlatoonDisband x{}: {}",
                              sites[key], key);
        }
        return 0;
    }
    // For the log: platoons that ended by their script.
    if (auto* simc = get_sim(L)) simc->note_platoon_died(*platoon, /*by_lua=*/true);
    // For the log: the comparison that PlatoonDisband makes with CreationTime.
    if (auto* simt = get_sim(L)) {
        auto& th = osc::sim::platoon_disband_throttle();
        th.disbands++;
        if (lua_istable(L, 2)) {
            lua_pushstring(L, "CreationTime");
            lua_gettable(L, 2);
            if (!lua_isnumber(L, -1)) {
                th.creation_missing++;
            } else {
                const double created = lua_tonumber(L, -1);
                const double now = simt->game_time();
                if (created == now) th.matched++;
                else if (std::abs(now - created) <
                         1.5 * osc::sim::SimState::SECONDS_PER_TICK)
                    th.age_1_tick++;
                else th.age_older++;
            }
            lua_pop(L, 1);
        }
    }
    if (auto* sim2 = get_sim(L)) {
        // For the log: what the platoon was to build.
        const char* pd = "no-table";
        std::string cons_desc;
        if (lua_istable(L, 2)) {
            lua_pushstring(L, "PlatoonData");
            lua_gettable(L, 2);
            if (!lua_istable(L, -1)) pd = "no-PlatoonData";
            else {
                lua_pushstring(L, "Construction");
                lua_gettable(L, -2);
                if (!lua_istable(L, -1)) pd = "no-Construction";
                else {
                    lua_pushstring(L, "BuildStructures");
                    lua_gettable(L, -2);
                    pd = lua_istable(L, -1) ? "HAS-BuildStructures"
                                            : "no-BuildStructures";
                    lua_pop(L, 1);
                    // For the log: everything in its Construction table, which decides what
                    // EngineerBuildAI does.
                    cons_desc = " cons{";
                    lua_pushnil(L);
                    while (lua_next(L, -2) != 0) {
                        if (lua_isstring(L, -2) || lua_isnumber(L, -2)) {
                            cons_desc += lua_tostring(L, -2);
                            cons_desc += "=";
                            int t = lua_type(L, -1);
                            if (t == LUA_TSTRING || t == LUA_TNUMBER)
                                cons_desc += lua_tostring(L, -1);
                            else
                                cons_desc += lua_typename(L, t);
                            cons_desc += " ";
                        }
                        lua_pop(L, 1);
                    }
                    cons_desc += "}";
                }
                lua_pop(L, 1);
            }
            lua_pop(L, 1);
        }
        std::string bname = "?";
        if (lua_istable(L, 2)) {
            lua_pushstring(L, "BuilderName");
            lua_gettable(L, 2);
            if (lua_isstring(L, -1)) bname = lua_tostring(L, -1);
            lua_pop(L, 1);
            lua_pushstring(L, "PlanName");
            lua_gettable(L, 2);
            bname += std::string("|plan=") +
                     (lua_isstring(L, -1) ? lua_tostring(L, -1) : "nil");
            lua_pop(L, 1);
        }
        spdlog::debug("[ai-platoon] tick={} DISBAND name='{}' {} units={} "
                      "builder='{}'{}",
                      sim2->tick_count(), platoon->name(), pd,
                      platoon->unit_ids().size(), bname, cons_desc);

        // For the log: only platoons that lived a short time.
        const u32 life = sim2->tick_count() >= platoon->created_tick()
                             ? sim2->tick_count() - platoon->created_tick() : 0;
        // The exact lifetime says which wait ended it.
        if (life <= 50) {
            // All callers, because the innermost is always PlatoonDisband.
            std::string chain;
            lua_Debug ar;
            for (int lvl = 1; lvl <= 3; ++lvl) {
                if (!lua_getstack(L, lvl, &ar)) break;
                lua_getinfo(L, "Sl", &ar);
                if (!ar.source || ar.currentline <= 0) continue;
                if (!chain.empty()) chain += " <- ";
                chain += std::string(ar.source) + ":" +
                         std::to_string(ar.currentline);
            }
            if (chain.empty()) chain = "<no lua frame>";
            const char* band = life <= 1 ? "life<=1" : life <= 10 ? "life<=10"
                                                                  : "life<=50";
            g_disband_fast[std::string(band) + " " + chain + " | " + bname]++;
        }
    }

    auto* sim = get_sim(L);

    // The units go back to the army pool, or the AI would run out of units for new platoons.
    // unit.PlatoonHandle stays, since it is the scripts' own field.
    if (sim) {
        auto* owner = sim->get_army(platoon->army_index());
        auto* pool = owner ? owner->find_platoon_by_name("ArmyPool") : nullptr;
        if (pool && pool != platoon) {
            for (u32 id : platoon->unit_ids()) {
                auto* e = sim->entity_registry().find(id);
                if (e && e->is_unit())
                    pool->add_unit(id);
            }
        }
    }

    if (platoon->lua_table_ref() >= 0) {
        lua_rawgeti(L, LUA_REGISTRYINDEX, platoon->lua_table_ref());
        int ptbl = lua_gettop(L);
        lua_pushstring(L, "OnDestroy");
        lua_gettable(L, ptbl);
        if (lua_isfunction(L, -1)) {
            lua_pushvalue(L, ptbl);
            if (lua_pcall(L, 1, 0, 0) != 0) {
                spdlog::warn("Platoon OnDestroy error: {}", lua_tostring(L, -1));
                lua_pop(L, 1);
            }
        } else {
            lua_pop(L, 1);
        }
        lua_pop(L, 1);
    }

    if (lua_istable(L, 2)) {
        lua_pushstring(L, "_c_object");
        lua_pushnil(L);
        lua_rawset(L, 2);
    }

    if (platoon->lua_table_ref() >= 0) {
        luaL_unref(L, LUA_REGISTRYINDEX, platoon->lua_table_ref());
        platoon->set_lua_table_ref(-2);
    }

    auto* brain = check_brain(L);
    if (brain) brain->destroy_platoon(platoon);

    return 0;
}

static int brain_GetPlatoonUniquelyNamed(lua_State* L) {
    auto* brain = check_brain(L);
    if (!brain) { lua_pushnil(L); return 1; }

    const char* name = luaL_checkstring(L, 2);
    auto* platoon = brain->find_platoon_by_name(name);

    if (platoon && platoon->lua_table_ref() >= 0) {
        lua_rawgeti(L, LUA_REGISTRYINDEX, platoon->lua_table_ref());
        // The pool may have been made before the platoon class was loaded, so its metatable is
        // set again.
        if (lua_istable(L, -1)) {
            osc::lua::set_instance_metatable(L, lua_gettop(L),
                                             "platoon_methods", "__platoon_class");
        }
    } else {
        spdlog::debug("GetPlatoonUniquelyNamed('{}') -> nil (brain={} platoon={} "
                      "ref={})",
                      name, brain->index(), platoon != nullptr,
                      platoon ? platoon->lua_table_ref() : -99);
        lua_pushnil(L);
    }
    return 1;
}

static std::string canonical_squad(lua_State* L, int index) {
    if (!lua_isstring(L, index)) return {};
    std::string squad = lua_tostring(L, index);
    std::transform(squad.begin(), squad.end(), squad.begin(),
                   [](unsigned char c) {
                       return static_cast<char>(std::tolower(c));
                   });
    return squad;
}

static bool platoon_unit_in_squad(const sim::Platoon& platoon, u32 id,
                                  const std::string& requested) {
    if (requested.empty()) return true;
    std::string actual = platoon.get_unit_squad(id);
    std::transform(actual.begin(), actual.end(), actual.begin(),
                   [](unsigned char c) {
                       return static_cast<char>(std::tolower(c));
                   });
    return actual == requested;
}

template <typename Fn>
static void for_each_platoon_unit(sim::Platoon& platoon, sim::SimState& sim,
                                  const std::string& squad, Fn&& fn) {
    for (u32 id : platoon.unit_ids()) {
        if (!platoon_unit_in_squad(platoon, id, squad)) continue;
        auto* entity = sim.entity_registry().find(id);
        if (!entity || !entity->is_unit()) continue;
        fn(*static_cast<sim::Unit*>(entity));
    }
}

static bool platoon_can_attack(sim::Platoon& platoon, sim::SimState& sim,
                               const std::string& squad, sim::Entity& target,
                               lua_State* L) {
    bool result = false;
    for_each_platoon_unit(platoon, sim, squad, [&](sim::Unit& unit) {
        if (result) return;
        for (const auto& weapon : unit.weapons()) {
            if (weapon &&
                weapon->can_target(unit, target, L, sim.terrain())) {
                result = true;
                return;
            }
        }
    });
    return result;
}

/// platoon:CanAttackTarget(squad, target) -> boolean
static int platoon_CanAttackTarget(lua_State* L) {
    auto* platoon = check_platoon(L);
    auto* sim = get_sim(L);
    auto* target = check_entity(L, 3);
    const bool ok = platoon && sim && target &&
                    platoon_can_attack(*platoon, *sim,
                                       canonical_squad(L, 2), *target, L);
    lua_pushboolean(L, ok ? 1 : 0);
    return 1;
}

static int platoon_GetPlatoonUnits(lua_State* L) {
    auto* platoon = check_platoon(L);
    auto* sim = get_sim(L);
    lua_newtable(L);
    if (!platoon || !sim) return 1;

    int result = lua_gettop(L);
    int idx = 1;
    for (u32 id : platoon->unit_ids()) {
        // One destroyed this tick is still one of them (0x007334b0).
        auto* e = sim->entity_registry().find(id);
        if (e && e->lua_table_ref() >= 0) {
            lua_pushnumber(L, idx++);
            lua_rawgeti(L, LUA_REGISTRYINDEX, e->lua_table_ref());
            lua_rawset(L, result);
        }
    }
    // It ends at the beginning of the next beat (platoon_beat.lua). A state of FAF's platoons
    // that begins before that would fail for want of a first unit.
    if (idx == 1 && !platoon->destroyed() && !platoon->uniquely_named())
        spdlog::debug("Platoon {} of army {} is asked for its units in tick {} and has none", platoon->platoon_id(),
                      platoon->army_index() + 1, sim->tick_count());
    return 1;
}

static int platoon_GetFactionIndex(lua_State* L) {
    auto* platoon = check_platoon(L);
    auto* sim = get_sim(L);
    i32 faction = 1;
    if (platoon && sim) {
        if (auto* brain = sim->get_army(platoon->army_index()))
            faction = brain->faction();
    }
    lua_pushnumber(L, faction);
    return 1;
}

// platoon:PlatoonCategoryCount(category)
static int platoon_PlatoonCategoryCount(lua_State* L) {
    auto* platoon = check_platoon(L);
    auto* sim = get_sim(L);
    i32 count = 0;
    if (platoon && sim && osc::lua::is_category(L, 2)) {
        for (u32 id : platoon->unit_ids()) {
            auto* e = sim->entity_registry().find(id);
            if (!e || e->dead_or_going() || !e->is_unit()) continue;
            auto* u = static_cast<sim::Unit*>(e);
            if (osc::lua::unit_matches_category(L, 2, u->categories()))
                count++;
        }
    }
    lua_pushnumber(L, count);
    return 1;
}

// platoon:PlatoonCategoryCountAroundPosition(category, position, radius)
static int platoon_PlatoonCategoryCountAroundPosition(lua_State* L) {
    auto* platoon = check_platoon(L);
    auto* sim = get_sim(L);
    i32 count = 0;
    if (platoon && sim && osc::lua::is_category(L, 2) && lua_istable(L, 3)) {
        lua_rawgeti(L, 3, 1);
        lua_rawgeti(L, 3, 2);
        lua_rawgeti(L, 3, 3);
        sim::Vector3 pos;
        pos.x = static_cast<f32>(lua_tonumber(L, -3));
        pos.y = static_cast<f32>(lua_tonumber(L, -2));
        pos.z = static_cast<f32>(lua_tonumber(L, -1));
        lua_pop(L, 3);
        f32 radius = static_cast<f32>(luaL_optnumber(L, 4, 20.0));
        f32 r2 = radius * radius;
        for (u32 id : platoon->unit_ids()) {
            auto* e = sim->entity_registry().find(id);
            if (!e || e->dead_or_going() || !e->is_unit()) continue;
            auto* u = static_cast<sim::Unit*>(e);
            const auto& up = e->position();
            f32 dx = up.x - pos.x, dy = up.y - pos.y, dz = up.z - pos.z;
            if (dx * dx + dy * dy + dz * dz > r2) continue;
            if (osc::lua::unit_matches_category(L, 2, u->categories()))
                count++;
        }
    }
    lua_pushnumber(L, count);
    return 1;
}

static int platoon_GetSquadUnits(lua_State* L) {
    auto* platoon = check_platoon(L);
    auto* sim = get_sim(L);
    lua_newtable(L);
    if (!platoon || !sim) return 1;

    const std::string squad = canonical_squad(L, 2);
    int result = lua_gettop(L);
    int idx = 1;
    for (u32 id : platoon->unit_ids()) {
        auto* e = sim->entity_registry().find(id);
        if (!e || e->lua_table_ref() < 0) continue;
        if (!platoon_unit_in_squad(*platoon, id, squad)) continue;
        lua_pushnumber(L, idx++);
        lua_rawgeti(L, LUA_REGISTRYINDEX, e->lua_table_ref());
        lua_rawset(L, result);
    }
    return 1;
}

static int platoon_GetSquadPosition(lua_State* L) {
    auto* platoon = check_platoon(L);
    auto* sim = get_sim(L);
    if (!platoon || !sim) { lua_pushnil(L); return 1; }

    const std::string squad = canonical_squad(L, 2);
    sim::Vector3 sum{};
    u32 count = 0;
    for_each_platoon_unit(*platoon, *sim, squad, [&](sim::Unit& unit) {
        sum.x += unit.position().x;
        sum.y += unit.position().y;
        sum.z += unit.position().z;
        ++count;
    });
    if (count == 0) { lua_pushnil(L); return 1; }
    sum.x /= static_cast<f32>(count);
    sum.y /= static_cast<f32>(count);
    sum.z /= static_cast<f32>(count);
    push_vector3(L, sum);
    return 1;
}

static int platoon_GetPlatoonPosition(lua_State* L) {
    auto* platoon = check_platoon(L);
    auto* sim = get_sim(L);
    if (!platoon || !sim) { lua_pushnil(L); return 1; }

    auto pos = platoon->get_position(sim->entity_registry());
    bool has_units = false;
    for (u32 id : platoon->unit_ids()) {
        auto* e = sim->entity_registry().find(id);
        if (e) { has_units = true; break; }
    }
    if (!has_units) { lua_pushnil(L); return 1; }

    push_vector3(L, pos);
    return 1;
}

static int platoon_GetBrain(lua_State* L) {
    auto* platoon = check_platoon(L);
    auto* sim = get_sim(L);
    if (!platoon || !sim) { lua_pushnil(L); return 1; }

    auto* brain = sim->get_army(platoon->army_index());
    if (!brain || brain->lua_table_ref() < 0) { lua_pushnil(L); return 1; }

    lua_rawgeti(L, LUA_REGISTRYINDEX, brain->lua_table_ref());
    return 1;
}

static int platoon_GetPersonality(lua_State* L) {
    auto* platoon = check_platoon(L);
    auto* sim = get_sim(L);
    auto* brain = platoon && sim ? sim->get_army(platoon->army_index()) : nullptr;
    if (!brain || brain->lua_table_ref() < 0) { lua_pushnil(L); return 1; }
    lua_rawgeti(L, LUA_REGISTRYINDEX, brain->lua_table_ref());
    lua_replace(L, 1);
    return brain_GetPersonality(L);
}

static int platoon_UniquelyNamePlatoon(lua_State* L) {
    auto* platoon = check_platoon(L);
    // This name protects the platoon from being ended when it is empty, unlike the template
    // name of MakePlatoon.
    if (platoon && lua_isstring(L, 2))
        platoon->set_uniquely_named(lua_tostring(L, 2));
    return 0;
}

static int platoon_Stop(lua_State* L) {
    auto* platoon = check_platoon(L);
    auto* sim = get_sim(L);
    if (!platoon || !sim) return 0;

    // Stops as retail's CPlatoon::Stop does: what is being built is ended first. The log says
    // which platoon stopped a factory.
    {
        int factory_victims = 0;
        std::string victims;
        for (u32 id : platoon->unit_ids()) {
            auto* e = sim->entity_registry().find(id);
            if (!e || !e->is_unit()) continue;
            auto* u = static_cast<sim::Unit*>(e);
            bool has_factory_cmd = false;
            for (const auto& c : u->command_queue())
                if (c.type == sim::CommandType::BuildFactory) {
                    has_factory_cmd = true;
                    break;
                }
            if (has_factory_cmd) {
                ++factory_victims;
                victims += " #" + std::to_string(id) + " '" +
                           u->blueprint_id() + "' queue=" +
                           std::to_string(u->command_queue().size());
            }
        }
        if (factory_victims) {
            // Who called, for the log.
            std::string caller;
            lua_Debug ar;
            for (int level = 1; lua_getstack(L, level, &ar); ++level) {
                if (lua_getinfo(L, "Sln", &ar) == 0) continue;
                if (ar.what && ar.what[0] == 'C') continue;
                caller = std::string(ar.source ? ar.source : "?") + ":" +
                         std::to_string(ar.currentline);
                if (ar.name && *ar.name)
                    caller += " (" + std::string(ar.name) + ")";
                break;
            }
            // Not a warning: nothing is wrong by itself.
            spdlog::debug("[ai-fac-probe] tick={} platoon:Stop on '{}' "
                          "plan='{}' units={} hit {} factory/ies with queued "
                          "BuildFactory:{} caller=[{}]",
                          sim->tick_count(), platoon->name(),
                          platoon->plan_name(), platoon->unit_ids().size(),
                          factory_victims, victims, caller);
        }
    }
    const std::string squad = canonical_squad(L, 2);
    for_each_platoon_unit(*platoon, *sim, squad, [&](sim::Unit& unit) {
        if (unit.is_killed()) return; // Moho 0x102f9440
        unit.drop_commands(sim->entity_registry(), L, sim->pathfinding_grid(),
                           "platoon:Stop");
    });
    return 0;
}

static std::string platoon_formation_script(lua_State* L, sim::SimState& sim,
        const std::vector<u32>& ids, const std::string& requested) {
    if (requested.empty() || ids.size() <= 1) return {};
    bool air = false, surface = false;
    for (u32 id : ids) {
        auto* unit = static_cast<sim::Unit*>(sim.entity_registry().find(id));
        if (unit->is_air_unit()) air = true;
        else surface = true;
    }
    const char* list = !air ? "SurfaceFormations"
        : surface ? "ComboFormations" : "AirFormations";
    const int top = lua_gettop(L);
    std::string result;
    lua_getglobal(L, "import");
    lua_pushstring(L, "/lua/formations.lua");
    if (lua_pcall(L, 1, 1, 0) == 0 && lua_istable(L, -1)) {
        lua_pushstring(L, list);
        lua_gettable(L, -2);
        if (lua_istable(L, -1)) {
            // The name as it is written in the list, whatever the case of the argument (Moho
            // 0x10163ee0).
            const auto lower = [](std::string value) {
                for (char& c : value)
                    if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
                return value;
            };
            const auto key = lower(requested);
            const int count = luaL_getn(L, -1);
            for (int i = 1; i <= count; ++i) {
                lua_rawgeti(L, -1, i);
                if (lua_isstring(L, -1) && lower(lua_tostring(L, -1)) == key)
                    result = lua_tostring(L, -1);
                lua_pop(L, 1);
                if (!result.empty()) break;
            }
        }
    } else {
        spdlog::warn("[formation] platoon cannot import formations.lua");
    }
    lua_settop(L, top);
    return result;
}

static int platoon_issue_formation_move(lua_State* L, sim::Platoon& platoon,
        sim::SimState& sim, sim::Vector3 position, sim::CommandType type,
        const std::string& requested_squad) {
    // With an override all squads together, else one after the other from Attack to Scout,
    // without Unassigned (exe 0x0072d860).
    if (sim.terrain())
        position.y = sim.terrain()->get_surface_height(position.x, position.z);
    lua_newtable(L);
    const int result = lua_gettop(L);
    int count = 0;
    const auto issue = [&](const std::string& squad, const std::string& formation) {
        std::vector<u32> ids;
        for_each_platoon_unit(platoon, sim, squad, [&](sim::Unit& unit) {
            if (!unit.is_killed()) ids.push_back(unit.entity_id());
        });
        if (ids.empty()) return;
        sim::UnitCommand command;
        command.type = type;
        command.target_pos = position;
        command.command_id = sim.next_command_id();
        command.formation_name = platoon_formation_script(L, sim, ids, formation);
        command.formation_heading = 0; // native identity orientation, spacing 1
        // One alone gets an ordinary order (Moho 0x102fa579, 0x102f97f9).
        command.in_formation = !command.formation_name.empty() && ids.size() > 1;
        // Behind the others, so a script can send a platoon along a route point
        // by point (exe 0x0072d54a, 0x0072dbdd and the five like them).
        sim.route_command(ids, command, false);
        lua_pushnumber(L, command.command_id);
        lua_rawseti(L, result, ++count);
    };
    if (!platoon.formation_override().empty()) {
        issue({}, platoon.formation_override());
    } else {
        for (const char* squad : {"attack", "artillery", "guard", "support", "scout"})
            if (requested_squad.empty() || requested_squad == squad)
                issue(squad, platoon.squad_formation(squad));
    }
    return 1;
}

/// One order for all of them behind the others; the platoon's answer is its handle.
static int platoon_issue_plain(lua_State* L, sim::SimState& sim, const std::vector<u32>& ids,
                               sim::CommandType type, const sim::Vector3& position, u32 target) {
    lua_newtable(L);
    if (ids.empty()) return 1;
    sim::UnitCommand command;
    command.type = type;
    command.target_pos = position;
    command.target_id = target;
    command.command_id = sim.next_command_id();
    sim.route_command(ids, command, false);
    lua_pushnumber(L, command.command_id);
    lua_rawseti(L, -2, 1);
    return 1;
}

static int platoon_UseFerryBeacon(lua_State* L) {
    auto* platoon = check_platoon(L);
    auto* sim = get_sim(L);
    auto* beacon = check_entity(L, 3);
    if (!platoon || !sim || !beacon) {
        lua_pushnil(L);
        return 1;
    }
    std::vector<u32> ids;
    for_each_platoon_unit(*platoon, *sim, {}, [&](sim::Unit& unit) {
        if (!unit.is_killed() && !unit.is_being_built() && unit.max_speed() > 0 &&
            osc::lua::unit_matches_category(L, 2, unit.categories()))
            ids.push_back(unit.entity_id());
    });
    return platoon_issue_plain(L, *sim, ids, sim::CommandType::TransportLoad, beacon->position(), beacon->entity_id());
}

static int platoon_MoveToLocation(lua_State* L) {
    auto* platoon = check_platoon(L);
    auto* sim = get_sim(L);
    if (!platoon || !sim || !lua_istable(L, 2)) {
        lua_pushnil(L);
        return 1;
    }

    // The place is argument 2.
    sim::Vector3 pos{};
    lua_rawgeti(L, 2, 1);
    if (lua_isnumber(L, -1)) pos.x = static_cast<f32>(lua_tonumber(L, -1));
    lua_pop(L, 1);
    lua_rawgeti(L, 2, 2);
    if (lua_isnumber(L, -1)) pos.y = static_cast<f32>(lua_tonumber(L, -1));
    lua_pop(L, 1);
    lua_rawgeti(L, 2, 3);
    if (lua_isnumber(L, -1)) pos.z = static_cast<f32>(lua_tonumber(L, -1));
    lua_pop(L, 1);

    const std::string squad = canonical_squad(L, 4);
    // With transports it is one plain move of the squad and of every transport of the
    // platoon, whatever squad that is in (exe 0x0072d860; the order is 2, Move, at
    // 0x0072db88). Nobody is loaded.
    if (lua_toboolean(L, 3) != 0) {
        std::vector<u32> ids;
        const auto add = [&](sim::Unit& unit) {
            if (!unit.is_killed() && std::find(ids.begin(), ids.end(), unit.entity_id()) == ids.end())
                ids.push_back(unit.entity_id());
        };
        for_each_platoon_unit(*platoon, *sim, squad, add);
        for_each_platoon_unit(*platoon, *sim, {}, [&](sim::Unit& unit) {
            if (unit.has_category("TRANSPORTATION")) add(unit);
        });
        return platoon_issue_plain(L, *sim, ids, sim::CommandType::Move, pos, 0);
    }
    return platoon_issue_formation_move(L, *platoon, *sim, pos,
                                        sim::CommandType::Move, squad);
}

static int platoon_AggressiveMoveToLocation(lua_State* L) {
    auto* platoon = check_platoon(L);
    auto* sim = get_sim(L);
    if (!platoon || !sim || !lua_istable(L, 2)) {
        lua_pushnil(L);
        return 1;
    }

    sim::Vector3 position{};
    lua_rawgeti(L, 2, 1);
    position.x = static_cast<f32>(lua_tonumber(L, -1));
    lua_pop(L, 1);
    lua_rawgeti(L, 2, 2);
    position.y = static_cast<f32>(lua_tonumber(L, -1));
    lua_pop(L, 1);
    lua_rawgeti(L, 2, 3);
    position.z = static_cast<f32>(lua_tonumber(L, -1));
    lua_pop(L, 1);

    const std::string squad = canonical_squad(L, 3);
    return platoon_issue_formation_move(L, *platoon, *sim, position,
                                        sim::CommandType::AggressiveMove, squad);
}

static int platoon_Patrol(lua_State* L) {
    auto* platoon = check_platoon(L);
    auto* sim = get_sim(L);
    if (!platoon || !sim || !lua_istable(L, 2)) {
        lua_pushnil(L);
        return 1;
    }

    sim::Vector3 pos{};
    lua_rawgeti(L, 2, 1);
    if (lua_isnumber(L, -1)) pos.x = static_cast<f32>(lua_tonumber(L, -1));
    lua_pop(L, 1);
    lua_rawgeti(L, 2, 2);
    if (lua_isnumber(L, -1)) pos.y = static_cast<f32>(lua_tonumber(L, -1));
    lua_pop(L, 1);
    lua_rawgeti(L, 2, 3);
    if (lua_isnumber(L, -1)) pos.z = static_cast<f32>(lua_tonumber(L, -1));
    lua_pop(L, 1);

    // One order for each squad.
    return platoon_issue_formation_move(L, *platoon, *sim, pos,
                                        sim::CommandType::Patrol, canonical_squad(L, 3));
}

// A platoon's order goes behind the others, like a script's (exe 0x0072eb01 to
// attack, 0x0072ef49 to guard, 0x00730428 to unload: all pass "do not clear").
static int platoon_AttackTarget(lua_State* L) {
    auto* platoon = check_platoon(L);
    auto* sim = get_sim(L);
    if (!platoon || !sim) { lua_pushnil(L); return 1; }

    auto* target = check_entity(L, 2);
    if (!target) { lua_pushnil(L); return 1; }

    u32 cmd_id = sim->next_command_id();
    sim::UnitCommand cmd;
    cmd.type = sim::CommandType::Attack;
    cmd.target_id = target->entity_id();
    cmd.target_pos = target->position();
    cmd.command_id = cmd_id;

    const std::string squad = canonical_squad(L, 3);
    for_each_platoon_unit(*platoon, *sim, squad,
                          [&](sim::Unit& unit) { sim->give_order(unit, cmd); });
    lua_pushnumber(L, cmd_id);
    return 1;
}

static int platoon_GuardTarget(lua_State* L) {
    auto* platoon = check_platoon(L);
    auto* sim = get_sim(L);
    if (!platoon || !sim) { lua_pushnil(L); return 1; }

    auto* target = check_entity(L, 2);
    if (!target) { lua_pushnil(L); return 1; }

    u32 cmd_id = sim->next_command_id();
    sim::UnitCommand cmd;
    cmd.type = sim::CommandType::Guard;
    cmd.target_id = target->entity_id();
    cmd.command_id = cmd_id;

    const std::string squad = canonical_squad(L, 3);
    for_each_platoon_unit(*platoon, *sim, squad,
                          [&](sim::Unit& unit) { sim->give_order(unit, cmd); });
    lua_pushnumber(L, cmd_id);
    return 1;
}

static int platoon_IsMoving(lua_State* L) {
    auto* platoon = check_platoon(L);
    auto* sim = get_sim(L);
    bool moving = false;
    if (platoon && sim) {
        const std::string squad = canonical_squad(L, 2);
        for_each_platoon_unit(*platoon, *sim, squad, [&](sim::Unit& unit) {
            moving = moving || unit.is_moving();
        });
    }
    lua_pushboolean(L, moving ? 1 : 0);
    return 1;
}

static int platoon_UnloadAllAtLocation(lua_State* L) {
    auto* platoon = check_platoon(L);
    auto* sim = get_sim(L);
    if (!platoon || !sim || !lua_istable(L, 2)) {
        lua_pushnil(L);
        return 1;
    }
    sim::Vector3 position{};
    lua_rawgeti(L, 2, 1);
    position.x = static_cast<f32>(lua_tonumber(L, -1));
    lua_pop(L, 1);
    lua_rawgeti(L, 2, 2);
    position.y = static_cast<f32>(lua_tonumber(L, -1));
    lua_pop(L, 1);
    lua_rawgeti(L, 2, 3);
    position.z = static_cast<f32>(lua_tonumber(L, -1));
    lua_pop(L, 1);

    // One order for everything of it that transports, or carries aircraft (0x102fc7c0).
    std::vector<u32> ids;
    for_each_platoon_unit(*platoon, *sim, {}, [&](sim::Unit& unit) {
        if (!unit.is_killed() && !unit.is_being_built() &&
            (unit.has_category("TRANSPORTATION") || unit.has_category("CARRIER")))
            ids.push_back(unit.entity_id());
    });
    return platoon_issue_plain(L, *sim, ids, sim::CommandType::TransportUnload, position, 0);
}

namespace {
/// By the distance and then the entity id, or equals would be decided by chance.
struct Near {
    f32 distance;
    sim::Unit* unit;
    bool operator<(const Near& o) const {
        return distance != o.distance ? distance < o.distance
                                      : unit->entity_id() < o.unit->entity_id();
    }
};

/// The closest for which `will_do` holds, or none. That may be costly, so the closest are asked
/// first.
template <typename F>
sim::Unit* closest(std::vector<Near>& units, F&& will_do) {
    std::sort(units.begin(), units.end());
    for (const Near& near : units)
        if (will_do(*near.unit)) return near.unit;
    return nullptr;
}
} // namespace

// platoon:FindClosestUnit(squad, allyStatus, isUnit, category) -> unit or nil.
static int platoon_FindClosestUnit(lua_State* L) {
    auto* platoon = check_platoon(L);
    auto* sim = get_sim(L);
    if (!platoon || !sim) { lua_pushnil(L); return 1; }

    const sim::Alliance wanted = osc::lua::alliance_word(L, 3);
    const std::string squad = canonical_squad(L, 2);
    const bool must_attack = lua_toboolean(L, 4) != 0;
    int cat_idx = osc::lua::is_category(L, 5) ? 5 : 0;

    sim::Vector3 center{};
    u32 center_count = 0;
    for_each_platoon_unit(*platoon, *sim, squad, [&](sim::Unit& unit) {
        center.x += unit.position().x;
        center.y += unit.position().y;
        center.z += unit.position().z;
        ++center_count;
    });
    if (center_count == 0) { lua_pushnil(L); return 1; }
    center.x /= static_cast<f32>(center_count);
    center.y /= static_cast<f32>(center_count);
    center.z /= static_cast<f32>(center_count);

    auto* brain = sim->get_army(platoon->army_index());
    if (!brain) { lua_pushnil(L); return 1; }
    i32 my_army = brain->index();

    std::vector<Near> candidates;
    for (u32 eid : sim->entity_registry().ordered_unit_ids()) {
        auto* entity = sim->entity_registry().find(eid);
        if (!entity || entity->is_killed()) continue; // Moho 0x102f9040
        auto* unit = static_cast<sim::Unit*>(entity);

        if (alliance_with(*brain, unit->army()) != wanted) continue;
        if (!sim->knows_of(*unit, static_cast<u32>(my_army))) continue;

        if (cat_idx > 0 &&
            !osc::lua::unit_matches_category(L, cat_idx, unit->categories()))
            continue;
        const f32 dx = unit->position().x - center.x;
        const f32 dz = unit->position().z - center.z;
        if (const f32 far = dx * dx + dz * dz; far < 1e30f) candidates.push_back({far, unit});
    }
    const auto* best = closest(candidates, [&](sim::Unit& unit) {
        return !must_attack || platoon_can_attack(*platoon, *sim, squad, unit, L);
    });

    if (best && best->lua_table_ref() >= 0) {
        lua_rawgeti(L, LUA_REGISTRYINDEX, best->lua_table_ref());
    } else {
        lua_pushnil(L);
    }
    return 1;
}

// platoon:FindPrioritizedUnit(squad, allyStatus, canAttack, position, radius): the nearest of
// the first category in the squad's list that has any.
static int platoon_FindPrioritizedUnit(lua_State* L) {
    auto* platoon = check_platoon(L);
    auto* sim = get_sim(L);
    if (!platoon || !sim) { lua_pushnil(L); return 1; }

    const sim::Alliance wanted = osc::lua::alliance_word(L, 3);
    const std::string squad = canonical_squad(L, 2);
    const bool must_attack = lua_toboolean(L, 4) != 0;

    f32 px = 0, pz = 0;
    if (lua_istable(L, 5)) {
        lua_rawgeti(L, 5, 1);
        px = static_cast<f32>(lua_tonumber(L, -1));
        lua_pop(L, 1);
        lua_rawgeti(L, 5, 3);
        pz = static_cast<f32>(lua_tonumber(L, -1));
        lua_pop(L, 1);
    }

    f32 radius = lua_isnumber(L, 6) ? static_cast<f32>(lua_tonumber(L, 6)) : 512.0f;

    auto* brain = sim->get_army(platoon->army_index());
    if (!brain) { lua_pushnil(L); return 1; }
    i32 my_army = brain->index();

    const int priorities_ref = platoon->priority_targets_ref(squad);
    if (priorities_ref < 0) { lua_pushnil(L); return 1; }
    lua_rawgeti(L, LUA_REGISTRYINDEX, priorities_ref);
    const int priorities = lua_gettop(L);

    const auto ids = sim->entity_registry().collect_in_radius(
        px, pz, radius, sim::EntityRegistry::Among::Units);
    sim::Unit* best = nullptr;
    std::vector<Near> candidates;
    for (int priority = 1; ; ++priority) {
        lua_rawgeti(L, priorities, priority);
        if (lua_isnil(L, -1)) { lua_pop(L, 1); break; }
        const int category = lua_gettop(L);
        candidates.clear();
        for (u32 eid : ids) {
            auto* entity = sim->entity_registry().find(eid);
            if (!entity || !entity->is_unit() || entity->dead_or_going()) continue;
            auto* unit = static_cast<sim::Unit*>(entity);

            if (alliance_with(*brain, unit->army()) != wanted) continue;
            if (!sim->knows_of(*unit, static_cast<u32>(my_army))) continue;
            if (osc::lua::is_category(L, category) &&
                !osc::lua::unit_matches_category(L, category,
                                                 unit->categories()))
                continue;
            const f32 dx = unit->position().x - px;
            const f32 dz = unit->position().z - pz;
            if (const f32 far = dx * dx + dz * dz; far < 1e30f)
                candidates.push_back({far, unit});
        }
        best = closest(candidates, [&](sim::Unit& unit) {
            return !must_attack || platoon_can_attack(*platoon, *sim, squad, unit, L);
        });
        lua_pop(L, 1); // category
        if (best) break;
    }
    lua_remove(L, priorities);

    if (best && best->lua_table_ref() >= 0) {
        lua_rawgeti(L, LUA_REGISTRYINDEX, best->lua_table_ref());
    } else {
        lua_pushnil(L);
    }
    return 1;
}

// The argument is one command, or the list that a move of a platoon returns.
static int platoon_IsCommandsActive(lua_State* L) {
    auto* platoon = check_platoon(L);
    auto* sim = get_sim(L);
    if (!platoon || !sim) {
        lua_pushboolean(L, 0);
        return 1;
    }

    std::vector<u32> command_ids;
    if (lua_istable(L, 2)) {
        for (int i = 1, n = luaL_getn(L, 2); i <= n; ++i) {
            lua_rawgeti(L, 2, i);
            if (lua_isnumber(L, -1))
                command_ids.push_back(static_cast<u32>(lua_tonumber(L, -1)));
            lua_pop(L, 1);
        }
    } else if (lua_isnumber(L, 2)) {
        command_ids.push_back(static_cast<u32>(lua_tonumber(L, 2)));
    }

    for (u32 id : platoon->unit_ids()) {
        auto* e = sim->entity_registry().find(id);
        if (!e || !e->is_unit()) continue;
        auto* unit = static_cast<sim::Unit*>(e);

        for (const auto& cmd : unit->command_queue()) {
            if (cmd.command_id != 0 &&
                std::find(command_ids.begin(), command_ids.end(), cmd.command_id)
                    != command_ids.end()) {
                lua_pushboolean(L, 1);
                return 1;
            }
        }
    }

    lua_pushboolean(L, 0);
    return 1;
}

// platoon:CalculatePlatoonThreat(threatType, category)
static int platoon_CalculatePlatoonThreat(lua_State* L) {
    auto* platoon = check_platoon(L);
    auto* sim = get_sim(L);
    if (!platoon || !sim) {
        lua_pushnumber(L, 0);
        return 1;
    }

    const char* threat_type = lua_isstring(L, 2) ? lua_tostring(L, 2) : "Overall";
    int cat_idx = osc::lua::is_category(L, 3) ? 3 : 0;

    f32 total = 0;
    for (u32 id : platoon->unit_ids()) {
        auto* e = sim->entity_registry().find(id);
        if (!e || e->dead_or_going() || !e->is_unit()) continue;
        auto* unit = static_cast<sim::Unit*>(e);

        if (cat_idx > 0 &&
            !osc::lua::unit_matches_category(L, cat_idx, unit->categories()))
            continue;

        total += get_unit_threat_for_type(unit, threat_type);
    }

    lua_pushnumber(L, total);
    return 1;
}

// platoon:CalculatePlatoonThreatAroundPosition(threatType, category, position, radius)
static int platoon_CalculatePlatoonThreatAroundPosition(lua_State* L) {
    auto* platoon = check_platoon(L);
    auto* sim = get_sim(L);
    if (!platoon || !sim) {
        lua_pushnumber(L, 0);
        return 1;
    }

    const char* threat_type = lua_isstring(L, 2) ? lua_tostring(L, 2) : "Overall";
    int cat_idx = osc::lua::is_category(L, 3) ? 3 : 0;

    f32 px = 0, pz = 0;
    if (lua_istable(L, 4)) {
        lua_rawgeti(L, 4, 1);
        px = static_cast<f32>(lua_tonumber(L, -1));
        lua_pop(L, 1);
        lua_rawgeti(L, 4, 3);
        pz = static_cast<f32>(lua_tonumber(L, -1));
        lua_pop(L, 1);
    }

    f32 radius = lua_isnumber(L, 5) ? static_cast<f32>(lua_tonumber(L, 5)) : 0;
    f32 radius_sq = radius * radius;

    f32 total = 0;
    for (u32 id : platoon->unit_ids()) {
        auto* e = sim->entity_registry().find(id);
        if (!e || e->dead_or_going() || !e->is_unit()) continue;
        auto* unit = static_cast<sim::Unit*>(e);

        if (cat_idx > 0 &&
            !osc::lua::unit_matches_category(L, cat_idx, unit->categories()))
            continue;

        if (radius > 0) {
            auto pos = unit->position();
            f32 dx = pos.x - px;
            f32 dz = pos.z - pz;
            if (dx * dx + dz * dz > radius_sq) continue;
        }

        total += get_unit_threat_for_type(unit, threat_type);
    }

    lua_pushnumber(L, total);
    return 1;
}

namespace {

/// Whom a squad of a template takes: a category, or one kind of unit by its name (exe
/// 0x00733d11), in upper or lower case (0x0072ad04).
struct SquadKind {
    int category = 0; ///< its place on the stack
    std::string name;

    SquadKind(lua_State* L, int index) {
        if (lua_type(L, index) == LUA_TSTRING) name = lua_tostring(L, index);
        else if (osc::lua::is_category(L, index)) category = index;
    }
    bool valid() const { return category != 0 || !name.empty(); }
    bool takes(lua_State* L, const sim::Unit& unit) const {
        return category != 0
                   ? osc::lua::unit_matches_category(L, category, unit.categories())
                   : same_word(name.c_str(), unit.blueprint_id().c_str());
    }
};

} // namespace

// platoon:CanFormPlatoon(template, count, location, radius) -> boolean. template = {name, plan,
// {category or unit, min, max, squad, formation}, ...}; min and max count `count` times;
// location and radius may be left out. Not without anybody, whatever the minima (exe 0x00734087).
// For the log: name and plan of a template.
static std::string tmpl_label(lua_State* L, int tmpl) {
    std::string out;
    lua_rawgeti(L, tmpl, 1);
    out += lua_isstring(L, -1) ? lua_tostring(L, -1) : "?";
    lua_pop(L, 1);
    out += "/";
    lua_rawgeti(L, tmpl, 2);
    out += lua_isstring(L, -1) ? lua_tostring(L, -1) : "?";
    lua_pop(L, 1);
    return out;
}

static int platoon_CanFormPlatoon(lua_State* L) {
    auto* platoon = check_platoon(L);
    auto* sim = get_sim(L);
    if (!platoon || !sim || !lua_istable(L, 2)) {
        lua_pushboolean(L, 0);
        return 1;
    }

    int tmpl = 2;
    int multiplier = lua_isnumber(L, 3)
                         ? static_cast<int>(lua_tonumber(L, 3))
                         : 1;
    if (multiplier < 1) multiplier = 1;

    bool has_location = lua_istable(L, 4) && lua_isnumber(L, 5);
    f32 loc_x = 0, loc_z = 0, radius_sq = 0;
    if (has_location) {
        lua_rawgeti(L, 4, 1);
        loc_x = static_cast<f32>(lua_tonumber(L, -1));
        lua_pop(L, 1);
        lua_rawgeti(L, 4, 3);
        loc_z = static_cast<f32>(lua_tonumber(L, -1));
        lua_pop(L, 1);
        f32 r = static_cast<f32>(lua_tonumber(L, 5));
        radius_sq = r * r;
    }

    int anybody = 0;
    for (int i = 3; ; i++) {
        lua_rawgeti(L, tmpl, i);
        if (lua_isnil(L, -1)) { lua_pop(L, 1); break; }
        if (!lua_istable(L, -1)) { lua_pop(L, 1); continue; }
        int sub = lua_gettop(L);

        lua_rawgeti(L, sub, 1);
        const SquadKind kind(L, lua_gettop(L));
        if (!kind.valid()) {
            lua_pop(L, 2); // kind + sub
            continue;
        }

        lua_rawgeti(L, sub, 2);
        int min_count = lua_isnumber(L, -1)
                            ? static_cast<int>(lua_tonumber(L, -1)) * multiplier
                            : multiplier;
        lua_pop(L, 1);

        int matched = 0;
        for (u32 id : platoon->unit_ids()) {
            auto* e = sim->entity_registry().find(id);
            if (!e || e->dead_or_going() || !e->is_unit()) continue;
            auto* unit = static_cast<sim::Unit*>(e);

            if (!kind.takes(L, *unit)) continue;

            if (has_location) {
                auto pos = unit->position();
                f32 dx = pos.x - loc_x;
                f32 dz = pos.z - loc_z;
                if (dx * dx + dz * dz > radius_sq) continue;
            }

            matched++;
        }

        lua_pop(L, 1); // kind
        lua_pop(L, 1); // sub

        anybody += matched;
        if (matched < min_count) {
            lua_pushboolean(L, 0);
            return 1;
        }
    }

    lua_pushboolean(L, anybody > 0);
    return 1;
}

// platoon:FormPlatoon(template, count, location, radius) -> a new platoon with units out of
// this one.
static int platoon_FormPlatoon(lua_State* L) {
    auto* pool = check_platoon(L);
    auto* sim = get_sim(L);
    if (lua_istable(L, 2))
        spdlog::debug("[ai-form] FORMED {}", tmpl_label(L, 2));
    if (!pool || !sim || !lua_istable(L, 2)) {
        lua_pushnil(L);
        return 1;
    }

    int tmpl = 2;
    int multiplier = lua_isnumber(L, 3)
                         ? static_cast<int>(lua_tonumber(L, 3))
                         : 1;
    if (multiplier < 1) multiplier = 1;

    bool has_location = lua_istable(L, 4) && lua_isnumber(L, 5);
    f32 loc_x = 0, loc_z = 0, radius_sq = 0;
    if (has_location) {
        lua_rawgeti(L, 4, 1);
        loc_x = static_cast<f32>(lua_tonumber(L, -1));
        lua_pop(L, 1);
        lua_rawgeti(L, 4, 3);
        loc_z = static_cast<f32>(lua_tonumber(L, -1));
        lua_pop(L, 1);
        f32 r = static_cast<f32>(lua_tonumber(L, 5));
        radius_sq = r * r;
    }

    auto* brain = sim->get_army(pool->army_index());
    if (!brain) { lua_pushnil(L); return 1; }

    lua_rawgeti(L, tmpl, 2);
    std::string plan = lua_isstring(L, -1) ? lua_tostring(L, -1) : "";
    lua_pop(L, 1);

    auto* new_platoon = brain->create_platoon("");
    // For the log.
    new_platoon->set_created_tick(sim->tick_count());
    sim->note_platoon_made();
    new_platoon->set_plan_name(plan);

    auto pool_ids = pool->unit_ids();

    std::vector<u32> transferred;

    for (int i = 3; ; i++) {
        lua_rawgeti(L, tmpl, i);
        if (lua_isnil(L, -1)) { lua_pop(L, 1); break; }
        if (!lua_istable(L, -1)) { lua_pop(L, 1); continue; }
        int sub = lua_gettop(L);

        lua_rawgeti(L, sub, 1);
        const SquadKind kind(L, lua_gettop(L));
        if (!kind.valid()) {
            lua_pop(L, 2); // kind + sub
            continue;
        }

        // The minimum at [2] is CanFormPlatoon's to ask. [3] is the maximum.
        lua_rawgeti(L, sub, 3);
        int max_count = lua_isnumber(L, -1)
                            ? static_cast<int>(lua_tonumber(L, -1)) * multiplier
                            : multiplier;
        lua_pop(L, 1);

        lua_rawgeti(L, sub, 4);
        std::string squad = lua_isstring(L, -1) ? lua_tostring(L, -1) : "Unassigned";
        lua_pop(L, 1);

        // [5] is the formation of the squad.
        lua_rawgeti(L, sub, 5);
        new_platoon->ensure_squad(squad,
            lua_isstring(L, -1) ? lua_tostring(L, -1) : "");
        lua_pop(L, 1);

        int taken = 0;
        for (u32 id : pool_ids) {
            if (taken >= max_count) break;

            bool already = false;
            for (u32 t : transferred) {
                if (t == id) { already = true; break; }
            }
            if (already) continue;

            auto* e = sim->entity_registry().find(id);
            if (!e || e->dead_or_going() || !e->is_unit()) continue;
            auto* unit = static_cast<sim::Unit*>(e);

            if (!kind.takes(L, *unit)) continue;

            if (has_location) {
                auto pos = unit->position();
                f32 dx = pos.x - loc_x;
                f32 dz = pos.z - loc_z;
                if (dx * dx + dz * dz > radius_sq) continue;
            }

            // It leaves any other platoon. Argument 1 is a platoon here and no brain.
            if (auto* b = sim->get_army(new_platoon->army_index()))
                b->move_unit_to_platoon(new_platoon, id);
            else
                new_platoon->add_unit(id);
            new_platoon->set_unit_squad(id, squad);
            transferred.push_back(id);
            taken++;
        }

        lua_pop(L, 1); // kind
        lua_pop(L, 1); // sub
    }

    for (u32 id : transferred) {
        pool->remove_unit(id);
    }

    lua_newtable(L);
    int plat_tbl = lua_gettop(L);

    lua_pushstring(L, "_c_object");
    lua_pushlightuserdata(L, new_platoon);
    lua_rawset(L, plat_tbl);

    lua_pushstring(L, "PlanName");
    lua_pushstring(L, plan.c_str());
    lua_rawset(L, plat_tbl);

    osc::lua::set_instance_metatable(L, plat_tbl, "platoon_methods",
                                     "__platoon_class");

    lua_pushvalue(L, plat_tbl);
    new_platoon->set_lua_table_ref(luaL_ref(L, LUA_REGISTRYINDEX));

    lua_pushstring(L, "OnCreate");
    lua_gettable(L, plat_tbl);
    if (lua_isfunction(L, -1)) {
        lua_pushvalue(L, plat_tbl);
        lua_pushstring(L, plan.c_str());
        if (lua_pcall(L, 2, 0, 0) != 0) {
            spdlog::warn("FormPlatoon OnCreate error: {}", lua_tostring(L, -1));
            lua_pop(L, 1);
        }
    } else {
        lua_pop(L, 1);
    }

    spdlog::debug("FormPlatoon: id={} army={} plan='{}' units={}",
                 new_platoon->platoon_id(), brain->index(), plan,
                 new_platoon->unit_ids().size());

    lua_pushvalue(L, plat_tbl);
    return 1;
}

// brain:CanBuildStructureAt(blueprint, position) -> bool. The same question that
// FindPlaceToBuild asks.
static int brain_CanBuildStructureAt(lua_State* L) {
    auto* sim = get_sim(L);
    if (!sim) { lua_pushboolean(L, 1); return 1; }
    // With the army, so that places it has ordered already count as taken. Otherwise the AI
    // would choose a place that it then cannot have, again and again.
    auto* brain = check_brain(L);

    std::string bp_id;
    if (lua_isstring(L, 2)) bp_id = lua_tostring(L, 2);

    // {[1]=x, [2]=y, [3]=z}
    f32 wx = 0, wz = 0;
    if (lua_istable(L, 3)) {
        lua_pushnumber(L, 1);
        lua_rawget(L, 3);
        wx = static_cast<f32>(lua_tonumber(L, -1));
        lua_pop(L, 1);
        lua_pushnumber(L, 3);
        lua_rawget(L, 3);
        wz = static_cast<f32>(lua_tonumber(L, -1));
        lua_pop(L, 1);
    }

    bool ok = sim->can_build_at(bp_id, wx, wz, 0,
                                brain ? brain->index() : -1);
    lua_pushboolean(L, ok ? 1 : 0);
    return 1;
}

// brain:IsAnyEngineerBuilding(category) -> bool. One that helps with an upgrade is not building
// (exe 0x0059369f).
static int brain_IsAnyEngineerBuilding(lua_State* L) {
    auto* brain = check_brain(L);
    auto* sim = get_sim(L);
    if (!brain || !sim) { lua_pushboolean(L, 0); return 1; }

    int cat_idx = osc::lua::is_category(L, 2) ? 2 : 0;
    i32 army = brain->index();

    bool found = false;
    sim->entity_registry().for_each_unit([&](sim::Entity& e) {
        if (found) return;
        if (e.is_killed() || !e.is_unit()) return; // 0x00593590
        auto& unit = static_cast<sim::Unit&>(e);
        if (unit.army() != army) return;
        if (!unit.has_category("ENGINEER") && !unit.has_category("COMMAND"))
            return;
        if (!unit.in_building_state()) return;

        if (cat_idx > 0) {
            auto* target = sim->entity_registry().find(unit.build_target_id());
            if (!target || !target->is_unit()) return;
            auto* target_unit = static_cast<sim::Unit*>(target);
            if (!osc::lua::unit_matches_category(L, cat_idx, target_unit->categories()))
                return;
        }
        found = true;
    });

    lua_pushboolean(L, found ? 1 : 0);
    return 1;
}

static int brain_SetCurrentPlan(lua_State* L) {
    auto* brain = check_brain(L);
    if (brain && lua_type(L, 2) == LUA_TSTRING)
        brain->set_current_plan(lua_tostring(L, 2));
    return 0;
}

static int brain_GiveStorage(lua_State* L) {
    auto* brain = check_brain(L);
    if (!brain) return 0;
    if (lua_type(L, 2) != LUA_TSTRING) return 0;
    std::string type = lua_tostring(L, 2);
    f64 amount = lua_tonumber(L, 3);
    if (type == "MASS" || type == "Mass")
        brain->give_storage(amount, 0);
    else if (type == "ENERGY" || type == "Energy")
        brain->give_storage(0, amount);
    return 0;
}

static int brain_SetResourceSharing(lua_State* L) {
    auto* brain = check_brain(L);
    if (brain) brain->set_resource_sharing(lua_toboolean(L, 2) != 0);
    return 0;
}

// SetArmyStatsTrigger(statName, triggerName, compareType, value [, category]). FAF's AI
// switches consumers off by it. When it fires: SimState::dispatch_stats_triggers.
static int brain_SetArmyStatsTrigger(lua_State* L) {
    auto* brain = check_brain(L);
    if (!brain) return 0;
    sim::ArmyBrain::StatsTrigger t;
    t.stat = lua_isstring(L, 2) ? lua_tostring(L, 2) : "";
    t.trigger_name = lua_isstring(L, 3) ? lua_tostring(L, 3) : "";
    t.comparator = lua_isstring(L, 4) ? lua_tostring(L, 4) : "";
    t.value = lua_isnumber(L, 5) ? lua_tonumber(L, 5) : 0.0;
    if (lua_gettop(L) >= 6 && osc::lua::is_category(L, 6))
        t.category = osc::lua::category_expression(L, 6);
    if (t.stat.empty() || t.trigger_name.empty()) return 0;
    // The same name again replaces the old one.
    brain->remove_stats_trigger(t.trigger_name);
    brain->set_stats_trigger(t);
    return 0;
}

static int brain_RemoveArmyStatsTrigger(lua_State* L) {
    auto* brain = check_brain(L);
    if (!brain) return 0;
    // Retail's signature is (statName, triggerName); the name is what identifies
    // the registration.
    if (lua_isstring(L, 3)) brain->remove_stats_trigger(lua_tostring(L, 3));
    else if (lua_isstring(L, 2)) brain->remove_stats_trigger(lua_tostring(L, 2));
    return 0;
}

// brain:CheckBlockingTerrain(from, to, arcType): "none" is a straight line, "low" a low arc,
// anything else a high one.
static int brain_CheckBlockingTerrain(lua_State* L) {
    auto* sim = get_sim(L);
    const auto* terrain = sim ? sim->terrain() : nullptr;
    if (!terrain) { lua_pushboolean(L, 0); return 1; }
    sim::Vector3 from = read_position(L, 2);
    sim::Vector3 to = read_position(L, 3);
    to.y += 0.25f;
    sim::BallisticArcRule arc = sim::BallisticArcRule::None;
    if (lua_isstring(L, 4)) {
        const char* value = lua_tostring(L, 4);
        if (std::strcmp(value, "low") == 0)
            arc = sim::BallisticArcRule::LowArc;
        else if (std::strcmp(value, "none") != 0)
            arc = sim::BallisticArcRule::HighArc;
    }
    lua_pushboolean(L, sim::terrain_arc_blocked(from, to, arc, *terrain));
    return 1;
}

// clang-format off
constexpr u64 aibrain_stack_count(int count) { return u64{1} << count; }
constexpr u64 aibrain_stack_range(int first, int last) {
    u64 result = 0;
    for (int count = first; count <= last; ++count)
        result |= aibrain_stack_count(count);
    return result;
}

const MethodEntry aibrain_methods[] = {
    // The rows with a contract check their number of arguments. Seven of retail's methods are
    // missing here.
    {"AssignThreatAtPosition", brain_AssignThreatAtPosition, aibrain_stack_range(3, 5), "0x596ad0: position, amount [, decay [, threat type]]"},
    {"AssignUnitsToPlatoon", brain_AssignUnitsToPlatoon, aibrain_stack_count(5), "0x5947b0: self, platoon, units, squad"},
    {"BuildPlatoon", brain_BuildPlatoon, aibrain_stack_count(4), "0x592fe0: self, template, factories, count"},
    {"BuildStructure", brain_BuildStructure, aibrain_stack_range(4, 5), "0x592160: builder, blueprint, location [, relative]"},
    {"BuildUnit", brain_BuildUnit, aibrain_stack_count(4), "0x593390: self, factory, blueprint, count"},
    {"CanBuildPlatoon", brain_CanBuildPlatoon, aibrain_stack_range(2, 3), "0x592ad0: self, template [, factories]"},
    {"CanBuildStructureAt", brain_CanBuildStructureAt, aibrain_stack_count(3), "0x591ef0: self, blueprint, position"},
    {"CheckBlockingTerrain", brain_CheckBlockingTerrain, aibrain_stack_count(4), "0x597b70: start, end, none/low/high arc"},
    {"CreateResourceBuildingNearest", brain_CreateResourceBuildingNearest, aibrain_stack_count(4), "0x590900: blueprint, x, z; nearest deposit"},
    {"CreateUnitNearSpot", brain_CreateUnitNearSpot, aibrain_stack_count(4), "0x5903e0: blueprint, x, z; nearest valid site"},
    {"DecideWhatToBuild", brain_DecideWhatToBuild, aibrain_stack_count(4), "0x58fed0: self, builder, type, buildingTypes"},
    {"DisbandPlatoon", brain_DisbandPlatoon, aibrain_stack_count(2), "0x593eb0: self, platoon"},
    {"FindPlaceToBuild", brain_FindPlaceToBuild, aibrain_stack_range(6, 10), "0x590f90: 5 required through 9 optional args"},
    {"FindUnit", brain_FindUnit, aibrain_stack_count(3), "0x58f4f0: category, needToBeIdle"},
    {"FindUpgradeBP", brain_FindUpgradeBP, aibrain_stack_count(3), "0x58f760: unit blueprint, upgrade list"},
    {"GetArmyIndex", brain_GetArmyIndex, aibrain_stack_count(1), "0x58cbc0: exact self"},
    {"GetArmyStartPos", brain_GetArmyStartPos, aibrain_stack_count(1), "0x590270: exact self; returns x,z"},
    {"GetArmyStat", brain_GetArmyStat, aibrain_stack_count(3), "0x58d620: stat name and default value"},
    {"GetAttackVectors", brain_GetAttackVectors, aibrain_stack_count(1), "0x5958b0: exact self; nil when the store is empty"},
    {"GetAvailableFactories", brain_GetAvailableFactories, aibrain_stack_range(1, 3), "0x592800: self [, position [, radius]]"},
    {"GetBlueprintStat", brain_GetBlueprintStat, aibrain_stack_count(3), "0x58e070: stat name and category"},
    {"GetCurrentEnemy", brain_GetCurrentEnemy, aibrain_stack_count(1), "0x58d2c0: exact self"},
    {"GetCurrentUnits", brain_GetCurrentUnits, aibrain_stack_count(2), "0x58e230: exact category counter"},
    {"GetEconomyIncome", brain_GetEconomyIncome, aibrain_stack_count(2), "0x596280: resource rate per sim tick"},
    {"GetEconomyRequested", brain_GetEconomyRequested, aibrain_stack_count(2), "0x596600: requested rate per sim tick"},
    {"GetEconomyStored", brain_GetEconomyStored, aibrain_stack_count(2), "0x595ec0: stored resource quantity"},
    {"GetEconomyStoredRatio", brain_GetEconomyStoredRatio, aibrain_stack_count(2), "0x596080: stored over capacity"},
    {"GetEconomyTrend", brain_GetEconomyTrend, aibrain_stack_count(2), "0x5967c0: resource trend per sim tick"},
    {"GetEconomyUsage", brain_GetEconomyUsage, aibrain_stack_count(2), "0x596440: actual use per sim tick"},
    {"GetFactionIndex", brain_GetFactionIndex, aibrain_stack_count(1), "0x58cd10: exact self"},
    {"GetHighestThreatPosition", brain_GetHighestThreatPosition, aibrain_stack_range(3, 5), "0x5973a0: ring, restriction [, type [, army]]"},
    {"GetListOfUnits", brain_GetListOfUnits, aibrain_stack_range(3, 4), "0x58e3c0: category, needIdle [, requireBuilt]"},
    {"GetMapWaterRatio", brain_GetMapWaterRatio, aibrain_stack_count(1), "0x596980: water cells divided by map cells"},
    {"GetNoRushTicks", brain_GetNoRushTicks, aibrain_stack_count(1), "0x598340: exact self; remaining ticks"},
    {"GetPersonality", brain_GetPersonality, aibrain_stack_count(1), "0x58cff0: brain-owned AverageJoe personality"},
    {"GetNumUnitsAroundPoint", brain_GetNumUnitsAroundPoint, aibrain_stack_range(4, 5), "0x594c90: category, point, radius [, alliance]"},
    {"GetPlatoonUniquelyNamed", brain_GetPlatoonUniquelyNamed, aibrain_stack_count(2), "0x594af0: exact unique name"},
    {"GetPlatoonsList", brain_GetPlatoonsList, aibrain_stack_count(1), "0x593c90: exact self"},
    {"GetThreatAtPosition", brain_GetThreatAtPosition, aibrain_stack_range(4, 6), "0x596d30: position, ring, restriction [, type [, army]]"},
    {"GetThreatBetweenPositions", brain_GetThreatBetweenPositions, aibrain_stack_range(4, 6), "0x597080: two positions, restriction [, type [, army]]"},
    {"GetThreatsAroundPosition", brain_GetThreatsAroundPosition, aibrain_stack_range(4, 6), "0x5976d0: position, ring, restriction [, type [, army]]"},
    {"GetUnitBlueprint", brain_GetUnitBlueprint, aibrain_stack_count(2), "0x58d420: blueprint id"},
    {"GetUnitsAroundPoint", brain_GetUnitsAroundPoint, aibrain_stack_range(4, 5), "0x594f20: category, point, radius [, alliance]"},
    {"GiveResource", brain_GiveResource, aibrain_stack_count(3), "0x58ed40: resource and amount"},
    {"GiveStorage", brain_GiveStorage, aibrain_stack_count(3), "0x58ef30: resource and amount"},
    {"IsAnyEngineerBuilding", brain_IsAnyEngineerBuilding, aibrain_stack_count(2), "0x593590: target category"},
    {"IsOpponentAIRunning", brain_IsOpponentAIRunning, aibrain_stack_count(1), "0x58ca40: exact self"},
    {"MakePlatoon", brain_MakePlatoon, aibrain_stack_range(2, 3), "0x5941a0: name [, plan]"},
    {"NumCurrentlyBuilding", brain_NumCurrentlyBuilding, aibrain_stack_count(3), "0x592590: buildee and builder categories"},
    {"PickBestAttackVector", brain_PickBestAttackVector, aibrain_stack_count(6) | aibrain_stack_count(8), "0x595ab0: platoon, squad, alliance, compareType, category [, importPath, field]"},
    {"PlatoonExists", brain_PlatoonExists, aibrain_stack_count(2), "0x593b10: platoon handle"},
    {"RemoveArmyStatsTrigger", brain_RemoveArmyStatsTrigger, aibrain_stack_count(3), "0x58eaf0: stat name and trigger name"},
    {"SetArmyStat", brain_SetArmyStat, aibrain_stack_count(3), "0x58d8f0: stat name and typed value"},
    {"SetArmyStatsTrigger", brain_SetArmyStatsTrigger, aibrain_stack_range(5, 6), "0x58e6d0: stat, name, comparator, value [, category]"},
    {"SetCurrentEnemy", brain_SetCurrentEnemy, aibrain_stack_count(2), "0x58d140: enemy brain or nil"},
    {"SetCurrentPlan", brain_SetCurrentPlan, aibrain_stack_count(2), "0x58ce60: plan name"},
    {"SetResourceSharing", brain_SetResourceSharing, aibrain_stack_count(2), "0x58f3a0: sharing boolean"},
    {"SetUpAttackVectorsToArmy", brain_SetUpAttackVectorsToArmy, aibrain_stack_range(1, 2), "0x595690: self [, category]; default MOBILE+STRUCTURE"},
    {"TakeResource", brain_TakeResource, aibrain_stack_count(3), "0x58f130: resource, amount; returns amount taken"},
    {nullptr, nullptr},
};
// clang-format on

// platoon:SetPlatoonFormationOverride(formation)
static int platoon_SetPlatoonFormationOverride(lua_State* L) {
    auto* platoon = check_platoon(L);
    if (platoon) platoon->set_formation_override(luaL_checkstring(L, 2));
    return 0;
}

// platoon:IsOpponentAIRunning() — true if any non-defeated, non-civilian enemy brain exists
static int platoon_IsOpponentAIRunning(lua_State* L) {
    auto* p = check_platoon(L);
    auto* sim = get_sim(L);
    if (!p || !sim) { lua_pushboolean(L, 0); return 1; }
    i32 my_army = p->army_index();
    for (size_t i = 0; i < sim->army_count(); ++i) {
        if (static_cast<i32>(i) == my_army) continue;
        auto* brain = sim->get_army(static_cast<i32>(i));
        if (!brain) continue;
        if (brain->is_civilian()) continue;
        if (brain->is_out_of_game()) continue;
        if (!sim->is_enemy(my_army, static_cast<i32>(i))) continue;
        lua_pushboolean(L, 1);
        return 1;
    }
    lua_pushboolean(L, 0);
    return 1;
}

// platoon:SetPrioritizedTargetList(category, table)
static int platoon_SetPrioritizedTargetList(lua_State* L) {
    auto* p = check_platoon(L);
    if (!p) return 0;
    const std::string squad = canonical_squad(L, 2);
    const int old_ref = p->priority_targets_ref(squad);
    if (old_ref >= 0) luaL_unref(L, LUA_REGISTRYINDEX, old_ref);
    lua_pushvalue(L, 3);
    p->set_priority_targets_ref(squad, luaL_ref(L, LUA_REGISTRYINDEX));
    return 0;
}

constexpr u64 platoon_stack_count(int count) { return u64{1} << count; }
constexpr u64 platoon_stack_range(int first, int last) {
    u64 result = 0;
    for (int count = first; count <= last; ++count)
        result |= platoon_stack_count(count);
    return result;
}

const MethodEntry platoon_methods[] = {
    // Nineteen of retail's methods are missing here.
    {"AggressiveMoveToLocation", platoon_AggressiveMoveToLocation, platoon_stack_range(2, 3), "0x736e20: position [, squad]; move while weapons acquire"},
    {"AttackTarget", platoon_AttackTarget, platoon_stack_range(2, 3), "0x7365e0: target [, squad]; squad-scoped attack"},
    {"CalculatePlatoonThreat", platoon_CalculatePlatoonThreat, platoon_stack_count(3), "0x738fa0: threat type and category fold"},
    {"CalculatePlatoonThreatAroundPosition", platoon_CalculatePlatoonThreatAroundPosition, platoon_stack_count(5), "0x7393e0: threat, category, position, radius"},
    {"CanAttackTarget", platoon_CanAttackTarget, platoon_stack_count(3), "0x736210: squad and target weapon eligibility"},
    {"CanFormPlatoon", platoon_CanFormPlatoon, platoon_stack_range(3, 5), "0x733970: template, multiplier [, location [, radius]]"},
    {"FindClosestUnit", platoon_FindClosestUnit, platoon_stack_count(5), "0x7358e0: squad, alliance, canAttack, category"},
    {"FindPrioritizedUnit", platoon_FindPrioritizedUnit, platoon_stack_count(6), "0x735630: squad, alliance, canAttack, position, radius"},
    {"FormPlatoon", platoon_FormPlatoon, platoon_stack_range(3, 5), "0x734370: template, multiplier [, location [, radius]]"},
    {"GetBrain", platoon_GetBrain, platoon_stack_count(1), "0x7325d0: owning brain"},
    {"GetFactionIndex", platoon_GetFactionIndex, platoon_stack_count(1), "0x732710: owner faction index"},
    {"GetPersonality", platoon_GetPersonality, platoon_stack_count(1), "0x732470: owner-brain personality"},
    {"GetPlatoonPosition", platoon_GetPlatoonPosition, platoon_stack_count(1), "0x732e00: live-unit centroid or nil"},
    {"GetPlatoonUnits", platoon_GetPlatoonUnits, platoon_stack_count(1), "0x7334b0: live member unit table"},
    {"GetSquadPosition", platoon_GetSquadPosition, platoon_stack_count(2), "0x7330c0: squad live-unit centroid or nil"},
    {"GetSquadUnits", platoon_GetSquadUnits, platoon_stack_count(2), "0x7332d0: exact squad member table"},
    {"GuardTarget", platoon_GuardTarget, platoon_stack_range(2, 3), "0x737b20: target [, squad]; squad-scoped guard"},
    {"IsCommandsActive", platoon_IsCommandsActive, platoon_stack_count(2), "0x738a00: command handle active in any member"},
    {"IsMoving", platoon_IsMoving, platoon_stack_count(2), "0x734ee0: requested squad has moving member"},
    {"IsOpponentAIRunning", platoon_IsOpponentAIRunning, platoon_stack_count(1), "0x732310: live non-civilian enemy brain exists"},
    {"MoveToLocation", platoon_MoveToLocation, platoon_stack_range(2, 4), "0x736ba0: position [, useTransports [, squad]]"},
    {"Patrol", platoon_Patrol, platoon_stack_range(2, 3), "0x737df0: position [, squad]; append patrol"},
    {"PlatoonCategoryCount", platoon_PlatoonCategoryCount, platoon_stack_count(2), "0x739cc0: category count over live members"},
    {"PlatoonCategoryCountAroundPosition",
        platoon_PlatoonCategoryCountAroundPosition, platoon_stack_count(4),
        "0x739940: category, position, radius count"},
    {"SetPrioritizedTargetList", platoon_SetPrioritizedTargetList, platoon_stack_count(3), "0x7353c0: squad and ordered category table"},
    {"SetPlatoonFormationOverride", platoon_SetPlatoonFormationOverride, platoon_stack_count(2), "0x738b40: store formation override string at platoon+0xc4"},
    {"Stop", platoon_Stop, platoon_stack_range(1, 2), "0x736440: optional squad; clear every member queue"},
    {"UniquelyNamePlatoon", platoon_UniquelyNamePlatoon, platoon_stack_count(2), "0x732860: set unique name and reap protection"},
    {"UnloadAllAtLocation", platoon_UnloadAllAtLocation, platoon_stack_count(2), "0x7378b0: unload all transport cargo at position"},

    {"UseFerryBeacon", platoon_UseFerryBeacon, platoon_stack_count(3), "DLL 0x102fcb30: category, beacon"},
    {nullptr, nullptr},
};

} // namespace osc::lua
