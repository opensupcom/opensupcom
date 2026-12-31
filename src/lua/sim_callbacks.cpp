#include "lua/sim_callbacks.hpp"

#include "lua/lua_value.hpp"
#include "lua/script_task.hpp"
#include "sim/entity.hpp"
#include "sim/entity_registry.hpp"
#include "sim/command_names.hpp"
#include "sim/sim_callback_queue.hpp"
#include "sim/sim_state.hpp"
#include "sim/unit.hpp"
#include "sim/unit_command.hpp"

#include <spdlog/spdlog.h>

#include <cstdlib>
#include <string_view>

extern "C" {
#include <lua.h>
}

namespace osc::lua {

namespace {

/// Builds and upgrades that the interface orders (IssueBlueprintCommand). No script of the game
/// has a handler for these, so they become orders here.
void apply_blueprint_command(const sim::SimCallbackEntry& cb, sim::SimState& sim) {
    std::string command, blueprint;
    int count = 1;
    bool clear = false;
    if (const auto* v = cb.args.find("command"))
        if (const auto* s = v->as_string()) command = *s;
    if (const auto* v = cb.args.find("blueprint"))
        if (const auto* s = v->as_string()) blueprint = *s;
    if (const auto* v = cb.args.find("count"))
        if (const auto* n = v->as_number()) count = static_cast<int>(*n);
    if (const auto* v = cb.args.find("clear"))
        if (const auto* b = v->as_bool()) clear = *b;

    std::vector<u32> ids;
    for (u32 eid : cb.unit_ids) {
        auto* e = sim.entity_registry().find(eid);
        if (e && e->is_unit() && !e->destroyed()) ids.push_back(eid);
    }

    sim::CommandType ct{};
    bool known = true;
    if (command == "UNITCOMMAND_BuildFactory")
        ct = sim::CommandType::BuildFactory;
    else if (command == "UNITCOMMAND_Upgrade")
        ct = sim::CommandType::Upgrade;
    else
        known = false;

    if (known && !ids.empty() && !blueprint.empty()) {
        if (count < 1) count = 1;
        // One order, one id, whatever the count.
        const u32 command_id = sim.next_command_id();
        for (int i = 0; i < count; i++) {
            sim::UnitCommand cmd;
            cmd.type = ct;
            cmd.blueprint_id = blueprint;
            cmd.command_id = command_id;
            sim.route_command(ids, cmd, clear && i == 0);
        }
        spdlog::debug("BlueprintCommand: {} {} x{} → {} unit(s){}", command,
                     blueprint, count, ids.size(), clear ? " (clear)" : "");
    } else {
        spdlog::warn("BlueprintCommand ignored: command='{}' blueprint='{}' "
                     "units={} known={}", command, blueprint, ids.size(), known);
    }
}

/// Not every script has every event.
void call_script(lua_State* L, int table_ref, const char* event, const i32* arg = nullptr) {
    if (table_ref < 0) return;
    lua_rawgeti(L, LUA_REGISTRYINDEX, table_ref);
    const int self = lua_gettop(L);
    lua_pushstring(L, event);
    lua_gettable(L, self);
    if (lua_isfunction(L, -1)) {
        lua_pushvalue(L, self);
        if (arg) lua_pushnumber(L, static_cast<lua_Number>(*arg));
        if (lua_pcall(L, arg ? 2 : 1, 0, 0) != 0)
            spdlog::warn("{} error: {}", event,
                         lua_isstring(L, -1) ? lua_tostring(L, -1) : "?");
    }
    lua_settop(L, self - 1);
}

void call_unit_script(lua_State* L, sim::Unit& unit, const char* event, const i32* arg = nullptr) {
    call_script(L, unit.lua_table_ref(), event, arg);
}

/// Commands that the interface orders (IssueCommand, IssueUnitCommand), by retail's names
/// without UNITCOMMAND_. They become orders here.
void apply_unit_command(const sim::SimCallbackEntry& cb, sim::SimState& sim,
                        lua_State* sim_L) {
    std::string command;
    bool clear = true; // retail's IssueCommand defaults to replacing the queue
    if (const auto* v = cb.args.find("command"))
        if (const auto* s = v->as_string()) command = *s;
    if (const auto* v = cb.args.find("clear"))
        if (const auto* b = v->as_bool()) clear = *b;
    // Scripts give either spelling: GetUnitCommandFromCommandCap answers the
    // short one, construction.lua writes the long one.
    constexpr std::string_view kPrefix = "UNITCOMMAND_";
    if (command.starts_with(kPrefix)) command.erase(0, kPrefix.size());

    // An unknown one is logged and does nothing.
    sim::CommandType ct{};
    bool known = false;
    if (const auto* c = sim::find_command_by_name(command)) {
        ct = c->type;
        known = true;
    }

    std::vector<u32> ids;
    for (u32 eid : cb.unit_ids) {
        auto* e = sim.entity_registry().find(eid);
        if (e && e->is_unit() && !e->destroyed()) ids.push_back(eid);
    }

    // Script: the TaskName in its parameters says which task (lua/script_task.hpp). A
    // commander's upgrade comes that way as well, and that one the simulation knows itself.
    std::string enhancement, params;
    if (known && ct == sim::CommandType::Script) {
        lua::LuaValue::Table own;
        std::string task;
        if (const auto* all = cb.args.as_table())
            for (const auto& [key, value] : *all) {
                const auto* name = key.as_string();
                if (name && (*name == "command" || *name == "clear")) continue;
                if (name && *name == "TaskName" && value.as_string())
                    task = *value.as_string();
                if (name && *name == "Enhancement" && value.as_string())
                    enhancement = *value.as_string();
                own.push_back({key, value});
            }
        if (task == "EnhanceTask" && !enhancement.empty()) {
            ct = sim::CommandType::Enhance;
        } else {
            enhancement.clear();
            push_lua_value(sim_L, own);
            params = script_params_text(sim_L, -1);
            lua_pop(sim_L, 1);
        }
    }

    if (!known || ids.empty()) {
        spdlog::warn("UnitCommand ignored: command='{}' units={} known={}",
                     command, ids.size(), known);
        return;
    }

    sim::UnitCommand cmd;
    cmd.type = ct;
    // Its name is in blueprint_id, as for other commands with a name.
    cmd.blueprint_id = enhancement;
    cmd.script_params = params;
    if (const auto* v = cb.args.find("target"))
        if (const auto* id = v->as_number()) cmd.target_id = static_cast<u32>(*id);
    cmd.command_id = sim.next_command_id();
    sim.route_command(ids, cmd, clear);
    spdlog::debug("UnitCommand: {} → {} unit(s){}", command, ids.size(),
                  clear ? " (clear)" : "");
}

/// A change of mode asked for by the interface (exe 0x00750110). Not for a unit that the player
/// may not command, nor for a dead one.
void apply_process_info(const sim::SimCallbackEntry& cb, sim::SimState& sim,
                        lua_State* sim_L) {
    std::string key, value;
    if (const auto* v = cb.args.find("key"))
        if (const auto* s = v->as_string()) key = *s;
    if (const auto* v = cb.args.find("value"))
        if (const auto* s = v->as_string()) value = *s;

    for (u32 eid : cb.unit_ids) {
        auto* e = sim.entity_registry().find(eid);
        if (!e || !e->is_unit() || e->destroyed() || e->is_killed() ||
            sim.focus_army() < 0 || e->army() != sim.focus_army())
            continue;
        auto& unit = static_cast<sim::Unit&>(*e);
        if (key == "ToggleScriptBit") {
            // Unit::ToggleScriptBit (0x006adf20) does nothing for a unit being
            // carried by a transport.
            const auto* carrier =
                sim.entity_registry().find(unit.transport_id());
            if (carrier && carrier->has_category("TRANSPORTATION")) continue;
            const i32 bit = std::atoi(value.c_str());
            unit.toggle_script_bit(bit);
            call_unit_script(sim_L, unit,
                             unit.get_script_bit(bit) ? "OnScriptBitSet"
                                                      : "OnScriptBitClear",
                             &bit);
        } else if (key == "SetPaused") {
            unit.set_paused(value == "true");
        } else if (key == "SetFireState") {
            if (const auto state = sim::Unit::parse_fire_state(value))
                unit.set_fire_state(*state);
        } else if (key == "SetAutoMode") {
            unit.switch_auto_mode(value == "true", sim_L);
        } else if (key == "SetRepeatQueue") {
            unit.switch_repeat_build_queue(value == "true", sim_L);
        } else if (key == "SiloBuildTactical" || key == "SiloBuildNuke") {
            // The value is the word "add" (0x007503fa). Routed, so that every
            // player's simulation hears of it.
            sim::UnitCommand cmd;
            cmd.type = key == "SiloBuildNuke" ? sim::CommandType::BuildSiloNuke
                                              : sim::CommandType::BuildSiloTactical;
            if (value == "add") sim.route_command({eid}, cmd, false);
        } else if (key == "CustomName") {
            unit.set_custom_name(value);
        } else if (key == "PlayNoStagingPlatformsVO" || key == "PlayBusyStagingPlatformsVO") {
            const auto* brain = sim.get_army(unit.army());
            if (value == "play" && brain && brain->lua_table_ref() >= 0)
                call_script(sim_L, brain->lua_table_ref(), ("On" + key).c_str());
        } else {
            spdlog::warn("ProcessInfo ignored: key='{}' value='{}'", key, value);
            return;
        }
    }
}

} // namespace

void drain_sim_callbacks(sim::SimCallbackQueue& queue, sim::SimState& sim,
                         lua_State* sim_L) {
    if (!sim_L || queue.empty()) return;
    auto callbacks = queue.drain();

    // These are the player's own orders, so in a network match they are sent to everybody.
    sim.set_human_input_active(true);
    const size_t waiting = sim.destructions_pending();

    // Once for all of them.
    lua_pushstring(sim_L, "import");
    lua_rawget(sim_L, LUA_GLOBALSINDEX);
    bool have_module = false;
    if (lua_isfunction(sim_L, -1)) {
        lua_pushstring(sim_L, "/lua/SimCallbacks.lua");
        if (lua_pcall(sim_L, 1, 1, 0) == 0 && lua_istable(sim_L, -1)) {
            have_module = true;
        } else {
            if (lua_isstring(sim_L, -1))
                spdlog::warn("SimCallback import error: {}", lua_tostring(sim_L, -1));
            lua_pop(sim_L, 1);
        }
    } else {
        lua_pop(sim_L, 1);
    }
    const int mod = have_module ? lua_gettop(sim_L) : 0;

    for (const auto& cb : callbacks) {
        if (cb.func_name == "BlueprintCommand") {
            apply_blueprint_command(cb, sim);
            continue;
        }
        if (cb.func_name == "UnitCommand") {
            apply_unit_command(cb, sim, sim_L);
            continue;
        }
        if (cb.func_name == "ProcessInfo") {
            apply_process_info(cb, sim, sim_L);
            continue;
        }
        if (!have_module) continue;

        // Each time anew, for a script may have changed the module.
        lua_pushstring(sim_L, "DoCallback");
        lua_rawget(sim_L, mod);
        if (!lua_isfunction(sim_L, -1)) {
            lua_pop(sim_L, 1);
            continue;
        }

        lua_pushstring(sim_L, cb.func_name.c_str());
        push_lua_value(sim_L, cb.args);

        if (!cb.unit_ids.empty()) {
            lua_newtable(sim_L);
            int units_tbl = lua_gettop(sim_L);
            int idx = 1;
            for (u32 eid : cb.unit_ids) {
                auto* entity = sim.entity_registry().find(eid);
                if (entity && entity->is_unit() && !entity->destroyed() &&
                    entity->lua_table_ref() >= 0) {
                    lua_rawgeti(sim_L, LUA_REGISTRYINDEX, entity->lua_table_ref());
                    lua_rawseti(sim_L, units_tbl, idx++);
                }
            }
        } else {
            lua_pushnil(sim_L); // no units
        }

        if (lua_pcall(sim_L, 3, 0, 0) != 0) {
            const char* err = lua_tostring(sim_L, -1);
            spdlog::warn("SimCallback '{}' error: {}", cb.func_name,
                         err ? err : "(unknown)");
            lua_pop(sim_L, 1);
        }
    }

    if (have_module) lua_pop(sim_L, 1); // module table
    sim.set_human_input_active(false);

    // In the original they come with the player's commands (Moho 0x102c0260), at the
    // start of a beat whose end empties the queue, also while the game is paused
    // (0x103194a7). Ours come after the tick, and no frame is to show what they
    // destroyed. What loading has destroyed waits for the end of the first tick: the interface
    // names the player's commander before it, and for an observer it does not.
    if (sim.destructions_pending() > waiting) sim.end_beat();
}

} // namespace osc::lua
