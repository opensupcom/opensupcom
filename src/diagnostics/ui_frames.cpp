#include "diagnostics/main_helpers.hpp"

#include "lua/session_chat.hpp"
#include "lua/sync_channel.hpp"
#include "sim/thread_manager.hpp"
#include "ui/ui_dispatch.hpp"

#include <chrono>
#include <thread>

// -- Frames without a window --
// The beat comes as in the program, by osc::lua::beats_for_frame, and not with every frame.
// tools/audit_beat_cadence.py checks that nobody else calls it.

/// One clock for all of them, so that short runs add up.
double& harness_beat_accumulator() { static double a = 0.0; return a; }

/// Counted where they happen, for the test of the beat.
HarnessBeatStats& harness_beat_stats() { static HarnessBeatStats s; return s; }

/// Returns how many there were, mostly none.
int harness_beat(lua_State* uL, double frame_dt) {
    auto& st = harness_beat_stats();
    ++st.frames;
    const int beats =
        osc::lua::beats_for_frame(harness_beat_accumulator(), frame_dt);
    for (int i = 0; i < beats; ++i) {
        ++st.beats;
        // In seconds. No script of the games uses it.
        osc::core::call_on_beat(uL, osc::sim::SimState::SECONDS_PER_TICK);
    }
    return beats;
}

/// N frames: threads, controls, and the beat when it is due.
void pump_ui_frames(
    osc::lua::LuaState& ui_lua_state,
    osc::sim::ThreadManager& ui_thread_manager,
    int count,
    osc::u32& ui_frame_counter) {
    lua_State* uL = ui_lua_state.raw();
    for (int i = 0; i < count; i++) {
        ui_frame_counter++;
        osc::lua::deliver_chat(uL);
        ui_thread_manager.resume_all(ui_frame_counter);
        harness_beat(uL, 1.0 / 60.0);
    }
}

void pump_ui_frames_with_controls(
    osc::lua::LuaState& ui_lua_state,
    osc::sim::ThreadManager& ui_thread_manager,
    osc::ui::UIControlRegistry& ui_registry,
    int count,
    osc::u32& ui_frame_counter) {
    lua_State* uL = ui_lua_state.raw();
    osc::ui::UIDispatch dispatch;
    for (int i = 0; i < count; i++) {
        ui_frame_counter++;
        osc::lua::deliver_chat(uL);
        ui_thread_manager.resume_all(ui_frame_counter);
        dispatch.update_controls(uL, ui_registry, 1.0 / 60.0);
        dispatch.dispatch_events(uL, ui_registry);
        harness_beat(uL, 1.0 / 60.0);
    }
}

/// Frames in real time, until `done` or the time is up. Returns how many. The interface's
/// WaitSeconds goes by the clock (userInit.lua), so without this a thread that waits would
/// never go on.
int pump_ui_frames_realtime(
    osc::lua::LuaState& ui_lua_state,
    osc::sim::ThreadManager& ui_thread_manager,
    osc::ui::UIControlRegistry& ui_registry,
    double seconds_budget,
    osc::u32& ui_frame_counter,
    const std::function<bool()>& done) {
    lua_State* uL = ui_lua_state.raw();
    osc::ui::UIDispatch dispatch;
    const auto start = std::chrono::steady_clock::now();
    const auto deadline = start + std::chrono::duration<double>(seconds_budget);
    auto last = start;
    int frames = 0;
    while (std::chrono::steady_clock::now() < deadline) {
        ui_frame_counter++;
        frames++;
        osc::lua::deliver_chat(uL);
        ui_thread_manager.resume_all(ui_frame_counter);
        dispatch.update_controls(uL, ui_registry, 1.0 / 60.0);
        dispatch.dispatch_events(uL, ui_registry);
        // The beat goes by the clock here, too.
        const auto now = std::chrono::steady_clock::now();
        harness_beat(uL, std::chrono::duration<double>(now - last).count());
        last = now;
        if (done && done()) break;
        // Short, so that it does not take longer than it must.
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return frames;
}
