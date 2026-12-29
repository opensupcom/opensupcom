#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <string>
#include <string_view>
#include <vector>

// The files that come with the program for the setup screen, as its manifest lists them. By
// real paths, because without the game there are no mounted files and none of its fonts. A list
// and not all that is in the folder, so that the check of licences sees each. All paths are
// within the bundle and never by the working directory.

namespace osc::bootstrap {

struct BootstrapAsset {
    std::string role;                 // "font" / "image" / "music"
    std::string name;                 // "body", "mark", "panel_brd_ul", ...
    std::filesystem::path path;       // absolute, real filesystem

    // What is in the file. Not for "music", which is read from `path` while it plays.
    std::vector<unsigned char> bytes;

    // The picture itself, for "image" only.
    int width = 0;
    int height = 0;
    std::vector<unsigned char> rgba;  // width*height*4, straight alpha

    bool decoded() const {
        return width > 0 && height > 0 &&
               rgba.size() == static_cast<std::size_t>(width) * height * 4;
    }
};

struct BootstrapScript {
    std::filesystem::path path;
    std::string source;
    // "@<path>", so that errors name the file.
    std::string chunk_name;
};

struct BootstrapResources {
    bool ok = false;
    std::string error;  // empty when ok

    std::filesystem::path root;  // resource_dir()/bootstrap
    int version = 0;

    // Run in this order in one environment.
    std::vector<BootstrapScript> scripts;
    std::vector<BootstrapAsset> assets;

    // From `colour`, as 0xRRGGBBAA. May be empty: the code has its own.
    std::map<std::string, std::uint32_t, std::less<>> colours;

    // From `text`, in units of the layout. May be empty: the code has its own.
    std::map<std::string, int, std::less<>> text_sizes;

    const BootstrapAsset* asset(std::string_view role,
                                std::string_view name) const;

    // The outline font if there is one, else the bitmap font. The only place that decides this.
    const BootstrapAsset* body_font() const;
    bool has_font() const { return body_font() != nullptr; }

    // `fallback` if the bundle does not name it.
    std::uint32_t colour(std::string_view role, std::uint32_t fallback) const;

    // In units of the layout; `fallback` if the bundle does not name it.
    int text_size(std::string_view role, int fallback) const;
};

// Never throws: what is missing is reported.
BootstrapResources load_bootstrap_resources(
    const std::filesystem::path& resource_dir);

// The copy in the build folder. Only for tests and for runs from there; the finished program
// goes by PlatformPaths::resource_dir().
std::filesystem::path developer_resource_dir();

// Our own init file for the game without FAF. Retail has none, because the list of its archives
// is within the program. The manifest names the same file, and a test compares the two.
std::filesystem::path bundled_retail_init(
    const std::filesystem::path& resource_dir);

}  // namespace osc::bootstrap
