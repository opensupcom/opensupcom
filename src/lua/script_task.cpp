#include "lua/script_task.hpp"

#include "lua/lua_handles.hpp"
#include "lua/lua_json.hpp"
#include "sim/sim_state.hpp"
#include "sim/unit.hpp"

#include <spdlog/spdlog.h>

extern "C" {
#include <lauxlib.h>
#include <lua.h>
}

namespace osc::lua {
namespace {

/// task:method([the argument on the stack]). True leaves one result.
bool call_task(lua_State* L, int task, const char* method, int arguments) {
    lua_pushstring(L, method);
    lua_gettable(L, task);
    if (!lua_isfunction(L, -1)) {
        lua_pop(L, 1 + arguments);
        return false;
    }
    lua_insert(L, -1 - arguments);
    lua_pushvalue(L, task);
    lua_insert(L, -1 - arguments);
    if (lua_pcall(L, 1 + arguments, 1, 0) != 0) {
        spdlog::warn("script task {}: {}", method,
                     lua_isstring(L, -1) ? lua_tostring(L, -1) : "?");
        lua_pop(L, 1);
        return false;
    }
    return true;
}

// As in Preferences: a byte that is not UTF-8 must not end the program.
std::string text_of(const nlohmann::json& params) {
    return params.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace);
}

} // namespace

std::string script_params_text(lua_State* L, int idx) {
    return text_of(lua_value_to_json(L, idx));
}

std::string enhancement_params(const std::string& enhancement) {
    return text_of({{"TaskName", "EnhanceTask"}, {"Enhancement", enhancement}});
}

int begin_script_task(lua_State* L, sim::Unit& unit, const std::string& params) {
    const int top = lua_gettop(L);
    push_json_value(L, nlohmann::json::parse(params, nullptr, false));
    if (!lua_istable(L, -1)) {
        lua_pop(L, 1);
        lua_newtable(L);
    }
    const int params_table = lua_gettop(L);
    lua_pushstring(L, "TaskName");
    lua_rawget(L, params_table);
    // Retail's own default, whose TaskTick says what is missing.
    const std::string name =
        lua_isstring(L, -1) ? lua_tostring(L, -1) : "ScriptTask";
    const std::string file = "/lua/sim/tasks/" + name + ".lua";

    lua_pushstring(L, "import");
    lua_rawget(L, LUA_GLOBALSINDEX);
    lua_pushstring(L, file.c_str());
    const bool loaded = lua_pcall(L, 1, 1, 0) == 0;
    if (loaded && lua_istable(L, -1)) {
        lua_pushstring(L, name.c_str());
        lua_rawget(L, -2);
    }
    if (!loaded || !lua_istable(L, -1)) {
        spdlog::warn("Script order: no task '{}' in {}{}{}", name, file,
                     loaded ? "" : ": ",
                     !loaded && lua_isstring(L, -1) ? lua_tostring(L, -1) : "");
        lua_settop(L, top);
        return LUA_NOREF;
    }
    const int task_class = lua_gettop(L);

    lua_newtable(L);
    const int task = lua_gettop(L);
    lua_pushstring(L, "_c_object");
    lua_pushlightuserdata(L, &unit);
    lua_rawset(L, task);
    set_handle_entity_id(L, task, unit.entity_id());
    lua_pushstring(L, "_c_sim_gen");
    lua_pushnumber(L, sim::SimState::sim_generation());
    lua_rawset(L, task);
    lua_pushvalue(L, task_class);
    lua_setmetatable(L, task);
    lua_pushvalue(L, task);
    const int ref = luaL_ref(L, LUA_REGISTRYINDEX);

    lua_pushvalue(L, params_table);
    call_task(L, task, "OnCreate", 1);
    lua_settop(L, top);
    return ref;
}

int tick_script_task(lua_State* L, int task_ref) {
    const int top = lua_gettop(L);
    lua_rawgeti(L, LUA_REGISTRYINDEX, task_ref);
    int status = kScriptTaskDone;
    if (lua_istable(L, -1) && call_task(L, top + 1, "TaskTick", 0) &&
        lua_isnumber(L, -1))
        status = static_cast<int>(lua_tonumber(L, -1));
    lua_settop(L, top);
    return status;
}

void end_script_task(lua_State* L, int task_ref) {
    const int top = lua_gettop(L);
    lua_rawgeti(L, LUA_REGISTRYINDEX, task_ref);
    if (lua_istable(L, -1)) {
        call_task(L, top + 1, "OnDestroy", 0);
        lua_pushstring(L, "_c_object"); // the engine's half is gone
        lua_pushlightuserdata(L, nullptr);
        lua_rawset(L, top + 1);
    }
    lua_settop(L, top);
    luaL_unref(L, LUA_REGISTRYINDEX, task_ref);
}

} // namespace osc::lua
