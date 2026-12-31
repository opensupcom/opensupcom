#pragma once

#include "app/host_settings.hpp"
#include "content/game_version.hpp"

#include <memory>
#include <optional>

namespace osc { class AppRuntime; struct StartNotice; }
namespace osc::cli { class CommandLine; }
namespace osc::renderer { class Renderer; }

namespace osc {

/// Whether the player wants the setup screen though all is well: --setup, or the Option key at the start.
bool setup_asked_for(const cli::CommandLine& args);

/// Whether a test plays the player at the setup screen, which then needs no window that is shown.
bool setup_plays_itself(const cli::CommandLine& args);

/// Asks for the folders of the game and of FAF, in the window that is there already. `asked_for`: all was
/// well, and the player can go back to that. Returns the program's exit code if it ends here; otherwise
/// `host_resolution`, `config` and `game_versions` say what was chosen.
std::optional<int> run_setup_screen(const cli::CommandLine& args, bool asked_for,
                                    const std::unique_ptr<platform::PlatformPaths>& host_paths,
                                    HostConfigResolution& host_resolution,
                                    const config::ValidationReport& host_report,
                                    renderer::Renderer* boot_renderer, StartNotice& start_notice,
                                    AppRuntime& app, lua::InitConfig& config,
                                    content::GameVersions& game_versions);

} // namespace osc
