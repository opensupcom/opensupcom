#pragma once

#include "config/config_file.hpp"
#include "config/host_config.hpp"
#include "config/validation.hpp"
#include "lua/init_loader.hpp"
#include "platform/platform_paths.hpp"

#include <filesystem>
#include <memory>
#include <string>

namespace osc::cli { class CommandLine; }

namespace osc {

struct HostConfigResolution {
    config::HostConfig config;
    fs::path config_file;
    config::LoadStatus load_status = config::LoadStatus::Absent;
    // What this version does not know, to be written back.
    std::string preserved_unknown_fields;
};

/// The command line, the environment, config.json, what was found, and what the program itself has.
HostConfigResolution resolve_host_config(int argc, char* argv[], const platform::PlatformPaths& paths,
                                         config::ValidationReport& report);

/// --config names another file than the usual one. Everything else stays where it is.
std::unique_ptr<platform::PlatformPaths> with_config_file(std::unique_ptr<platform::PlatformPaths> paths,
                                                          std::filesystem::path file);

lua::InitConfig parse_args(const cli::CommandLine& args);

/// Whether the game begins in full screen: display.mode, but never for pictures or a test.
bool starts_in_full_screen(const cli::CommandLine& args, const config::HostConfig& cfg);

/// What the detail of the ground makes of `ren_ViewError`: twice the error at low, half of it at
/// high.
f32 ground_error_scale(const config::HostConfig& cfg);

/// Which init file, by what was chosen: FAF's own, or ours for the game without FAF, which has none.
/// Empty if --init says so already.
std::filesystem::path derive_init_file(const cli::CommandLine& args, const config::HostConfig& cfg,
                                       const std::filesystem::path& resource_dir);

} // namespace osc
