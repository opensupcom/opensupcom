#pragma once

#include <memory>

namespace osc { struct BootContext; }
namespace osc::cli { class CommandLine; }
namespace osc::lua { class SmokeTestHarness; }
namespace osc::renderer { class Renderer; }

namespace osc {

/// Whether a match is calculated beside the drawing, on a thread of its own (config::MatchConfig).
struct MatchWay {
    bool on = false;
    double begin_later = 0;         ///< seconds, see BeatClock
    /// Asked for by an option or a variable. Otherwise --capture-frames goes by one thread, so that its
    /// pictures are always the same.
    bool also_for_pictures = false;
};

/// The frame loop. The window is there already, from the loading screen. False when it was closed before
/// every picture of --capture-frames was made.
bool run_windowed_session(const BootContext& ctx, renderer::Renderer* boot_renderer,
                          std::unique_ptr<lua::SmokeTestHarness>& instrument_harness,
                          const cli::CommandLine& args, bool no_decals, bool profile_enabled,
                          const MatchWay& way = {});

} // namespace osc
