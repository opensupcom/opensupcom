#pragma once
/// Somebody who plays a mission of the campaign: with the shipped interface and a camera, but
/// without a window.

#include "diagnostics/menu_player.hpp"

#include "lua/lua_value.hpp"
#include "lua/session_config.hpp"
#include "picture/picture_maker.hpp"
#include "renderer/render_transform.hpp"
#include "scripts/game.hpp"
#include "ui/world_view.hpp"

#include <spdlog/sinks/base_sink.h>

#include <algorithm>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

namespace osc::diagnostics {

/// What the scripts have raised, in either state.
class Raised final : public spdlog::sinks::base_sink<std::mutex> {
public:
    std::vector<std::string> take() {
        const std::lock_guard<std::mutex> lock(mutex_);
        return std::exchange(said_, {});
    }

protected:
    void sink_it_(const spdlog::details::log_msg& msg) override {
        if (msg.level < spdlog::level::warn) return;
        std::string text(msg.payload.data(), msg.payload.size());
        // What does nothing on purpose has a test of its own.
        if (text.find(".lua:") != std::string::npos && !text.starts_with("[mission]") &&
            !text.starts_with("[campaign]") && !text.starts_with("[stub]"))
            said_.push_back(std::move(text));
    }
    void flush_() override {}

private:
    std::vector<std::string> said_;
};

struct MissionPlayer : MenuPlayer {
    std::shared_ptr<Raised> raised = std::make_shared<Raised>();
    sim::SimCallbackQueue sent; ///< what the interface has for the simulation, as in windowed_session.cpp
    renderer::Camera camera;
    std::function<void()> each_frame = [] {};

    MissionPlayer(UiGate& gate, const osc::BootContext& context) : MenuPlayer{gate, context, {}} {
        spdlog::default_logger()->sinks().push_back(raised);
        give_interface(&sent, &input);
    }
    ~MissionPlayer() {
        give_interface(nullptr, nullptr);
        std::erase(spdlog::default_logger()->sinks(), raised);
    }

    std::string sim(const std::string& chunk) { return eval(g, *ctx.sim_lua_state, chunk); }

    /// The mission as --map starts it. `asked` is the table that it was asked for with.
    bool start(const std::string& mission, int difficulty, int faction, lua::LuaValue& asked) {
        lua_State* L = ctx.ui_lua_state.raw();
        const std::string file = "/maps/" + mission + "/" + mission + "_scenario.lua";
        if (const auto error = scripts::call(L, scripts::game::mission_session, 1, file, difficulty, faction))
            return g.check(false, mission + ": " + *error);
        asked = lua::sorted(lua::read_lua_value(L, -1).value_or(lua::LuaValue{}));
        lua_pop(L, 1);
        raised->take();
        return g.check(osc::enter_match(ctx, described(asked), {.input = &input}), mission + ": it starts");
    }

    lua::SessionConfig described(const lua::LuaValue& asked) const {
        lua_State* L = ctx.ui_lua_state.raw();
        lua::push_lua_value(L, asked);
        auto config = lua::read_session_config(L, -1);
        lua_pop(L, 1);
        return config;
    }

    /// A tick, and the frames of the interface that belong to it. The films go on without a
    /// renderer, whose work that is: the talk waits for their end.
    void beat() {
        constexpr int kFrames = 6;
        constexpr f32 kFrame = static_cast<f32>(sim::SimState::SECONDS_PER_TICK) / kFrames;
        ctx.sim_state->tick();
        osc::lua::sync_beat(ctx.sim_lua_state->raw(), ctx.ui_lua_state.raw());
        for (int i = 0; i < kFrames; ++i) {
            for (const auto& c : ctx.ui_registry.all())
                if (c && !c->destroyed() && c->movie_playing() && c->video_decoder())
                    c->video_decoder()->advance(kFrame);
            open_eyes();
            ui::follow_units(ctx.ui_registry, *picture::picture_of(*ctx.sim_state, -1), {});
            camera.frame(kFrame, kFrame);
            pump_ui_frames_with_controls(ctx.ui_lua_state, ctx.ui_thread_manager, ctx.ui_registry, 1,
                                         ctx.ui_frame_count);
            each_frame();
        }
        osc::lua::drain_sim_callbacks(sent, *ctx.sim_state);
    }

    std::string faction = "UEF"; ///< or AEON, Cybran: which sign to click

    /// The first mission asks for the player's faction when its film is over, and waits. The buttons
    /// have no words, so each is known by its sound.
    void choose_faction() {
        lua_State* L = ctx.ui_lua_state.raw();
        const std::string sound = "UI_" + faction + "_Rollover";
        for (const auto& c : ctx.ui_registry.all()) {
            if (!c || c->destroyed() || c->lua_table_ref() < 0) continue;
            lua_rawgeti(L, LUA_REGISTRYINDEX, c->lua_table_ref());
            lua_pushstring(L, "cue");
            lua_rawget(L, -2);
            const bool it = lua_type(L, -1) == LUA_TSTRING && lua_tostring(L, -1) == sound;
            lua_pop(L, 1);
            if (it) {
                lua_setglobal(L, "osc_button");
                lua("local button = rawget(_G, 'osc_button') rawset(_G, 'osc_button', nil) button:OnClick({})");
                return;
            }
            lua_pop(L, 1);
        }
    }

    /// The match goes on, with its films and its talk, until this is so in the simulation. Once a
    /// second it is asked, and somebody does `meanwhile`.
    bool play_until(const std::string& so, int ticks, const std::function<void()>& meanwhile = [] {}) {
        for (int i = 0; i < ticks; ++i) {
            if (i % 10 == 0) {
                if (sim("return (" + so + ") and true or false") == "true") return true;
                choose_faction();
                meanwhile();
            }
            beat();
        }
        return false;
    }

    /// The left button at this point of the screen, with the camera for what is under it.
    void click(double x, double y) {
        ui::UIDispatch mouse;
        mouse.set_frame_context(1600, 900, &camera);
        mouse.on_cursor_pos(x, y);
        for (const int action : {GLFW_PRESS, GLFW_RELEASE}) {
            mouse.on_mouse_button(GLFW_MOUSE_BUTTON_LEFT, action, 0);
            mouse.dispatch_events(ctx.ui_lua_state.raw(), ctx.ui_registry);
        }
    }

    /// Looks at this place and clicks on it. False when it does not come into the picture.
    bool click_ground(f32 x, f32 z) {
        const f32 y = ctx.sim_state->surface_height(x, z);
        camera.set_distance(100);
        for (int i = 0; i < 20; ++i) {
            camera.set_target(x, z);
            beat();
            for (auto* c : ctx.ui_registry.world_views()) {
                auto* view = static_cast<ui::WorldView*>(c);
                f32 sx = 0, sy = 0;
                if (view->camera() != &camera || !view->project(x, y, z, sx, sy)) continue;
                if (std::abs(sx - 800) > 300 || std::abs(sy - 450) > 200) continue;
                click(sx, sy);
                return true;
            }
        }
        return false;
    }

    /// Shoots at what the objective marks until it is fulfilled.
    void fulfil(const std::string& mission, const std::string& objective) {
        const std::string it = "ScenarioInfo." + objective;
        int most = 0;
        const bool over = play_until("not " + it + ".Active", 300, [&] {
            most = std::max(most, ask(ctx.sim_lua_state->raw(), script::gate_mission_shoot, objective).whole());
        });
        g.check(most > 0 && over && sim("return " + it + ".Complete") == "true",
                fmt::format("{}: {} is fulfilled when the {} that it marks have been shot", mission, objective, most));
    }

    /// What a script has raised is a fault, whatever it is.
    void no_faults(const std::vector<std::string>& said, const std::string& mission) {
        for (const auto& text : said) g.check(false, mission + ": a script raised: " + text);
    }
    void no_faults(const std::string& mission) { no_faults(raised->take(), mission); }

private:
    /// What it calls the simulation by, and what holds the selection. Without the second no click on the
    /// world does anything.
    void give_interface(sim::SimCallbackQueue* queue, ui::InputHandler* selection) {
        lua_State* L = ctx.ui_lua_state.raw();
        const auto put = [&](const char* key, void* value) {
            lua_pushstring(L, key);
            value ? lua_pushlightuserdata(L, value) : lua_pushnil(L);
            lua_rawset(L, LUA_REGISTRYINDEX);
        };
        put("__osc_sim_callback_queue", queue);
        put("__osc_input_handler", selection);
    }

    /// The renderer's camera belongs to the main view, and here there is no renderer.
    void open_eyes() {
        for (auto* c : ctx.ui_registry.world_views()) {
            auto* view = static_cast<ui::WorldView*>(c);
            if (view->camera_name() != "WorldCamera" || view->camera() == &camera) continue;
            const auto* terrain = ctx.sim_state->terrain();
            if (!terrain) continue;
            camera.set_terrain(terrain);
            camera.set_viewport(1600, 900);
            camera.init(static_cast<f32>(terrain->map_width()), static_cast<f32>(terrain->map_height()));
            view->register_camera("WorldCamera", &camera);
            view->set_viewport(1600, 900);
        }
    }
};

} // namespace osc::diagnostics
