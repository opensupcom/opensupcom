#pragma once

struct lua_State;

namespace osc::lua {

class LuaState;

/// For the init file's own state only: `io.dir` lists folders of the computer.
void register_init_bindings(LuaState& state);

/// Once the game's files are mounted.
void register_blueprint_bindings(LuaState& state);

/// What BlueprintLoaderUpdateProgress() does, which the scripts call for every blueprint they
/// load. The program shows its loading screen with it. Null to switch it off.
void set_blueprint_progress_hook(void (*hook)());

/// Runs /schook + `base_vpath` if there is such a file, in the environment at `env_index` (0 =
/// globals). doscript does this itself; this is for files that the engine runs directly. True
/// if there was one.
bool run_schook_hooks(lua_State* L, const char* base_vpath, int env_index,
                      unsigned parent_span = 0);

} // namespace osc::lua
