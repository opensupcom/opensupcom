#pragma once
// Every name has a blueprint of an effect here, for tests that are about something else:
// without one CreateAttachedEmitter and its like make nothing.
#include <catch2/catch_test_macros.hpp>

#include "lua/lua_state.hpp"
#include "renderer/emitter_blueprint.hpp"

namespace osc::test {

inline void any_emitter_exists(lua::LuaState& lua) {
    renderer::shared_emitter_blueprints().clear(); // it outlives a test
    REQUIRE(lua.do_string("rawset(_G, 'dofile', function() "
                          "EmitterBlueprint {Lifetime = -1} end)").ok());
}

} // namespace osc::test
