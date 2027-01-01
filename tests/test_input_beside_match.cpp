// What the mouse and the keys do while a beat of the match is calculated beside the drawing. The view goes on in those
// frames (UIDispatch::move_views), and what was clicked and typed waits for the next one in which the match rests.

#include "drawn_match.hpp"

#include "lua/lua_state.hpp"
#include "lua/moho_bindings.hpp"
#include "lua/sim_bindings.hpp"
#include "lua/sim_callbacks.hpp"
#include "renderer/camera.hpp"
#include "sim/manipulator.hpp"
#include "sim/sim_callback_queue.hpp"
#include "sim/sim_state.hpp"
#include "sim/unit.hpp"
#include "sim/weapon.hpp"
#include "ui/input_handler.hpp"
#include "ui/ui_control.hpp"
#include "ui/ui_dispatch.hpp"
#include "ui/world_view.hpp"

#include <catch2/catch_test_macros.hpp>

#include <GLFW/glfw3.h>

#include <algorithm>
#include <cmath>
#include <functional>
#include <memory>
#include <set>
#include <tuple>
#include <utility>

extern "C" {
#include <lua.h>
}

namespace {

constexpr double FRAME = 1 / 60.0;
/// So many frames has a beat of 65 ms, as a large battle has them.
constexpr int BEAT_FRAMES = 4;

struct Screen {
    osc::lua::LuaState state;
    osc::sim::SimState sim{state.raw(), nullptr};
    osc::ui::UIControlRegistry registry;
    osc::ui::InputHandler input;
    osc::renderer::Camera camera;
    osc::ui::UIDispatch dispatch;
    osc::ui::WorldView* view = nullptr;
    osc::sim::SimCallbackQueue sent; ///< what buttons and keys order
    osc::u32 commander = 0;

    Screen() {
        osc::lua::register_moho_bindings(state, sim);
        osc::lua::register_ui_bindings(state, registry);
        lua_State* L = state.raw();
        for (const auto& [name, value] : {std::pair<const char*, void*>{"__osc_input_handler", &input},
                                          {"osc_sim_state", &sim}}) {
            lua_pushstring(L, name);
            lua_pushlightuserdata(L, value);
            lua_rawset(L, LUA_REGISTRYINDEX);
        }
        const auto made = state.do_string(R"(
            view = {}
            moho.UIWorldView.__init(view, GetFrame(0), 'WorldCamera', 1, false)
            view.Left, view.Top, view.Right, view.Bottom, view.Depth = 0, 0, 1600, 900, 20
        )");
        INFO((made.ok() ? "" : made.error().message));
        REQUIRE(made.ok());
        REQUIRE(registry.world_views().size() == 1);
        view = static_cast<osc::ui::WorldView*>(registry.world_views().front());
        camera.init(512, 512);
        camera.set_target(256, 256);
        camera.set_distance(150);
        view->register_camera("WorldCamera", &camera);
        view->set_viewport(1600, 900);
        view->set_global_camera_commands(true);

        lua_pushstring(L, "__osc_sim_callback_queue");
        lua_pushlightuserdata(L, &sent);
        lua_rawset(L, LUA_REGISTRYINDEX);
        input.set_player_army(0);
        sim.add_army("ARMY_1", "a");
        commander = unit(256, 256);
    }
    osc::u32 unit(osc::f32 x, osc::f32 z) {
        auto made = std::make_unique<osc::sim::Unit>();
        made->set_army(0);
        made->add_category("COMMAND");
        made->add_category("SELECTABLE");
        made->set_position({x, 0, z});
        return sim.entity_registry().register_entity(std::move(made));
    }
    /// What a frame of the renderer does with the view before the interface has its part.
    std::function<void()> before = [] {};
    void frame_at_rest() {
        before();
        dispatch.set_frame_context(1600, 900, &camera, view->transforms());
        dispatch.run_frame(state.raw(), registry, FRAME);
    }
    void frame_beside() {
        before();
        dispatch.set_frame_context(1600, 900, &camera, view->transforms());
        dispatch.move_views(state.raw(), registry, FRAME);
    }
    std::pair<osc::f32, osc::f32> at(osc::f32 x, osc::f32 z) const {
        osc::f32 sx = 0, sy = 0;
        REQUIRE(view->project(x, 0, z, sx, sy));
        return {sx, sy};
    }
    void mouse(std::pair<osc::f32, osc::f32> to, int action = -1, int mods = 0) {
        dispatch.on_cursor_pos(to.first, to.second);
        if (action >= 0) dispatch.on_mouse_button(GLFW_MOUSE_BUTTON_LEFT, action, mods);
    }
    /// A click on the commander where the last picture has shown it. Is it selected when the match rests again?
    bool click_selects(int frames_beside) {
        osc::f32 x = 0, y = 0;
        REQUIRE(view->project(256, 0, 256, x, y));
        dispatch.on_cursor_pos(x, y);
        dispatch.on_mouse_button(GLFW_MOUSE_BUTTON_LEFT, GLFW_PRESS, 0);
        dispatch.on_mouse_button(GLFW_MOUSE_BUTTON_LEFT, GLFW_RELEASE, 0);
        for (int i = 0; i < frames_beside; ++i) frame_beside();
        osc::f32 now_x = 0, now_y = 0;
        REQUIRE(view->project(256, 0, 256, now_x, now_y));
        frame_at_rest();
        UNSCOPED_INFO("the commander was " << std::hypot(now_x - x, now_y - y) << " points beside the click by then");
        return input.selected().contains(commander);
    }
};

} // namespace

TEST_CASE("a click while the view moves hits what was under it", "[beside-input]") {
    Screen s;
    SECTION("the view stands, and a beat is calculated") { CHECK(s.click_selects(BEAT_FRAMES)); }
    SECTION("the view moves, and the match rests") {
        s.dispatch.push_screen_side(1, 0);
        s.frame_at_rest();
        CHECK(s.click_selects(0));
    }
}

TEST_CASE("a click while the view moves and a beat is calculated hits what was under it", "[beside-input]") {
    Screen s;
    s.dispatch.push_screen_side(1, 0);
    s.frame_at_rest();
    CHECK(s.click_selects(BEAT_FRAMES));
}

TEST_CASE("the view stands still as soon as the key is up, also while a beat is calculated", "[beside-input]") {
    Screen s;
    s.dispatch.on_key(GLFW_KEY_RIGHT, GLFW_PRESS, 0);
    s.frame_at_rest();
    const auto at = s.camera.target_x();
    REQUIRE(at != 256);
    s.dispatch.on_key(GLFW_KEY_RIGHT, GLFW_RELEASE, 0);
    for (int i = 0; i < BEAT_FRAMES; ++i) s.frame_beside();
    INFO("it went on by " << std::abs(s.camera.target_x() - at) << " ogrids, after " << std::abs(at - 256)
                          << " in the frame with the key");
    CHECK(s.camera.target_x() == at);
}

TEST_CASE("a click while the camera moves by itself and a beat is calculated hits what was under it", "[beside-input]") {
    Screen s;
    s.camera.set_target(240, 250);
    s.frame_at_rest();
    SECTION("the zoom still glides after the wheel") {
        s.camera.set_target_distance(40);
        s.before = [&] { s.camera.frame(1 / 15.0f); };
        s.frame_at_rest();
    }
    SECTION("it follows a unit") {
        s.camera.follow({99});
        s.before = [&] { s.camera.look_at_followed(s.camera.target_x() + 5, 0, 250); };
        s.frame_at_rest();
    }
    const auto was = s.at(256, 256);
    CHECK(s.click_selects(BEAT_FRAMES));
    const auto now = s.at(256, 256);
    CHECK(std::hypot(now.first - was.first, now.second - was.second) > 50); // or this shows nothing
}

TEST_CASE("a click on a unit that moves meanwhile hits it where it was drawn", "[beside-input]") {
    Screen s;
    osc::test::DrawnMatch drawn;
    s.view->set_transforms(&drawn);
    auto& unit = *s.sim.entity_registry().find(s.commander);
    drawn.capture_sim_tick(s.sim);
    s.sim.tick();
    unit.set_position({266, 0, 256}); // as far as a fast aeroplane flies between two beats
    drawn.capture_sim_tick(s.sim);
    osc::f32 share = 0;
    s.before = [&] { drawn.osc::renderer::RenderTransformInterpolator::begin_frame(share = std::min(share + 0.2f, 1.0f)); };
    s.frame_at_rest();
    const auto seen = drawn.position(unit);
    s.mouse(s.at(seen.x, seen.z), GLFW_PRESS);
    s.mouse(s.at(seen.x, seen.z), GLFW_RELEASE);
    for (int i = 0; i < BEAT_FRAMES; ++i) s.frame_beside();
    s.frame_at_rest();
    CHECK(drawn.position(unit).x > seen.x + 5);
    CHECK(s.input.selected().contains(s.commander));
}

TEST_CASE("each waiting click goes by the picture that it was made in, and a box by that of its end", "[beside-input]") {
    Screen s;
    const auto other = s.unit(280, 270);
    s.dispatch.push_screen_side(1, 0);
    s.frame_at_rest();
    SECTION("two clicks one after the other at rest") {
        for (const auto& [x, z, mods] : {std::tuple{256.0f, 256.0f, 0}, std::tuple{280.0f, 270.0f, GLFW_MOD_SHIFT}}) {
            s.mouse(s.at(x, z), GLFW_PRESS, mods);
            s.mouse(s.at(x, z), GLFW_RELEASE, mods);
            s.frame_at_rest();
        }
        CHECK(s.input.selected() == std::set<osc::u32>{s.commander, other});
    }
    SECTION("two clicks, and the view has moved between them") {
        s.mouse(s.at(256, 256), GLFW_PRESS);
        s.mouse(s.at(256, 256), GLFW_RELEASE);
        for (int i = 0; i < 2; ++i) s.frame_beside();
        s.mouse(s.at(280, 270), GLFW_PRESS, GLFW_MOD_SHIFT);
        s.mouse(s.at(280, 270), GLFW_RELEASE, GLFW_MOD_SHIFT);
        for (int i = 0; i < 2; ++i) s.frame_beside();
        s.frame_at_rest();
        CHECK(s.input.selected() == std::set<osc::u32>{s.commander, other});
    }
    SECTION("a box") {
        const auto middle = s.at(256, 256);
        s.mouse({middle.first - 300, middle.second - 40}, GLFW_PRESS);
        s.frame_at_rest();
        const auto end = s.at(256, 256);
        REQUIRE(std::abs(end.first - middle.first) < 200);
        s.mouse({end.first + 40, end.second + 40});
        s.mouse({end.first + 40, end.second + 40}, GLFW_RELEASE);
        for (int i = 0; i < BEAT_FRAMES; ++i) s.frame_beside();
        s.frame_at_rest();
        CHECK(s.input.selected() == std::set<osc::u32>{s.commander});
    }
}

TEST_CASE("a key that goes down while a beat is calculated moves the view at once", "[beside-input]") {
    Screen s;
    s.frame_at_rest();
    const auto at = s.camera.target_x();
    s.dispatch.on_key(GLFW_KEY_RIGHT, GLFW_PRESS, 0);
    s.frame_beside();
    CHECK(s.camera.target_x() != at);
    s.dispatch.on_focus(false); // nobody will tell of its release
    const auto still = s.camera.target_x();
    s.frame_beside();
    CHECK(s.camera.target_x() == still);
}

TEST_CASE("an order by the mouse goes after what a button has ordered before it", "[beside-input]") {
    Screen s;
    s.sim.set_local_source(0);
    s.frame_at_rest();
    s.input.set_selected({s.commander});
    auto& unit = static_cast<osc::sim::Unit&>(*s.sim.entity_registry().find(s.commander));
    unit.add_command_cap("RULEUCC_Move");
    unit.set_motion_type("RULEUMT_Land");
    osc::sim::UnitCommand stop;
    stop.type = osc::sim::CommandType::Stop;
    s.sent.push({.unit_ids = {s.commander}, .what = osc::sim::SimInput::Order{stop, true}});
    const auto to = s.at(270, 262);
    s.dispatch.on_cursor_pos(to.first, to.second);
    s.dispatch.on_mouse_button(GLFW_MOUSE_BUTTON_RIGHT, GLFW_PRESS, 0);
    s.dispatch.on_mouse_button(GLFW_MOUSE_BUTTON_RIGHT, GLFW_RELEASE, 0);
    s.frame_at_rest();
    osc::lua::drain_sim_callbacks(s.sent, s.sim); // before the beat, as the frame loop does
    REQUIRE(unit.command_queue().size() == 1);
    CHECK(unit.command_queue().front().type == osc::sim::CommandType::Move);
}
