#pragma once

#include <filesystem>
#include <memory>

// Where the program reads and where it writes. Its own files may be read-only and are replaced
// by an update; the settings belong to the user and stay. Nothing is written beside the program
// or into the working directory.

namespace osc::platform {

class PlatformPaths {
public:
    virtual ~PlatformPaths() = default;

    // For the settings, by the system's own functions. The caller makes it.
    //   macOS    ~/Library/Application Support/OpenSupcom
    //   Windows  %LOCALAPPDATA%\OpenSupcom
    //   Linux    $XDG_CONFIG_HOME/opensupcom, else ~/.config/opensupcom
    virtual std::filesystem::path user_config_dir() const = 0;

    // For the logs, where the system's users look for them.
    //   macOS    ~/Library/Logs/OpenSupcom
    //   Windows  %LOCALAPPDATA%\OpenSupcom\logs
    //   Linux    $XDG_STATE_HOME/opensupcom, else ~/.local/state/opensupcom
    // If a class does not say, it is user_config_dir().
    // Below, resource_dir(): the files that come with the program,
    // OpenSupcom.app/Contents/Resources on macOS. Never the working directory.
    virtual std::filesystem::path user_log_dir() const;

    virtual std::filesystem::path resource_dir() const = 0;

    // In user_config_dir(), unless --config names another.
    virtual std::filesystem::path user_config_file() const;
};

// Those of this system.
std::unique_ptr<PlatformPaths> make_native_paths();

// Before the first window: macOS is not to bring back the windows of the last run. After a
// crash it would ask whether it should, in a dialog inside glfwInit(), and nothing would be
// seen of the game. True when the system has taken note; false where there is no such thing.
bool keep_no_windows();

// These folders and no others, for --config and for tests.
std::unique_ptr<PlatformPaths> make_fixed_paths(
    std::filesystem::path config_dir, std::filesystem::path resource_dir);

}  // namespace osc::platform
