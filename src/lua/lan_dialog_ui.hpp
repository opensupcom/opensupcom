#pragma once

struct lua_State;

namespace osc::lua {

/// The button "LAN Game" of the main menu and its dialog, for --lan. If the game's interface is not as
/// expected, the menu stays usable.
void show_lan_dialog(lua_State* L);

} // namespace osc::lua
