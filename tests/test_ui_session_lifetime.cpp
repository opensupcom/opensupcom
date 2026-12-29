#include <catch2/catch_test_macros.hpp>
#include "lua/lua_state.hpp"
#include "ui/wld_ui_provider.hpp"
#include "ui/ui_control.hpp"
#include "ui/ui_dispatch.hpp"
extern "C" {
#include <lua.h>
}

TEST_CASE("session input resets both handler owners without splitting module identity",
          "[ui]") {
    osc::lua::LuaState lua;
    osc::ui::WldUIProvider provider;
    osc::ui::UIControlRegistry registry;
    osc::ui::UIDispatch dispatch;
    REQUIRE(lua.do_string(R"(
        __modules = {}
        local escape = {}
        cachedEscape = escape
        __modules['/lua/ui/dialogs/eschandler.lua'] = escape
        -- A module made here, because this is about how long the engine keeps it.
        reloads = 0
        function doscript(path, env)
            assert(path == '/lua/ui/dialogs/eschandler.lua')
            assert(env == cachedEscape, 'must preserve existing import references')
            reloads = reloads + 1
            local stack = {}
            function env.PushEscapeHandler(fn) table.insert(stack, fn) end
            function env.HandleEsc()
                if table.getn(stack) > 0 then stack[table.getn(stack)]()
                else defaultEsc = (defaultEsc or 0) + 1 end
            end
        end
        doscript('/lua/ui/dialogs/eschandler.lua', escape)
        staleCalls, liveCalls = 0, 0
        escape.PushEscapeHandler(function() staleCalls = staleCalls + 1 end)
        legacy = function() staleCalls = staleCalls + 1 end
        __modules['/lua/ui/uimain.lua'] = {
            SetEscapeHandler = function(fn) legacy = fn end,
            EscapeHandler = function()
                if legacy then legacy() else cachedEscape.HandleEsc() end
            end,
            StartGameUI = function() end,
        }
        function OnSync() end
    )").ok());
    const int top = lua_gettop(lua.raw());
    provider.start_session_ui(lua.raw());
    CHECK(lua_gettop(lua.raw()) == top);
    dispatch.on_key(256, 1, 0);
    dispatch.dispatch_events(lua.raw(), registry);
    REQUIRE(lua.do_string(R"(
        assert(legacy == nil)
        assert(staleCalls == 0 and defaultEsc == 1)
        cachedEscape.PushEscapeHandler(function() liveCalls = liveCalls + 1 end)
    )").ok());
    provider.start_session_ui(lua.raw()); // NOT another session
    REQUIRE(lua.do_string(R"(
        cachedEscape.HandleEsc()
        assert(liveCalls == 1 and reloads == 2, 'live session modal must survive')
    )").ok());
    provider.reset_for_restart(lua.raw());
    provider.start_session_ui(lua.raw());
    REQUIRE(lua.do_string(R"(
        cachedEscape.HandleEsc()
        assert(staleCalls == 0 and liveCalls == 1 and defaultEsc == 2)
        assert(reloads == 3, 'restart owns a fresh input lifetime')
    )").ok());
}
