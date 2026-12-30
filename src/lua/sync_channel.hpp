#pragma once

struct lua_State;

namespace osc::lua {

/// One beat, which goes on in a pause as well: the simulation's table `Sync` is copied to the
/// interface (PreviousSync = Sync, Sync = the copy), the interface's OnSync() runs, and the
/// simulation's ResetSyncTable() empties the table. Errors are logged.
void sync_beat(lua_State* sim_L, lua_State* ui_L);

/// The last part of it alone, for a match that nobody looks at.
void reset_sync(lua_State* sim_L);

/// The beats while the game is paused: the scripts count on them. `accumulator` is the caller's
/// clock in seconds. Returns how many there were.
int beat_while_paused(double& accumulator, double dt, lua_State* sim_L,
                      lua_State* ui_L);

/// How many beats a frame of `dt` seconds has, at ten a second and at most four, so that a long
/// stop does not bring them all at once. The only place that decides it;
/// tools/audit_beat_cadence.py checks that.
int beats_for_frame(double& accumulator, double dt);

/// The army being watched, from 0, -1 for an observer. The same answer in both states.
int focus_army(lua_State* L);

/// Sets it, from either state. When it changes, the simulation's NoteFocusArmyChanged(new, old)
/// is called, as in retail: that is how the interface's panels hear of it.
void set_focus_army(lua_State* L, int army);

} // namespace osc::lua
