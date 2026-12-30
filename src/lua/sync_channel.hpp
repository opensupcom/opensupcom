#pragma once

struct lua_State;

namespace osc::lua {

/// One beat, which goes on in a pause as well: the simulation's table `Sync` is copied to the
/// interface (PreviousSync = Sync, Sync = the copy, with who has paused in it), the interface's
/// OnSync() runs, and the simulation's ResetSyncTable() empties the table. Errors are logged.
void sync_beat(lua_State* sim_L, lua_State* ui_L);

/// The last part of it alone, for a match that nobody looks at.
void reset_sync(lua_State* sim_L);

/// How many beats a frame of `dt` seconds has while the game is paused, for the scripts count on
/// them: ten a second and at most four, so that a long stop does not bring them all at once.
/// `accumulator` is the caller's clock in seconds. The only place that decides it;
/// tools/audit_beat_cadence.py checks that.
int beats_for_frame(double& accumulator, double dt);

/// The army being watched, from 0, -1 for an observer. The same answer in both states.
int focus_army(lua_State* L);

/// Sets it, from either state. When it changes, the simulation's NoteFocusArmyChanged(new, old)
/// is called, as in retail: that is how the interface's panels hear of it.
void set_focus_army(lua_State* L, int army);

/// The same for a script of the interface and for the console: nothing happens when the player
/// may not look at that army (SimState::may_watch).
void ask_focus_army(lua_State* L, int army);

} // namespace osc::lua
