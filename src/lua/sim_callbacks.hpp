#pragma once

#include "lua/lua_value.hpp"
#include "sim/unit_command.hpp"

#include <optional>
#include <string_view>

struct lua_State;

namespace osc::sim {
class SimCallbackQueue;
class SimState;
} // namespace osc::sim

namespace osc::lua {

/// Hands what the interface has queued to the simulation, once a frame and in the order it was
/// given. After the ticks and the sync table, before OnBeat, input and drawing.
void drain_sim_callbacks(sim::SimCallbackQueue& queue, sim::SimState& sim);

/// The order that a script of the interface means by retail's name of it, with or without
/// UNITCOMMAND_: GetUnitCommandFromCommandCap answers the short one, construction.lua writes
/// the long one. `params` are those of a Script order; `L` is any state. Nothing for a name
/// that we do not know, which is logged.
std::optional<sim::UnitCommand> order_by_name(lua_State* L, std::string_view name,
                                              const LuaValue& params = {});

} // namespace osc::lua
