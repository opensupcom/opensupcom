#pragma once

#include "core/math_types.hpp"
#include "core/types.hpp"

#include <optional>
#include <string>

struct lua_State;

namespace osc::ui {

/// The building that the player is about to place. sync_build_ghost() takes it from the mode of the
/// scripts once a frame; the picture and the orders both read it here, so that they agree.
struct BuildInHand {
    std::string blueprint; ///< empty for none
    f32 foot_x = 1, foot_z = 1;
    bool in_reach = false; ///< only within reach of all who are to build it, the mode 'buildanchored'
    /// Where the button went down, while a row of buildings is dragged out.
    std::optional<Vector3> press;
};

/// That of the interface whose state `L` is.
BuildInHand& build_in_hand(lua_State* L);

} // namespace osc::ui
