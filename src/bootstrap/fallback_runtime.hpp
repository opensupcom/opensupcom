#pragma once

#include "bootstrap/boot_state.hpp"

// The setup screen with its Lua state, its controls and its sound. It is destroyed as a whole
// before the game's interface is made; the window and the renderer stay.

namespace osc::bootstrap {

// Destroying it takes everything down in the right order, and there is no other way.
class FallbackRuntime {
public:
    virtual ~FallbackRuntime() = default;

    virtual BootState state() const = 0;

    // One frame. False when it has been applied or left; then destroy it.
    virtual bool render_frame(double dt) = 0;
};

}  // namespace osc::bootstrap
