#pragma once

struct lua_State;

namespace osc::ui {

/// Once, at the end of the start: tells the options screen what this device can do, and lets
/// every saved option reach the engine.
void apply_saved_options(lua_State* L);

} // namespace osc::ui
