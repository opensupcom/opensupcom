#include "lua/game_colors.hpp"

#include "lua/engine_bindings.hpp"
#include "lua/lua_state.hpp"
#include "vfs/virtual_file_system.hpp"

extern "C" {
#include <lauxlib.h>
#include <lua.h>
}

namespace osc::lua {
namespace {

constexpr const char* kFile = "/lua/gameColors.lua";

/// The texts of a list, up to the first that is none.
std::vector<std::string> texts(lua_State* L, int table, const char* field) {
    std::vector<std::string> out;
    lua_pushstring(L, field);
    lua_rawget(L, table);
    for (int i = 1; lua_istable(L, -1); ++i) {
        lua_rawgeti(L, -1, i);
        const bool text = lua_type(L, -1) == LUA_TSTRING;
        if (text) out.emplace_back(lua_tostring(L, -1));
        lua_pop(L, 1);
        if (!text) break;
    }
    lua_pop(L, 1);
    return out;
}

} // namespace

Result<sim::GameColors> read_game_colors(vfs::VirtualFileSystem* vfs) {
    const auto file = vfs ? vfs->read_file(kFile) : std::nullopt;
    if (!file) return Error(std::string(kFile) + " is not there");
    LuaState state;
    state.set_vfs(vfs);
    lua_State* L = state.raw();
    if (auto ran = state.do_buffer(file->data(), file->size(), "@/lua/gameColors.lua"); !ran)
        return Error(std::string(kFile) + ": " + ran.error().message);
    run_schook_hooks(L, kFile, 0);

    lua_pushstring(L, "GameColors");
    lua_rawget(L, LUA_GLOBALSINDEX);
    if (!lua_istable(L, -1)) return Error(std::string(kFile) + " has no GameColors");
    const int table = lua_gettop(L);
    sim::GameColors colors{texts(L, table, "PlayerColors"), texts(L, table, "ArmyColors"), {}};
    lua_pushstring(L, "CivilianArmyColor");
    lua_rawget(L, table);
    if (lua_type(L, -1) == LUA_TSTRING) colors.civilian = lua_tostring(L, -1);
    return colors;
}

} // namespace osc::lua
