#pragma once

struct lua_State;
namespace osc::sim { class SimState; }

namespace osc::diagnostics {

/// OSC_MOVE_CENSUS=1: how many aircraft stand still in the air, and how many buildings stand on
/// water that their blueprint forbids. Out of how many, and by blueprint.
bool move_census_enabled();
/// Every aircraft, after every tick.
void move_census_sample_tick(sim::SimState& sim);
/// All buildings, once at the end.
void move_census_sweep_structures(sim::SimState& sim, lua_State* L);
void move_census_report();

} // namespace osc::diagnostics
