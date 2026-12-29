#pragma once

struct lua_State;

namespace osc::sim {
class SimCallbackQueue;
class SimState;
} // namespace osc::sim

namespace osc::lua {

/// Hands what the interface has queued to the simulation: DoCallback(name, args, units) of
/// /lua/SimCallbacks.lua, once a frame and in the order it was given. After the ticks and the
/// sync table, before OnBeat, input and drawing.
void drain_sim_callbacks(sim::SimCallbackQueue& queue, sim::SimState& sim,
                         lua_State* sim_L);

} // namespace osc::lua
