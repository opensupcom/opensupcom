#pragma once

#include "core/types.hpp"

struct lua_State;

namespace osc::ui {

/// Loads /lua/UserSync.lua, however the match was started. Nothing the second time.
void load_user_sync(lua_State* L);

/// Destroys all controls, as retail does when it changes the Lua state
/// (CUIManager::SetNewLuaState).
void clear_screens(lua_State* L);

/// Whether the interface of a match is built and not only being built. The original tells it what the player
/// asks for from then on (exe 0x0089225d, after 0x008921dd).
bool game_interface_there(lua_State* L);

/// What is behind moho.WldUIProvider_methods: the interface of a match from its beginning to
/// its end.
class WldUIProvider {
public:
    WldUIProvider() = default;

    /// The start of a match: clears the menu, has uimain.StartGameUI make the scripts'
    /// provider, and shows the loading screen. Once in each match.
    void start_session_ui(lua_State* L);

    /// The scripts build the interface out of sight (CreateGameInterface), and
    /// StopLoadingDialog fades it in.
    void create_game_interface(lua_State* L, bool is_replay);

    void destroy_game_interface(lua_State* L);

    /// For a restart: all of it happens again. Forgets the scripts' provider as well, without
    /// calling any script. `L` may be null.
    void reset_for_restart(lua_State* L = nullptr);

    void start_loading_dialog(lua_State* L);
    void stop_loading_dialog(lua_State* L);

    bool game_interface_created() const { return game_interface_created_; }

private:
    bool game_interface_created_ = false;
    bool session_ui_started_ = false;
    bool loading_dialog_shown_ = false;
};

} // namespace osc::ui
