#pragma once
/// Orders that a script of the game carries out, from /lua/sim/tasks/. The parameters name a
/// task in TaskName. The engine makes an object of the class of that name from the file of that
/// name, calls OnCreate(params), then TaskTick() until it is done, then OnDestroy() (exe
/// 0x00629380, 0x00629530).

#include <string>

struct lua_State;

namespace osc::sim {
class Unit;
}

namespace osc::lua {

inline constexpr int kScriptTaskDone = -1; ///< ScriptTask.lua's TASKSTATUS.Done

/// The table at `idx` as the text a command carries, and `params` of the
/// functions below. Functions and userdata do not travel.
std::string script_params_text(lua_State* L, int idx);

/// The parameters of the one task the engine knows by name, a commander's
/// upgrade: CommandType::Enhance carries the enhancement, as `EnhanceTask`.
std::string enhancement_params(const std::string& enhancement);

/// Create the task for `unit`. A registry reference, or LUA_NOREF when the file
/// has no such class, which is logged.
int begin_script_task(lua_State* L, sim::Unit& unit, const std::string& params);
/// TaskTick()'s status. An error in the script ends the task.
int tick_script_task(lua_State* L, int task_ref);
/// OnDestroy(), and let go of the object.
void end_script_task(lua_State* L, int task_ref);

} // namespace osc::lua
