// The folders on Linux, by the XDG rules.

#include "platform/platform_paths.hpp"

#if defined(__linux__)

#include <cstdlib>
#include <system_error>
#include <utility>

namespace osc::platform {
namespace {

std::filesystem::path xdg_config_home() {
    const char* xdg = std::getenv("XDG_CONFIG_HOME");
    // Only if it is absolute.
    if (xdg != nullptr && xdg[0] == '/') {
        return std::filesystem::path(xdg);
    }
    const char* home = std::getenv("HOME");
    if (home == nullptr || home[0] == '\0') return {};
    return std::filesystem::path(home) / ".config";
}

/// Beside the program, where the build puts its files, or where they are once it is installed.
std::filesystem::path own_files() {
    std::error_code ec;
    const auto beside = std::filesystem::read_symlink("/proc/self/exe", ec).parent_path();
    if (!ec && std::filesystem::is_directory(beside / "bootstrap", ec)) return beside;
    return std::filesystem::path(OSC_PACKAGED_PREFIX) / "share" / "opensupcom";
}

class NativePaths : public PlatformPaths {
public:
    NativePaths(std::filesystem::path config_dir,
                std::filesystem::path resource_dir)
        : config_dir_(std::move(config_dir)),
          resource_dir_(std::move(resource_dir)) {}

    std::filesystem::path user_config_dir() const override {
        return config_dir_;
    }
    // Logs are "state" by those rules.
    std::filesystem::path user_log_dir() const override {
        const char* state = std::getenv("XDG_STATE_HOME");
        if (state != nullptr && *state != '\0') {
            return std::filesystem::path(state) / "opensupcom";
        }
        const char* home = std::getenv("HOME");
        if (home != nullptr && *home != '\0') {
            return std::filesystem::path(home) / ".local" / "state" /
                   "opensupcom";
        }
        return config_dir_;
    }
    std::filesystem::path resource_dir() const override {
        return resource_dir_;
    }

private:
    std::filesystem::path config_dir_;
    std::filesystem::path resource_dir_;
};

}  // namespace

bool keep_no_windows() { return false; }

std::unique_ptr<PlatformPaths> make_native_paths() {
    return std::make_unique<NativePaths>(xdg_config_home() / "opensupcom", own_files());
}

}  // namespace osc::platform

#endif  // defined(__linux__)
