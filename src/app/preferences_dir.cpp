#include "app/preferences_dir.hpp"

#include <spdlog/fmt/fmt.h>
#include <spdlog/spdlog.h>

#include <cstdlib>
#include <random>
#include <system_error>

namespace osc {

namespace fs = std::filesystem;

namespace {

/// Removed by the static destructor, so on a return from main() and on
/// std::exit(). A run that is killed leaves its folder to the system's own
/// cleaning of the temporary directory.
struct PrivateDir {
    fs::path path;

    PrivateDir() {
        std::error_code ec;
        const fs::path base = fs::temp_directory_path(ec);
        std::random_device random;
        for (int i = 0; i < 100 && !ec && path.empty(); ++i) {
            const fs::path dir =
                base / fmt::format("opensupcom-prefs-{:08x}{:08x}", random(), random());
            // False for one that exists: never somebody else's.
            if (fs::create_directory(dir, ec)) path = dir;
        }
        if (!path.empty())
            fs::permissions(path, fs::perms::owner_all, ec);
    }
    ~PrivateDir() {
        std::error_code ec;
        if (!path.empty()) fs::remove_all(path, ec);
    }
};

} // namespace

fs::path preferences_dir(const fs::path& players, bool nobody_plays) {
    if (!nobody_plays) return players;
    static const PrivateDir own;
    if (own.path.empty()) {
        spdlog::critical("preferences: no temporary folder for this automated run");
        std::exit(1);
    }
    spdlog::info("preferences: automated run, kept in {} until it exits; the "
                 "player's own are not read or written",
                 own.path.string());
    return own.path;
}

} // namespace osc
