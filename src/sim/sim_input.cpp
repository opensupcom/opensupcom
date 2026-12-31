// The gate for what players do: SimState::take_input, and send_input, the way to it from the
// interface of this machine.

#include "sim/sim_input.hpp"

#include "lua/lua_value.hpp"
#include "sim/manipulator.hpp"
#include "sim/shield.hpp"
#include "sim/sim_state.hpp"
#include "sim/unit.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <bit>
#include <cstdlib>
#include <utility>

extern "C" {
#include <lua.h>
}

namespace osc::sim {

namespace {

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
            spdlog::warn("{} error: {}", event, lua_isstring(L, -1) ? lua_tostring(L, -1) : "?");
    }
    lua_settop(L, self - 1);
}

/// Has no number of its own: it is about an order that is there, whose number it carries.
bool names_an_order(CommandType type) {
    return type == CommandType::ChangeBuilds || type == CommandType::SetTarget ||
           type == CommandType::Withdraw;
}

} // namespace

void SimState::set_players(u32 count) {
    players_ = count >= 32 ? ~0u : (1u << count) - 1;
    current_source_ = last_player();
}

u32 SimState::last_player() const {
    return players_ == 0 ? kNoSource : 31 - static_cast<u32>(std::countl_zero(players_));
}

bool SimState::obeys(i32 army, u32 source) const {
    const auto* brain = army < 0 ? nullptr : army_at(static_cast<size_t>(army));
    if (brain && brain->is_out_of_game()) return false;
    return (brain && brain->obeys(source)) || cheats_enabled_;
}

bool SimState::source_commands(i32 army) const { return obeys(army, current_source_); }

bool SimState::may_watch(i32 army) const {
    if (army < -1 || army >= static_cast<i32>(armies_.size())) return false;
    if (local_source_ == kNoSource || cheats_enabled_ || game_ended_) return true;
    return army >= 0 && armies_[static_cast<size_t>(army)]->obeys(local_source_);
}

std::vector<u32> SimState::commanded_by(u32 source, const std::vector<u32>& unit_ids) const {
    std::vector<u32> own;
    own.reserve(unit_ids.size());
    for (u32 id : unit_ids) {
        const auto* e = entity_registry_.find(id);
        if (e && e->is_unit() && !e->destroyed() && obeys(e->army(), source)) own.push_back(id);
    }
    if (own.size() != unit_ids.size())
        spdlog::debug("{} of {} units are gone, or not for player {} to command",
                      unit_ids.size() - own.size(), unit_ids.size(), source);
    return own;
}

void SimState::send_input(SimInput input) {
    if (local_source_ == kNoSource) return;
    input.source = local_source_;
    if (!network_sink_) return take_input(input);
    if (std::holds_alternative<SimInput::Order>(input.what)) {
        input.unit_ids = commanded_by(local_source_, input.unit_ids);
        if (!input.unit_ids.empty()) network_sink_(input);
        return;
    }
    // Callbacks and modes are not sent yet and are done here only, but the orders that their
    // scripts give are sent.
    relaying_ = true;
    take_input(input);
    relaying_ = false;
}

void SimState::leave() {
    if (recorder_) recorder_->left();
    set_game_ended(true);
}

void SimState::take_input(const SimInput& input) {
    ++inputs_taken_;
    // Within a tick are only the orders of a network match, which are for a certain one.
    if (recorder_ && !ticking_) recorder_->sent(tick_count_, input);
    current_source_ = input.source;
    const size_t waiting = pending_destruction_.size();
    std::visit([&](const auto& what) { do_input(input, what); }, input.what);
    current_source_ = last_player();

    // In the original an input comes at the start of a beat whose end takes away what it has
    // destroyed (0x103194a7), also while the game is paused. Between two ticks no picture is to
    // show that. What loading has destroyed waits for the end of the first tick: the interface
    // names the player's commander before it, and for an observer it does not.
    if (!ticking_ && pending_destruction_.size() > waiting) end_beat();
}

void SimState::do_input(const SimInput& input, const SimInput::Order& order) {
    const auto ids = commanded_by(input.source, input.unit_ids);
    if (ids.empty()) return;
    UnitCommand command = order.command;
    // Here and not where it is given, so that it is the same on every machine.
    if (command.command_id == 0 && !names_an_order(command.type)) command.command_id = next_command_id();
    for (u32 i = 0; i < order.count; ++i) {
        const bool clear = order.clear_existing && i == 0;
        note_order(ids, command, clear);
        carry_out(ids, command, clear);
    }
}

void SimState::do_input(const SimInput& input, const SimInput::Callback& callback) {
    if (!L_) return;
    const int top = lua_gettop(L_);
    lua_pushstring(L_, "import");
    lua_rawget(L_, LUA_GLOBALSINDEX);
    if (!lua_isfunction(L_, -1)) return lua_settop(L_, top);
    lua_pushstring(L_, "/lua/SimCallbacks.lua");
    if (lua_pcall(L_, 1, 1, 0) != 0 || !lua_istable(L_, -1)) {
        if (lua_isstring(L_, -1)) spdlog::warn("SimCallback import error: {}", lua_tostring(L_, -1));
        return lua_settop(L_, top);
    }
    lua_pushstring(L_, "DoCallback");
    lua_rawget(L_, -2);
    if (!lua_isfunction(L_, -1)) return lua_settop(L_, top);

    lua_pushstring(L_, callback.name.c_str());
    lua::push_lua_value(L_, callback.value);
    if (input.unit_ids.empty()) {
        lua_pushnil(L_);
    } else {
        lua_newtable(L_);
        int n = 0;
        for (u32 id : input.unit_ids) {
            const auto* e = entity_registry_.find(id);
            if (!e || !e->is_unit() || e->destroyed() || e->lua_table_ref() < 0) continue;
            lua_rawgeti(L_, LUA_REGISTRYINDEX, e->lua_table_ref());
            lua_rawseti(L_, -2, ++n);
        }
    }
    if (lua_pcall(L_, 3, 0, 0) != 0) {
        const char* error = lua_tostring(L_, -1);
        spdlog::warn("SimCallback '{}' error: {}", callback.name, error ? error : "(unknown)");
    }
    lua_settop(L_, top);
}

void SimState::do_input(const SimInput& input, const SimInput::ProcessInfo& info) {
    const auto& [key, value] = info;
    for (u32 id : input.unit_ids) {
        auto* e = entity_registry_.find(id);
        if (!e || !e->is_unit() || e->destroyed() || e->is_killed() || !obeys(e->army(), input.source))
            continue;
        auto& unit = static_cast<Unit&>(*e);
        if (key == "ToggleScriptBit") {
            // Unit::ToggleScriptBit (0x006adf20) does nothing for a unit being carried by a
            // transport.
            const auto* carrier = entity_registry_.find(unit.transport_id());
            if (carrier && carrier->has_category("TRANSPORTATION")) continue;
            const i32 bit = std::atoi(value.c_str());
            unit.toggle_script_bit(bit);
            call_script(L_, unit.lua_table_ref(),
                        unit.get_script_bit(bit) ? "OnScriptBitSet" : "OnScriptBitClear", &bit);
        } else if (key == "SetPaused") {
            unit.set_paused(value == "true");
        } else if (key == "SetFireState") {
            if (const auto state = Unit::parse_fire_state(value)) unit.set_fire_state(*state);
        } else if (key == "SetAutoMode") {
            unit.switch_auto_mode(value == "true", L_);
        } else if (key == "SetRepeatQueue") {
            unit.switch_repeat_build_queue(value == "true", L_);
        } else if (key == "SiloBuildTactical" || key == "SiloBuildNuke") {
            // The value is the word "add" (0x007503fa).
            UnitCommand missile;
            missile.type = key == "SiloBuildNuke" ? CommandType::BuildSiloNuke : CommandType::BuildSiloTactical;
            if (value == "add") route_command({id}, missile, false);
        } else if (key == "CustomName") {
            unit.set_custom_name(value);
        } else if (key == "PlayNoStagingPlatformsVO" || key == "PlayBusyStagingPlatformsVO") {
            if (const auto* brain = get_army(unit.army()); value == "play" && brain)
                call_script(L_, brain->lua_table_ref(), ("On" + key).c_str());
        } else {
            spdlog::warn("ProcessInfo ignored: key='{}' value='{}'", key, value);
            return;
        }
    }
}

void SimState::do_input(const SimInput& input, const SimInput::Departure&) {
    if (input.source < 32) players_ &= ~(1u << input.source);
    for (size_t i = 0; i < armies_.size(); ++i) {
        if (!armies_[i]->obeys(input.source)) continue;
        armies_[i]->set_obeys(input.source, false);
        // Another may command it as well (exe 0x00707a40).
        if (armies_[i]->command_sources() == 0) abandon_army(static_cast<i32>(i));
    }
}

} // namespace osc::sim
