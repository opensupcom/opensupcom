#include "platform/platform_paths.hpp"

#include <utility>

namespace osc::platform {

// For tests that only have one folder.
std::filesystem::path PlatformPaths::user_log_dir() const {
    return user_config_dir();
}

std::filesystem::path PlatformPaths::user_config_file() const {
    return user_config_dir() / "config.json";
}

namespace {

class FixedPaths : public PlatformPaths {
public:
    FixedPaths(std::filesystem::path config_dir,
               std::filesystem::path resource_dir)
        : config_dir_(std::move(config_dir)),
          resource_dir_(std::move(resource_dir)) {}

    std::filesystem::path user_config_dir() const override { return config_dir_; }
    std::filesystem::path resource_dir() const override { return resource_dir_; }

private:
    std::filesystem::path config_dir_;
    std::filesystem::path resource_dir_;
};

}  // namespace

std::unique_ptr<PlatformPaths> make_fixed_paths(
    std::filesystem::path config_dir, std::filesystem::path resource_dir) {
    return std::make_unique<FixedPaths>(std::move(config_dir),
                                        std::move(resource_dir));
}

}  // namespace osc::platform
