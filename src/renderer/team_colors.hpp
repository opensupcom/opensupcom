#pragma once
/// Colours by friend and foe: the button of the map's panel and Ctrl+E. Strategic icons go by
/// them, in the minimap too, and nothing else does: the original asks for the switch in one
/// place only, where it draws an icon (exe 0x00863721). What FAF does to its score panel is its
/// scripts' own.

#include "core/types.hpp"

#include <array>
#include <vector>

struct lua_State;

namespace osc::renderer {

struct TeamColors {
    bool on = false;
    /// FAF: one for each army, counted from 0, instead of the four of the game.
    std::vector<std::array<f32, 3>> by_army;

    /// As TeamColorMode has left it in the interface's state. The colours are read only while
    /// they are on.
    static TeamColors current(lua_State* L);
};

} // namespace osc::renderer
