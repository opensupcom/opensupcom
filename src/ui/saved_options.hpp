#pragma once

#include "core/types.hpp"

#include <vector>

struct lua_State;

namespace osc::ui {

/// How many samples a pixel can have on this graphics chip, for GetAntiAliasingOptions.
void offer_samples(lua_State* L, const std::vector<u32>& offered);

/// Once, at the end of the start: tells the options screen what this device can do, and lets
/// every saved option reach the engine.
void apply_saved_options(lua_State* L);

} // namespace osc::ui
