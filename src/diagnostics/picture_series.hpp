#pragma once
/// The pictures of --capture-frames, and what tests want of the frame loop beside them. The loop itself is
/// in src/windowed_session.cpp.

#include "core/types.hpp"

#include <cstdio>
#include <memory>
#include <string>
#include <vector>

namespace osc { struct BootContext; }
namespace osc::audio { class SoundManager; }
namespace osc::cli { class CommandLine; }
namespace osc::lua { class LuaState; }
namespace osc::renderer { class Renderer; }
namespace osc::sim { class SimState; }

namespace osc::diagnostics {

/// --capture-frames 30,120,300: a PNG and a line in the manifest for each, then the end. By frames and not
/// by seconds, so that it is the same on every computer.
struct PictureSeries {
    PictureSeries(const BootContext& ctx, renderer::Renderer& renderer, const cli::CommandLine& args);

    bool wanted() const { return !capture_frames.empty(); }
    size_t next() const { return next_capture; } ///< which one of them
    /// What take() and kill_subject() do at this frame needs a match that rests.
    bool asks_the_match(long frame_index) const {
        return frame_index == capture_unit_kill_frame ||
               (next_capture < capture_frames.size() && capture_frames[next_capture] <= frame_index);
    }

    void open(const cli::CommandLine& args);
    /// --audio-voice-probe: how many sounds there are, how many of them can be heard, and the
    /// camera's zoom.
    void probe_voices(long frame_index);
    /// Those that are due at this frame, with a good deal about each in the log.
    void take(long frame_index);
    /// The unit of --capture-unit is killed at --capture-unit-kill-frame, by its script. After the
    /// picture, so that one of this frame still shows it alive.
    void kill_subject(long frame_index);
    /// True once, and then the files are closed.
    bool all_taken();
    void say_what_is_next(long frame_index) const;
    /// At the end of the loop. False if the window was closed before all pictures were made.
    bool close(long frame_index);

private:
    renderer::Renderer& renderer;
    std::unique_ptr<sim::SimState>& sim_state;
    std::unique_ptr<lua::LuaState>& sim_lua_state;
    const audio::SoundManager* sound;
    std::vector<int> capture_frames;
    std::string capture_dir;
    size_t next_capture = 0;
    std::FILE* capture_manifest = nullptr;
    std::FILE* voice_probe_file = nullptr;
    long capture_unit_kill_frame; ///< -1 for never
    bool capture_subject_killed = false;
};

/// --camera-x and so on, for a picture of one place. What is not given stays.
struct CaptureCamera {
    CaptureCamera(const BootContext& ctx, renderer::Renderer& renderer, const cli::CommandLine& args);

    /// It moves by itself for a picture, so that two pictures of one run show a movement.
    void pan(long frame_index);
    /// Once, when there is a scene. OSC_STAGE_LUA runs then, too.
    void place();
    bool placed() const { return camera_placed; }

private:
    renderer::Renderer& renderer;
    std::unique_ptr<sim::SimState>& sim_state;
    std::unique_ptr<lua::LuaState>& sim_lua_state;
    f32 cam_x, cam_z, cam_dist, cam_yaw, cam_pitch;
    f32 cam_target_dist; ///< where the zoom is to go, so that several pictures show the way there
    f32 cam_fov;         ///< in radians, for tests that measure a fixed part of the picture
    f32 cam_pan_x, cam_pan_z;
    long cam_pan_frame;
    bool camera_placed = false;
};

/// The click on the lobby's launch button, for --capture-lobby-launch.
void click_launch(const BootContext& ctx);

} // namespace osc::diagnostics
