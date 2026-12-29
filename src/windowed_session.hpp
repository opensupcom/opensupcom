#pragma once

#include <memory>

namespace osc { struct BootContext; }
namespace osc::cli { class CommandLine; }
namespace osc::lua { class SmokeTestHarness; }
namespace osc::renderer { class Renderer; }

namespace osc {

/// The frame loop. The window is there already, from the loading screen. False when it was closed before
/// every picture of --capture-frames was made.
bool run_windowed_session(const BootContext& ctx, renderer::Renderer* boot_renderer,
                          std::unique_ptr<lua::SmokeTestHarness>& instrument_harness,
                          const cli::CommandLine& args, bool no_decals, bool profile_enabled);

} // namespace osc
