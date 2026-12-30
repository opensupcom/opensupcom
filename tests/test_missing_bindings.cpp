// Functions of the engine that scripts call, each by what it does and not only that it is
// there.

#include <catch2/catch_test_macros.hpp>

#include "lua/engine_stats.hpp"
#include "any_emitter.hpp"
#include <catch2/catch_approx.hpp>

#include <cmath>
#include <cstdio>
#include <memory>

#include "core/front_end_data.hpp"
#include "core/game_state.hpp"
#include "lua/lua_state.hpp"
#include "lua/deprecated_bindings.hpp"
#include "lua/moho_bindings.hpp"
#include "lua/sim_bindings.hpp"
#include "map/heightmap.hpp"
#include "map/terrain.hpp"
#include "map/visibility_grid.hpp"
#include "renderer/renderer.hpp"
#include "sim/manipulator.hpp"
#include "sim/projectile.hpp"
#include "sim/prop.hpp"
#include "sim/shield.hpp"
#include "sim/sim_state.hpp"
#include "sim/unit.hpp"
#include "ui/ui_control.hpp"
#include "ui/ui_dispatch.hpp"
#include "ui/font_metrics_provider.hpp"
#include "vfs/virtual_file_system.hpp"

extern "C" {
#include <lua.h>
#include <lauxlib.h>
}

namespace {

/// The interface's state.
struct UiFixture {
    osc::lua::LuaState lua;
    osc::sim::SimState sim{lua.raw(), nullptr};
    osc::ui::UIControlRegistry registry;
    UiFixture() {
        osc::lua::register_moho_bindings(lua, sim);
        osc::lua::register_ui_bindings(lua, registry);
    }
};

struct SimFixture {
    osc::lua::LuaState lua;
    osc::sim::SimState sim{lua.raw(), nullptr};
    SimFixture() {
        osc::lua::register_moho_bindings(lua, sim);
        osc::lua::register_sim_bindings(lua, sim);
    }
};

class FontReadProbe final : public osc::vfs::MountPoint {
public:
    mutable unsigned reads = 0;
    std::optional<std::vector<char>> read_file(std::string_view) const override {
        ++reads;
        return std::nullopt;
    }
    bool file_exists(std::string_view) const override { return false; }
    std::vector<std::string> find_files(std::string_view, std::string_view) const override { return {}; }
    std::optional<osc::vfs::FileInfo> get_file_info(std::string_view) const override { return std::nullopt; }
    std::string provider_id() const override { return "test:font-session"; }
};

/// Where the functions look for it.
void stash_game_state(lua_State* L, osc::GameStateManager* mgr) {
    lua_pushstring(L, "__osc_game_state_mgr");
    lua_pushlightuserdata(L, mgr);
    lua_rawset(L, LUA_REGISTRYINDEX);
}

void stash_renderer(lua_State* L, osc::renderer::Renderer* renderer) {
    lua_pushstring(L, "__osc_renderer");
    lua_pushlightuserdata(L, renderer);
    lua_rawset(L, LUA_REGISTRYINDEX);
}

} // namespace

TEST_CASE("Maui font source and cached misses do not survive a UI session rebind",
          "[bindings][ui][hide-notification]") {
    osc::vfs::VirtualFileSystem files;
    auto mount = std::make_unique<FontReadProbe>();
    auto* probe = mount.get();
    files.mount("/", std::move(mount), /*game_folder=*/true);
    auto& fonts = osc::ui::FontMetricsProvider::instance();
    fonts.set_vfs(&files);
    // Always detach before the local VFS dies, even on a failed assertion.
    struct Reset { ~Reset() { osc::ui::FontMetricsProvider::instance().set_vfs(nullptr); } } reset;
    osc::ui::FontMetricsProvider::Metrics metrics{};
    SECTION("a new assetless UI must not read the previous session's mounts") {
        UiFixture next;
        CHECK_FALSE(fonts.get_metrics("session-probe", 14, metrics));
        CHECK(probe->reads == 0);
    }
    SECTION("a remount must retry a previously missing font") {
        CHECK_FALSE(fonts.get_metrics("session-probe", 14, metrics));
        const auto first = probe->reads;
        REQUIRE(first > 0);
        CHECK_FALSE(fonts.get_metrics("session-probe", 14, metrics));
        CHECK(probe->reads == first);
        fonts.set_vfs(&files);
        CHECK_FALSE(fonts.get_metrics("session-probe", 14, metrics));
        CHECK(probe->reads > first);
    }
}

TEST_CASE("Maui Hide Show and SetHidden propagate OnHide and honor its veto",
          "[bindings][ui][hide-notification]") {
    UiFixture f;
    auto* L = f.lua.raw();
    auto make = [&](const char* name, osc::ui::UIControl* parent) {
        auto* c = f.registry.get(f.registry.create());
        c->set_parent(parent);
        osc::lua::push_instance(L, "control_methods", nullptr, c);
        lua_pushvalue(L, -1);
        c->set_lua_table_ref(luaL_ref(L, LUA_REGISTRYINDEX));
        lua_setglobal(L, name);
        return c;
    };
    auto* parent = make("parent", nullptr);
    auto* child = make("child", parent);
    auto* leaf = make("leaf", child);
    auto r = f.lua.do_string(R"(
        local calls = {}
        local function notify(name)
            return function(self, hidden)
                table.insert(calls, name .. tostring(hidden))
                return self.veto
            end
        end
        parent.OnHide = notify('p')
        child.OnHide = notify('c')
        leaf.OnHide = notify('l')
        parent:Hide()
        assert(parent:IsHidden() and child:IsHidden() and leaf:IsHidden())
        assert(table.concat(calls, ',') == 'ptrue,ctrue,ltrue')
        calls = {}
        -- It hears of it also when nothing has changed (exe 0x0078e700).
        parent:SetHidden(true)
        assert(table.concat(calls, ',') == 'ptrue,ctrue,ltrue')
        calls = {}
        child.veto = true
        parent:Show()
        assert(not parent:IsHidden())
        assert(child:IsHidden() and leaf:IsHidden(), 'veto includes own state')
        assert(table.concat(calls, ',') == 'pfalse,cfalse', 'veto stops traversal')
        child.veto = false
        parent:SetHidden(false)
        assert(not parent:IsHidden() and not child:IsHidden() and not leaf:IsHidden())
        parent.veto = true
        parent:Hide()
        assert(not parent:IsHidden() and not child:IsHidden() and not leaf:IsHidden())
        return true
    )");
    if (!r.ok()) UNSCOPED_INFO(r.error().message);
    REQUIRE(r.ok());
    CHECK_FALSE(parent->hidden());
    CHECK_FALSE(child->hidden());
    CHECK_FALSE(leaf->hidden());
}

TEST_CASE("Maui hidden containers can have visible interactive children",
          "[bindings][ui][hide-notification]") {
    UiFixture f;
    auto* L = f.lua.raw();
    auto* parent = f.registry.get(f.registry.create());
    auto* child = f.registry.get(f.registry.create());
    child->set_parent(parent);
    for (auto* c : {parent, child}) {
        osc::lua::push_instance(L, "control_methods", nullptr, c);
        lua_pushvalue(L, -1);
        c->set_lua_table_ref(luaL_ref(L, LUA_REGISTRYINDEX));
        lua_setglobal(L, c == parent ? "parent" : "child");
    }
    auto r = f.lua.do_string(R"(
        parent:Hide()
        parent.OnHide = function(self, hidden)
            if not hidden then child:Show() end
            return not hidden
        end
        -- As the grid does it: it is hidden itself, and shows its cells again in OnHide.
        parent:Show()
        assert(parent:IsHidden() and not child:IsHidden())
        child.Left = 10 child.Top = 10 child.Right = 30 child.Bottom = 30
        child.Depth = 10
        return true
    )");
    if (!r.ok()) UNSCOPED_INFO(r.error().message);
    REQUIRE(r.ok());
    osc::ui::UIDispatch dispatch;
    CHECK(dispatch.hit_test(L, parent, 20, 20) == child);
    child->set_hidden(true);
    CHECK(dispatch.hit_test(L, parent, 20, 20) == nullptr);
}

TEST_CASE("Maui OnHide can destroy a child before recursive notification",
          "[bindings][ui][hide-notification]") {
    UiFixture f;
    auto* L = f.lua.raw();
    auto* parent = f.registry.get(f.registry.create());
    auto* child = f.registry.get(f.registry.create());
    child->set_parent(parent);
    for (auto* c : {parent, child}) {
        osc::lua::push_instance(L, "control_methods", nullptr, c);
        lua_pushvalue(L, -1);
        c->set_lua_table_ref(luaL_ref(L, LUA_REGISTRYINDEX));
        lua_setglobal(L, c == parent ? "parent" : "child");
    }
    auto r = f.lua.do_string(R"(
        child.OnHide = function() error('destroyed child must not be notified') end
        parent.OnHide = function() child:Destroy() end
        parent:Hide()
        assert(parent:IsHidden())
        return true
    )");
    if (!r.ok()) UNSCOPED_INFO(r.error().message);
    REQUIRE(r.ok());
    CHECK(child->destroyed());
    CHECK_FALSE(child->hidden());
}

TEST_CASE("Maui constructors inherit parent visibility before OnInit",
          "[bindings][ui][hide-notification]") {
    UiFixture f;
    auto r = f.lua.do_string(R"(
        local methods = moho.control_methods
        local parent = setmetatable({}, {__index=methods})
        InternalCreateGroup(parent, nil)
        parent:Hide()
        for _, ctor in {InternalCreateGroup, InternalCreateBitmap, InternalCreateText,
                        InternalCreateEdit, InternalCreateItemList, InternalCreateScrollbar} do
            local events = {}
            local child = setmetatable({
                OnHide = function(self, hidden)
                    assert(hidden)
                    table.insert(events, 'hide')
                end,
                OnInit = function(self)
                    assert(self:IsHidden(), 'hidden parent must not leak a new child')
                    table.insert(events, 'init')
                end,
            }, {__index=methods})
            ctor(child, parent)
            assert(child:IsHidden())
            assert(table.concat(events, ',') == 'hide,init')
            -- Another parent later is not the same as one from the beginning (exe 0x0078e060).
            local visible = setmetatable({}, {__index=methods})
            InternalCreateGroup(visible, nil)
            child:SetParent(visible)
            assert(child:IsHidden(), 'SetParent must preserve explicit visibility')
        end
        return true
    )");
    if (!r.ok()) UNSCOPED_INFO(r.error().message);
    REQUIRE(r.ok());
}

TEST_CASE("Maui ApplyFunction visits self and direct children including hidden",
          "[bindings][ui][hide-notification]") {
    UiFixture f;
    auto r = f.lua.do_string(R"(
        local function control(name, parent)
            local c = setmetatable({name=name}, {__index=moho.control_methods})
            InternalCreateGroup(c, parent)
            return c
        end
        local root = control('root')
        local child = control('child', root)
        local leaf = control('leaf', child)
        child:Hide()
        local seen = {}
        root:ApplyFunction(function(c) table.insert(seen, c.name); return true end)
        assert(table.concat(seen, ',') == 'root,child', 'direct, not recursive traversal')
        local ok, err = pcall(function()
            root:ApplyFunction(function(c) if c == child then error('callback failure') end end)
        end)
        assert(not ok and string.find(err, 'callback failure'))
        return true
    )");
    if (!r.ok()) UNSCOPED_INFO(r.error().message);
    REQUIRE(r.ok());
}

TEST_CASE("SessionIsActive answers the UI state, not just the sim",
          "[bindings][ui]") {
    UiFixture f;
    osc::GameStateManager mgr;
    stash_game_state(f.lua.raw(), &mgr);

    // SessionIsActive: yes while there is a match. The interface asks for the border of the
    // map, quick saves and more.
    auto front = f.lua.do_string(
        "assert(SessionIsActive() == false, 'no session in the front end')\n"
        "return true");
    if (!front) INFO(front.error().message);
    REQUIRE(front.ok());

    // From loading to the score screen.
    for (auto s : {osc::GameState::LOADING, osc::GameState::GAME,
                   osc::GameState::SCORE}) {
        mgr.transition_to(s, f.lua.raw());
        auto r = f.lua.do_string(
            "assert(SessionIsActive() == true, 'session must be active')\n"
            "return true");
        if (!r) INFO(r.error().message);
        REQUIRE(r.ok());
    }

    mgr.transition_to(osc::GameState::FRONT_END, f.lua.raw());
    auto back = f.lua.do_string(
        "assert(SessionIsActive() == false, 'back in the front end')\n"
        "return true");
    if (!back) INFO(back.error().message);
    REQUIRE(back.ok());
}

TEST_CASE("_c_CreateEntity refuses a bad self instead of crashing",
          "[bindings][sim]") {
    SimFixture f;
    // _c_CreateEntity without a table is an error and no crash.
    auto no_self = f.lua.do_string(
        "local ok = pcall(_c_CreateEntity)\n"
        "assert(ok == false, 'must raise, not crash or silently succeed')\n"
        "return true");
    if (!no_self) INFO(no_self.error().message);
    REQUIRE(no_self.ok());

    auto bad_self = f.lua.do_string(
        "assert(pcall(_c_CreateEntity, 42)   == false, 'number self')\n"
        "assert(pcall(_c_CreateEntity, nil)  == false, 'nil self')\n"
        "assert(pcall(_c_CreateEntity, 'no') == false, 'string self')\n"
        "return true");
    if (!bad_self) INFO(bad_self.error().message);
    REQUIRE(bad_self.ok());

    // And with one it works.
    auto good = f.lua.do_string(
        "local t = {}\n"
        "_c_CreateEntity(t)\n"
        "assert(t._c_object, 'a table self must still receive _c_object')\n"
        "assert(t._entity_id, 'and an _entity_id')\n"
        "return true");
    if (!good) INFO(good.error().message);
    REQUIRE(good.ok());
}

// The original gives it the army of its Owner, an entity or a number counted from 0, or else
// Army, counted from 1 (exe 0x00698e38 to 0x00698f52).
TEST_CASE("an entity made by a script belongs to its owner's army",
          "[bindings][sim]") {
    SimFixture f;
    for (const char* name : {"ARMY_1", "ARMY_2", "ARMY_3"}) f.sim.add_army(name, name);
    auto r = f.lua.do_string(R"(
        local function made(spec)
            local t = setmetatable({}, { __index = moho.entity_methods })
            _c_CreateEntity(t, spec)
            return t
        end
        local function army(spec) return made(spec):GetArmy() end
        assert(army({ Army = 3 }) == 3, 'an army')
        assert(army({ Owner = 1 }) == 2, 'an owner by number, from 0')
        assert(army({ Owner = 1, Army = 3 }) == 2, 'the owner comes first')
        local owner = made({ Army = 2 })
        assert(army({ Owner = owner }) == 2, 'an owner that is an entity')
        assert(army({ Owner = made({ Owner = owner }) }) == 2, 'and one of its own')
        assert(army({}) == -1 and army(nil) == -1, 'nobody')
        assert(army({ Owner = made({}) }) == -1, 'the owner has none')
        assert(army({ Army = 4 }) == -1, 'there is no fourth')
        assert(not pcall(made, { Army = 0 }), 'an army below the first')
        assert(not pcall(made, { Owner = {} }), 'an owner that is no object')
        return true
    )");
    if (!r) INFO(r.error().message);
    REQUIRE(r.ok());
}

TEST_CASE("Random follows retail's three arities", "[bindings][sim]") {
    SimFixture f;
    // Random(max) is 1 to max. Drawn often, because once could be right by chance.
    auto r = f.lua.do_string(R"(
        for i = 1, 200 do
            local x = Random()
            assert(x >= 0 and x < 1, 'Random() must be a float in [0,1), got ' .. x)
        end

        local seen = {}
        for i = 1, 400 do
            local x = Random(6)
            assert(x >= 1 and x <= 6, 'Random(6) out of [1,6]: ' .. x)
            assert(x == math.floor(x), 'Random(6) must be an integer, got ' .. x)
            seen[x] = true
        end
        for v = 1, 6 do
            assert(seen[v], 'Random(6) never produced ' .. v ..
                            ' in 400 draws -- it is not drawing from [1,max]')
        end

        local lo_seen, hi_seen = false, false
        for i = 1, 400 do
            local x = Random(10, 12)
            assert(x >= 10 and x <= 12, 'Random(10,12) out of range: ' .. x)
            if x == 10 then lo_seen = true end
            if x == 12 then hi_seen = true end
        end
        assert(lo_seen and hi_seen, 'Random(min,max) must include both endpoints')
        return true
    )");
    if (!r) INFO(r.error().message);
    REQUIRE(r.ok());
}

TEST_CASE("deprecation wrappers observe without changing behaviour",
          "[bindings][sim]") {
    SimFixture f;
    lua_State* L = f.lua.raw();

    // A wrapper that logs changes nothing: the same arguments and results.
    lua_pushcfunction(L, [](lua_State* co) -> int {
        lua_newtable(co);
        for (int i = 1; i <= 3; ++i) {
            lua_pushvalue(co, i);
            lua_rawseti(co, -2, i);
        }
        lua_setglobal(co, "__probe_args");
        lua_pushstring(co, "one");
        lua_pushstring(co, "two");
        return 2;
    });
    lua_setglobal(L, "WatchedBinding");
    const std::vector<osc::lua::DeprecatedBinding> watched = {{nullptr, "WatchedBinding"}};
    REQUIRE(osc::lua::install_deprecation_wrappers(L, "?", watched) == 1);

    auto r = f.lua.do_string(R"(
        local x, y = WatchedBinding(1, 'two', false)
        assert(x == 'one' and y == 'two', 'both return values must survive')
        assert(__probe_args[1] == 1, 'arg 1 must pass through')
        assert(__probe_args[2] == 'two', 'arg 2 must pass through')
        assert(__probe_args[3] == false, 'arg 3 must pass through')
        return true
    )");
    if (!r) INFO(r.error().message);
    REQUIRE(r.ok());

    // Only once round each.
    REQUIRE(osc::lua::install_deprecation_wrappers(L, "?", watched) == 0);
}

TEST_CASE("deprecation wrappers must not break coroutine yields",
          "[bindings][sim]") {
    // And one can wait in it. A wrapper written in C would not let a thread wait.
    UiFixture f;
    lua_State* L = f.lua.raw();
    lua_CFunction raw_yielder = [](lua_State* co) -> int {
        lua_pushnumber(co, 1);
        return lua_yield(co, 1);
    };
    lua_pushcfunction(L, raw_yielder);
    lua_setglobal(L, "WatchedBinding");
    REQUIRE(osc::lua::install_deprecation_wrappers(L, "?", {{nullptr, "WatchedBinding"}}) == 1);

    // It really is wrapped.
    lua_getglobal(L, "WatchedBinding");
    REQUIRE(lua_tocfunction(L, -1) != raw_yielder);
    lua_pop(L, 1);

    auto r = f.lua.do_string(R"(
        local co = coroutine.create(function()
            WatchedBinding()
            return 'resumed'
        end)
        local ok, yielded = coroutine.resume(co)
        assert(ok, 'first resume must not error, got: ' .. tostring(yielded))
        assert(coroutine.status(co) == 'suspended',
               'the binding must yield THROUGH the wrapper, not run to completion')
        local ok2, result = coroutine.resume(co)
        assert(ok2, 'second resume must not error, got: ' .. tostring(result))
        assert(result == 'resumed', 'the thread must continue after the yield')
        assert(coroutine.status(co) == 'dead', 'and then finish')
        return true
    )");
    if (!r) INFO(r.error().message);
    REQUIRE(r.ok());
}

TEST_CASE("__EngineStats exists for FAF's performance.lua", "[bindings][ui]") {
    UiFixture f;
    // FAF's performance.lua reads __EngineStats while it is loaded, and an unknown global is an
    // error. Children has to be a table.
    auto r = f.lua.do_string(R"(
        assert(__EngineStats, '__EngineStats must exist in the UI state')
        assert(type(__EngineStats) == 'table', 'it is a table, not a function')
        assert(type(__EngineStats.Children) == 'table',
               'performance.lua:678 iterates .Children')
        -- As FAF does it, over an empty tree.
        local n = 0
        for k, stat in __EngineStats.Children do n = n + 1 end
        assert(n == 0, 'nobody has said what is in it, so it is empty')
        return true
    )");
    if (!r) INFO(r.error().message);
    REQUIRE(r.ok());
}

TEST_CASE("__EngineStats has the engine's numbers when a script reads them",
          "[bindings][ui][overlay]") {
    using osc::EngineStat;
    int reads = 0;
    osc::i64 tick = 7;
    osc::lua::set_engine_stats(
        {{"Frame",
          [&] {
              ++reads;
              return EngineStat{"Frame", {}, {{"Time", 20.0}, {"FPS", 50.0}}};
          }},
         {"EntityCount",
          [&] { return EngineStat{"EntityCount", osc::i64{12}, {{"Unit", osc::i64{5}}}}; }},
         {"Tick", [&] { return EngineStat{"Tick", tick}; }}});
    UiFixture f;
    const auto run = [&](const char* source) {
        auto r = f.lua.do_string(source);
        if (!r) FAIL_CHECK(r.error().message);
    };
    // As uidebug.lua finds the frame rate, and as EngineStats.lua walks the tree.
    run(R"(
        function stat(...)
            local at = __EngineStats
            for i = 1, arg.n do
                local found
                for _, child in at.Children do
                    if child.Name == arg[i] then found = child end
                end
                at = found
            end
            return at
        end
        assert(stat('Frame').Name == 'Frame')
        assert(stat('Frame').Value == nil and stat('Frame').Type == nil)
    )");
    CHECK(reads == 2); // Value and Type; its name costs nothing
    run(R"(
        local time, fps = stat('Frame', 'Time'), stat('Frame', 'FPS')
        assert(time.Type == 'Float' and fps.Type == 'Float')
        assert(time.Value * fps.Value == 1000)
        assert(stat('EntityCount').Value == 12 and stat('EntityCount').Type == 'Integer')
        assert(stat('EntityCount', 'Unit').Value == 5)
        assert(stat('EntityCount', 'Unit').Children == nil and stat('Tick').Children == nil)
        kept = stat('Tick')
        assert(kept.Value == 7)
        assert(kept == stat('Tick'), 'the scripts keep a group from frame to frame')
    )");
    tick = 8;
    run("assert(kept.Value == 8, 'and find the new number in it')");
    osc::lua::set_engine_stats({});
    run("assert(kept.Value == nil, 'when the match is over nobody is asked')");
}

TEST_CASE("SessionGetScenarioInfo preserves script writes for one session", "[bindings][ui][scenario-identity]") {
    UiFixture f;
    auto r = f.lua.do_string(R"(
        local a = SessionGetScenarioInfo()
        a.PlayableAreaWidth = 321
        a.PlayableRect = {12, 24, 333, 444}
        a.Options.scriptOwned = true
        collectgarbage()
        local b = SessionGetScenarioInfo()
        assert(rawequal(a, b), 'session table identity changed')
        assert(b.PlayableAreaWidth == 321 and b.PlayableRect[1] == 12)
        assert(b.Options.scriptOwned, 'nested table was reconstructed')
        oldScenario = a
    )");
    if (!r) INFO(r.error().message);
    REQUIRE(r.ok());
    const int top = lua_gettop(f.lua.raw());
    osc::lua::reset_ui_scenario_info(f.lua.raw());
    REQUIRE(lua_gettop(f.lua.raw()) == top);
    r = f.lua.do_string(R"(
        local nextScenario = SessionGetScenarioInfo()
        assert(not rawequal(nextScenario, oldScenario), 'new session reused old table')
        assert(nextScenario.PlayableAreaWidth == nil and nextScenario.PlayableRect == nil)
        assert(nextScenario.Options.scriptOwned == nil)
        assert(oldScenario.PlayableAreaWidth == 321, 'reset mutated a retained old table')
    )");
    if (!r) INFO(r.error().message);
    REQUIRE(r.ok());
}

TEST_CASE("SessionGetScenarioInfo retains loading identity when the sim attaches", "[bindings][ui][scenario-identity]") {
    UiFixture f;
    auto* L = f.lua.raw();
    osc::lua::reset_ui_scenario_info(L);
    lua_pushstring(L, "osc_sim_state"); lua_pushnil(L); lua_rawset(L, LUA_REGISTRYINDEX);
    lua_pushstring(L, "__osc_scenario_size");
    lua_newtable(L);
    lua_pushnumber(L, 512); lua_rawseti(L, -2, 1);
    lua_pushnumber(L, 1024); lua_rawseti(L, -2, 2);
    lua_rawset(L, LUA_REGISTRYINDEX);
    auto r = f.lua.do_string(R"(
        loadingScenario = SessionGetScenarioInfo()
        assert(loadingScenario.size[1] == 512 and loadingScenario.size[2] == 1024)
        loadingScenario.PlayableAreaWidth = 400
        loadingScenario.PlayableRect = {1, 2, 401, 802}
        loadingSize = loadingScenario.size
    )");
    if (!r) INFO(r.error().message);
    REQUIRE(r.ok());
    lua_pushstring(L, "osc_sim_state"); lua_pushlightuserdata(L, &f.sim); lua_rawset(L, LUA_REGISTRYINDEX);
    r = f.lua.do_string(R"(
        local live = SessionGetScenarioInfo()
        assert(rawequal(live, loadingScenario), 'loading-to-game replaced table')
        assert(rawequal(live.size, loadingSize), 'loading-to-game replaced size')
        assert(live.PlayableAreaWidth == 400 and live.PlayableRect[4] == 802)
        assert(type(live.Options) == 'table' and type(live.Armies) == 'table')
    )");
    if (!r) INFO(r.error().message);
    REQUIRE(r.ok());
}

TEST_CASE("SessionGetScenarioInfo().size is a {w,h} table", "[bindings][ui]") {
    UiFixture f;
    // SessionGetScenarioInfo().size is {width, depth}, as FAF's reclaim.lua reads it. Without a
    // map it is left out.
    auto r = f.lua.do_string(R"(
        local si = SessionGetScenarioInfo()
        assert(type(si) == 'table', 'must return a table')
        if si.size ~= nil then
            assert(type(si.size) == 'table',
                   'size must be {width,height}, not a ' .. type(si.size))
            assert(type(si.size[1]) == 'number', 'size[1] is the width')
            assert(type(si.size[2]) == 'number', 'size[2] is the height')
        end
        assert(si.size_x == nil and si.size_z == nil,
               'size_x/size_z were invented; nothing in either corpus reads them')

        -- score.lua joins texts with the name for Share, so it must be one that it knows.
        assert(type(si.Options) == 'table', 'Options must exist')
        local known = {FullShare=1, ShareUntilDeath=1, TransferToKiller=1,
                       Defectors=1, CivilianDeserter=1}
        assert(known[si.Options.Share],
               'Options.Share must be a key score.lua looks up, got ' ..
               tostring(si.Options.Share))
        return true
    )");
    if (!r) INFO(r.error().message);
    REQUIRE(r.ok());
}

TEST_CASE("Sim ScenarioInfo.PlayableArea defaults to the full map",
          "[bindings][sim]") {
    // FAF asks ScenarioInfo.PlayableArea of every aircraft that falls, and no script sets it in
    // a skirmish. So it is the whole map, or an aircraft would be gone at once. 512 by 512 as
    // long as there is no map.
    SimFixture f;
    auto r = f.lua.do_string(R"(
        local pa = ScenarioInfo.PlayableArea
        assert(type(pa) == 'table', 'PlayableArea must be a table, got ' ..
               tostring(pa))
        assert(pa[1] == 0 and pa[2] == 0 and pa[3] == 512 and pa[4] == 512,
               'stub default is {0,0,512,512}, got ' .. pa[1] .. ',' ..
               pa[2] .. ',' .. pa[3] .. ',' .. pa[4])
        return true
    )");
    if (!r) INFO(r.error().message);
    REQUIRE(r.ok());

    // With a map it is as large as that.
    osc::lua::LuaState lua;
    osc::sim::SimState sim(lua.raw(), nullptr);
    osc::map::Heightmap hm(256, 256, 0.0078125f,
                           std::vector<osc::u16>(257 * 257, 3200));
    sim.set_terrain(
        std::make_unique<osc::map::Terrain>(std::move(hm), 17.5f, true));
    osc::lua::register_moho_bindings(lua, sim);
    osc::lua::register_sim_bindings(lua, sim);
    auto r2 = lua.do_string(R"(
        local pa = ScenarioInfo.PlayableArea
        assert(pa[3] == 256 and pa[4] == 256,
               'map size must drive x1/z1, got ' .. pa[3] .. ',' .. pa[4])
        local function inArea(x, z)
            return x > pa[1] and x < pa[3] and z > pa[2] and z < pa[4]
        end
        assert(inArea(50, 50), 'an interior crash site is in the playable area')
        assert(not inArea(-5, 50), 'x outside the map is not playable')
        return true
    )");
    if (!r2) INFO(r2.error().message);
    REQUIRE(r2.ok());

    // What the scenario has set stays.
    osc::lua::LuaState lua2;
    osc::sim::SimState sim2(lua2.raw(), nullptr);
    auto pre = lua2.do_string(
        "ScenarioInfo = { PlayableArea = {10, 20, 30, 40} }\nreturn true");
    REQUIRE(pre.ok());
    osc::lua::register_moho_bindings(lua2, sim2);
    osc::lua::register_sim_bindings(lua2, sim2);
    auto r3 = lua2.do_string(R"(
        assert(ScenarioInfo.PlayableArea[1] == 10 and
               ScenarioInfo.PlayableArea[4] == 40,
               'a scenario-provided PlayableArea must be preserved')
        return true
    )");
    if (!r3) INFO(r3.error().message);
    REQUIRE(r3.ok());
}

TEST_CASE("FormatTime renders the clock retail's way", "[bindings][ui]") {
    UiFixture f;
    // MM:SS, or H:MM:SS from an hour on.
    auto r = f.lua.do_string(R"(
        assert(FormatTime(0)    == '00:00', 'got ' .. FormatTime(0))
        assert(FormatTime(9)    == '00:09', 'got ' .. FormatTime(9))
        assert(FormatTime(75)   == '01:15', 'got ' .. FormatTime(75))
        assert(FormatTime(599)  == '09:59', 'got ' .. FormatTime(599))
        assert(FormatTime(3600) == '1:00:00', 'got ' .. FormatTime(3600))
        assert(FormatTime(3661) == '1:01:01', 'got ' .. FormatTime(3661))
        -- No minus sign on the screen.
        assert(FormatTime(-5)   == '00:00', 'got ' .. FormatTime(-5))
        return true
    )");
    if (!r) INFO(r.error().message);
    REQUIRE(r.ok());
}

TEST_CASE("GameTime tracks SIM time, not wall clock", "[bindings][ui]") {
    UiFixture f;
    // The match's own seconds, which stand still in a pause.
    auto r = f.lua.do_string("assert(GameTime() == 0, 'fresh sim is at t=0')\n"
                             "return true");
    if (!r) INFO(r.error().message);
    REQUIRE(r.ok());

    for (int i = 0; i < 10; ++i) f.sim.tick();

    auto r2 = f.lua.do_string(
        "assert(GameTime() > 0, 'GameTime must advance once the sim ticks')\n"
        "return true");
    if (!r2) INFO(r2.error().message);
    REQUIRE(r2.ok());
}

namespace {

/// What OkayToMessWithArmy says of three armies, and GetCurrentCommandSource, while the script
/// of a player's callback runs; "yes no no 1", say.
std::string rights_of(SimFixture& f, osc::u32 source) {
    const auto made = f.lua.do_string(R"(
        import = function() return {DoCallback = function(name, value, units)
            told = ''
            for army = 1, 3 do told = told .. (OkayToMessWithArmy(army) and 'yes ' or 'no ') end
            told = told .. tostring(GetCurrentCommandSource())
        end} end)");
    REQUIRE(made.ok());
    f.sim.take_input({source, {}, osc::sim::SimInput::Callback{"Ask", {}}});
    REQUIRE(f.lua.do_string("return told").ok());
    const std::string told = lua_tostring(f.lua.raw(), -1);
    lua_settop(f.lua.raw(), 0);
    return told;
}

} // namespace

TEST_CASE("OkayToMessWithArmy asks who sent it, not who is on the screen", "[bindings][sim]") {
    SimFixture f;
    while (f.sim.army_count() < 3) f.sim.add_army("ARMY", "ARMY");
    f.sim.set_players(2);
    f.sim.army_at(0)->set_command_sources(1 << 0);
    f.sim.army_at(1)->set_command_sources(1 << 1);
    f.sim.army_at(2)->set_command_sources(0); // a computer's
    for (int watched : {0, 1, -1}) {
        f.sim.set_focus_army(watched);
        CHECK(rights_of(f, 0) == "yes no no 1");
        CHECK(rights_of(f, 1) == "no yes no 2");
        CHECK(rights_of(f, 7) == "no no no 8");
        CHECK(rights_of(f, osc::sim::kNoSource) == "no no no nil");
    }
    // FAF shares armies with it; both numbers count from 0 there.
    REQUIRE(f.lua.do_string("SetCommandSource(2, 0, true) SetCommandSource(0, 0, false)").ok());
    CHECK(rights_of(f, 0) == "no no yes 1");
    // With cheats everything goes, but for an army that is out of the game (exe 0x00711486).
    f.sim.set_cheats_enabled(true);
    f.sim.army_at(1)->set_out_of_game();
    CHECK(rights_of(f, 0) == "yes no yes 1");
}

TEST_CASE("CreateTrail returns an effect distinct from a plain emitter",
          "[bindings][sim]") {
    SimFixture f;
    // CreateTrail(entity, bone, army, blueprint), like CreateAttachedEmitter.
    osc::test::any_emitter_exists(f.lua);
    auto r = f.lua.do_string(R"(
        local fx = CreateTrail(nil, -1, 1, '/effects/emitters/trail_01_emit.bp')
        assert(fx, 'CreateTrail must return an effect handle')
        -- The scripts go on with it at once.
        assert(fx.ScaleEmitter, 'returned handle must carry IEffect methods')
        assert(fx.OffsetEmitter, 'returned handle must carry IEffect methods')
        return true
    )");
    if (!r) INFO(r.error().message);
    REQUIRE(r.ok());
}

TEST_CASE("IsInCategory accepts a bare category NAME", "[bindings][ui]") {
    UiFixture f;   // construction.lua runs in the UI state, so does this
    // IsInCategory takes a category or its name, and most scripts pass the name.
    auto* u = new osc::sim::Unit();
    u->set_army(0);
    u->add_category("LAND");
    u->add_category("MOBILE");
    u->add_category("COMMAND");
    const osc::u32 id = f.sim.entity_registry().register_entity(
        std::unique_ptr<osc::sim::Unit>(u));

    lua_State* L = f.lua.raw();
    lua_pushnumber(L, id);
    lua_setglobal(L, "__osc_test_unit_id");

    auto r = f.lua.do_string(R"(
        local u = GetUnitById(__osc_test_unit_id)
        assert(u, 'fixture unit must be reachable')
        assert(u:IsInCategory('LAND')    == true,  'a category it has')
        assert(u:IsInCategory('COMMAND') == true,  'and another')
        assert(u:IsInCategory('AIR')     == false, 'one it does not have')
        -- ALLUNITS fits every unit; the construction panel needs that.
        assert(u:IsInCategory('ALLUNITS') == true, 'ALLUNITS matches every unit')

        -- As construction.lua does it.
        local sortedUnits = {
            [1] = {cat = 'ALLUNITS'}, [2] = {cat = 'LAND'}, [3] = {cat = 'AIR'},
        }
        local cat = 0
        for i, t in sortedUnits do
            if u:IsInCategory(t.cat) then cat = i end
        end
        assert(cat ~= 0, 'cat == 0 means sortedUnits[0] is nil and FormatData dies')
        return true
    )");
    if (!r) INFO(r.error().message);
    REQUIRE(r.ok());
}

TEST_CASE("GetUnitById cannot recover an enemy hidden by fog",
          "[bindings][ui][fow]") {
    osc::lua::LuaState lua;
    std::vector<osc::u16> heights(65 * 65, 0);
    auto terrain = std::make_unique<osc::map::Terrain>(
        osc::map::Heightmap(64, 64, 1.0f, std::move(heights)), 0.0f);
    osc::sim::SimState sim{lua.raw(), nullptr};
    sim.set_terrain(std::move(terrain));
    osc::ui::UIControlRegistry registry;
    osc::lua::register_moho_bindings(lua, sim);
    osc::lua::register_ui_bindings(lua, registry);
    sim.build_visibility_grid();
    sim.add_army("ARMY_1", "ARMY_1");
    sim.add_army("ARMY_2", "ARMY_2");

    auto enemy = std::make_unique<osc::sim::Unit>();
    enemy->set_army(1);
    enemy->add_category("VISIBLETORECON");
    enemy->set_position({48.0f, 0.0f, 48.0f});
    const osc::u32 enemy_id =
        sim.entity_registry().register_entity(std::move(enemy));

    osc::renderer::Renderer renderer;
    renderer.set_player_army(0);
    renderer.set_fog_enabled(true);
    stash_renderer(lua.raw(), &renderer);
    lua_pushnumber(lua.raw(), enemy_id);
    lua_setglobal(lua.raw(), "__osc_hidden_enemy_id");

    auto hidden = lua.do_string(
        "assert(GetUnitById(__osc_hidden_enemy_id) == nil, "
        "'hidden enemy leaked through the UI object lookup')\n"
        "return true");
    if (!hidden) INFO(hidden.error().message);
    REQUIRE(hidden.ok());

    sim.visibility_grid()->paint_circle(
        0, 48.0f, 48.0f, 4.0f, osc::map::VisFlag::Vision);
    sim.tick_recon(0);
    auto visible = lua.do_string(
        "assert(GetUnitById(__osc_hidden_enemy_id) ~= nil, "
        "'enemy under current intel must remain addressable')\n"
        "return true");
    if (!visible) INFO(visible.error().message);
    REQUIRE(visible.ok());
}

TEST_CASE("a one-tick stun suppresses one complete movement update",
          "[bindings][sim][stun][timing]") {
    SimFixture f;
    auto unit = std::make_unique<osc::sim::Unit>();
    auto* u = unit.get();
    u->set_fraction_complete(1.0f);
    u->set_position({0.0f, 0.0f, 0.0f});
    u->set_max_speed(10.0f);
    f.sim.entity_registry().register_entity(std::move(unit));

    osc::sim::UnitCommand move;
    move.type = osc::sim::CommandType::Move;
    move.target_pos = {10.0f, 0.0f, 0.0f};
    u->push_command(move, true);

    // One tick, and then it is over.
    u->set_stunned_seconds(0.1f);
    REQUIRE(u->stun_ticks() == 1);
    f.sim.tick();
    CHECK(u->position().x == Catch::Approx(0.0f));
    CHECK(u->stun_ticks() == 0);
    f.sim.tick();
    CHECK(u->position().x > 0.0f);
}

TEST_CASE("FallDown returns a persistent prop-owned motor whose Whack tips it",
          "[bindings][sim][prop]") {
    SimFixture f;
    // The chain of classes that the game's scripts would make.
    REQUIRE(f.lua.do_string(
        "setmetatable(moho.prop_methods, {__index=moho.entity_methods}); "
        "return true").ok());
    auto prop = std::make_unique<osc::sim::Prop>();
    auto* p = prop.get();
    const osc::u32 id = f.sim.entity_registry().register_entity(std::move(prop));

    // As create_prop makes it. The motor goes back to the prop by its id.
    lua_State* L = f.lua.raw();
    osc::lua::push_instance(
        L, "prop_methods", nullptr, p,
        static_cast<double>(osc::sim::SimState::sim_generation()));
    lua_pushstring(L, "_entity_id");
    lua_pushnumber(L, id);
    lua_rawset(L, -3);
    lua_pushvalue(L, -1);
    p->set_lua_table_ref(luaL_ref(L, LUA_REGISTRYINDEX));
    lua_setglobal(L, "__osc_fall_prop");

    auto whack = f.lua.do_string(R"(
        local motor = __osc_fall_prop:FallDown()
        assert(type(motor) == 'table', 'FallDown returns an engine handle')
        assert(type(motor.Whack) == 'function', 'the handle exposes Whack')
        motor:Whack(1, 0, 0, 0.5, true)
        return true
    )");
    if (!whack.ok()) UNSCOPED_INFO(whack.error().message);
    REQUIRE(whack.ok());
    REQUIRE(p->has_fall_motor());
    REQUIRE(p->fall_motor_active());

    const auto before = p->orientation();
    f.sim.tick();
    CHECK(p->fall_angle() == Catch::Approx(0.5f));
    CHECK((p->orientation().x != before.x || p->orientation().z != before.z));
    f.sim.tick();
    CHECK(p->fall_angle() == Catch::Approx(1.05f));
    for (int i = 0; i < 9; ++i) f.sim.tick();

    CHECK_FALSE(p->fall_motor_active());
    CHECK(p->fall_angle() == Catch::Approx(1.5707963f).margin(0.0001f));
    const auto up = osc::sim::quat_rotate(p->orientation(), {0, 1, 0});
    CHECK(std::abs(up.y) < 0.001f); // settled on its side, not still upright
    CHECK(up.x > 0.99f);            // first locked direction was +X

    // After Whack the script waits, calls SinkAway(-.1), waits 100 ticks more and destroys the
    // tree: ten down in all.
    const auto before_sink = p->position();
    auto sink = f.lua.do_string("__osc_fall_prop:SinkAway(-0.1)");
    REQUIRE(sink.ok());
    for (int i = 0; i < 100; ++i) f.sim.tick();
    CHECK(p->position().y == Catch::Approx(before_sink.y - 10.0f));

    // Whack(..., false) swings back: (angle, speed) is (.2,.1), (.2,0), (.1,-.05).
    osc::sim::Prop swaying;
    swaying.whack_fall_motor(1.0f, 0.0f, 0.2f, false);
    swaying.tick_fall_motor();
    CHECK(swaying.fall_angle() == Catch::Approx(0.2f));
    swaying.tick_fall_motor();
    CHECK(swaying.fall_angle() == Catch::Approx(0.2f));
    swaying.tick_fall_motor();
    CHECK(swaying.fall_angle() == Catch::Approx(0.1f));
}

TEST_CASE("FallDown on a retired prop still returns a MotorFallDown",
          "[bindings][sim][prop]") {
    // FallDown always returns a motor, also for a tree that is gone (exe 0x0069c090). Vanilla's
    // proptree.lua calls it for one that it has just destroyed.
    SimFixture f;
    REQUIRE(f.lua.do_string(
        "setmetatable(moho.prop_methods, {__index=moho.entity_methods}); "
        "return true").ok());
    auto prop = std::make_unique<osc::sim::Prop>();
    auto* p = prop.get();
    const osc::u32 id = f.sim.entity_registry().register_entity(std::move(prop));

    lua_State* L = f.lua.raw();
    osc::lua::push_instance(
        L, "prop_methods", nullptr, p,
        static_cast<double>(osc::sim::SimState::sim_generation()));
    lua_pushstring(L, "_entity_id");
    lua_pushnumber(L, id);
    lua_rawset(L, -3);
    lua_pushvalue(L, -1);
    p->set_lua_table_ref(luaL_ref(L, LUA_REGISTRYINDEX));
    lua_setglobal(L, "__osc_dead_tree");

    // By Destroy(), as the script does it.
    REQUIRE(f.lua.do_string("__osc_dead_tree:Destroy()").ok());
    f.sim.tick();  // it goes when the tick is over
    REQUIRE(f.sim.entity_registry().find(id) == nullptr);

    // As proptree.lua goes on.
    auto replay = f.lua.do_string(R"(
        local self = __osc_dead_tree
        self.Motor = self.Motor or self:FallDown()
        assert(self.Motor ~= nil,
               'FallDown must answer with a motor, never nil')
        assert(type(self.Motor.Whack) == 'function',
               'the handle must still expose Whack')
        self.Motor:Whack(1, 0, 0, 1, true)
        return true
    )");
    if (!replay.ok()) UNSCOPED_INFO(replay.error().message);
    REQUIRE(replay.ok());

    // Nothing moves, and nothing comes back.
    CHECK(f.sim.entity_registry().find(id) == nullptr);
    f.sim.tick();
}

TEST_CASE("indexing a number returns nil, as Moho's Lua does",
          "[bindings][lua]") {
    SimFixture f;
    // Reading a field of a number gives nil, as FAF's lazyvar.lua does it.
    auto r = f.lua.do_string(R"(
        -- As lazyvar.lua does it.
        local val = 42
        local destroy = val.Destroy
        assert(destroy == nil, 'a missing field on a number reads as nil')

        assert((0).anything  == nil, 'literals too')
        assert((1.5).Destroy == nil, 'floats too')

        -- The numbers share one table of fields (luaT_shared in ltm.c). The game's config.lua,
        -- which is not here, forbids writing to it.
        local n = 1
        n.foo = 2
        assert((7).foo == 2 and n == 1, 'a field written to a number')
        n.foo = nil
        assert((7).foo == nil, 'and taken away again')

        -- Otherwise they are as before.
        assert(2 + 2 == 4 and tostring(7) == '7' and type(1) == 'number')
        return true
    )");
    if (!r) INFO(r.error().message);
    REQUIRE(r.ok());
}

TEST_CASE("indexing a boolean returns nil, as Moho's Lua does",
          "[bindings][lua]") {
    SimFixture f;
    // And of a boolean: Unit.lua writes `false` for a dead unit, and SimSync.lua goes through
    // all of them.
    auto r = f.lua.do_string(R"(
        -- As SimSync.lua goes through the units.
        local UnitData = {[10] = {OwnerArmy = 1}, [11] = false, [12] = {OwnerArmy = 2}}
        local seen = 0
        for entityID, data in UnitData do
            if data.OwnerArmy then seen = seen + 1 end
        end
        assert(seen == 2, 'tombstones must read as nil, not raise; saw ' .. seen)

        -- By a variable, because `false.field` is no Lua.
        local tombstone = false
        assert(tombstone.OwnerArmy == nil,
               'a field on a boolean reads as nil')
        assert((true).anything == nil, 'true too')

        -- Written too: vanilla's EndCommandMode does it to a `false` at every order given
        -- outside a command mode, and reads it back.
        local modeData = false
        modeData.isCancel = true
        assert(modeData.isCancel and modeData == false, 'a field written to false')
        assert((1).isCancel == nil and ({}).isCancel == nil, 'only booleans have it')

        -- Otherwise they are as before.
        assert(tostring(false) == 'false' and type(true) == 'boolean'
               and (not false))
        return true
    )");
    if (!r) INFO(r.error().message);
    REQUIRE(r.ok());
}

TEST_CASE("GetDepositsAroundPoint reports FAF's deposit types", "[bindings][ui]") {
    UiFixture f;
    // FAF only: the deposits of one kind near a place, as {X1,X2,Z1,Z2,Type,Dist}. 0 is all, 1
    // mass, 2 hydrocarbon.
    osc::sim::ResourceDeposit mass;
    mass.x = 100.0f; mass.z = 200.0f; mass.size = 2.0f;
    mass.type = osc::sim::ResourceDeposit::Mass;
    osc::sim::ResourceDeposit hydro;
    hydro.x = 300.0f; hydro.z = 400.0f; hydro.size = 2.0f;
    hydro.type = osc::sim::ResourceDeposit::Hydrocarbon;
    f.sim.add_resource_deposit(mass);
    f.sim.add_resource_deposit(hydro);

    auto r = f.lua.do_string(R"(
        -- 1 is mass and 2 hydrocarbon for the scripts, and 0 and 1 in the engine.
        local d = GetDepositsAroundPoint(100, 200, 0.8, 0)
        assert(table.getn(d) == 1, 'one deposit in range, got ' .. table.getn(d))
        assert(d[1].Type == 1, 'mass must report Type 1, got ' .. d[1].Type)
        assert(d[1].X1 == 99 and d[1].X2 == 101, 'X box straddles the point')
        assert(d[1].Z1 == 199 and d[1].Z2 == 201, 'Z box straddles the point')
        assert(d[1].Dist == 0, 'Dist is measured from the query point')

        local h = GetDepositsAroundPoint(300, 400, 0.8, 0)
        assert(h[1].Type == 2, 'hydrocarbon must report Type 2, got ' .. h[1].Type)

        -- Mass only.
        assert(table.getn(GetDepositsAroundPoint(300, 400, 0.8, 1)) == 0,
               'filter 1 selects mass only')
        assert(table.getn(GetDepositsAroundPoint(300, 400, 0.8, 2)) == 1,
               'filter 2 selects hydrocarbon only')

        -- Nothing there: an empty list.
        local none = GetDepositsAroundPoint(-9999, -9999, 0.8, 0)
        assert(type(none) == 'table' and table.getn(none) == 0, 'empty list')
        return true
    )");
    if (!r) INFO(r.error().message);
    REQUIRE(r.ok());
}

TEST_CASE("IsProjectile and IsCollisionBeam classify a kill's instigator",
          "[bindings][sim]") {
    // IsProjectile and IsCollisionBeam. Vanilla's MobileUnit.OnKilled asks who has killed a
    // unit, and takes the `unit` of a shot or a beam.
    SimFixture f;
    lua_State* L = f.lua.raw();

    // One of each.
    auto unit = std::make_unique<osc::sim::Unit>();
    auto* u = unit.get();
    f.sim.entity_registry().register_entity(std::move(unit));

    auto projectile = std::make_unique<osc::sim::Projectile>();
    auto* p = projectile.get();
    f.sim.entity_registry().register_entity(std::move(projectile));

    // A beam is an Entity with a mark, not a class of its own.
    auto beam = std::make_unique<osc::sim::Entity>();
    auto* b = beam.get();
    b->set_collision_beam(true);
    f.sim.entity_registry().register_entity(std::move(beam));

    auto prop = std::make_unique<osc::sim::Prop>();
    auto* pr = prop.get();
    f.sim.entity_registry().register_entity(std::move(prop));

    auto bind = [&](const char* name, osc::sim::Entity* e) {
        lua_newtable(L);
        lua_pushstring(L, "_c_object");
        lua_pushlightuserdata(L, e);
        lua_rawset(L, -3);
        lua_setglobal(L, name);
    };
    bind("the_unit", u);
    bind("the_proj", p);
    bind("the_beam", b);
    bind("the_prop", pr);

    auto r = f.lua.do_string(R"(
        -- What defaultunits.lua:1198-1207 finds out, as a function.
        local function classify(instigator)
            if not instigator then return end
            if IsUnit(instigator) then return instigator end
            local fired = IsProjectile(instigator) or IsCollisionBeam(instigator)
            return fired and instigator.unit
        end

        -- The scripts take the `unit` of the shot, because it counts for whoever has fired.
        local launcher = { name = 'launcher' }
        the_proj.unit = launcher
        the_beam.unit = launcher

        assert(classify(the_unit) == the_unit, 'a unit is its own instigator')
        assert(classify(the_proj) == launcher, 'a projectile resolves to .unit')
        assert(classify(the_beam) == launcher, 'a beam resolves to .unit')

        -- Only one of them says yes.
        assert(IsProjectile(the_proj) == true, 'projectile is a projectile')
        assert(IsUnit(the_proj) == false, 'a projectile is not a unit')
        assert(IsProp(the_proj) == false, 'a projectile is not a prop')
        assert(IsCollisionBeam(the_beam) == true, 'beam is a beam')
        assert(IsProjectile(the_beam) == false, 'a beam is not a projectile')
        assert(IsCollisionBeam(the_proj) == false, 'a projectile is not a beam')
        assert(IsProjectile(the_unit) == false, 'a unit is not a projectile')
        assert(IsCollisionBeam(the_unit) == false, 'a unit is not a beam')

        -- A prop is none of them.
        assert(classify(the_prop) == false, 'a prop matches no arm')

        -- Anything else is no, and not an error.
        assert(IsProjectile(nil) == false, 'nil is not a projectile')
        assert(IsProjectile(7) == false, 'a number is not a projectile')
        assert(IsCollisionBeam('x') == false, 'a string is not a beam')
        return true
    )");
    if (!r) INFO(r.error().message);
    REQUIRE(r.ok());
}

// -- Functions that return a table have all its fields --
// Also when there is nothing to say, because the scripts reckon with them.

TEST_CASE("GetMissileInfo of a unit without a magazine has noughts, and one that is gone raises",
          "[bindings][ui]") {
    UiFixture f;
    const osc::u32 id =
        f.sim.entity_registry().register_entity(std::make_unique<osc::sim::Unit>());
    lua_pushnumber(f.lua.raw(), id);
    lua_setglobal(f.lua.raw(), "__osc_test_unit_id");
    // As in retail (exe 0x008cb570). Then as vanilla's orders.lua uses it.
    auto r = f.lua.do_string(R"(
        unit = GetUnitById(__osc_test_unit_id)
        local info = unit:GetMissileInfo()
        assert(type(info) == 'table', 'GetMissileInfo returns a table')
        local fields = {'nukeSiloStorageCount', 'nukeSiloMaxStorageCount',
                        'tacticalSiloStorageCount', 'tacticalSiloMaxStorageCount',
                        'nukeSiloBuildCount', 'tacticalSiloBuildCount'}
        for i = 1, 6 do
            local k = fields[i]
            assert(type(info[k]) == 'number',
                   k .. ' must be a number, got ' .. type(info[k]))
            assert(info[k] == 0, k .. ' must be 0')
        end
        local s = string.format('%d/%d', info.nukeSiloStorageCount,
                                info.nukeSiloMaxStorageCount)
        assert(s == '0/0', 'the verbatim orders.lua format must not raise')
        return true
    )");
    if (!r) INFO(r.error().message);
    REQUIRE(r.ok());

    f.sim.entity_registry().unregister_entity(id);
    const auto gone = f.lua.do_string("return unit:GetMissileInfo()");
    REQUIRE_FALSE(gone.ok());
    CHECK(gone.error().message.find("no longer exists") != std::string::npos);
}

TEST_CASE("camera SaveSettings emits retail's field set, RestoreSettings consumes it",
          "[bindings][ui][camera]") {
    UiFixture f;
    osc::renderer::Renderer renderer;
    stash_renderer(f.lua.raw(), &renderer);
    auto& cam = renderer.camera();
    cam.set_target(100.0f, 200.0f);
    cam.set_distance(150.0f);
    cam.set_yaw(0.5f);
    cam.set_pitch(0.9f);

    // {Focus, Zoom, Pitch, Heading}, as in retail (exe 0x007b44f0, 0x007b46e0).
    auto r = f.lua.do_string(R"(
        local cam = GetCamera('WorldCamera')
        local s = cam:SaveSettings()
        assert(type(s.Focus) == 'table', 'Focus vector present')
        assert(s.Focus[1] == 100.0, 'Focus x is the camera target x')
        assert(s.Focus[3] == 200.0, 'Focus z is the camera target z')
        assert(s.Zoom == 150.0, 'Zoom is the retail field name')
        -- Retail's camera that is not turned has the heading pi (exe 0x007af65f).
        local function turned(h) return math.abs(h - math.pi - 0.5) < 1e-4 end
        assert(turned(s.Heading), 'Heading is the retail field name')
        assert(s.Pitch == 0.9, 'Pitch is the retail field name')
        assert(s.target_x == nil and s.target_z == nil and s.distance == nil
               and s.yaw == nil and s.pitch == nil,
               'the invented field names are gone')

        -- Changed, put back, and read again.
        cam:SetZoom(55.0, 0)
        cam:RestoreSettings(s)
        local s2 = cam:SaveSettings()
        assert(s2.Zoom == 150.0, 'RestoreSettings restores Zoom')
        assert(s2.Focus[1] == 100.0 and s2.Focus[3] == 200.0,
               'RestoreSettings restores Focus')
        assert(turned(s2.Heading), 'RestoreSettings restores Heading')
        assert(s2.Pitch == 0.9, 'RestoreSettings restores Pitch')
        return true
    )");
    if (!r) INFO(r.error().message);
    REQUIRE(r.ok());
}

TEST_CASE("the camera calls of the shipped hotkeys", "[bindings][ui][camera]") {
    UiFixture f;
    osc::renderer::Renderer renderer;
    stash_renderer(f.lua.raw(), &renderer);
    auto& cam = renderer.camera();
    const auto lua = [&](const std::string& chunk) {
        auto r = f.lua.do_string("local cam = GetCamera('WorldCamera')\n" + chunk);
        INFO((r ? "" : r.error().message));
        REQUIRE(r.ok());
    };
    // zoompopper.lua, which calls this heading straight ahead.
    lua("cam:SnapTo({200, 0, 300}, {3.14159, 1.2, 0}, 80) cam:RevertRotation()");
    CHECK((cam.target_x() == 200 && cam.target_z() == 300 && cam.distance() == 80));
    CHECK(std::abs(cam.yaw()) < 1e-3f);
    for (int i = 0; i < 60; ++i) cam.frame(1.0f / 60);
    CHECK(cam.pitch() == cam.zoom_pitch());
    CHECK_FALSE(cam.spinning());
    // selection.lua zooms back after it has gone to a group.
    lua("cam:SetZoom(150, 0) assert(cam:GetZoom() == 150)");
    CHECK((cam.target_x() == 200 && cam.target_z() == 300));
    // reclaim.lua looks every frame whether the view has moved.
    lua("local at = cam:GetFocusPosition() assert(at[1] == 200 and at[3] == 300)");
    lua("cam:MoveTo({400, 0, 500}, {math.pi, 1, 0}, 60, 2)");
    cam.frame(1);
    CHECK((cam.target_x() > 200 && cam.target_x() < 400));
    cam.frame(1);
    CHECK((cam.target_x() == 400 && cam.target_z() == 500 && cam.distance() == 60));
    lua("cam:MoveToRegion({x0 = 100, y0 = 200, x1 = 140, y1 = 260}, 0)");
    CHECK((cam.target_x() == 120 && cam.target_z() == 230 && cam.distance() == 60));
}

TEST_CASE("camera SaveSettings with no renderer returns the zeroed struct",
          "[bindings][ui][camera]") {
    UiFixture f; // no renderer stashed: the headless guard path
    auto r = f.lua.do_string(R"(
        local s = GetCamera('WorldCamera'):SaveSettings()
        assert(type(s) == 'table', 'returns a table')
        assert(type(s.Focus) == 'table' and s.Focus[1] == 0
               and s.Focus[2] == 0 and s.Focus[3] == 0, 'zeroed Focus vector')
        assert(s.Zoom == 0 and s.Pitch == 0 and s.Heading == 0,
               'zeroed scalars, not an empty table')
        return true
    )");
    if (!r) INFO(r.error().message);
    REQUIRE(r.ok());
}

TEST_CASE("EulerToQuaternion tilts a building to the ground it stands on",
          "[bindings][sim]") {
    SimFixture f;
    auto r = f.lua.do_string(R"(
        local function rotate(q, v)
            local qx, qy, qz, qw = q[1], q[2], q[3], q[4]
            local tx = 2 * (qy * v[3] - qz * v[2])
            local ty = 2 * (qz * v[1] - qx * v[3])
            local tz = 2 * (qx * v[2] - qy * v[1])
            return {
                v[1] + qw * tx + (qy * tz - qz * ty),
                v[2] + qw * ty + (qz * tx - qx * tz),
                v[3] + qw * tz + (qx * ty - qy * tx),
            }
        end
        local function same(a, b, message)
            for i = 1, 3 do
                assert(math.abs(a[i] - b[i]) < 0.00002, message .. ' ' .. i ..
                       ': got ' .. a[i] .. ', expected ' .. b[i])
            end
        end
        -- FAF's TerrainUtils.GetTerrainSlopeAngles: the first angle is how
        -- the ground rises towards +X, the second how it rises towards -Z.
        for _, slope in {{0.2, 0}, {0, 0.3}, {-0.072, 0}, {0, -0.047}} do
            local q = EulerToQuaternion(math.atan(slope[1]), math.atan(-slope[2]), 0)
            local x, z = rotate(q, {1, 0, 0}), rotate(q, {0, 0, 1})
            assert(math.abs(x[2] / x[1] - slope[1]) < 0.00002, 'along x')
            assert(math.abs(z[2] / z[3] - slope[2]) < 0.00002, 'along z')
            -- and it is not turned about the vertical by it
            assert(math.abs(x[3]) < 0.00002 and math.abs(z[1]) < 0.00002, 'turned')
        end
        -- All three at once are roll, then pitch, then yaw.
        local all = EulerToQuaternion(0.3, -0.7, 1.9)
        for _, v in {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}} do
            local once = rotate(EulerToQuaternion(0.3, 0, 0), v)
            once = rotate(EulerToQuaternion(0, -0.7, 0), once)
            once = rotate(EulerToQuaternion(0, 0, 1.9), once)
            same(rotate(all, v), once, 'order')
        end
        -- The yaw is a heading: forward turns from +Z towards +X.
        same(rotate(EulerToQuaternion(0, 0, 0.4), {0, 0, 1}),
             {math.sin(0.4), 0, math.cos(0.4)}, 'heading')
        return true
    )");
    if (!r) INFO(r.error().message);
    REQUIRE(r.ok());
}

TEST_CASE("OrientFromDir rotates local forward onto the supplied direction",
          "[bindings][sim]") {
    SimFixture f;
    // Forward is +z, and straight up or down is 90 degrees round x (exe 0x00511f80).
    auto r = f.lua.do_string(R"(
        local function rotate(q, v)
            local qx, qy, qz, qw = q[1], q[2], q[3], q[4]
            local tx = 2 * (qy * v[3] - qz * v[2])
            local ty = 2 * (qz * v[1] - qx * v[3])
            local tz = 2 * (qx * v[2] - qy * v[1])
            return {
                v[1] + qw * tx + (qy * tz - qz * ty),
                v[2] + qw * ty + (qz * tx - qx * tz),
                v[3] + qw * tz + (qx * ty - qy * tx),
            }
        end
        local function close(a, b, message)
            assert(math.abs(a - b) < 0.00002,
                   message .. ': got ' .. a .. ', expected ' .. b)
        end
        local function check(v)
            local q = OrientFromDir(v)
            close(q[1]*q[1] + q[2]*q[2] + q[3]*q[3] + q[4]*q[4],
                  1, 'unit quaternion')
            local n = math.sqrt(v[1]*v[1] + v[2]*v[2] + v[3]*v[3])
            local got = rotate(q, {0, 0, 1})
            close(got[1], v[1]/n, 'forward x')
            close(got[2], v[2]/n, 'forward y')
            close(got[3], v[3]/n, 'forward z')
            return q
        end

        local zero = OrientFromDir({0, 0, 0})
        close(zero[1], 0, 'zero x')
        close(zero[2], 0, 'zero y')
        close(zero[3], 0, 'zero z')
        close(zero[4], 1, 'zero w')
        local up = check({0, 30, 0})
        local down = check({0, -30, 0})
        assert(up[1] < 0 and down[1] > 0,
               'vertical fallbacks must be opposite rotations around X')
        check({1, 0, 0})
        check({-2.5, 3.25, 7.75})
        local ok = pcall(function()
            OrientFromDir({0, 0, 1}, {1, 0, 0})
        end)
        assert(not ok, 'retail requires exactly one vector argument')
        return true
    )");
    if (!r) INFO(r.error().message);
    REQUIRE(r.ok());
}
