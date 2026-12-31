#include "ui/wld_ui_provider.hpp"

#include "ui/lua_call.hpp"
#include "ui/ui_control.hpp"
#include "core/game_state.hpp"
#include <spdlog/spdlog.h>

#include <vector>

extern "C" {
#include <lua.h>
#include <lauxlib.h>
}

namespace osc::ui {

/// The scripts' provider table, from InternalCreateWldUIProvider. False and nothing pushed
/// without one.
static bool push_provider_table(lua_State* L) {
    lua_pushstring(L, "__osc_wld_ui_provider_table");
    lua_rawget(L, LUA_REGISTRYINDEX);
    if (lua_istable(L, -1)) return true;
    lua_pop(L, 1);
    return false;
}

static int call_provider_method(lua_State* L, const char* name,
                                bool arg = false, int nargs = 0) {
    if (!push_provider_table(L)) return 0;
    lua_pushstring(L, name);
    lua_gettable(L, -2);
    if (!lua_isfunction(L, -1)) {
        lua_pop(L, 2);
        return 0;
    }
    // Below the method.
    int provider_idx = lua_gettop(L) - 1;
    lua_pushvalue(L, provider_idx); // self
    if (nargs > 0) lua_pushboolean(L, arg ? 1 : 0);
    if (!call_lua(L, 1 + nargs, 0, "WldUIProvider", name)) {
        lua_pop(L, 1); // provider table
        return -1;
    }
    lua_pop(L, 1); // provider table
    return 1;
}

/// The menu does not outlive the start of a match: retail makes a new Lua state for the
/// interface. Ours keeps the state, so all controls are destroyed instead, or they would
/// swallow the clicks on the world. The cursor has no parent and stays.
void clear_screens(lua_State* L) {
    lua_pushstring(L, "__osc_root_frame");
    lua_rawget(L, LUA_REGISTRYINDEX);
    if (!lua_istable(L, -1)) {
        lua_pop(L, 1);
        return;
    }
    lua_pushstring(L, "_c_object");
    lua_rawget(L, -2);
    auto* root = static_cast<UIControl*>(lua_touserdata(L, -1));
    lua_pop(L, 2);
    if (!root) return;

    std::vector<UIControl*> kids(root->children().begin(),
                                 root->children().end());
    int destroyed = 0;
    for (auto* child : kids) {
        if (!child || child->destroyed() || child->lua_table_ref() < 0)
            continue;
        lua_rawgeti(L, LUA_REGISTRYINDEX, child->lua_table_ref());
        lua_pushstring(L, "Destroy");
        lua_gettable(L, -2);
        if (lua_isfunction(L, -1)) {
            lua_pushvalue(L, -2); // self
            if (call_lua(L, 1, 0, "session clear", "Destroy")) destroyed++;
        } else {
            lua_pop(L, 1);
        }
        lua_pop(L, 1); // control table
    }
    if (destroyed > 0)
        spdlog::info("cleared {} top-level controls (retail ClearFrame "
                     "semantics)", destroyed);
}

// In every match, before the interface is built: it defines Sync, UnitData and OnSync(). Only
// this file and not the whole SessionInit.lua, because ours keeps one state and the rest would
// replace the modules under it.
void load_user_sync(lua_State* L) {
    static const char kUserSync[] =
        "if not rawget(_G, 'OnSync') then\n"
        "    doscript('/lua/UserSync.lua')\n"
        "    LOG('session start: UserSync.lua loaded (Sync/UnitData/OnSync)')\n"
        "end\n";
    if (luaL_loadbuffer(L, kUserSync, sizeof(kUserSync) - 1,
                        "=session-usersync") == 0) {
        call_lua(L, 0, 0, "session start", "UserSync.lua");
    } else {
        spdlog::warn("UserSync chunk load error: {}", lua_tostring(L, -1));
        lua_pop(L, 1);
    }
}

static constexpr const char* kThere = "__osc_game_interface_there";

bool game_interface_there(lua_State* L) {
    lua_pushstring(L, kThere);
    lua_rawget(L, LUA_REGISTRYINDEX);
    const bool there = lua_toboolean(L, -1) != 0;
    lua_pop(L, 1);
    return there;
}

static void note_game_interface(lua_State* L, bool there) {
    lua_pushstring(L, kThere);
    lua_pushboolean(L, there);
    lua_rawset(L, LUA_REGISTRYINDEX);
}

void WldUIProvider::reset_for_restart(lua_State* L) {
    game_interface_created_ = false;
    session_ui_started_ = false;
    loading_dialog_shown_ = false;
    if (L) {
        lua_pushstring(L, "__osc_wld_ui_provider_table");
        lua_pushnil(L);
        lua_rawset(L, LUA_REGISTRYINDEX);
    }
}

void WldUIProvider::start_session_ui(lua_State* L) {
    if (session_ui_started_) return;
    session_ui_started_ = true;

    clear_screens(L);

    // The escape handlers of the menu go too. The module is run again in its own table, because
    // others hold on to that. After the controls are destroyed and before the match makes new
    // ones.
    static constexpr char kResetInput[] = R"(
        local modules = rawget(_G, '__modules')
        if modules then
            local ui = rawget(modules, '/lua/ui/uimain.lua')
            if ui and ui.SetEscapeHandler then ui.SetEscapeHandler(nil) end
            local path = '/lua/ui/dialogs/eschandler.lua'
            local escape = rawget(modules, path)
            if escape then doscript(path, escape) end
        end
    )";
    if (luaL_loadbuffer(L, kResetInput, sizeof(kResetInput) - 1,
                        "=session-input-reset") == 0) {
        call_lua(L, 0, 0, "session start", "escape-handler lifetime reset");
    } else {
        spdlog::error("Session input reset load error: {}", lua_tostring(L, -1));
        lua_pop(L, 1);
    }

    load_user_sync(L);

    // uimain.lua's StartGameUI, a function of the module, makes the provider. Not a second
    // time, or the loading film of the first would never end.
    {
        bool provider_exists = false;
        if (push_provider_table(L)) {
            provider_exists = true;
            lua_pop(L, 1);
        }
        if (!provider_exists) {
            osc::core::push_module_fn(L, "/lua/ui/uimain.lua", "StartGameUI");
            if (lua_isfunction(L, -1)) {
                if (call_lua(L, 0, 0, "uimain", "StartGameUI")) {
                    spdlog::info("WldUIProvider: uimain.StartGameUI → "
                                 "provider created");
                }
            } else {
                lua_pop(L, 1);
                spdlog::warn("WldUIProvider: uimain.StartGameUI not found "
                             "(module not imported?)");
            }
        } else {
            spdlog::info("WldUIProvider: session UI already started — "
                         "reusing existing provider (no second StartGameUI)");
        }
    }

    start_loading_dialog(L);
}

void WldUIProvider::create_game_interface(lua_State* L, bool is_replay) {
    if (game_interface_created_) return;

    // For callers that have not done it themselves.
    start_session_ui(L);

    // A method of the provider; in some versions a global function.
    int mres = call_provider_method(L, "CreateGameInterface", is_replay, 1);
    if (mres == 0) {
        // The global function.
        lua_pushstring(L, "CreateGameInterface");
        lua_rawget(L, LUA_GLOBALSINDEX);
        if (lua_isfunction(L, -1)) {
            lua_pushboolean(L, is_replay ? 1 : 0);
            if (call_lua(L, 1, 0, "global", "CreateGameInterface")) mres = 1;
        } else {
            lua_pop(L, 1);
            spdlog::warn("WldUIProvider: CreateGameInterface not found in Lua");
        }
    }

    if (mres > 0) {
        game_interface_created_ = true;
        spdlog::info("WldUIProvider: CreateGameInterface completed "
                     "(HUD built hidden — retail contract)");
        // After the interface exists. The scripts fade it in then.
        stop_loading_dialog(L);
        note_game_interface(L, true);
    }
}

void WldUIProvider::destroy_game_interface(lua_State* L) {
    if (!game_interface_created_) return;
    note_game_interface(L, false);

    // A method of the provider, else a global function.
    if (call_provider_method(L, "DestroyGameInterface") == 0) {
        lua_pushstring(L, "DestroyGameInterface");
        lua_rawget(L, LUA_GLOBALSINDEX);
        if (lua_isfunction(L, -1)) {
            call_lua(L, 0, 0, "global", "DestroyGameInterface");
        } else {
            lua_pop(L, 1);
        }
    }
    game_interface_created_ = false;
    session_ui_started_ = false;
}

void WldUIProvider::start_loading_dialog(lua_State* L) {
    // Only once, or there would be a second film.
    if (loading_dialog_shown_) return;
    if (!call_provider_method(L, "StartLoadingDialog")) {
        spdlog::debug("WldUIProvider: no Lua provider for StartLoadingDialog");
        return;
    }
    loading_dialog_shown_ = true;
}

/// The scripts leave the film to the engine. It goes behind the picture that StopLoadingDialog
/// fades in.
static void destroy_loading_movie(lua_State* L) {
    if (!push_provider_table(L)) return;
    int prov = lua_gettop(L);
    lua_pushstring(L, "loadingDialog");
    lua_rawget(L, prov);
    if (lua_istable(L, -1)) {
        int movie = lua_gettop(L);
        lua_pushstring(L, "Destroy");
        lua_gettable(L, movie); // metatable chain
        if (lua_isfunction(L, -1)) {
            lua_pushvalue(L, movie); // self
            if (call_lua(L, 1, 0, "loading movie", "Destroy")) {
                spdlog::info("WldUIProvider: loading movie destroyed");
            }
        } else {
            lua_pop(L, 1);
        }
        lua_pop(L, 1); // movie table
        lua_pushstring(L, "loadingDialog");
        lua_pushnil(L);
        lua_rawset(L, prov);
    } else {
        lua_pop(L, 1); // non-table loadingDialog
    }
    lua_pop(L, 1); // provider table
}

void WldUIProvider::stop_loading_dialog(lua_State* L) {
    // Only the first time.
    if (!loading_dialog_shown_) return;
    loading_dialog_shown_ = false;

    // First the scripts, which cover the film with a picture; then the film goes.
    if (!call_provider_method(L, "StopLoadingDialog")) {
        spdlog::debug("WldUIProvider: no Lua provider for StopLoadingDialog");
    }
    destroy_loading_movie(L);
}

} // namespace osc::ui
