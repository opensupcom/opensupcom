#pragma once

#include "core/types.hpp"
#include "lua/lua_value.hpp"
#include "sim/unit_command.hpp"

#include <string>
#include <variant>
#include <vector>

namespace osc::sim {

/// Who sends: the number of a player's machine, from 0; scripts count it from 1. Retail's
/// command source, and its number for nobody (exe 0x0074fa56).
inline constexpr u32 kNoSource = 0xff;

/// The kinds of a SimInput. In front of it, because a variant cannot make one whose own class is not
/// finished: GCC's library refuses that.
namespace input {
struct Order {
    UnitCommand command;
    bool clear_existing = true;
    /// So many orders with one number, as for five tanks at a click.
    u32 count = 1;
};
/// SimCallback: DoCallback(name, value, units) of /lua/SimCallbacks.lua.
struct Callback {
    std::string name;
    lua::LuaValue value;
};
/// A mode of each of the units: paused, its fire state, a switch, its name (retail's
/// ProcessInfoPair, exe 0x00750110).
struct ProcessInfo {
    std::string key;
    std::string value;
};
/// The player has gone for good (retail's CommandSourceTerminated, exe 0x0074fa70).
struct Departure {};
} // namespace input

/// One thing that a player, or the interface for them, sends into the match. SimState::take_input
/// is the only way in: the same inputs before the same ticks are the same match.
///
/// What the interface sends by itself is the player's too, as the name of the commander before
/// the first tick, which a replay of the original has once for each player. The army on the
/// screen (SetFocusArmy, and the NoteFocusArmyChanged that it calls in the simulation's
/// scripts), the pause and the speed are the watcher's: two who see one match may have others.
struct SimInput {
    using Order = input::Order;
    using Callback = input::Callback;
    using ProcessInfo = input::ProcessInfo;
    using Departure = input::Departure;

    u32 source = kNoSource;
    std::vector<u32> unit_ids;
    std::variant<Order, Callback, ProcessInfo, Departure> what;
};

} // namespace osc::sim
