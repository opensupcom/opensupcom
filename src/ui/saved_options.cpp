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

void apply_saved_options(lua_State* L) {
    if (auto error = scripts::run(L, scripts::interface::device_options)) warn("SetCustomData", *error);
    // OPTIONS_Apply(true) (EXE 0x90e499).
    run(L, "Apply", "import('/lua/options/optionslogic.lua').Apply(true)");
    // Its `set` does nothing at start-up: the device asks for this one when it is made
    // (EXE 0x90f0c4).
    run(L, "vsync",
        "ConExecute('SC_VerticalSync ' .. tostring(import('/lua/user/prefs.lua').GetOption('vsync')))");
}

} // namespace osc::ui
