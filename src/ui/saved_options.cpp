#include "ui/saved_options.hpp"

#include "scripts/interface.hpp"

#include <spdlog/spdlog.h>

#include <cstring>
#include <string>

extern "C" {
#include <lua.h>
#include <lauxlib.h>
}

namespace osc::ui {

namespace {

void warn(const char* what, const std::string& error) {
    spdlog::warn("Error running '/lua/options/optionslogic.lua':{} {}", what, error);
}

void run(lua_State* L, const char* what, const char* chunk) {
    const int top = lua_gettop(L);
    if (luaL_loadbuffer(L, chunk, std::strlen(chunk), what) != 0 || lua_pcall(L, 0, 0, 0) != 0)
        warn(what, lua_isstring(L, -1) ? lua_tostring(L, -1) : "?");
    lua_settop(L, top);
}

} // namespace

void offer_samples(lua_State* L, const std::vector<u32>& offered) {
    u32 all = 0;
    for (const u32 samples : offered) all |= samples;
    lua_pushstring(L, "osc_sample_counts");
    lua_pushnumber(L, all);
    lua_rawset(L, LUA_REGISTRYINDEX);
}

void offer_device_options(lua_State* L) {
    if (auto error = scripts::run(L, scripts::interface::device_options)) warn("SetCustomData", *error);
}

void apply_saved_options(lua_State* L) {
    offer_device_options(L);
    // OPTIONS_Apply(true) (EXE 0x90e499).
    run(L, "Apply", "import('/lua/options/optionslogic.lua').Apply(true)");
    // The `set` of these two does nothing at start-up: the device asks for them when it is made
    // (EXE 0x90f0c4, 0x90f96a).
    run(L, "vsync",
        "ConExecute('SC_VerticalSync ' .. tostring(import('/lua/user/prefs.lua').GetOption('vsync')))");
    run(L, "antialiasing",
        "ConExecute('SC_AntiAliasingSamples ' .. import('/lua/user/prefs.lua').GetOption('antialiasing'))");
}

} // namespace osc::ui
