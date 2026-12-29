#include "bootstrap/bootstrap_resources.hpp"

#include <cstring>
#include <fstream>
#include <sstream>
#include <system_error>

#include <spdlog/spdlog.h>

#include "renderer/frame_capture.hpp"  // read_png: zlib-based, already a dep

namespace osc::bootstrap {

namespace {

constexpr const char* kManifestName = "bootstrap.manifest";
constexpr int kSupportedVersion = 1;

// How every PNG begins. Not by the name alone.
constexpr unsigned char kPngSignature[8] = {0x89, 'P',  'N',  'G',
                                            0x0D, 0x0A, 0x1A, 0x0A};

// Our own format, see the file.
constexpr const char* kFontMagic = "oscfont";

std::vector<std::string> split_words(const std::string& line) {
    std::vector<std::string> words;
    std::istringstream in(line);
    std::string word;
    while (in >> word) words.push_back(word);
    return words;
}

bool read_bytes(const std::filesystem::path& path,
                std::vector<unsigned char>& out) {
    std::ifstream in(path, std::ios::binary | std::ios::ate);
    if (!in.is_open()) return false;
    const auto size = in.tellg();
    if (size < 0) return false;
    in.seekg(0, std::ios::beg);
    out.resize(static_cast<size_t>(size));
    if (out.empty()) return true;
    return static_cast<bool>(
        in.read(reinterpret_cast<char*>(out.data()), size));
}

// Nothing outside of the bundle, whatever the manifest says.
bool resolve_in_bundle(const std::filesystem::path& root,
                       const std::string& relative,
                       std::filesystem::path& out, std::string& error) {
    const std::filesystem::path rel(relative);
    if (rel.is_absolute()) {
        error = "manifest path must be relative to the bundle: " + relative;
        return false;
    }
    for (const auto& part : rel) {
        if (part == "..") {
            error = "manifest path escapes the bundle: " + relative;
            return false;
        }
    }
    out = root / rel;
    return true;
}

}  // namespace

const BootstrapAsset* BootstrapResources::asset(std::string_view role,
                                                std::string_view name) const {
    for (const auto& a : assets) {
        if (a.role == role && a.name == name) return &a;
    }
    return nullptr;
}

std::filesystem::path developer_resource_dir() {
#ifdef OSC_BOOTSTRAP_DEV_RESOURCE_DIR
    return std::filesystem::path(OSC_BOOTSTRAP_DEV_RESOURCE_DIR);
#else
    return {};
#endif
}

const BootstrapAsset* BootstrapResources::body_font() const {
    if (const BootstrapAsset* outline = asset("font", "body")) return outline;
    return asset("font", "bodyBitmap");
}

std::filesystem::path bundled_retail_init(
    const std::filesystem::path& resource_dir) {
    if (resource_dir.empty()) return {};
    return resource_dir / "bootstrap" / "lua" / "init_retail.lua";
}

std::uint32_t BootstrapResources::colour(std::string_view role,
                                         std::uint32_t fallback) const {
    const auto it = colours.find(role);
    return it == colours.end() ? fallback : it->second;
}

int BootstrapResources::text_size(std::string_view role, int fallback) const {
    const auto it = text_sizes.find(role);
    return it == text_sizes.end() ? fallback : it->second;
}

BootstrapResources load_bootstrap_resources(
    const std::filesystem::path& resource_dir) {
    BootstrapResources res;
    res.root = resource_dir / "bootstrap";

    const std::filesystem::path manifest_path = res.root / kManifestName;
    std::ifstream manifest(manifest_path);
    if (!manifest.is_open()) {
        res.error = "no bundled setup resources at " + manifest_path.string();
        return res;
    }

    std::string line;
    int line_no = 0;
    while (std::getline(manifest, line)) {
        ++line_no;
        // As in the Lua that comes with it.
        const auto hash = line.find('#');
        if (hash != std::string::npos) line.erase(hash);
        const auto words = split_words(line);
        if (words.empty()) continue;

        const std::string& directive = words[0];
        const auto fail = [&](const std::string& why) {
            res.error = manifest_path.string() + ":" + std::to_string(line_no) +
                        ": " + why;
        };

        if (directive == "version") {
            if (words.size() != 2) { fail("version takes one argument"); return res; }
            res.version = std::stoi(words[1]);
            if (res.version != kSupportedVersion) {
                fail("unsupported manifest version " + words[1]);
                return res;
            }
        } else if (directive == "lua") {
            if (words.size() != 2) { fail("lua takes one path"); return res; }
            BootstrapScript script;
            std::string why;
            if (!resolve_in_bundle(res.root, words[1], script.path, why)) {
                fail(why);
                return res;
            }
            std::ifstream in(script.path, std::ios::binary);
            if (!in.is_open()) {
                fail("missing bundled script " + script.path.string());
                return res;
            }
            std::ostringstream body;
            body << in.rdbuf();
            script.source = body.str();
            script.chunk_name = "@" + script.path.string();
            res.scripts.push_back(std::move(script));
        } else if (directive == "init") {
            // The init file is not run here but much later, by InitLoader. It is in the list so
            // that the check of the package knows of it.
            if (words.size() != 3) {
                fail("init takes a name and a path");
                return res;
            }
            BootstrapAsset asset;
            asset.role = "init";
            asset.name = words[1];
            std::string why;
            if (!resolve_in_bundle(res.root, words[2], asset.path, why)) {
                fail(why);
                return res;
            }
            if (!std::filesystem::exists(asset.path)) {
                fail("missing bundled asset " + asset.path.string());
                return res;
            }
            res.assets.push_back(std::move(asset));
        } else if (directive == "music") {
            // Only its path: music is read while it plays.
            if (words.size() != 3) {
                fail("music takes a name and a path");
                return res;
            }
            BootstrapAsset asset;
            asset.role = "music";
            asset.name = words[1];
            std::string why;
            if (!resolve_in_bundle(res.root, words[2], asset.path, why)) {
                fail(why);
                return res;
            }
            char magic[4] = {};
            std::ifstream in(asset.path, std::ios::binary);
            if (!in.is_open() || !in.read(magic, sizeof(magic))) {
                fail("missing bundled asset " + asset.path.string());
                return res;
            }
            if (std::memcmp(magic, "OggS", sizeof(magic)) != 0) {
                fail(asset.path.string() + " is not an Ogg stream");
                return res;
            }
            res.assets.push_back(std::move(asset));
        } else if (directive == "font" || directive == "image") {
            if (words.size() != 3) {
                fail(directive + " takes a name and a path");
                return res;
            }
            BootstrapAsset asset;
            asset.role = directive;
            asset.name = words[1];
            std::string why;
            if (!resolve_in_bundle(res.root, words[2], asset.path, why)) {
                fail(why);
                return res;
            }
            if (!read_bytes(asset.path, asset.bytes)) {
                fail("missing bundled asset " + asset.path.string());
                return res;
            }
            if (directive == "image") {
                if (asset.bytes.size() < sizeof(kPngSignature) ||
                    std::memcmp(asset.bytes.data(), kPngSignature,
                                sizeof(kPngSignature)) != 0) {
                    fail(asset.path.string() + " is not a PNG");
                    return res;
                }
                // Now, so that a damaged file is reported with the others.
                osc::u32 w = 0, h = 0;
                if (!osc::renderer::read_png(asset.path.string(), asset.rgba,
                                             w, h)) {
                    fail(asset.path.string() + " is not a decodable PNG");
                    return res;
                }
                asset.width = static_cast<int>(w);
                asset.height = static_cast<int>(h);
            } else {
                // Our own bitmap font, or TrueType. By how the file begins.
                const std::string magic(kFontMagic);
                const bool is_oscfont =
                    asset.bytes.size() >= magic.size() &&
                    std::memcmp(asset.bytes.data(), magic.data(),
                                magic.size()) == 0;

                // 0x00010000 or "true".
                bool is_truetype = false;
                bool is_cff = false;
                if (asset.bytes.size() >= 4) {
                    const unsigned char* m = asset.bytes.data();
                    is_truetype = (m[0] == 0x00 && m[1] == 0x01 &&
                                   m[2] == 0x00 && m[3] == 0x00) ||
                                  std::memcmp(m, "true", 4) == 0 ||
                                  std::memcmp(m, "ttcf", 4) == 0;
                    // OTTO has outlines of another kind, which stb_truetype reads only in part.
                    // So it is refused by name.
                    is_cff = std::memcmp(m, "OTTO", 4) == 0;
                }

                if (is_cff) {
                    fail(asset.path.string() +
                         " has CFF/PostScript outlines (OTTO); export it as a "
                         ".ttf with TrueType outlines");
                    return res;
                }
                if (!is_oscfont && !is_truetype) {
                    fail(asset.path.string() +
                         " is neither an oscfont nor a TrueType font");
                    return res;
                }
            }
            res.assets.push_back(std::move(asset));
        } else if (directive == "text") {
            // `text <role> <units>`: a size in the units of the layout, the same on every
            // display. A role that nobody knows is kept.
            if (words.size() != 3) {
                fail("text takes a role and a size in layout units");
                return res;
            }
            int units = 0;
            try {
                units = std::stoi(words[2]);
            } catch (const std::exception&) {
                fail("text '" + words[1] + "': expected a number, got '" +
                     words[2] + "'");
                return res;
            }
            // Nothing else can be read; the layout is 900 units high.
            if (units <= 0 || units > 200) {
                fail("text '" + words[1] + "': size " + words[2] +
                     " is out of range (1..200 layout units)");
                return res;
            }
            res.text_sizes[words[1]] = units;
        } else if (directive == "colour") {
            // `colour <role> <value>`. A role that nobody knows is kept.
            if (words.size() != 3) {
                fail("colour takes a role and RRGGBB or RRGGBBAA");
                return res;
            }
            const std::string& hex = words[2];
            if (hex.size() != 6 && hex.size() != 8) {
                fail("colour '" + words[1] + "': expected RRGGBB or RRGGBBAA, "
                     "got '" + hex + "'");
                return res;
            }
            if (hex.find_first_not_of("0123456789abcdefABCDEF") !=
                std::string::npos) {
                fail("colour '" + words[1] + "': '" + hex + "' is not hex");
                return res;
            }
            std::uint32_t value =
                static_cast<std::uint32_t>(std::stoul(hex, nullptr, 16));
            if (hex.size() == 6) value = (value << 8) | 0xFFu;  // opaque
            res.colours[words[1]] = value;
        } else {
            fail("unknown directive '" + directive + "'");
            return res;
        }
    }

    if (res.version == 0) {
        res.error = manifest_path.string() + ": no version directive";
        return res;
    }
    if (res.scripts.empty()) {
        res.error = manifest_path.string() + ": names no Lua scripts";
        return res;
    }
    // Without any font nothing can be shown, so this is said here. Any will do: the bitmap font
    // is there for when the other one is missing.
    if (!res.has_font()) {
        res.error = manifest_path.string() + ": names no font asset";
        return res;
    }

    res.ok = true;
    spdlog::info("first run: bundled setup resources loaded from {} "
                 "({} scripts, {} assets)",
                 res.root.string(), res.scripts.size(), res.assets.size());
    return res;
}

}  // namespace osc::bootstrap
