#pragma once

#include "lua/lua_value.hpp"
#include "sim/sim_input.hpp"
#include "sim/unit_command.hpp"

#include <optional>
#include <string_view>

struct lua_State;

namespace osc::sim {
class SimCallbackQueue;
class SimState;
} // namespace osc::sim

namespace osc::lua {

/// Hands what the interface has queued to the simulation, in the order it was given. Before each beat,
/// so that a button is as quick as the mouse, and after it for what OnBeat has sent.
void drain_sim_callbacks(sim::SimCallbackQueue& queue, sim::SimState& sim);

/// An order that does not go through the queue: the mouse's. What buttons and keys have sent before it
/// goes first, or a Stop would take away the order that came after it.
void send_in_turn(lua_State* ui_L, sim::SimState& sim, sim::SimInput input);

/// The order that a script of the interface means by retail's name of it, with or without
/// UNITCOMMAND_: GetUnitCommandFromCommandCap answers the short one, construction.lua writes
/// the long one. `params` are those of a Script order; `L` is any state. Nothing for a name
/// that we do not know, which is logged.
std::optional<sim::UnitCommand> order_by_name(lua_State* L, std::string_view name,
                                              const LuaValue& params = {});

} // namespace osc::lua
