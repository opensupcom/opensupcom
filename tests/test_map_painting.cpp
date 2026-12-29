#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "lua/lua_state.hpp"
#include "lua/moho_bindings.hpp"
#include "renderer/camera.hpp"
#include "renderer/overlay_renderer.hpp"
#include "renderer/renderer.hpp"
#include "sim/sim_state.hpp"
#include "ui/ui_control.hpp"
#include "ui/world_view.hpp"

extern "C" {
#include <lauxlib.h>
#include <lua.h>
}

#include <algorithm>
#include <cmath>
#include <memory>

namespace {

void stash_renderer(lua_State* L, osc::renderer::Renderer* renderer) {
    lua_pushstring(L, "__osc_renderer");
    lua_pushlightuserdata(L, renderer);
    lua_rawset(L, LUA_REGISTRYINDEX);
}

osc::ui::WorldView* make_lua_world_view(lua_State* L,
                                        osc::ui::UIControlRegistry& registry) {
    auto owned = std::make_unique<osc::ui::WorldView>();
    auto* view = owned.get();
    registry.add(std::move(owned));

    lua_newtable(L);
    lua_pushstring(L, "_c_object");
    lua_pushlightuserdata(L, view);
    lua_rawset(L, -3);
    lua_pushvalue(L, -1);
    view->set_lua_table_ref(luaL_ref(L, LUA_REGISTRYINDEX));
    lua_setglobal(L, "_test_paint_view");
    return view;
}

float screen_extent(const std::vector<osc::renderer::LineInstance>& lines) {
    float min_x = 1e9f, max_x = -1e9f;
    float min_y = 1e9f, max_y = -1e9f;
    for (const auto& line : lines) {
        min_x = std::min({min_x, line.x0, line.x1});
        max_x = std::max({max_x, line.x0, line.x1});
        min_y = std::min({min_y, line.y0, line.y1});
        max_y = std::max({max_y, line.y0, line.y1});
    }
    return std::max(max_x - min_x, max_y - min_y);
}

} // namespace

TEST_CASE("current FAF world-paint globals cross OnRenderWorld",
          "[ui][map-paint]") {
    osc::lua::LuaState lua;
    osc::ui::UIControlRegistry registry;
    osc::sim::SimState sim{lua.raw(), nullptr};
    osc::lua::register_moho_bindings(lua, sim);
    osc::lua::register_ui_bindings(lua, registry);
    osc::renderer::Renderer renderer;
    stash_renderer(lua.raw(), &renderer);
    auto* view = make_lua_world_view(lua.raw(), registry);

    // FAF's functions for shapes on the map only work while the view is being drawn, and
    // SetCustomRender switches that on.
    auto outside = lua.do_string(R"(
        local ok, err = pcall(UI_DrawLine,
            {10, 2, 20}, {30, 2, 40}, 'FF00FF', 0.5)
        assert(not ok and string.find(err, 'only while OnRenderWorld runs'))
    )");
    if (!outside)
        INFO(outside.error().message);
    REQUIRE(outside.ok());

    auto install = lua.do_string(R"(
        function _test_paint_view:OnRenderWorld(delta)
            assert(type(delta) == 'number')
            UI_DrawLine({10, 2, 20}, {30, 2, 40}, '80FF0000', 0.5)
            UI_DrawCircle({50, 3, 60}, 7, '00FF00')
            UI_DrawRect({70, 4, 80}, 9, '0000FF', 0.25)
        end
        moho.UIWorldView.SetCustomRender(_test_paint_view, true)
    )");
    if (!install)
        INFO(install.error().message);
    REQUIRE(install.ok());
    REQUIRE(view->custom_render_enabled());

    renderer.collect_custom_world_render(lua.raw(), registry, 1.0 / 60.0);
    const auto& primitives = renderer.overlay_renderer().map_paint_primitives();
    REQUIRE(primitives.size() == 3);
    CHECK(primitives[0].kind == osc::renderer::MapPaintKind::Line);
    const std::array<float, 3> expected_from{10.0f, 2.0f, 20.0f};
    const std::array<float, 3> expected_to{30.0f, 2.0f, 40.0f};
    CHECK(primitives[0].p0 == expected_from);
    CHECK(primitives[0].p1 == expected_to);
    CHECK(primitives[0].thickness == Catch::Approx(0.5f));
    CHECK(primitives[0].color[0] == Catch::Approx(1.0f));
    CHECK(primitives[0].color[3] == Catch::Approx(128.0f / 255.0f));
    CHECK(primitives[1].kind == osc::renderer::MapPaintKind::Circle);
    CHECK(primitives[1].thickness == Catch::Approx(0.15f));
    CHECK(primitives[2].kind == osc::renderer::MapPaintKind::Rect);

    auto disable = lua.do_string(
        "moho.UIWorldView.SetCustomRender(_test_paint_view, false)");
    REQUIRE(disable.ok());
    renderer.collect_custom_world_render(lua.raw(), registry, 1.0 / 60.0);
    CHECK(renderer.overlay_renderer().map_paint_primitives().empty());
}

TEST_CASE("world primitives project at two camera distances",
          "[renderer][map-paint]") {
    osc::renderer::OverlayRenderer overlay;
    overlay.queue_map_paint_circle({256.0f, 0.0f, 256.0f}, 20.0f,
                                   {1.0f, 0.5f, 0.0f, 1.0f}, 0.15f);

    osc::renderer::Camera camera;
    camera.init(512.0f, 512.0f);
    camera.set_target(256.0f, 256.0f);
    camera.set_yaw(0.0f);
    camera.set_pitch(0.9f);

    camera.set_distance(80.0f);
    const auto near_lines = overlay.project_map_paint_primitives(
        camera.view_proj(16.0f / 9.0f), 1600, 900);
    camera.set_distance(240.0f);
    const auto far_lines = overlay.project_map_paint_primitives(
        camera.view_proj(16.0f / 9.0f), 1600, 900);

    // As many pieces as FAF's circle has. From further away it is smaller, because it lies in
    // the world and not on the screen.
    REQUIRE(near_lines.size() == 48);
    REQUIRE(far_lines.size() == 48);
    CHECK(screen_extent(near_lines) > screen_extent(far_lines) * 2.0f);
    for (const auto& line : far_lines)
        CHECK(line.thickness >= 2.0f);
}
