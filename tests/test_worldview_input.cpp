// Clicks into the world: what is selected, and where an order goes. The ground counts, and not
// a plane at height 0.

#include <catch2/catch_test_macros.hpp>
#include <catch2/catch_approx.hpp>

#include <chrono>
#include <cmath>
#include <string>
#include <vector>

#include "ui/ui_dispatch.hpp"
#include "ui/world_view.hpp"
#include "map/terrain.hpp"
#include "map/visibility_grid.hpp"
#include "renderer/camera.hpp"
#include "renderer/presentation_switches.hpp"
#include "renderer/input_handler.hpp"
#include "sim/bone_data.hpp"
#include "sim/sim_state.hpp"
#include "sim/unit.hpp"
#include "sim/weapon.hpp"
#include "sim/manipulator.hpp"
#include "sim/prop.hpp"
#include "ui/command_mode.hpp"
#include "ui/console_command.hpp"
#include "ui/console_var.hpp"

extern "C" {
#include <lua.h>
#include <lauxlib.h>
#include <lualib.h>
}

using Catch::Approx;

namespace {

struct Fixture {
    lua_State* L = lua_open();
    osc::sim::SimState sim;
    osc::renderer::InputHandler ih;
    osc::ui::WorldView wv;
    osc::renderer::Camera cam;

    Fixture() : sim(L, nullptr) {
        // At the middle of the map.
        cam.set_target(128.0f, 128.0f);
        cam.set_distance(300.0f);
        cam.set_yaw(0.0f);
        cam.set_pitch(0.9f);
        wv.register_camera("TestCam", &cam);
        wv.set_viewport(3200, 1800);

        // As the program hands them over.
        lua_pushstring(L, "__osc_input_handler");
        lua_pushlightuserdata(L, &ih);
        lua_rawset(L, LUA_REGISTRYINDEX);
        lua_pushstring(L, "osc_sim_state");
        lua_pushlightuserdata(L, &sim);
        lua_rawset(L, LUA_REGISTRYINDEX);
    }
    ~Fixture() { lua_close(L); }

    osc::u32 spawn(int army, osc::f32 x, osc::f32 y, osc::f32 z) {
        while (static_cast<int>(sim.army_count()) <= army) sim.add_army("ARMY", "a");
        auto unit = std::make_unique<osc::sim::Unit>();
        unit->add_command_cap("RULEUCC_Move");
        unit->add_command_cap("RULEUCC_Attack");
        unit->add_weapon(std::make_unique<osc::sim::Weapon>());
        unit->set_army(army);
        unit->set_motion_type("RULEUMT_Land");
        unit->add_category("COMMAND");
        unit->add_category("SELECTABLE");
        unit->add_category("VISIBLETORECON");
        unit->set_position({x, y, z});
        return sim.entity_registry().register_entity(std::move(unit));
    }

    /// About as large as a land factory: 5x5, with a mesh that begins below the ground.
    osc::sim::BoneData factory_mesh = [] {
        osc::sim::BoneData m;
        m.has_mesh_bounds = true;
        m.mesh_min = {-2.5f, -1.7f, -2.7f};
        m.mesh_max = {2.5f, 3.9f, 2.7f};
        return m;
    }();
    osc::u32 spawn_building(int army, osc::f32 x, osc::f32 y, osc::f32 z) {
        auto unit = std::make_unique<osc::sim::Unit>();
        unit->set_army(army);
        unit->set_position({x, y, z});
        unit->set_footprint_size(5.0f, 5.0f);
        unit->set_mesh_extents(5.0f, 4.5f, 5.45f);
        unit->set_bone_data(&factory_mesh);
        unit->add_category("SELECTABLE");
        return sim.entity_registry().register_entity(std::move(unit));
    }

    /// Light a circle for one army and let that army look.
    void light(osc::u32 army, osc::f32 x, osc::f32 z, osc::f32 radius) {
        for (int i = static_cast<int>(sim.army_count()); i < 2; ++i)
            sim.add_army("ARMY_" + std::to_string(i + 1), "a");
        sim.set_alliance(0, 1, osc::sim::Alliance::Enemy);
        sim.visibility_grid()->paint_circle(army, x, z, radius,
                                            osc::map::VisFlag::Vision);
        sim.tick_recon(army);
    }

    osc::ui::UIEvent press(int button, osc::f64 x, osc::f64 y, int mods = 0) {
        osc::ui::UIEvent ev;
        ev.type = osc::ui::UIEventType::BUTTON_PRESS;
        ev.key_code = button;
        ev.mouse_x = x;
        ev.mouse_y = y;
        ev.modifiers = mods;
        return ev;
    }
    osc::ui::UIEvent release(int button, osc::f64 x, osc::f64 y, int mods = 0) {
        osc::ui::UIEvent ev = press(button, x, y, mods);
        ev.type = osc::ui::UIEventType::BUTTON_RELEASE;
        return ev;
    }
};

} // namespace

TEST_CASE("WorldView click selects the unit under the cursor", "[worldview][input]") {
    Fixture f;
    f.ih.set_player_army(1);

    // On ground that is 18 high.
    auto id = f.spawn(1, 100.0f, 18.2f, 100.0f);

    // A click right on it.
    osc::f32 sx = 0, sy = 0;
    REQUIRE(f.wv.project(100.0f, 18.2f, 100.0f, sx, sy));

    osc::ui::UIDispatch dispatch;
    dispatch.handle_world_view_click(f.L, &f.wv, f.press(0, sx, sy));
    dispatch.handle_world_view_click(f.L, &f.wv, f.release(0, sx, sy));

    REQUIRE(f.ih.selected().count(id) == 1);
}

TEST_CASE("WorldView click selects across a large terrain-height offset", "[worldview][input]") {
    Fixture f;
    f.ih.set_player_army(1);

    // In a corner, on high ground.
    auto id = f.spawn(1, 214.5f, 18.2f, 230.5f);

    osc::f32 sx = 0, sy = 0;
    REQUIRE(f.wv.project(214.5f, 18.2f, 230.5f, sx, sy));

    osc::ui::UIDispatch dispatch;
    dispatch.handle_world_view_click(f.L, &f.wv, f.press(0, sx, sy));
    dispatch.handle_world_view_click(f.L, &f.wv, f.release(0, sx, sy));

    REQUIRE(f.ih.selected().count(id) == 1);
}

// An enemy can be selected if it is seen, but not ordered.
TEST_CASE("WorldView click selects an enemy unit under the cursor",
          "[worldview][input]") {
    Fixture f;
    f.ih.set_player_army(1);

    auto enemy = f.spawn(0, 100.0f, 0.0f, 100.0f);
    osc::f32 sx = 0, sy = 0;
    REQUIRE(f.wv.project(100.0f, 0.0f, 100.0f, sx, sy));

    osc::ui::UIDispatch dispatch;
    dispatch.handle_world_view_click(f.L, &f.wv, f.press(0, sx, sy));
    dispatch.handle_world_view_click(f.L, &f.wv, f.release(0, sx, sy));

    REQUIRE(f.ih.selected().count(enemy) == 1);
}

// Retail's rectangle keeps only the player's own (exe 0x00869a00); a single click may look at
// an enemy.
TEST_CASE("WorldView drag select leaves enemy units in the box alone",
          "[worldview][input]") {
    Fixture f;
    f.ih.set_player_army(1);

    auto own = f.spawn(1, 100.0f, 0.0f, 100.0f);
    f.spawn(0, 140.0f, 0.0f, 140.0f); // an enemy

    osc::f32 x1 = 0, y1 = 0, x2 = 0, y2 = 0;
    REQUIRE(f.wv.project(100.0f, 0.0f, 100.0f, x1, y1));
    REQUIRE(f.wv.project(140.0f, 0.0f, 140.0f, x2, y2));

    osc::ui::UIDispatch dispatch;
    dispatch.handle_world_view_click(f.L, &f.wv,
        f.press(0, std::min(x1, x2) - 20, std::min(y1, y2) - 20));
    dispatch.handle_world_view_click(f.L, &f.wv,
        f.release(0, std::max(x1, x2) + 20, std::max(y1, y2) + 20));

    CHECK(f.ih.selected() == std::set<osc::u32>{own});
}

// An order goes to one's own only, also when an enemy is selected with them.
TEST_CASE("WorldView right-click refuses orders to a selected enemy",
          "[worldview][input]") {
    Fixture f;
    f.ih.set_player_army(0); // == sim focus_army (default 0)

    auto own = f.spawn(0, 120.0f, 0.0f, 120.0f);
    auto enemy = f.spawn(1, 136.0f, 0.0f, 136.0f);
    f.ih.set_selected({own, enemy});

    osc::ui::UIDispatch dispatch;
    dispatch.handle_world_view_click(f.L, &f.wv, f.press(1, 1600, 900));
    dispatch.handle_world_view_click(f.L, &f.wv, f.release(1, 1600, 900));

    auto* own_unit = static_cast<osc::sim::Unit*>(
        f.sim.entity_registry().find(own));
    auto* enemy_unit = static_cast<osc::sim::Unit*>(
        f.sim.entity_registry().find(enemy));
    REQUIRE(own_unit != nullptr);
    REQUIRE(enemy_unit != nullptr);
    CHECK(own_unit->command_queue().size() == 1);   // own unit obeys
    CHECK(enemy_unit->command_queue().empty());     // enemy refuses
}

// In the fog it can only be selected when it is detected.
TEST_CASE("WorldView click: fog-on enemy needs intel to be selectable",
          "[worldview][input]") {
    Fixture f;
    f.ih.set_player_army(1);

    osc::map::Heightmap hm(256, 256, 0.1f,
                           std::vector<osc::u16>(257 * 257, 0));
    f.sim.set_terrain(
        std::make_unique<osc::map::Terrain>(std::move(hm), 0.0f, false));
    f.sim.build_visibility_grid();
    REQUIRE(f.sim.visibility_grid() != nullptr);
    f.sim.set_fog_presentation_enabled(true);

    auto enemy = f.spawn(0, 100.0f, 0.0f, 100.0f);
    osc::f32 sx = 0, sy = 0;
    REQUIRE(f.wv.project(100.0f, 0.0f, 100.0f, sx, sy));

    osc::ui::UIDispatch dispatch;
    dispatch.handle_world_view_click(f.L, &f.wv, f.press(0, sx, sy));
    dispatch.handle_world_view_click(f.L, &f.wv, f.release(0, sx, sy));
    CHECK(f.ih.selected().empty()); // never seen -> not selectable

    f.light(1, 100.0f, 100.0f, 24.0f);
    dispatch.handle_world_view_click(f.L, &f.wv, f.press(0, sx, sy));
    dispatch.handle_world_view_click(f.L, &f.wv, f.release(0, sx, sy));
    CHECK(f.ih.selected().count(enemy) == 1); // under intel -> selectable
}

TEST_CASE("WorldView drag select catches units in the screen rect", "[worldview][input]") {
    Fixture f;
    f.ih.set_player_army(0);

    auto id1 = f.spawn(0, 100.0f, 0.0f, 100.0f);
    auto id2 = f.spawn(0, 140.0f, 0.0f, 140.0f);
    auto id3 = f.spawn(0, 200.0f, 0.0f, 200.0f); // far away

    osc::f32 x1 = 0, y1 = 0, x2 = 0, y2 = 0;
    REQUIRE(f.wv.project(100.0f, 0.0f, 100.0f, x1, y1));
    REQUIRE(f.wv.project(140.0f, 0.0f, 140.0f, x2, y2));

    osc::ui::UIDispatch dispatch;
    dispatch.handle_world_view_click(f.L, &f.wv,
        f.press(0, std::min(x1, x2) - 20, std::min(y1, y2) - 20));
    dispatch.handle_world_view_click(f.L, &f.wv,
        f.release(0, std::max(x1, x2) + 20, std::max(y1, y2) + 20));

    CHECK(f.ih.selected().count(id1) == 1);
    CHECK(f.ih.selected().count(id2) == 1);
    CHECK(f.ih.selected().count(id3) == 0);
}

TEST_CASE("WorldView right-click issues a move to the refined world position", "[worldview][input]") {
    Fixture f;
    f.ih.set_player_army(0);

    auto id = f.spawn(0, 128.0f, 0.0f, 128.0f);
    f.ih.set_selected({id});

    // In the middle of the screen it is about where the camera looks.
    osc::ui::UIDispatch dispatch;
    dispatch.handle_world_view_click(f.L, &f.wv, f.press(1, 1600, 900));
    dispatch.handle_world_view_click(f.L, &f.wv, f.release(1, 1600, 900));

    // The unit has the order.
    auto* e = f.sim.entity_registry().find(id);
    REQUIRE(e != nullptr);
    auto* unit = static_cast<osc::sim::Unit*>(e);
    CHECK(!unit->command_queue().empty());
}

// -- Which control is hit --
// Of two at the same depth the smaller one wins only among children of one parent. Otherwise it
// goes from front to back.

#include "lua/lua_state.hpp"
#include "lua/moho_bindings.hpp"
#include "lua/sim_bindings.hpp"
#include "ui/ui_control.hpp"

TEST_CASE("hit_test: cross-parent tie keeps front-to-back order (WorldView wins)",
          "[ui][hit_test]") {
    osc::lua::LuaState state;
    osc::sim::SimState sim(state.raw(), nullptr);
    osc::ui::UIControlRegistry registry;
    osc::lua::register_moho_bindings(state, sim);
    osc::lua::register_ui_bindings(state, registry);
    lua_State* L = state.raw();

    // A small one made first and a large one made later, each with a parent of its own.
    auto r = state.do_string(R"(
        small_parent = {}
        InternalCreateGroup(small_parent, GetFrame(0))
        small = {}
        InternalCreateGroup(small, small_parent)
        small.Left = 100 small.Top = 100
        small.Right = 110 small.Bottom = 110

        big_parent = {}
        InternalCreateGroup(big_parent, GetFrame(0))
        big = {}
        InternalCreateGroup(big, big_parent)
        big.Left = 0 big.Top = 0
        big.Right = 1600 big.Bottom = 900

        -- both at the same depth
        small.Depth = 50
        big.Depth = 50
        return true
    )");
    if (!r.ok()) { UNSCOPED_INFO(r.error().message); }
    REQUIRE(r.ok());

    osc::ui::UIControl* small = nullptr;
    osc::ui::UIControl* big = nullptr;
    for (auto& p : registry.all()) {
        if (p->lua_table_ref() >= 0) {
            lua_rawgeti(L, LUA_REGISTRYINDEX, p->lua_table_ref());
            // By their width: 10 and 1600.
            auto read_num = [&](const char* field) -> osc::f32 {
                lua_pushstring(L, field);
                lua_rawget(L, -2);
                osc::f32 v = 0;
                if (lua_isnumber(L, -1))
                    v = static_cast<osc::f32>(lua_tonumber(L, -1));
                lua_pop(L, 1);
                return v;
            };
            osc::f32 left = read_num("Left"), right = read_num("Right");
            if (right - left == 10.0f) small = p.get();
            if (right - left == 1600.0f) big = p.get();
            lua_pop(L, 1);
        }
    }
    REQUIRE(small != nullptr);
    REQUIRE(big != nullptr);

    osc::ui::UIDispatch dispatch;
    osc::ui::UIControl* root = nullptr;
    lua_pushstring(L, "__osc_root_frame");
    lua_rawget(L, LUA_REGISTRYINDEX);
    lua_pushstring(L, "_c_object");
    lua_rawget(L, -2);
    root = static_cast<osc::ui::UIControl*>(lua_touserdata(L, -1));
    lua_pop(L, 2);
    REQUIRE(root != nullptr);

    auto* hit = dispatch.hit_test(L, root, 105.0, 105.0);
    CHECK(hit == big);
}

TEST_CASE("hit_test: same-parent equal-depth tie goes to the EARLIEST-created "
          "(BitmapCombo dropdown rows)",
          "[ui][hit_test]") {
    osc::lua::LuaState state;
    osc::sim::SimState sim(state.raw(), nullptr);
    osc::ui::UIControlRegistry registry;
    osc::lua::register_moho_bindings(state, sim);
    osc::lua::register_ui_bindings(state, registry);
    lua_State* L = state.raw();

    // Of two children of one parent at the same depth the first one wins. BitmapCombo needs it,
    // which makes its rows before the frame around them.
    auto r = state.do_string(R"(
        parent = {}
        InternalCreateGroup(parent, GetFrame(0))
        bg = {}
        InternalCreateGroup(bg, parent)
        bg.Left = 90 bg.Top = 90
        bg.Right = 200 bg.Bottom = 200
        swatch = {}
        InternalCreateGroup(swatch, parent)
        swatch.Left = 100 swatch.Top = 100
        swatch.Right = 120 swatch.Bottom = 120
        swatch.Depth = 50
        bg.Depth = 50
        return true
    )");
    if (!r.ok()) { UNSCOPED_INFO(r.error().message); }
    REQUIRE(r.ok());

    osc::ui::UIControl* swatch = nullptr;
    osc::ui::UIControl* bg_ctrl = nullptr;
    osc::ui::UIControl* root = nullptr;
    for (auto& p : registry.all()) {
        if (p->lua_table_ref() >= 0) {
            lua_rawgeti(L, LUA_REGISTRYINDEX, p->lua_table_ref());
            lua_pushstring(L, "Left"); lua_rawget(L, -2);
            osc::f32 left = 0;
            if (lua_isnumber(L, -1))
                left = static_cast<osc::f32>(lua_tonumber(L, -1));
            lua_pop(L, 1);
            if (left == 100.0f) swatch = p.get();
            if (left == 90.0f) bg_ctrl = p.get();
            lua_pop(L, 1);
        }
    }
    lua_pushstring(L, "__osc_root_frame");
    lua_rawget(L, LUA_REGISTRYINDEX);
    lua_pushstring(L, "_c_object");
    lua_rawget(L, -2);
    root = static_cast<osc::ui::UIControl*>(lua_touserdata(L, -1));
    lua_pop(L, 2);
    REQUIRE(swatch != nullptr);
    REQUIRE(bg_ctrl != nullptr);
    REQUIRE(root != nullptr);

    osc::ui::UIDispatch dispatch;
    auto* hit = dispatch.hit_test(L, root, 105.0, 105.0);
    CHECK(hit == bg_ctrl);   // earliest-created sibling, not the swatch
}

// -- Only one way into the world --
// A click on a minimap goes to the minimap and not to the world below it.

#include <GLFW/glfw3.h>

TEST_CASE("WorldView: a minimap view declines world input", "[worldview][input]") {
    Fixture f;
    f.ih.set_player_army(1);
    f.wv.set_minimap(true);

    auto id = f.spawn(1, 100.0f, 18.2f, 100.0f);
    osc::f32 sx = 0, sy = 0;
    REQUIRE(f.wv.project(100.0f, 18.2f, 100.0f, sx, sy));

    osc::ui::UIDispatch dispatch;
    CHECK(!dispatch.handle_world_view_click(f.L, &f.wv, f.press(0, sx, sy)));
    CHECK(!dispatch.handle_world_view_click(f.L, &f.wv, f.release(0, sx, sy)));
    CHECK(f.ih.selected().empty());

    // Nor does a right click there give an order in the world.
    f.ih.set_selected({id});
    CHECK(!dispatch.handle_world_view_click(f.L, &f.wv, f.press(1, sx, sy)));
    auto* e = f.sim.entity_registry().find(id);
    REQUIRE(e != nullptr);
    CHECK(static_cast<osc::sim::Unit*>(e)->command_queue().empty());
}

TEST_CASE("WorldView right-click issues exactly ONE command", "[worldview][input]") {
    Fixture f;
    f.ih.set_player_army(0);

    auto id = f.spawn(0, 128.0f, 0.0f, 128.0f);
    f.ih.set_selected({id});

    osc::ui::UIDispatch dispatch;
    dispatch.handle_world_view_click(f.L, &f.wv, f.press(1, 1600, 900));
    dispatch.handle_world_view_click(f.L, &f.wv, f.release(1, 1600, 900));

    auto* e = f.sim.entity_registry().find(id);
    REQUIRE(e != nullptr);
    auto* unit = static_cast<osc::sim::Unit*>(e);
    REQUIRE(unit->command_queue().size() == 1);
}

// -- On a screen with two pixels a point --
// Clicks and the layout count in points, and so does the view.
TEST_CASE("WorldView click round-trips in logical (2x Retina) space",
          "[worldview][input]") {
    Fixture f;
    f.wv.set_viewport(1600, 900); // logical points for a 3200x1800 framebuffer
    f.ih.set_player_army(1);

    auto id = f.spawn(1, 128.0f, 18.2f, 128.0f);

    osc::f32 sx = 0, sy = 0;
    REQUIRE(f.wv.project(128.0f, 18.2f, 128.0f, sx, sy));
    // Within the points and not at twice that.
    CHECK(sx >= 0.0f);
    CHECK(sx <= 1600.0f);
    CHECK(sy >= 0.0f);
    CHECK(sy <= 900.0f);

    osc::ui::UIDispatch dispatch;
    dispatch.handle_world_view_click(f.L, &f.wv, f.press(0, sx, sy));
    dispatch.handle_world_view_click(f.L, &f.wv, f.release(0, sx, sy));
    REQUIRE(f.ih.selected().count(id) == 1);
}

// -- Who gets a click --
// The topmost control, and then its parents one by one until one of them uses it. What only
// decorates is not hit at all (DisableHitTest).
TEST_CASE("dispatch: world press — retail bubbling with hit-disabled overlay",
          "[worldview][input]") {
    osc::lua::LuaState state;
    osc::sim::SimState sim(state.raw(), nullptr);
    osc::ui::UIControlRegistry registry;
    osc::lua::register_moho_bindings(state, sim);
    osc::lua::register_ui_bindings(state, registry);
    lua_State* L = state.raw();

    osc::renderer::InputHandler ih;
    osc::renderer::Camera cam;
    cam.set_target(128.0f, 128.0f);
    cam.set_distance(300.0f);
    cam.set_yaw(0.0f);
    cam.set_pitch(0.9f);
    ih.set_player_army(1);

    // As the program hands them over.
    lua_pushstring(L, "__osc_input_handler");
    lua_pushlightuserdata(L, &ih);
    lua_rawset(L, LUA_REGISTRYINDEX);
    lua_pushstring(L, "osc_sim_state");
    lua_pushlightuserdata(L, &sim);
    lua_rawset(L, LUA_REGISTRYINDEX);

    // A parent that uses every click, in it the view, and in front of that a decoration.
    auto r = state.do_string(R"(
        container = {}
        InternalCreateGroup(container, GetFrame(0))
        container.Left = 0 container.Top = 0
        container.Right = 1600 container.Bottom = 900
        container.Depth = 10
        rawset(container, 'HandleEvent', function(self, event) return true end)

        wv = {}
        moho.UIWorldView.__init(wv, container, 'WorldCamera', 1, false)
        wv.Left = 0 wv.Top = 0
        wv.Right = 1600 wv.Bottom = 900
        wv.Depth = 20

        leaf = {}
        InternalCreateGroup(leaf, container)
        leaf.Left = 0 leaf.Top = 0
        leaf.Right = 1600 leaf.Bottom = 900
        leaf.Depth = 30
        return true
    )");
    if (!r.ok()) { UNSCOPED_INFO(r.error().message); }
    REQUIRE(r.ok());

    // With a camera and a size.
    osc::ui::WorldView* wv_ctrl = nullptr;
    for (auto& p : registry.all()) {
        if (auto* w = dynamic_cast<osc::ui::WorldView*>(p.get())) {
            if (!w->is_minimap()) { wv_ctrl = w; break; }
        }
    }
    REQUIRE(wv_ctrl != nullptr);
    wv_ctrl->register_camera("WorldCamera", &cam);
    wv_ctrl->set_viewport(1600, 900);

    // A commander on the ground, and where it is on the screen.
    auto unit = std::make_unique<osc::sim::Unit>();
    unit->set_army(1);
    unit->add_category("COMMAND");
    unit->add_category("SELECTABLE");
    unit->set_position({128.0f, 18.2f, 128.0f});
    auto id = sim.entity_registry().register_entity(std::move(unit));

    osc::f32 sx = 0, sy = 0;
    REQUIRE(wv_ctrl->project(128.0f, 18.2f, 128.0f, sx, sy));

    // If the decoration is hit the parent uses the click, and nothing is selected.
    {
        osc::ui::UIDispatch dispatch;
        dispatch.on_cursor_pos(sx, sy);
        dispatch.on_mouse_button(GLFW_MOUSE_BUTTON_LEFT, GLFW_PRESS, 0);
        dispatch.dispatch_events(L, registry);
        dispatch.on_cursor_pos(sx, sy);
        dispatch.on_mouse_button(GLFW_MOUSE_BUTTON_LEFT, GLFW_RELEASE, 0);
        dispatch.dispatch_events(L, registry);
        CHECK(ih.selected().count(id) == 0);
    }

    // If it is not hit the view gets the click.
    {
        auto r2 = state.do_string(
            "moho.control_methods.DisableHitTest(leaf) return true");
        REQUIRE(r2.ok());
        osc::ui::UIDispatch dispatch;
        dispatch.on_cursor_pos(sx, sy);
        dispatch.on_mouse_button(GLFW_MOUSE_BUTTON_LEFT, GLFW_PRESS, 0);
        dispatch.dispatch_events(L, registry);
        dispatch.on_cursor_pos(sx, sy);
        dispatch.on_mouse_button(GLFW_MOUSE_BUTTON_LEFT, GLFW_RELEASE, 0);
        dispatch.dispatch_events(L, registry);
        CHECK(ih.selected().count(id) == 1);
    }
}

TEST_CASE("DisableHitTest(true) takes everything below the control along",
          "[worldview][input]") {
    // As minimap.lua does it, or the picture behind the window would be in the way.
    osc::lua::LuaState state;
    osc::sim::SimState sim(state.raw(), nullptr);
    osc::ui::UIControlRegistry registry;
    osc::lua::register_moho_bindings(state, sim);
    osc::lua::register_ui_bindings(state, registry);
    const auto r = state.do_string(R"(
        local m = moho.control_methods
        local function make(parent)
            local c = {}
            InternalCreateGroup(c, parent)
            return c
        end
        local top = make(GetFrame(0))
        local child = make(top)
        local grandchild = make(child)
        local beside = make(GetFrame(0))
        local function off()
            local out = ''
            for _, c in {top, child, grandchild, beside} do
                out = out .. (m.IsHitTestDisabled(c) and '1' or '0')
            end
            return out
        end
        m.DisableHitTest(top)
        plain = off()
        m.DisableHitTest(top, true)
        all = off()
        m.EnableHitTest(top)
        self_on = off()
        m.EnableHitTest(top, true)
        all_on = off()
    )");
    INFO((r.ok() ? "" : r.error().message));
    REQUIRE(r.ok());
    const auto text = [&](const char* name) {
        lua_getglobal(state.raw(), name);
        std::string out = lua_tostring(state.raw(), -1);
        lua_pop(state.raw(), 1);
        return out;
    };
    CHECK(text("plain") == "1000");
    CHECK(text("all") == "1110");
    CHECK(text("self_on") == "0110");
    CHECK(text("all_on") == "0000");
}

// -- A building --
// A click anywhere on it selects it. The rule itself is tested in test_mouse_pick.cpp.

TEST_CASE("WorldView: clicking a building's upper body selects it",
          "[worldview][input]") {
    Fixture f;
    f.ih.set_player_army(1);
    // So near that the building is much larger than the tolerance.
    f.cam.set_distance(60.0f);
    auto id = f.spawn_building(1, 128.0f, 0.0f, 128.0f);

    osc::f32 base_sx = 0, base_sy = 0;
    REQUIRE(f.wv.project(128.0f, 0.0f, 128.0f, base_sx, base_sy));

    // Near its top.
    osc::f32 top_sx = 0, top_sy = 0;
    REQUIRE(f.wv.project(128.0f, 4.3f, 128.0f, top_sx, top_sy));

    // Far from its foot, or it would be hit in any case.
    osc::f32 ddx = top_sx - base_sx, ddy = top_sy - base_sy;
    REQUIRE(std::sqrt(ddx * ddx + ddy * ddy) > 28.0f);

    osc::ui::UIDispatch dispatch;
    CHECK(dispatch.handle_world_view_click(f.L, &f.wv, f.press(0, top_sx, top_sy)));
    CHECK(dispatch.handle_world_view_click(f.L, &f.wv, f.release(0, top_sx, top_sy)));
    REQUIRE(f.ih.selected().size() == 1);
    CHECK(f.ih.selected().count(id) == 1);
}

TEST_CASE("WorldView: clicking a building's near edge selects it",
          "[worldview][input]") {
    Fixture f;
    f.ih.set_player_army(1);
    f.cam.set_distance(60.0f);
    auto id = f.spawn_building(1, 128.0f, 0.0f, 128.0f);

    // A corner of the footprint, on the ground.
    osc::f32 sx = 0, sy = 0;
    REQUIRE(f.wv.project(130.4f, 0.0f, 130.4f, sx, sy));

    osc::ui::UIDispatch dispatch;
    CHECK(dispatch.handle_world_view_click(f.L, &f.wv, f.press(0, sx, sy)));
    CHECK(dispatch.handle_world_view_click(f.L, &f.wv, f.release(0, sx, sy)));
    REQUIRE(f.ih.selected().size() == 1);
    CHECK(f.ih.selected().count(id) == 1);
}

// -- A rectangle --
// Dragging is not a click.

TEST_CASE("WorldView: a drag selects every unit inside the box",
          "[worldview][input]") {
    Fixture f;
    f.ih.set_player_army(1);
    auto a = f.spawn(1, 118.0f, 0.0f, 118.0f);
    auto b = f.spawn(1, 138.0f, 0.0f, 138.0f);
    auto outside = f.spawn(1, 300.0f, 0.0f, 300.0f);

    osc::f32 ax = 0, ay = 0, bx = 0, by = 0;
    REQUIRE(f.wv.project(118.0f, 0.0f, 118.0f, ax, ay));
    REQUIRE(f.wv.project(138.0f, 0.0f, 138.0f, bx, by));

    // Both are well inside.
    osc::f64 x0 = std::min(ax, bx) - 40, y0 = std::min(ay, by) - 40;
    osc::f64 x1 = std::max(ax, bx) + 40, y1 = std::max(ay, by) + 40;

    osc::ui::UIDispatch dispatch;
    CHECK(dispatch.handle_world_view_click(f.L, &f.wv, f.press(0, x0, y0)));
    CHECK(dispatch.handle_world_view_click(f.L, &f.wv, f.release(0, x1, y1)));

    CHECK(f.ih.selected().count(a) == 1);
    CHECK(f.ih.selected().count(b) == 1);
    CHECK(f.ih.selected().count(outside) == 0);
}

TEST_CASE("WorldView: a press and release in the same spot is a click, not a drag",
          "[worldview][input]") {
    Fixture f;
    f.ih.set_player_army(1);
    auto id = f.spawn(1, 128.0f, 0.0f, 128.0f);
    osc::f32 sx = 0, sy = 0;
    REQUIRE(f.wv.project(128.0f, 0.0f, 128.0f, sx, sy));

    osc::ui::UIDispatch dispatch;
    // A few pixels are still a click.
    CHECK(dispatch.handle_world_view_click(f.L, &f.wv, f.press(0, sx, sy)));
    CHECK(dispatch.handle_world_view_click(f.L, &f.wv,
                                           f.release(0, sx + 2, sy + 2)));
    REQUIRE(f.ih.selected().size() == 1);
    CHECK(f.ih.selected().count(id) == 1);
}

// -- The wheel --
// One step of the wheel is one step of the zoom. There are two ways it can come, by the window
// and by the scripts, and only one may count.

#include <cmath>

using osc::f32;

TEST_CASE("WorldView wheel: base behaviour zooms exactly once per notch",
          "[worldview]") {
    Fixture f;
    const f32 t0 = f.cam.target_distance();

    // Up is closer.
    osc::ui::UIEvent wheel;
    wheel.type = osc::ui::UIEventType::MOUSE_WHEEL;
    wheel.mouse_x = 1600;
    wheel.mouse_y = 900;
    wheel.wheel_delta = 1.0;
    osc::ui::UIDispatch dispatch;
    CHECK(dispatch.handle_world_view_click(f.L, &f.wv, wheel));

    // Exactly one step.
    const f32 one_step = t0 * std::pow(2.0f, -osc::renderer::Camera::CAM_ZOOM_AMOUNT);
    CHECK(f.cam.target_distance() == Approx(one_step).margin(0.01f));

    // And one more.
    CHECK(dispatch.handle_world_view_click(f.L, &f.wv, wheel));
    const f32 two_steps = one_step * std::pow(2.0f, -osc::renderer::Camera::CAM_ZOOM_AMOUNT);
    CHECK(f.cam.target_distance() == Approx(two_steps).margin(0.01f));
}

TEST_CASE("WorldView wheel: the gate can tell one delivery from two",
          "[worldview]") {
    // Two would be something else.
    Fixture f1, f2;
    const f32 t0 = f1.cam.target_distance();

    // One,
    f1.wv.zoom_scale(1600, 900, 120.0f, 120.0f);
    // and two.
    f2.wv.zoom_scale(1600, 900, 120.0f, 120.0f);
    f2.wv.zoom_scale(1600, 900, 120.0f, 120.0f);

    const f32 one = t0 * std::pow(2.0f, -osc::renderer::Camera::CAM_ZOOM_AMOUNT);
    const f32 two = t0 * std::pow(2.0f, -2.0f * osc::renderer::Camera::CAM_ZOOM_AMOUNT);

    CHECK(f1.cam.target_distance() == Approx(one).margin(0.01f));
    CHECK(f2.cam.target_distance() == Approx(two).margin(0.01f));
    CHECK(one != Approx(two).epsilon(0.05));
}

TEST_CASE("WorldView wheel: minimap view does not zoom",
          "[worldview]") {
    Fixture f;
    f.wv.set_minimap(true);
    const f32 t0 = f.cam.target_distance();

    osc::ui::UIEvent wheel;
    wheel.type = osc::ui::UIEventType::MOUSE_WHEEL;
    wheel.mouse_x = 100;
    wheel.mouse_y = 100;
    wheel.wheel_delta = 1.0;
    osc::ui::UIDispatch dispatch;
    CHECK(!dispatch.handle_world_view_click(f.L, &f.wv, wheel));
    CHECK(f.cam.target_distance() == Approx(t0));
}

// -- What an order is at --
// Many right clicks: at an enemy that nobody sees there must be no attack, and beside one that
// is seen neither. The numbers are logged.
namespace {

/// What the unit was ordered.
struct ClickOutcome {
    osc::sim::CommandType type = osc::sim::CommandType::Move;
    osc::u32 target_id = 0;
};

ClickOutcome right_click_outcome(Fixture& f, osc::u32 selected_id,
                                 osc::f64 sx, osc::f64 sy) {
    auto* unit = static_cast<osc::sim::Unit*>(
        f.sim.entity_registry().find(selected_id));
    REQUIRE(unit != nullptr);
    unit->clear_commands();
    osc::ui::UIDispatch dispatch;
    dispatch.handle_world_view_click(f.L, &f.wv, f.press(1, sx, sy));
    dispatch.handle_world_view_click(f.L, &f.wv, f.release(1, sx, sy));
    ClickOutcome out;
    if (!unit->command_queue().empty()) {
        out.type = unit->command_queue().back().type;
        out.target_id = unit->command_queue().back().target_id;
    }
    return out;
}

/// Flat ground, and a grid of what is seen.
void give_flat_world(Fixture& f) {
    osc::map::Heightmap hm(256, 256, 0.1f,
                           std::vector<osc::u16>(257 * 257, 0));
    f.sim.set_terrain(
        std::make_unique<osc::map::Terrain>(std::move(hm), 0.0f, false));
    f.sim.build_visibility_grid();
    REQUIRE(f.sim.visibility_grid() != nullptr);
}

} // namespace

// The scripts send a marker, or the signal to a mission's group, when the mode ends and that is no
// cancelling (multifunction.lua, objectives2.lua).
TEST_CASE("The left button puts a ping, and the right one takes the mode back", "[worldview][input][ping]") {
    Fixture f;
    f.ih.set_player_army(0);
    const auto own = f.spawn(0, 100.0f, 0.0f, 100.0f);
    f.ih.set_selected({own});
    REQUIRE(lua_dostring(f.L, "mode, ended = 'ping', ''\n"
                              "__modules = { ['/lua/ui/game/commandmode.lua'] = {\n"
                              "    GetCommandMode = function() return { mode, mode and { pingtype = 'move' } } end,\n"
                              "    EndCommandMode = function(cancel)\n"
                              "        mode, ended = false, ended .. (cancel and 'taken back ' or 'put ')\n"
                              "    end } }") == 0);
    const auto ended = [&] {
        lua_getglobal(f.L, "ended");
        const std::string how = lua_tostring(f.L, -1);
        lua_pop(f.L, 1);
        return how;
    };
    osc::f32 sx = 0, sy = 0;
    REQUIRE(f.wv.project(120.0f, 0.0f, 120.0f, sx, sy));
    osc::ui::UIDispatch dispatch;
    SECTION("left") {
        dispatch.handle_world_view_click(f.L, &f.wv, f.press(0, sx, sy));
        CHECK(ended() == "put ");
        dispatch.handle_world_view_click(f.L, &f.wv, f.release(0, sx, sy));
        CHECK(ended() == "put ");
    }
    SECTION("right") {
        dispatch.handle_world_view_click(f.L, &f.wv, f.press(1, sx, sy));
        CHECK(ended() == "taken back ");
    }
    // It is no order, and the selection stays.
    CHECK(static_cast<osc::sim::Unit*>(f.sim.entity_registry().find(own))->command_queue().empty());
    CHECK(f.ih.selected().count(own) == 1);
}

TEST_CASE("FOW arm: right-clicking into unseen territory must not "
          "acquire a target", "[worldview][input]") {
    Fixture f;
    f.ih.set_player_army(0);
    give_flat_world(f);
    f.sim.set_fog_presentation_enabled(true);

    auto own = f.spawn(0, 20.0f, 0.0f, 20.0f);
    f.ih.set_selected({own});

    // Those that hit the map, with an enemy just there. All others are counted apart.
    int population = 0, leaked = 0, unprojectable = 0;
    for (int i = 0; i < 240; ++i) {
        // All over the view.
        const osc::f64 sx = 400.0 + (i % 20) * 120.0;
        const osc::f64 sy = 300.0 + (i / 20) * 100.0;
        osc::f32 wx = 0, wy = 0, wz = 0;
        if (!f.wv.get_mouse_world_pos(static_cast<osc::f32>(sx),
                                      static_cast<osc::f32>(sy), wx, wy, wz)) {
            ++unprojectable;
            continue;
        }
        auto enemy = f.spawn(1, wx, wy, wz);
        // Nobody has ever seen this place.
        REQUIRE_FALSE(f.sim.has_any_intel(f.sim.entity_registry().find(enemy), 0));
        ++population;
        auto out = right_click_outcome(f, own, sx, sy);
        if (out.type == osc::sim::CommandType::Attack || out.target_id != 0)
            ++leaked;
        f.sim.entity_registry().unregister_entity(enemy);
    }
    WARN("[fog] population=" << population
         << " unprojectable=" << unprojectable
         << " leaked=" << leaked);
    REQUIRE(population >= 200);   // the denominator must not be empty
    CHECK(leaked == 0);
}

TEST_CASE("SNAP arm: right-clicking clear of a visible enemy must not "
          "acquire it", "[worldview][input]") {
    // By pixels, because that is what a player sees, and from three heights.
    const osc::f32 distances[] = {50.0f, 150.0f, 300.0f};
    int total_population = 0, total_snapped = 0;
    for (osc::f32 dist : distances) {
        Fixture f;
        f.ih.set_player_army(0);
        give_flat_world(f);
        f.sim.set_fog_presentation_enabled(true);
        f.cam.set_distance(dist);
        f.cam.set_pitch(0.9f);

        auto own = f.spawn(0, 20.0f, 0.0f, 20.0f);
        f.ih.set_selected({own});

        // A tank in sight, right where the camera looks.
        auto enemy = f.spawn(1, 128.0f, 0.0f, 128.0f);
        auto* eu = static_cast<osc::sim::Unit*>(
            f.sim.entity_registry().find(enemy));
        eu->set_footprint_size(1.0f, 1.0f);
        eu->set_mesh_extents(1.0f, 1.0f, 1.0f);
        f.light(0, 128.0f, 128.0f, 64.0f);
        REQUIRE(f.sim.has_any_intel(f.sim.entity_registry().find(enemy), 0));

        osc::f32 ex = 0, ey = 0;
        REQUIRE(f.wv.project(128.0f, 0.0f, 128.0f, ex, ey));

        // On it, it is an attack.
        CHECK(right_click_outcome(f, own, ex, ey).target_id == enemy);

        // How large it is on the screen. The clicks begin outside of that and of the tolerance.
        osc::f32 bx0 = 1e9f, bx1 = -1e9f, by0 = 1e9f, by1 = -1e9f;
        for (int c = 0; c < 8; ++c) {
            osc::f32 psx = 0, psy = 0;
            REQUIRE(f.wv.project(128.0f + ((c & 1) ? 0.5f : -0.5f),
                                 0.0f + ((c & 2) ? 1.0f : 0.0f),
                                 128.0f + ((c & 4) ? 0.5f : -0.5f), psx, psy));
            bx0 = std::min(bx0, psx); bx1 = std::max(bx1, psx);
            by0 = std::min(by0, psy); by1 = std::max(by1, psy);
        }
        const osc::f32 half_box_px = std::max(
            std::max(bx1 - ex, ex - bx0), std::max(by1 - ey, ey - by0));
        const osc::f32 clear_px = half_box_px +
                                  osc::ui::UI_SELECT_TOLERANCE_DEFAULT + 8.0f;

        // In eight directions, up to 400 pixels away.
        int population = 0, snapped = 0;
        osc::f32 reach_px = 0.0f;
        for (int a = 0; a < 8; ++a) {
            const osc::f32 ang = static_cast<osc::f32>(a) * (6.2831853f / 8.0f);
            for (osc::f32 rad = clear_px; rad <= 400.0f; rad += 8.0f) {
                const osc::f64 sx = ex + std::cos(ang) * rad;
                const osc::f64 sy = ey + std::sin(ang) * rad;
                if (sx < 0 || sy < 0 || sx > 3200 || sy > 1800) continue;
                osc::f32 wx = 0, wy = 0, wz = 0;
                if (!f.wv.get_mouse_world_pos(static_cast<osc::f32>(sx),
                                              static_cast<osc::f32>(sy),
                                              wx, wy, wz))
                    continue;
                ++population;
                if (right_click_outcome(f, own, sx, sy).target_id == enemy) {
                    ++snapped;
                    reach_px = std::max(reach_px, rad);
                }
            }
        }
        WARN("[snap] cam_dist=" << dist
             << " half_box_px=" << half_box_px
             << " clear_px=" << clear_px
             << " population=" << population
             << " snapped=" << snapped
             << " reach_px=" << reach_px);
        CHECK(population >= 100);
        total_population += population;
        total_snapped += snapped;
    }
    WARN("[snap, all] population=" << total_population
         << " snapped=" << total_snapped);
    CHECK(total_snapped == 0);
}

// -- The cursor for orders --
// worldview.lua takes it from GetRightMouseButtonOrder(). The click goes by the same function,
// so that both always agree.

TEST_CASE("order cursor: the RMB order names what is under the cursor",
          "[worldview][input]") {
    Fixture f;
    f.ih.set_player_army(0);
    give_flat_world(f);
    f.sim.set_fog_presentation_enabled(true);

    auto own = f.spawn(0, 20.0f, 0.0f, 20.0f);
    const std::vector<osc::u32> sel{own};
    const osc::f32 tol = osc::ui::UI_SELECT_TOLERANCE_DEFAULT;

    auto enemy = f.spawn(1, 128.0f, 0.0f, 128.0f);
    f.light(0, 128.0f, 128.0f, 64.0f);
    osc::f32 ex = 0, ey = 0;
    REQUIRE(f.wv.project(128.0f, 0.0f, 128.0f, ex, ey));

    SECTION("a visible enemy under the cursor is RULEUCC_Attack") {
        auto o = osc::ui::resolve_right_mouse_order(f.sim, f.wv, 0, sel,
                                                    ex, ey, tol);
        CHECK(o.name == "RULEUCC_Attack");
        CHECK(o.target_id == enemy);
    }
    SECTION("bare ground is a move") {
        auto o = osc::ui::resolve_right_mouse_order(f.sim, f.wv, 0, sel,
                                                    ex + 300.0f, ey, tol);
        CHECK(o.name == "RULEUCC_Move");
        CHECK(o.target_id == 0);
    }
    SECTION("an empty selection names no order") {
        auto o = osc::ui::resolve_right_mouse_order(f.sim, f.wv, 0, {},
                                                    ex, ey, tol);
        CHECK(o.name.empty());
    }
}

TEST_CASE("order cursor: a reclaimable is RULEUCC_Reclaim only for a "
          "selection that can reclaim", "[worldview][input]") {
    Fixture f;
    f.ih.set_player_army(0);
    give_flat_world(f);
    f.sim.set_fog_presentation_enabled(true);

    // Props can be pointed at up to a zoom of 150 (exe 0x00875334).
    f.cam.set_distance(100.0f);
    // A wreck. Nobody has to see it now.
    auto wreck = std::make_unique<osc::sim::Prop>();
    wreck->set_army(-1);
    wreck->set_reclaimable(true);
    wreck->add_category("RECLAIMABLE");
    wreck->set_position({128.0f, 0.0f, 128.0f});
    const auto wreck_id = f.sim.entity_registry().register_entity(std::move(wreck));

    osc::f32 ex = 0, ey = 0;
    REQUIRE(f.wv.project(128.0f, 0.0f, 128.0f, ex, ey));
    const osc::f32 tol = osc::ui::UI_SELECT_TOLERANCE_DEFAULT;

    auto engineer = f.spawn(0, 20.0f, 0.0f, 20.0f);
    static_cast<osc::sim::Unit*>(f.sim.entity_registry().find(engineer))
        ->add_command_cap("RULEUCC_Reclaim");
    auto tank = f.spawn(0, 22.0f, 0.0f, 22.0f); // no reclaim cap

    auto with_engineer = osc::ui::resolve_right_mouse_order(
        f.sim, f.wv, 0, {engineer}, ex, ey, tol);
    CHECK(with_engineer.name == "RULEUCC_Reclaim");
    CHECK(with_engineer.target_id == wreck_id);

    // A tank cannot reclaim, so it is a move.
    auto with_tank = osc::ui::resolve_right_mouse_order(
        f.sim, f.wv, 0, {tank}, ex, ey, tol);
    CHECK(with_tank.name == "RULEUCC_Move");
}

TEST_CASE("the command-mode path shares the same gated hit test",
          "[worldview][input]") {
    // The buttons of the panel take their target by pick_command_target, so the same has to
    // hold there.
    Fixture f;
    f.ih.set_player_army(0);
    give_flat_world(f);
    f.sim.set_fog_presentation_enabled(true);

    auto enemy = f.spawn(1, 128.0f, 0.0f, 128.0f);
    osc::f32 ex = 0, ey = 0;
    REQUIRE(f.wv.project(128.0f, 0.0f, 128.0f, ex, ey));
    const osc::f32 tol = osc::ui::UI_SELECT_TOLERANCE_DEFAULT;

    // Nothing is known to be there.
    CHECK(osc::ui::pick_command_target(f.wv, f.sim, 0, ex, ey, tol,
                                       osc::ui::TargetWant::Enemy) == 0);

    f.light(0, 128.0f, 128.0f, 64.0f);
    CHECK(osc::ui::pick_command_target(f.wv, f.sim, 0, ex, ey, tol,
                                       osc::ui::TargetWant::Enemy) == enemy);
}

TEST_CASE("ui_SelectTolerance comes from the shipped WorldViewParams",
          "[worldview][input]") {
    // The tolerance is ui_SelectTolerance of worldview.lua, as in retail (exe 0x00874485), so
    // that a mod can change it.
    lua_State* L = lua_open();

    // Without that file it is retail's own number.
    CHECK(osc::ui::ui_select_tolerance(L) ==
          Approx(osc::ui::UI_SELECT_TOLERANCE_DEFAULT));

    // As import.lua leaves a module.
    lua_newtable(L);                                  // __modules
    lua_pushstring(L, "/lua/ui/controls/worldview.lua");
    lua_newtable(L);                                  // module env
    lua_pushstring(L, "WorldViewParams");
    lua_newtable(L);
    lua_pushstring(L, "ui_SelectTolerance");
    lua_pushnumber(L, 19.0);
    lua_rawset(L, -3);
    lua_rawset(L, -3);                                // env.WorldViewParams
    lua_rawset(L, -3);                                // __modules[path] = env
    lua_pushstring(L, "__modules");
    lua_pushvalue(L, -2);
    lua_rawset(L, LUA_GLOBALSINDEX);
    lua_pop(L, 1);

    CHECK(osc::ui::ui_select_tolerance(L) == Approx(19.0f));
    lua_close(L);
}

// -- Console variables --
// Every name that the scripts of the games use is there, setting one has an effect, and none is
// a command and a variable at once.

namespace {

/// As the scripts call it.
int test_conexecute(lua_State* L) {
    osc::ui::console_execute(L, luaL_checkstring(L, 1));
    return 0;
}

void install_conexecute(lua_State* L) {
    // With the library for texts, because they use string.format.
    luaopen_base(L);
    luaopen_string(L);
    lua_pushstring(L, "ConExecute");
    lua_pushcfunction(L, test_conexecute);
    lua_rawset(L, LUA_GLOBALSINDEX);
}

/// All the names, from both games. tools/console_var_census.py finds them in the archives and
/// fails if there is one more.
const char* const kShippedConExecuteNames[] = {
    "cam_DefaultMiniLOD", "Cam_Free", "cam_SetLOD", "cam_ZoomAmount",
    "CreateProp", "d3d_WindowsCursor", "dbg", "graphics_Fidelity",
    "net_AckDelay", "net_MaxBacklog", "net_MaxResendDelay", "net_MaxSendRate",
    "net_MinResendDelay", "net_SendDelay", "range_RenderBuild",
    "range_RenderHighlighted", "range_RenderSelected", "ren_bloom",
    "ren_MipSkipLevels", "ren_Oblivion", "ren_SelectBoxes", "ren_ShadowLOD",
    "ren_ShadowSize", "ren_shownetworkstats", "ren_Skydome", "ren_ui",
    "res_AfterPrefetchDelay", "res_PrefetcherActivityDelay",
    "SC_AntiAliasingSamples", "SC_CameraScaleLOD", "SC_FrameTimeClamp",
    "SC_PrimaryAdapter", "SC_SecondaryAdapter", "SC_ToggleCursorClip",
    "SC_VerticalSync", "SetFocusArmy", "shadow_Fidelity", "StartCommandMode",
    "ui_AlwaysRenderStrategicIcons", "ui_ArrowKeysScrollView",
    "ui_CommandClickScale", "UI_ForceLifbarsOnEnemy",
    "ui_KeyboardPanAccelerateMultiplier", "ui_KeyboardPanSpeed",
    "ui_KeyboardRotateAccelerateMultiplier", "ui_KeyboardRotateSpeed",
    "UI_Lua", "UI_NisRenderIcons", "ui_RenderCustomNames",
    "UI_RenderUnitBars", "ui_ScreenEdgeScrollView", "UI_SelectByCategory",
    "ui_SelectTolerance", "UI_ToggleGamePanels", "WLD_DecreaseSimRate",
    "WLD_GameSpeed", "WLD_IncreaseSimRate",
};

} // namespace

TEST_CASE("every name the shipped Lua ConExecutes is a name we know",
          "[worldview][console]") {
    const std::size_t n = sizeof(kShippedConExecuteNames) /
                          sizeof(kShippedConExecuteNames[0]);
    // 57 of them.
    REQUIRE(n == 57);

    std::vector<std::string> unknown;
    int as_verb = 0, as_var = 0;
    for (std::size_t i = 0; i < n; ++i) {
        const std::string name = kShippedConExecuteNames[i];
        if (osc::ui::find_console_verb(name)) { ++as_verb; continue; }
        if (osc::ui::find_console_var(name)) { ++as_var; continue; }
        unknown.push_back(name);
    }
    INFO("verbs=" << as_verb << " vars=" << as_var
         << " unknown=" << unknown.size()
         << (unknown.empty() ? std::string() : " first=" + unknown.front()));
    CHECK(unknown.empty());
    CHECK(as_verb + as_var == 57);
    // Each is a command or a variable.
    CHECK(as_verb + as_var == static_cast<int>(n));
    // Only `dbg` is in no program of the games. FAF's PathDebugger.lua calls it all the same,
    // and it does nothing there either.
    CHECK(osc::ui::find_console_verb("dbg") != nullptr);
}

TEST_CASE("the verb table and the variable table are disjoint",
          "[worldview][console]") {
    // No name is both. In retail there is one list, which refuses the second.
    const auto& vars = osc::ui::console_vars();
    // 285 that tools/dump_console_registry.py has found in the programs
    // (console_var_table.inc), and three of FAF's that it cannot find
    // (console_var_table_faf.inc).
    REQUIRE(vars.size() == 288);
    int faf_added = 0;
    for (const auto& v : vars) {
        const std::string n = v.name;
        if (n == "ui_StrategicIconScale" || n == "ui_DepositIconScale" ||
            n == "ui_ProjectileIconScale")
            ++faf_added;
    }
    CHECK(faf_added == 3);
    int collisions = 0;
    for (const auto& v : vars) {
        if (osc::ui::find_console_verb(v.name)) {
            UNSCOPED_INFO("both a verb and a variable: " << v.name);
            ++collisions;
        }
    }
    CHECK(collisions == 0);

    // Sorted, and none twice.
    for (std::size_t i = 1; i < vars.size(); ++i) {
        UNSCOPED_INFO(vars[i - 1].name << " vs " << vars[i].name);
        REQUIRE(std::string(vars[i - 1].name) != std::string(vars[i].name));
    }

    // Each that is said to have an effect is there.
    for (const auto& v : vars) {
        if (osc::ui::console_var_has_consumer(v.name)) {
            SUCCEED();
        }
    }
    CHECK(osc::ui::console_var_has_consumer("ui_SelectTolerance"));
    CHECK(osc::ui::console_var_has_consumer("ren_SelectBoxes"));
    CHECK(osc::ui::console_var_has_consumer("ui_NisRenderIcons"));
    CHECK(osc::ui::console_var_has_consumer("ui_RenderUnitBars"));
    CHECK(osc::ui::console_var_has_consumer("ui_ForceLifbarsOnEnemy"));
    CHECK(osc::ui::console_var_has_consumer("ren_Oblivion"));
    CHECK(osc::ui::console_var_has_consumer("ren_Ui"));
    CHECK(osc::ui::console_var_has_consumer("range_RenderSelected"));
    CHECK(osc::ui::console_var_has_consumer("range_RenderHighlighted"));
    CHECK(osc::ui::console_var_has_consumer("range_RenderBuild"));
}

TEST_CASE("presentation switches use six recovered retail seeds and live values",
          "[worldview][console][renderer]") {
    using osc::renderer::PresentationSwitches;
    osc::ui::console_vars_reset();

    const auto defaults = PresentationSwitches::current();
    CHECK(defaults.select_boxes);
    CHECK(defaults.nis_render_icons);
    CHECK(defaults.render_unit_bars);
    CHECK_FALSE(defaults.force_enemy_bars);
    CHECK_FALSE(defaults.oblivion);
    CHECK(defaults.render_ui);
    CHECK_FALSE(defaults.render_selected_ranges);
    CHECK(defaults.draws_world());
    CHECK(defaults.draws_ui());

    const auto set = [](const char* name, const char* value) {
        const auto* def = osc::ui::find_console_var(name);
        REQUIRE(def != nullptr);
        REQUIRE(osc::ui::console_var_apply(*def, value) ==
                osc::ui::ConsoleResult::Ran);
    };
    set("ren_SelectBoxes", "false");
    set("ui_NisRenderIcons", "off");
    set("ui_RenderUnitBars", "false");
    set("UI_ForceLifbarsOnEnemy", "1"); // as FAF's options write it
    set("ren_Oblivion", "true");
    set("ren_Ui", "off");
    set("range_RenderSelected", "on");

    const auto live = PresentationSwitches::current();
    CHECK_FALSE(live.select_boxes);
    CHECK_FALSE(live.nis_render_icons);
    CHECK_FALSE(live.render_unit_bars);
    CHECK(live.force_enemy_bars);
    CHECK(live.oblivion);
    CHECK_FALSE(live.render_ui);
    CHECK(live.render_selected_ranges);
    CHECK_FALSE(live.draws_world());
    CHECK_FALSE(live.draws_ui());
    osc::ui::console_vars_reset();
}

TEST_CASE("asking for a console variable, or refusing its argument, sets nothing",
          "[worldview][console]") {
    osc::ui::console_vars_reset();
    const auto run = [](const char* name, const char* args) {
        const auto* def = osc::ui::find_console_var(name);
        REQUIRE(def != nullptr);
        return osc::ui::console_var_apply(*def, args);
    };
    using osc::ui::ConsoleResult;
    // Never written: the reader goes on with what the game begins with.
    CHECK(run("ui_KeyboardPanSpeed", "") == ConsoleResult::Ran);
    CHECK(run("ui_KeyboardPanSpeed", "fast") == ConsoleResult::LuaError);
    CHECK(run("ren_bloom", "show") == ConsoleResult::Ran);
    CHECK(run("ren_bloom", "perhaps") == ConsoleResult::LuaError);
    CHECK(run("shadow_Fidelity", "high") == ConsoleResult::LuaError);
    CHECK(osc::ui::console_var_float("ui_KeyboardPanSpeed", 90.0f) == 90.0f);
    CHECK(osc::ui::console_var_bool("ren_bloom", true));
    CHECK(osc::ui::console_var_int("shadow_Fidelity", 2) == 2);
    CHECK_FALSE(osc::ui::console_var_is_set("ren_bloom"));
    CHECK(osc::ui::console_vars_written().empty());
    // Written before: it keeps that.
    CHECK(run("ui_KeyboardPanSpeed", "30") == ConsoleResult::Ran);
    CHECK(run("ui_KeyboardPanSpeed", "fast") == ConsoleResult::LuaError);
    CHECK(osc::ui::console_var_float("ui_KeyboardPanSpeed", 90.0f) == 30.0f);
    CHECK(run("shadow_Fidelity", "3") == ConsoleResult::Ran);
    CHECK(run("shadow_Fidelity", "/= 0") == ConsoleResult::LuaError);
    CHECK(osc::ui::console_var_int("shadow_Fidelity", 2) == 3);
    osc::ui::console_vars_reset();
}

TEST_CASE("FAF's three tolerance calls reach the pick, through real Lua",
          "[worldview][console]") {
    osc::ui::console_vars_reset();
    Fixture f;
    f.ih.set_player_army(0);
    install_conexecute(f.L);

    // An enemy right under the mouse.
    const osc::u32 enemy = f.spawn(1, 128.0f, 0.0f, 128.0f);
    osc::f32 ex = 0, ey = 0;
    REQUIRE(f.wv.project(128.0f, 0.0f, 128.0f, ex, ey));
    REQUIRE(osc::ui::pick_command_target(f.wv, f.sim, 0, ex, ey,
                                         osc::ui::UI_SELECT_TOLERANCE_DEFAULT,
                                         osc::ui::TargetWant::Enemy) == enemy);

    // 1. As FAF sets it back, with its own format.
    REQUIRE(lua_dostring(
        f.L, "local t = 3 ConExecute(string.format('ui_SelectTolerance %i', t))")
            == 0);
    CHECK(osc::ui::console_var_is_set("ui_SelectTolerance"));
    CHECK(osc::ui::ui_select_tolerance(f.L) == Approx(3.0f));

    // 2. -1000 switches it off (FAF's worldview.lua).
    REQUIRE(lua_dostring(
        f.L, "local t = -1000 "
             "ConExecute(string.format('ui_SelectTolerance %i', t))") == 0);
    CHECK(osc::ui::ui_select_tolerance(f.L) == Approx(-1000.0f));
    CHECK(osc::ui::pick_command_target(f.wv, f.sim, 0, ex, ey,
                                       osc::ui::ui_select_tolerance(f.L),
                                       osc::ui::TargetWant::Enemy) == 0);

    // 3. And a large one finds the enemy again.
    REQUIRE(lua_dostring(
        f.L, "local t = 20 ConExecute(string.format('ui_SelectTolerance %i', t))")
            == 0);
    CHECK(osc::ui::ui_select_tolerance(f.L) == Approx(20.0f));
    CHECK(osc::ui::pick_command_target(f.wv, f.sim, 0, ex, ey,
                                       osc::ui::ui_select_tolerance(f.L),
                                       osc::ui::TargetWant::Enemy) == enemy);

    // The console counts more than the file (exe 0x00fb7954).
    lua_newtable(f.L);
    lua_pushstring(f.L, "/lua/ui/controls/worldview.lua");
    lua_newtable(f.L);
    lua_pushstring(f.L, "WorldViewParams");
    lua_newtable(f.L);
    lua_pushstring(f.L, "ui_SelectTolerance");
    lua_pushnumber(f.L, 19.0);
    lua_rawset(f.L, -3);
    lua_rawset(f.L, -3);
    lua_rawset(f.L, -3);
    lua_pushstring(f.L, "__modules");
    lua_pushvalue(f.L, -2);
    lua_rawset(f.L, LUA_GLOBALSINDEX);
    lua_pop(f.L, 1);
    CHECK(osc::ui::ui_select_tolerance(f.L) == Approx(20.0f));

    // Without it the file counts.
    osc::ui::console_vars_reset();
    CHECK(osc::ui::ui_select_tolerance(f.L) == Approx(19.0f));
}

TEST_CASE("retail's console-variable grammar", "[worldview][console]") {
    osc::ui::console_vars_reset();
    lua_State* L = lua_open();
    using osc::ui::console_execute;
    using R = osc::ui::ConsoleResult;

    // on, off, true, false, in any case, and `tog`.
    CHECK(console_execute(L, "ren_SelectBoxes true") == R::Ran);
    CHECK(osc::ui::console_var_bool("ren_SelectBoxes", false));
    CHECK(console_execute(L, "REN_SELECTBOXES off") == R::Ran);
    CHECK_FALSE(osc::ui::console_var_bool("ren_SelectBoxes", true));
    CHECK(console_execute(L, "ren_SelectBoxes tog") == R::Ran);
    CHECK(osc::ui::console_var_bool("ren_SelectBoxes", false));
    // Anything else is an error.
    CHECK(console_execute(L, "ren_SelectBoxes banana") == R::LuaError);
    CHECK(osc::ui::console_var_bool("ren_SelectBoxes", false));
    // options.lua saves its switches as 0 and 1 and sends them on as such.
    CHECK(console_execute(L, "ren_SelectBoxes 0") == R::Ran);
    CHECK_FALSE(osc::ui::console_var_bool("ren_SelectBoxes", true));
    CHECK(console_execute(L, "ren_SelectBoxes 1") == R::Ran);
    CHECK(osc::ui::console_var_bool("ren_SelectBoxes", false));

    // The scripts write some names in another case than the program.
    CHECK(console_execute(L, "ren_oblivion true") == R::Ran);
    CHECK(console_execute(L, "UI_ForceLifbarsOnEnemy false") == R::Ran);
    CHECK(console_execute(L, "ren_shownetworkstats true") == R::Ran);

    // Whole numbers, with retail's operators.
    CHECK(console_execute(L, "net_MaxBacklog 8192") == R::Ran);
    CHECK(osc::ui::console_var_int("net_MaxBacklog", 0) == 8192);
    CHECK(console_execute(L, "net_MaxBacklog += 8") == R::Ran);
    CHECK(osc::ui::console_var_int("net_MaxBacklog", 0) == 8200);
    CHECK(console_execute(L, "net_MaxBacklog /= 0") == R::LuaError);
    CHECK(osc::ui::console_var_int("net_MaxBacklog", 0) == 8200);

    // And others.
    CHECK(console_execute(L, "cam_DefaultMiniLOD 1.8") == R::Ran);
    CHECK(osc::ui::console_var_float("cam_DefaultMiniLOD", 0.0f)
          == Approx(1.8f));

    // `show` reads it. A switch named alone changes over (exe 0x0041d498), which is how
    // credits.lua puts the world out and on again, and what Alt-L (UI_RenderUnitBars, on from
    // the start) and Ctrl-V (Cam_Free, off) are.
    CHECK(console_execute(L, "ren_Oblivion show") == R::Ran);
    CHECK(osc::ui::console_var_bool("ren_Oblivion", false));
    CHECK(console_execute(L, "ren_Oblivion") == R::Ran);
    CHECK_FALSE(osc::ui::console_var_bool("ren_Oblivion", true));
    CHECK(console_execute(L, "ren_Ui show") == R::Ran);
    CHECK_FALSE(osc::ui::console_var_is_set("ren_Ui"));
    for (const bool shown : {false, true}) {
        CHECK(console_execute(L, "UI_RenderUnitBars") == R::Ran);
        CHECK(osc::ui::console_var_bool("ui_RenderUnitBars", !shown) == shown);
        CHECK(console_execute(L, "Cam_Free") == R::Ran);
        CHECK(osc::ui::console_var_bool("cam_Free", shown) == !shown);
    }

    // What changes the match is refused, or it would run apart from the others.
    CHECK(console_execute(L, "sim_ShowDamage true") == R::SimRefused);
    CHECK_FALSE(osc::ui::console_var_is_set("sim_ShowDamage"));

    // One that nobody knows.
    CHECK(console_execute(L, "NoSuchVarAtAll 1") == R::Unknown);

    // Which have been set.
    const auto written = osc::ui::console_vars_written();
    CHECK(written.size() == 8);
    lua_close(L);
    osc::ui::console_vars_reset();
}
