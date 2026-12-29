/// A unit as the interface's scripts see it: one table for each unit, for as long as it lives,
/// as in retail (Moho 0x10480cf0). The scripts use these tables as keys, compare them and keep
/// fields in them. They are kept in a registry by entity id, and every method looks the unit up
/// in the simulation first.
/// An enemy out of sight is read from the army's record of it. Its table has `_c_recon_focus`
/// in place of `_c_object`, and every method has an answer for that case. The same table
/// changes from one to the other as sight comes and goes.
#include "lua/bindings/moho_internal.hpp"

#include "lua/category_utils.hpp"
#include "lua/moho_bindings.hpp"
#include "lua/sync_channel.hpp"
#include "renderer/input_handler.hpp"
#include "sim/command_names.hpp"
#include "sim/entity_registry.hpp"
#include "sim/order_rules.hpp"
#include "sim/sim_callback_queue.hpp"
#include "sim/sim_state.hpp"
#include "sim/unit.hpp"

#include <algorithm>
#include <cctype>
#include <iterator>
#include <limits>
#include <string>
#include <string_view>
#include <vector>

namespace osc::lua {
namespace {

constexpr const char* kUnitTables = "__osc_user_units";
constexpr const char* kUnitMetatable = "__osc_ui_unit_mt";
constexpr const char* kReconFocus = "_c_recon_focus";

/// Push the registry, entity id -> table. Slot 0 says which session it is for:
/// ids start again with every match, and this Lua state outlives one.
void push_unit_tables(lua_State* L) {
    const f64 session = sim::SimState::sim_generation();
    lua_pushstring(L, kUnitTables);
    lua_rawget(L, LUA_REGISTRYINDEX);
    if (lua_istable(L, -1)) {
        lua_rawgeti(L, -1, 0);
        const bool current = lua_tonumber(L, -1) == session;
        lua_pop(L, 1);
        if (current) return;
    }
    lua_pop(L, 1);
    lua_newtable(L);
    lua_pushnumber(L, session);
    lua_rawseti(L, -2, 0);
    lua_pushstring(L, kUnitTables);
    lua_pushvalue(L, -2);
    lua_rawset(L, LUA_REGISTRYINDEX);
}

void push_unit_metatable(lua_State* L);

void push_user_unit(lua_State* L, u32 id, sim::Entity* live, i32 recon_focus) {
    push_unit_tables(L);
    lua_rawgeti(L, -1, static_cast<int>(id));
    if (!lua_istable(L, -1)) {
        lua_pop(L, 1);
        lua_newtable(L);
        set_handle_entity_id(L, -1, id);
        lua_pushstring(L, "_c_sim_gen");
        lua_pushnumber(L, sim::SimState::sim_generation());
        lua_rawset(L, -3);
        push_unit_metatable(L);
        lua_setmetatable(L, -2);
        lua_pushvalue(L, -1);
        lua_rawseti(L, -3, static_cast<int>(id));
    }
    lua_remove(L, -2);
    lua_pushstring(L, "_c_object");
    if (live) lua_pushlightuserdata(L, live);
    else lua_pushnil(L);
    lua_rawset(L, -3);
    lua_pushstring(L, kReconFocus);
    if (live) lua_pushnil(L);
    else lua_pushnumber(L, recon_focus);
    lua_rawset(L, -3);
}

/// The army whose record this table reads, or -1 for the unit itself.
i32 recon_focus_of(lua_State* L, int idx) {
    if (!lua_istable(L, idx)) return -1;
    lua_pushvalue(L, idx);
    lua_pushstring(L, kReconFocus);
    lua_rawget(L, -2);
    const i32 focus =
        lua_isnumber(L, -1) ? static_cast<i32>(lua_tonumber(L, -1)) : -1;
    lua_pop(L, 2);
    return focus;
}

const sim::BlipSnapshot* recon_snapshot(lua_State* L) {
    const i32 focus = recon_focus_of(L, 1);
    auto* sim = focus >= 0 ? get_sim(L) : nullptr;
    const u32 id = sim ? handle_entity_id(L, 1) : 0;
    return id ? sim->recon_presentation_for(id, focus) : nullptr;
}

/// The unit with this id, as the interface may see it, or nil.
void push_unit_by_id(lua_State* L, u32 id) {
    auto* sim = id ? get_sim(L) : nullptr;
    auto* e = sim ? sim->entity_registry().find(id) : nullptr;
    if (e && e->is_unit() && !e->destroyed()) push_unit_for_ui(L, e);
    else lua_pushnil(L);
}

// The names of the groups a unit is in are the interface's own, by id. The three that scripts
// call for a unit they only hope is alive do not raise when it is not.

int add_selection_set(lua_State* L) {
    auto* ih = get_input_handler(L);
    const u32 id = handle_entity_id(L, 1);
    const char* name = lua_tostring(L, 2);
    if (ih && id && name) ih->selection_set_add(id, name);
    return 0;
}

int remove_selection_set(lua_State* L) {
    auto* ih = get_input_handler(L);
    const u32 id = handle_entity_id(L, 1);
    const char* name = lua_tostring(L, 2);
    if (ih && id && name) ih->selection_set_remove(id, name);
    return 0;
}

int has_selection_set(lua_State* L) {
    const auto* ih = get_input_handler(L);
    const u32 id = handle_entity_id(L, 1);
    const char* name = lua_tostring(L, 2);
    bool found = false;
    if (ih && id && name) {
        const auto names = ih->selection_sets_of(id);
        found = std::find(names.begin(), names.end(), name) != names.end();
    }
    lua_pushboolean(L, found ? 1 : 0);
    return 1;
}

int get_selection_sets(lua_State* L) {
    lua_newtable(L);
    const auto* ih = get_input_handler(L);
    const u32 id = handle_entity_id(L, 1);
    if (!ih || !id) return 1;
    int i = 1;
    for (const auto& name : ih->selection_sets_of(id)) {
        lua_pushstring(L, name.c_str());
        lua_rawseti(L, -2, i++);
    }
    return 1;
}

// What an army remembers of a unit it cannot see. What the record does not hold is answered
// with a neutral value of the right kind, because the scripts use it without looking.

int is_dead(lua_State* L) {
    const auto* snap = recon_snapshot(L);
    lua_pushboolean(L, snap ? snap->dead : user_unit_is_gone(L));
    return 1;
}

int recon_false(lua_State* L) {
    lua_pushboolean(L, 0);
    return 1;
}

int recon_nil(lua_State* L) {
    lua_pushnil(L);
    return 1;
}

int recon_empty_table(lua_State* L) {
    lua_newtable(L);
    return 1;
}

int recon_nothing(lua_State*) { return 0; }

void set_number(lua_State* L, const char* key, f64 value) {
    lua_pushstring(L, key);
    lua_pushnumber(L, value);
    lua_rawset(L, -3);
}

int recon_GetEntityId(lua_State* L) {
    push_entity_id(L, handle_entity_id(L, 1));
    return 1;
}

int recon_GetArmy(lua_State* L) {
    const auto* snap = recon_snapshot(L);
    lua_pushnumber(L, snap ? snap->entity_army + 1 : -1);
    return 1;
}

int recon_GetUnitId(lua_State* L) {
    const auto* snap = recon_snapshot(L);
    if (snap && !snap->blueprint_id.empty())
        lua_pushstring(L, snap->blueprint_id.c_str());
    else
        lua_pushnil(L);
    return 1;
}

int recon_GetBlueprint(lua_State* L) {
    const auto* snap = recon_snapshot(L);
    std::string key = snap ? snap->blueprint_id : std::string();
    std::transform(key.begin(), key.end(), key.begin(),
                   [](unsigned char c) { return std::tolower(c); });
    lua_pushstring(L, "__blueprints");
    lua_rawget(L, LUA_GLOBALSINDEX);
    if (!lua_istable(L, -1)) return recon_nil(L);
    lua_pushstring(L, key.c_str());
    lua_rawget(L, -2);
    return 1;
}

int recon_GetBuildRate(lua_State* L) {
    lua_pushnumber(L, 1.0); // construction.lua divides by it
    return 1;
}

int recon_GetEconData(lua_State* L) {
    lua_newtable(L);
    for (const char* key : {"energyConsumed", "energyProduced",
                            "energyRequested", "massConsumed", "massProduced",
                            "massRequested"})
        set_number(L, key, 0.0);
    return 1;
}

int recon_GetFootPrintSize(lua_State* L) {
    const auto* snap = recon_snapshot(L);
    lua_pushnumber(L, snap ? std::max(snap->footprint_x, snap->footprint_z)
                           : 0.0f);
    return 1;
}

int recon_GetFuelRatio(lua_State* L) {
    lua_pushnumber(L, -1.0); // retail's "has no fuel"
    return 1;
}

int recon_GetHealth(lua_State* L) {
    const auto* snap = recon_snapshot(L);
    lua_pushnumber(L, snap ? snap->health : 0.0f);
    return 1;
}

int recon_GetMaxHealth(lua_State* L) {
    const auto* snap = recon_snapshot(L);
    lua_pushnumber(L, snap ? snap->max_health : 0.0f);
    return 1;
}

int recon_GetMissileInfo(lua_State* L) {
    lua_newtable(L);
    for (const char* key :
         {"nukeSiloStorageCount", "nukeSiloMaxStorageCount",
          "tacticalSiloStorageCount", "tacticalSiloMaxStorageCount",
          "nukeSiloBuildCount", "tacticalSiloBuildCount"})
        set_number(L, key, 0.0);
    return 1;
}

int recon_GetPosition(lua_State* L) {
    const auto* snap = recon_snapshot(L);
    if (!snap) return recon_nil(L);
    push_vector3(L, snap->last_known_position);
    return 1;
}

int recon_GetShieldRatio(lua_State* L) {
    lua_pushnumber(L, 0.0); // unknown: draw no bar
    return 1;
}

int recon_GetStat(lua_State* L) {
    const f64 fallback = lua_isnumber(L, 3) ? lua_tonumber(L, 3) : 0.0;
    lua_newtable(L);
    set_number(L, "Value", fallback);
    return 1;
}

int recon_GetWorkProgress(lua_State* L) {
    const auto* snap = recon_snapshot(L);
    lua_pushnumber(L, snap ? snap->fraction_complete : 0.0f);
    return 1;
}

int recon_IsInCategory(lua_State* L) {
    const auto* snap = recon_snapshot(L);
    lua_pushboolean(L, snap && unit_matches_category(L, 2, snap->categories));
    return 1;
}

/// An enemy on radar only has a live table, but health and place are the record's: the unit's
/// own would show it through the fog.
const sim::BlipSnapshot* interface_snapshot(lua_State* L) {
    auto* sim = get_sim(L);
    auto* e = check_entity(L);
    return sim && e ? sim->interface_snapshot_for(*e, focus_army(L)) : nullptr;
}

int live_GetHealth(lua_State* L) {
    const auto* snap = interface_snapshot(L);
    if (!snap) return entity_GetHealth(L);
    lua_pushnumber(L, snap->health);
    return 1;
}

int live_GetMaxHealth(lua_State* L) {
    const auto* snap = interface_snapshot(L);
    if (!snap) return entity_GetMaxHealth(L);
    lua_pushnumber(L, snap->max_health);
    return 1;
}

int live_GetPosition(lua_State* L) {
    const auto* snap = interface_snapshot(L);
    if (!snap) return entity_GetPosition(L);
    push_vector3(L, snap->last_known_position);
    return 1;
}

/// Where an order leads, as far as the player's army can tell. The target of one that has
/// lost its blip is nothing, and that is at no place at all (EXE 0x008c4bc5, 0x004f1840).
sim::Vector3 shown_target(lua_State* L, const sim::SimState& sim, const sim::Unit& unit,
                          sim::UnitCommand order) {
    constexpr f32 none = std::numeric_limits<f32>::quiet_NaN();
    if (order.blip != 0 && (!sim::aim_at_blip(sim, unit.army(), order) || order.out_of_view))
        return {none, none, none};
    const auto* target =
        order.target_id ? sim.entity_registry().find(order.target_id) : nullptr;
    if (!target) return order.target_pos;
    const i32 focus = focus_army(L);
    // An order at the unit itself, as a script gives it and as aircraft give chase, lasts
    // when nobody sees or hears the enemy any more (exe 0x005dfee5, 0x005e94e0). Its target
    // is then nothing here. (In the original it is so from the start, 0x005e92a0.)
    if (target->is_unit() && !sim.interface_has(*target, focus)) return {none, none, none};
    const auto* snap = sim.interface_snapshot_for(*target, focus);
    return snap ? snap->last_known_position : target->position();
}

/// The orders of a unit, {type, position} each and nothing else (exe 0x008cb220). `type` is the
/// command's name without its prefix; `position` is where its target is now. A FACTORY answers
/// with the orders it gives to what it builds (0x008cb2b3); rallypoint.lua finds the point to
/// mark that way.
int live_GetCommandQueue(lua_State* L) {
    auto* u = check_unit(L);
    auto* sim = get_sim(L);
    lua_newtable(L);
    int n = 0;
    const auto add = [&](const char* type, const sim::Vector3& position) {
        lua_newtable(L);
        lua_pushstring(L, "type");
        lua_pushstring(L, type);
        lua_rawset(L, -3);
        lua_pushstring(L, "position");
        push_vector3(L, position);
        lua_rawset(L, -3);
        lua_rawseti(L, -2, ++n);
    };
    if (u->has_category("FACTORY")) {
        for (const auto& order : u->factory_orders())
            add(sim::describe_command(order).command, shown_target(L, *sim, *u, order));
        return 1;
    }
    // An order is in the interface's queue from the moment it is given
    // (0x008b6327): scripts that give one look for it at once. Ours is on its
    // way to the sim until the next tick, so what is under way counts too.
    struct Row { std::string type; sim::Vector3 position; };
    std::vector<Row> rows;
    for (const auto& cmd : u->command_queue())
        rows.push_back({sim::describe_command(cmd).command, shown_target(L, *sim, *u, cmd)});
    if (const auto* sent = get_callback_queue(L))
        for (const auto& order : sent->pending()) {
            const auto* command = order.args.find("command");
            const auto* name = command ? command->as_string() : nullptr;
            if (!name || std::find(order.unit_ids.begin(), order.unit_ids.end(),
                                   u->entity_id()) == order.unit_ids.end())
                continue;
            constexpr std::string_view kPrefix = "UNITCOMMAND_";
            const std::string type = name->starts_with(kPrefix)
                                         ? name->substr(kPrefix.size()) : *name;
            const auto* clear = order.args.find("clear");
            const bool* replace = clear ? clear->as_bool() : nullptr;
            if (replace ? *replace : order.func_name == "UnitCommand")
                rows.clear();
            if (type != "Stop") rows.push_back({type, {}});
        }
    for (const auto& row : rows) add(row.type.c_str(), row.position);
    return 1;
}

int live_GetCreator(lua_State* L) {
    push_unit_by_id(L, check_unit(L)->creator_id());
    return 1;
}

int live_GetCustomName(lua_State* L) {
    const auto& name = check_unit(L)->custom_name();
    if (name.empty()) lua_pushnil(L);
    else lua_pushstring(L, name.c_str());
    return 1;
}

int live_GetFocus(lua_State* L) {
    push_unit_by_id(L, focus_of(*check_unit(L)));
    return 1;
}

int live_GetFootPrintSize(lua_State* L) {
    const auto* u = check_unit(L);
    lua_pushnumber(L, std::max(u->footprint_size_x(), u->footprint_size_z()));
    return 1;
}

/// The unit it assists or guards, or nil.
int live_GetGuardedEntity(lua_State* L) {
    const auto& queue = check_unit(L)->command_queue();
    const bool guards = !queue.empty() &&
                        queue.front().type == sim::CommandType::Guard;
    push_unit_by_id(L, guards ? queue.front().target_id : 0);
    return 1;
}

/// Is an unload order waiting in the transport this unit is in? (EXE
/// 0x008c85b0: commands 24 and 25 of the unit it is attached to.)
int live_HasUnloadCommandQueuedUp(lua_State* L) {
    auto* sim = get_sim(L);
    const u32 carrier_id = check_unit(L)->transport_id();
    const auto* carrier =
        carrier_id ? sim->entity_registry().find(carrier_id) : nullptr;
    bool found = false;
    if (carrier && carrier->is_unit())
        for (const auto& cmd :
             static_cast<const sim::Unit*>(carrier)->command_queue())
            found |= cmd.type == sim::CommandType::TransportUnload;
    lua_pushboolean(L, found ? 1 : 0);
    return 1;
}

/// ProcessInfo(key, value), both strings (EXE 0x008c87f0).
int live_ProcessInfo(lua_State* L) {
    queue_process_info(L, {handle_entity_id(L, 1)}, luaL_checkstring(L, 2),
                       luaL_checkstring(L, 3));
    return 0;
}

int live_SetCustomName(lua_State* L) {
    queue_process_info(L, {handle_entity_id(L, 1)}, "CustomName",
                       luaL_checkstring(L, 2));
    return 0;
}

/// Retail's UserUnit methods and nothing of the simulation's own: a sim binding
/// reached from here would hand out tables of the other Lua state, or let a
/// script of the interface change a unit.
struct Method {
    const char* name;
    lua_CFunction live;
    lua_CFunction recon;
    /// What only its own army knows: of another's unit in sight the answer is the one
    /// for a record.
    bool of_own = false;
    /// These accept a table whose unit is gone. The rest raise an error (0x00828720), and
    /// scripts depend on that.
    bool accepts_dead = false;
};

const Method kMethods[] = {
    {"AddSelectionSet", add_selection_set, add_selection_set, false, true},
    {"CanAttackTarget", stub_return_false, recon_false}, // no shipped caller
    {"GetArmy", entity_GetArmy, recon_GetArmy},
    {"GetBlueprint", entity_GetBlueprint, recon_GetBlueprint},
    {"GetBuildRate", unit_GetBuildRate, recon_GetBuildRate, true},
    {"GetCommandQueue", live_GetCommandQueue, recon_empty_table, true},
    {"GetCreator", live_GetCreator, recon_nil, true},
    {"GetCustomName", live_GetCustomName, recon_nil},
    {"GetEconData", unit_GetEconData, recon_GetEconData, true},
    {"GetEntityId", entity_GetEntityId, recon_GetEntityId},
    {"GetFocus", live_GetFocus, recon_nil, true},
    {"GetFootPrintSize", live_GetFootPrintSize, recon_GetFootPrintSize},
    {"GetFuelRatio", unit_GetFuelRatio, recon_GetFuelRatio, true},
    {"GetGuardedEntity", live_GetGuardedEntity, recon_nil, true},
    {"GetHealth", live_GetHealth, recon_GetHealth},
    {"GetMaxHealth", live_GetMaxHealth, recon_GetMaxHealth},
    {"GetMissileInfo", unit_GetMissileInfo, recon_GetMissileInfo, true},
    {"GetPosition", live_GetPosition, recon_GetPosition},
    {"GetSelectionSets", get_selection_sets, get_selection_sets},
    {"GetShieldRatio", unit_GetShieldRatio, recon_GetShieldRatio, true},
    {"GetStat", unit_GetStat, recon_GetStat, true},
    {"GetUnitId", unit_GetUnitId, recon_GetUnitId},
    {"GetWorkProgress", unit_GetWorkProgress, recon_GetWorkProgress, true},
    {"HasSelectionSet", has_selection_set, has_selection_set, false, true},
    {"HasUnloadCommandQueuedUp", live_HasUnloadCommandQueuedUp, recon_false, true},
    {"IsAutoMode", unit_IsAutoMode, recon_false, true},
    {"IsAutoSurfaceMode", stub_return_false, recon_false, true}, // no such mode yet
    {"IsDead", is_dead, is_dead, false, true},
    {"IsIdle", unit_IsIdleState, recon_false, true, true},
    {"IsInCategory", unit_IsInCategory, recon_IsInCategory},
    {"IsOverchargePaused", unit_IsOverchargePaused, recon_false, true},
    {"IsRepeatQueue", unit_IsRepeatQueue, recon_false, true},
    {"IsStunned", unit_IsStunned, recon_false},
    {"ProcessInfo", live_ProcessInfo, recon_nothing, true},
    {"RemoveSelectionSet", remove_selection_set, remove_selection_set, false, true},
    {"SetCustomName", live_SetCustomName, recon_nothing, true},
    // FAF's program adds two more.
    {"GetFractionComplete", entity_GetFractionComplete, recon_GetWorkProgress},
};

int call_method(lua_State* L) {
    const auto& method =
        kMethods[static_cast<size_t>(lua_tonumber(L, lua_upvalueindex(1)))];
    if (recon_focus_of(L, 1) >= 0) return method.recon(L);
    const auto* unit = check_unit(L);
    if (!method.accepts_dead && !unit) raise_no_game_object(L, 1);
    if (method.of_own && unit && !players_own(L, *unit)) return method.recon(L);
    return method.live(L);
}

void push_unit_metatable(lua_State* L) {
    lua_pushstring(L, kUnitMetatable);
    lua_rawget(L, LUA_REGISTRYINDEX);
    if (lua_istable(L, -1)) return;
    lua_pop(L, 1);
    lua_newtable(L);
    lua_pushstring(L, "__index");
    lua_newtable(L);
    for (size_t i = 0; i < std::size(kMethods); ++i) {
        lua_pushstring(L, kMethods[i].name);
        lua_pushnumber(L, static_cast<f64>(i));
        lua_pushcclosure(L, call_method, 1);
        lua_rawset(L, -3);
    }
    lua_rawset(L, -3);
    lua_pushstring(L, kUnitMetatable);
    lua_pushvalue(L, -2);
    lua_rawset(L, LUA_REGISTRYINDEX);
}

} // namespace

u32 focus_of(const sim::Unit& unit) {
    for (u32 id : {unit.build_target_id(), unit.repair_target_id(), unit.capture_target_id(),
                   unit.reclaim_target_id()})
        if (id != 0) return id;
    return unit.focus_entity_id();
}

bool players_own(lua_State* L, const sim::Entity& e) {
    const i32 focus = focus_army(L);
    return focus < 0 || e.army() == focus;
}

void push_unit_for_ui(lua_State* L, sim::Entity* entity) {
    const u32 id = entity->entity_id();
    const auto* sim = get_sim(L);
    const i32 focus = focus_army(L);
    const bool remembered = sim && focus >= 0 && entity->army() != focus &&
                            sim->recon_presentation_for(id, focus);
    push_user_unit(L, id, remembered ? nullptr : entity, focus);
}

bool user_unit_is_gone(lua_State* L) {
    if (recon_snapshot(L)) return false;
    const auto* e = check_entity(L);
    return !e || e->destroyed();
}

void push_recon_unit_for_ui(lua_State* L, u32 entity_id, i32 focus) {
    push_user_unit(L, entity_id, nullptr, focus);
}

void release_dead_user_units(lua_State* L) {
    auto* sim = get_sim(L);
    if (!sim) return;
    push_unit_tables(L);
    const int tables = lua_gettop(L);
    lua_pushnil(L);
    while (lua_next(L, tables) != 0) {
        const u32 id = static_cast<u32>(lua_tonumber(L, -2));
        const i32 focus = recon_focus_of(L, lua_gettop(L));
        if (id != 0 && !sim->entity_registry().find(id) &&
            !(focus >= 0 && sim->recon_presentation_for(id, focus))) {
            lua_pushstring(L, "_c_object");
            lua_pushlightuserdata(L, nullptr);
            lua_rawset(L, -3);
            lua_pushstring(L, kReconFocus);
            lua_pushnil(L);
            lua_rawset(L, -3);
            lua_pushvalue(L, -2);
            lua_pushnil(L);
            lua_rawset(L, tables); // an existing key may be cleared mid-walk
        }
        lua_pop(L, 1);
    }
    lua_pop(L, 1);
}

} // namespace osc::lua
