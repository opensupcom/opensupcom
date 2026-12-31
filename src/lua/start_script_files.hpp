#pragma once

struct lua_State;

namespace osc::lua {

/// The start file of FAF comes out of somebody else's folder and gets `io` and `os`, as in the original. Here it
/// may read everywhere, and write, delete and rename only in "Gas Powered Games" below what we give it as
/// LOCAL_APPDATA (InitConfig::user_dir): there the original has its cache, which FAF empties, and we have
/// nothing of the player's. Elsewhere the functions answer as for a file that the system does not let one open,
/// and the log names the path. Those that start a program or load a library are gone.
/// For a state that has opened `io`, before any script runs in it.
void guard_start_script_files(lua_State* L);

} // namespace osc::lua
