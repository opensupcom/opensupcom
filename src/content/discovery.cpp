#include "content/discovery.hpp"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <unordered_set>
#include <vector>

#include "content/discovery_internal.hpp"

namespace osc::content {

namespace {

namespace fs = std::filesystem;

// Every value of a "path" key, in the order of the file.
std::vector<fs::path> extract_vdf_paths(std::string_view text) {
    std::vector<fs::path> paths;
    const std::string needle = "\"path\"";
    std::size_t search = 0;
    while (search < text.size()) {
        const auto key_at = text.find(needle, search);
        if (key_at == std::string_view::npos) break;
        search = key_at + needle.size();

        const auto open = text.find('"', search);
        if (open == std::string_view::npos) break;
        const auto close = text.find('"', open + 1);
        if (close == std::string_view::npos) break;
        search = close + 1;

        // \\ stands for \ in some of these files.
        std::string raw(text.substr(open + 1, close - open - 1));
        std::string unescaped;
        unescaped.reserve(raw.size());
        for (std::size_t i = 0; i < raw.size(); ++i) {
            if (raw[i] == '\\' && i + 1 < raw.size() && raw[i + 1] == '\\') {
                unescaped.push_back('\\');
                ++i;
            } else {
                unescaped.push_back(raw[i]);
            }
        }
        if (!unescaped.empty()) paths.emplace_back(unescaped);
    }
    return paths;
}

std::string_view trim_left(std::string_view s) {
    std::size_t i = 0;
    while (i < s.size() &&
           std::isspace(static_cast<unsigned char>(s[i]))) {
        ++i;
    }
    return s.substr(i);
}

// Nothing if it is not set.
std::optional<std::string> env_path(const char* name) {
    const char* val = std::getenv(name);
    if (!val || !val[0]) return std::nullopt;
    return std::string(val);
}

// $STEAM_LIBRARY_FOLDERS_VDF for tests, else the usual place.
std::optional<fs::path> find_steam_vdf() {
    if (auto p = env_path("OSC_STEAM_LIBRARY_VDF")) return fs::path(*p);

    std::vector<fs::path> candidates;
#if defined(_WIN32)
    if (auto p = env_path("ProgramFiles(x86)")) {
        candidates.emplace_back(*p);
    }
    if (auto p = env_path("ProgramFiles")) {
        candidates.emplace_back(*p);
    }
#elif defined(__APPLE__)
    if (auto home = env_path("HOME")) {
        candidates.emplace_back(*home + "/Library/Application Support/Steam");
    }
#else
    if (auto home = env_path("HOME")) {
        candidates.emplace_back(*home + "/.steam/steam");
        candidates.emplace_back(*home + "/.local/share/Steam");
    }
#endif
    // Steam keeps it twice. The first is the one it goes by.
    for (const auto& root : candidates) {
        for (const char* folder : {"config", "steamapps"}) {
            const auto vdf = root / folder / "libraryfolders.vdf";
            std::error_code ec;
            if (fs::exists(vdf, ec)) return vdf;
        }
    }
    return std::nullopt;
}

// Where the game usually is. Guesses.
std::vector<fs::path> common_fa_install_dirs() {
    std::vector<fs::path> out;
#if defined(_WIN32)
    if (auto p = env_path("ProgramFiles(x86)")) {
        out.emplace_back(*p + "/Steam/steamapps/common/"
                             "Supreme Commander Forged Alliance");
        out.emplace_back(*p + "/GOG Games/"
                             "Supreme Commander Forged Alliance");
    }
#elif defined(__APPLE__)
    if (auto home = env_path("HOME")) {
        out.emplace_back(*home +
                         "/Library/Application Support/Steam/steamapps/common/"
                         "Supreme Commander Forged Alliance");
    }
#else
    if (auto home = env_path("HOME")) {
        out.emplace_back(*home +
                         "/.steam/steam/steamapps/common/"
                         "Supreme Commander Forged Alliance");
        out.emplace_back(*home +
                         "/.local/share/Steam/steamapps/common/"
                         "Supreme Commander Forged Alliance");
    }
#endif
    return out;
}

// Where FAF usually is. Guesses.
std::vector<fs::path> common_faf_data_dirs() {
    std::vector<fs::path> out;
#if defined(_WIN32)
    out.push_back(usual_faf_folder());
    if (auto p = env_path("LOCALAPPDATA")) {
        out.emplace_back(*p + "/FAForever");
    }
#elif defined(__APPLE__)
    if (auto home = env_path("HOME")) {
        out.emplace_back(*home + "/.faforever"); // the client's own (its OsMac.java)
        out.emplace_back(*home + "/Library/Application Support/FAForever");
    }
#else
    if (auto home = env_path("HOME")) {
        out.emplace_back(*home + "/.faforever"); // the client's own (its OsPosix.java)
        out.emplace_back(*home + "/.local/share/FAForever");
    }
#endif
    return out;
}

// FAF's client writes there where the game is. Read as text, not run.
std::optional<fs::path> fa_path_from_faf_root(const fs::path& faf_root) {
    const auto lua = faf_root / "fa_path.lua";
    std::error_code ec;
    if (!fs::exists(lua, ec)) return std::nullopt;
    std::ifstream in(lua);
    if (!in.is_open()) return std::nullopt;
    std::ostringstream buf;
    buf << in.rdbuf();
    const auto parsed = internal::read_fa_path_assignment(buf.str());
    if (!parsed) return std::nullopt;
    auto fa = fs::path(*parsed);
    // With either kind of slash.
    std::error_code exists_ec;
    if (!fs::exists(fa, exists_ec)) return std::nullopt;
    return fa;
}

void push_unique(std::vector<internal::CandidateSource>& v,
                 internal::CandidateSource src) {
    for (const auto& existing : v) {
        if (existing.path == src.path) return;
    }
    v.push_back(std::move(src));
}

}  // namespace

namespace internal {

std::vector<fs::path> parse_library_folders_vdf(std::string_view text) {
    return extract_vdf_paths(text);
}

std::optional<std::string> read_fa_path_assignment(std::string_view lua_text) {
    // The first line `fa_path = ...`.
    std::size_t pos = 0;
    while (pos < lua_text.size()) {
        const auto nl = lua_text.find('\n', pos);
        const auto line = lua_text.substr(
            pos, (nl == std::string_view::npos ? lua_text.size() : nl) - pos);
        pos = (nl == std::string_view::npos ? lua_text.size() : nl + 1);

        const auto trimmed = trim_left(line);
        constexpr std::string_view kKey = "fa_path";
        if (trimmed.size() <= kKey.size() ||
            trimmed.substr(0, kKey.size()) != kKey) {
            continue;
        }
        std::size_t i = kKey.size();
        while (i < trimmed.size() &&
               std::isspace(static_cast<unsigned char>(trimmed[i]))) {
            ++i;
        }
        if (i >= trimmed.size() || trimmed[i] != '=') continue;
        ++i;
        while (i < trimmed.size() &&
               std::isspace(static_cast<unsigned char>(trimmed[i]))) {
            ++i;
        }
        // In either kind of quotes: FAF's client uses the one, and version 0.2 of this program wrote the other.
        if (i >= trimmed.size() ||
            (trimmed[i] != '"' && trimmed[i] != '\'')) {
            continue;
        }
        const char quote = trimmed[i];
        const auto value_open = i + 1;
        const auto value_close = trimmed.find(quote, value_open);
        if (value_close == std::string_view::npos) continue;
        return std::string(trimmed.substr(value_open,
                                           value_close - value_open));
    }
    return std::nullopt;
}

std::vector<CandidateSource> fa_candidate_sources() {
    std::vector<CandidateSource> out;

    // 1. What FAF's client has written, which is the best.
    for (const auto& faf_root : common_faf_data_dirs()) {
        if (auto fa = fa_path_from_faf_root(faf_root)) {
            push_unique(out, {*fa, "FAF client configuration"});
        }
    }

    // 2. Steam's libraries.
    if (const auto vdf = find_steam_vdf()) {
        std::ifstream in(*vdf);
        if (in.is_open()) {
            std::ostringstream buf;
            buf << in.rdbuf();
            for (const auto& lib : parse_library_folders_vdf(buf.str())) {
                push_unique(out, {
                    lib / "steamapps" / "common" /
                        "Supreme Commander Forged Alliance",
                    "Steam library",
                });
            }
        }
    }

    // 3. The usual places.
    for (const auto& dir : common_fa_install_dirs()) {
        push_unique(out, {dir, "common install location"});
    }

    return out;
}

std::vector<CandidateSource> faf_candidate_sources() {
    std::vector<CandidateSource> out;
    for (const auto& dir : common_faf_data_dirs()) {
        push_unique(out, {dir, "common install location"});
    }
    return out;
}

}  // namespace internal

fs::path usual_faf_folder() {
#if defined(_WIN32)
    return fs::path(env_path("ProgramData").value_or("C:/ProgramData")) / "FAForever";
#else
    return {};
#endif
}

std::vector<DiscoveryCandidate> discover(RootKind kind) {
    std::vector<DiscoveryCandidate> out;
    const auto sources = (kind == RootKind::ForgedAlliance)
                             ? internal::fa_candidate_sources()
                             : internal::faf_candidate_sources();

    // Only what is there. A folder that is there and not good is offered, with what is wrong
    // with it.
    const auto present = [](const fs::path& p) {
        std::error_code ec;
        return fs::is_directory(p, ec);
    };

    // Checked, and kept in any case.
    for (const auto& src : sources) {
        if (!present(src.path)) continue;
        DiscoveryCandidate c;
        c.path = src.path;
        c.kind = kind;
        c.how_found = src.how_found;
        c.validation = validate_root(kind, src.path);
        out.push_back(std::move(c));
    }

    // The good ones first, and otherwise as they were.
    std::stable_sort(out.begin(), out.end(),
                     [](const DiscoveryCandidate& a,
                        const DiscoveryCandidate& b) {
                         return a.validation.usable > b.validation.usable;
                     });
    return out;
}

}  // namespace osc::content
