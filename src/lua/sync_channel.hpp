#pragma once

#include "lua/lua_value.hpp"

#include <optional>

struct lua_State;

namespace osc::lua {

/// What a beat has for the interface: the simulation's table `Sync`, which its ResetSyncTable() empties
/// then, still in the simulation's time (exe 0x0074e810). Nothing before the simulation has one.
std::optional<LuaValue> gather_sync(lua_State* sim_L);

/// Takes it in: PreviousSync = Sync, Sync = `sync`, with who has paused in it, and OnSync() runs. Errors
/// are logged.
void deliver_sync(lua_State* ui_L, const LuaValue& sync);

/// Both, for a beat on one thread, which goes on in a pause as well.
void sync_beat(lua_State* sim_L, lua_State* ui_L);

/// For a match that nobody looks at: the table is emptied alone.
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
