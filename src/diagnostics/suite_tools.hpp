#pragma once
/// What the tests in the `*_suite.cpp` files have in common. suite_tools.cpp also has
/// check_thread_errors and watch_everything, which integration_tests.hpp declares.

#include "core/types.hpp"
#include "diagnostics/answer.hpp"

#include <string_view>

struct lua_State;

namespace osc::sim { class SimState; }

namespace osc::test {

namespace script = osc::scripts::diagnostics; // the .lua files in src/diagnostics/scripts
using diagnostics::Answer;
using diagnostics::ask;

/// A unit of the first army, on the ground or the water there. 0 if there is none.
u32 spawn(lua_State* L, std::string_view blueprint, f32 x, f32 z);

/// Does away with trees, rocks and wrecks there: a builder would first reclaim what is in its way.
void clear_ground(sim::SimState& sim, f32 x, f32 z, f32 reach);

} // namespace osc::test
