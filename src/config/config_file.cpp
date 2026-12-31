// Reads and writes config.json. It is written to a second file in the same folder, flushed and
// then renamed, so there is always a whole one. A file that cannot be read is left alone, and
// so is one from a newer version. What this version does not know is kept and written back.
// Values stay text here, and resolve() (resolver.hpp) says what they mean and whether they are
// in range.

#include "config/config_file.hpp"

#include <nlohmann/json.hpp>

#include <atomic>
#include <cerrno>
#include <charconv>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#if defined(_WIN32)
#include <windows.h>
#else
#include <fcntl.h>
#include <unistd.h>
#endif

namespace osc::config {
namespace {

// -- Texts --
// As resolver.cpp reads and writes them.

bool parse_int_raw(std::string_view raw, int& out) {
    if (raw.empty()) return false;
    const char* begin = raw.data();
    const char* end = raw.data() + raw.size();
    const auto result = std::from_chars(begin, end, out);
    return result.ec == std::errc{} && result.ptr == end;
}

bool parse_double_raw(std::string_view raw, double& out) {
    if (raw.empty()) return false;
    char* end = nullptr;
    errno = 0;
    const double value = std::strtod(raw.data(), &end);
    if (errno != 0 || end != raw.data() + raw.size()) return false;
    out = value;
    return true;
}

bool parse_bool_raw(std::string_view raw, bool& out) {
    if (raw == "true" || raw == "1" || raw == "yes" || raw == "on") {
        out = true;
        return true;
    }
    if (raw == "false" || raw == "0" || raw == "no" || raw == "off") {
        out = false;
        return true;
    }
    return false;
}

bool parse_window_mode_raw(std::string_view raw, WindowMode& out) {
    if (raw == "windowed")   { out = WindowMode::Windowed;   return true; }
    if (raw == "borderless") { out = WindowMode::Borderless; return true; }
    if (raw == "fullscreen") { out = WindowMode::Fullscreen; return true; }
    return false;
}

bool parse_tristate_raw(std::string_view raw, TriState& out) {
    if (raw == "auto") { out = TriState::Auto; return true; }
    bool flag = false;
    if (!parse_bool_raw(raw, flag)) return false;
    out = flag ? TriState::On : TriState::Off;
    return true;
}

const char* window_mode_name(WindowMode mode) {
    switch (mode) {
        case WindowMode::Windowed:   return "windowed";
        case WindowMode::Borderless: return "borderless";
        case WindowMode::Fullscreen: return "fullscreen";
    }
    return "windowed";
}

const char* tristate_name(TriState state) {
    switch (state) {
        case TriState::Auto: return "auto";
        case TriState::On:   return "on";
        case TriState::Off:  return "off";
    }
    return "auto";
}

// As in resolver.cpp.
const char* expectation_for(std::string_view key) {
    if (key == "display.width" || key == "display.height")
        return "expected a whole number of pixels";
    if (key == "display.renderScale" || key == "audio.masterVolume")
        return "expected a number";
    if (key == "display.mode")
        return "expected windowed, borderless or fullscreen";
    if (key == "display.groundDetail")
        return "expected low, normal or high";
    if (key == "display.highDpi" || key == "ui.scale")
        return "expected auto, on or off";
    if (key == "display.vsync" || key == "audio.enabled" || key == "match.ownThread")
        return "expected true or false";
    if (key == "match.beginLater")
        return "expected milliseconds, 0 to 90";
    if (key == "content.profile")
        return "expected retail or faf";
    return "value not accepted";
}

// A plain value as text. Nothing for objects, lists and null.
std::optional<std::string> scalar_to_string(const nlohmann::json& value) {
    if (value.is_string()) return value.get<std::string>();
    if (value.is_boolean()) return value.get<bool>() ? std::string{"true"}
                                                     : std::string{"false"};
    if (value.is_number_integer()) return std::to_string(value.get<long long>());
    if (value.is_number_unsigned()) {
        return std::to_string(value.get<unsigned long long>());
    }
    if (value.is_number_float()) {
        const double d = value.get<double>();
        // 1600.0 becomes "1600".
        if (std::trunc(d) == d && d >= -9.2e18 && d < 9.2e18) {
            return std::to_string(static_cast<long long>(d));
        }
        return value.dump();
    }
    return std::nullopt;
}

// The sections of the file.
constexpr std::string_view kSections[] = {"content", "display", "audio", "ui", "log", "match"};

// Puts a text into the field of that name. False if it cannot be read as that kind; the range
// is not checked here.
bool apply_raw(HostConfig& cfg, std::string_view key, const std::string& raw,
               ValidationReport& report) {
    const auto assign = [&](auto& field, auto value) {
        field.value = std::move(value);
        field.source = ValueSource::ConfigFile;
        field.origin = std::string(key);
    };
    const auto fail = [&]() {
        report.add({std::string(key), Severity::Error, "invalid_value",
                    "'" + raw + "' is not valid: " + expectation_for(key),
                    ValueSource::ConfigFile, std::string(key)});
        return false;
    };

    if (key == "content.faPath" || key == "content.fafPath") {
        assign(key == "content.faPath" ? cfg.content.fa_path
                                       : cfg.content.faf_path,
               raw);
        return true;
    }
    if (key == "content.profile") {
        const ContentProfile profile = profile_from_name(raw);
        if (profile == ContentProfile::Unknown) return fail();
        assign(cfg.content.profile, profile);
        return true;
    }
    if (key == "display.mode") {
        WindowMode mode{};
        if (!parse_window_mode_raw(raw, mode)) return fail();
        assign(cfg.display.mode, mode);
        return true;
    }
    if (key == "display.groundDetail") {
        GroundDetail detail{};
        if (!ground_detail_from_name(raw, detail)) return fail();
        assign(cfg.display.ground_detail, detail);
        return true;
    }
    if (key == "display.width" || key == "display.height") {
        int value = 0;
        if (!parse_int_raw(raw, value)) return fail();
        assign(key == "display.width" ? cfg.display.width
                                      : cfg.display.height,
               value);
        return true;
    }
    if (key == "display.display") {
        assign(cfg.display.display, raw);
        return true;
    }
    if (key == "display.highDpi") {
        TriState state{};
        if (!parse_tristate_raw(raw, state)) return fail();
        assign(cfg.display.high_dpi, state);
        return true;
    }
    if (key == "display.renderScale") {
        double value = 0.0;
        if (!parse_double_raw(raw, value)) return fail();
        assign(cfg.display.render_scale, value);
        return true;
    }
    if (key == "display.vsync" || key == "audio.enabled" || key == "match.ownThread") {
        bool value = false;
        if (!parse_bool_raw(raw, value)) return fail();
        assign(key == "display.vsync"   ? cfg.display.vsync
               : key == "audio.enabled" ? cfg.audio.enabled
                                        : cfg.match.own_thread,
               value);
        return true;
    }
    if (key == "match.beginLater") {
        int value = 0;
        if (!parse_int_raw(raw, value)) return fail();
        assign(cfg.match.begin_later, value);
        return true;
    }
    if (key == "audio.masterVolume") {
        double value = 0.0;
        if (!parse_double_raw(raw, value)) return fail();
        assign(cfg.audio.master_volume, value);
        return true;
    }
    if (key == "ui.scale") {
        assign(cfg.ui.scale, raw);
        return true;
    }
    if (key == "ui.language") {
        assign(cfg.ui.language, raw);
        return true;
    }
    if (key == "log.level") {
        const LogLevel level = log_level_from_name(raw);
        if (level == LogLevel::Unknown) return fail();
        assign(cfg.log.level, level);
        return true;
    }
    return false;
}

// Such as "faPath" of "content".
bool is_known_member(std::string_view section, std::string_view member) {
    std::string key(section);
    key += '.';
    key += member;
    return find_field(key) != nullptr;
}

// Only what came from the file itself. A text that the resolver can read.
std::optional<std::string> raw_string_for(const HostConfig& cfg,
                                          std::string_view key) {
    const auto filed = [](const auto& field) {
        return field.source == ValueSource::ConfigFile;
    };

    if (key == "content.faPath") {
        if (!filed(cfg.content.fa_path)) return std::nullopt;
        return cfg.content.fa_path.value;
    }
    if (key == "content.fafPath") {
        if (!filed(cfg.content.faf_path)) return std::nullopt;
        return cfg.content.faf_path.value;
    }
    if (key == "content.profile") {
        if (!filed(cfg.content.profile)) return std::nullopt;
        return std::string(profile_name(cfg.content.profile.value));
    }
    if (key == "display.mode") {
        if (!filed(cfg.display.mode)) return std::nullopt;
        return std::string(window_mode_name(cfg.display.mode.value));
    }
    if (key == "display.width") {
        if (!filed(cfg.display.width)) return std::nullopt;
        return std::to_string(cfg.display.width.value);
    }
    if (key == "display.height") {
        if (!filed(cfg.display.height)) return std::nullopt;
        return std::to_string(cfg.display.height.value);
    }
    if (key == "display.display") {
        if (!filed(cfg.display.display)) return std::nullopt;
        return cfg.display.display.value;
    }
    if (key == "display.highDpi") {
        if (!filed(cfg.display.high_dpi)) return std::nullopt;
        return std::string(tristate_name(cfg.display.high_dpi.value));
    }
    if (key == "display.renderScale") {
        if (!filed(cfg.display.render_scale)) return std::nullopt;
        return nlohmann::json(cfg.display.render_scale.value).dump();
    }
    if (key == "display.vsync") {
        if (!filed(cfg.display.vsync)) return std::nullopt;
        return cfg.display.vsync.value ? std::string("true")
                                       : std::string("false");
    }
    if (key == "display.groundDetail") {
        if (!filed(cfg.display.ground_detail)) return std::nullopt;
        return std::string(ground_detail_name(cfg.display.ground_detail.value));
    }
    if (key == "audio.enabled") {
        if (!filed(cfg.audio.enabled)) return std::nullopt;
        return cfg.audio.enabled.value ? std::string("true")
                                       : std::string("false");
    }
    if (key == "audio.masterVolume") {
        if (!filed(cfg.audio.master_volume)) return std::nullopt;
        return nlohmann::json(cfg.audio.master_volume.value).dump();
    }
    if (key == "ui.scale") {
        if (!filed(cfg.ui.scale)) return std::nullopt;
        return cfg.ui.scale.value;
    }
    if (key == "ui.language") {
        if (!filed(cfg.ui.language)) return std::nullopt;
        return cfg.ui.language.value;
    }
    if (key == "log.level") {
        if (!filed(cfg.log.level)) return std::nullopt;
        return std::string(log_level_name(cfg.log.level.value));
    }
    if (key == "match.ownThread") {
        if (!filed(cfg.match.own_thread)) return std::nullopt;
        return std::string(cfg.match.own_thread.value ? "true" : "false");
    }
    if (key == "match.beginLater") {
        if (!filed(cfg.match.begin_later)) return std::nullopt;
        return std::to_string(cfg.match.begin_later.value);
    }
    return std::nullopt;
}

// The folder too, or the rename could be lost when the power fails. If that does not work
// nothing is said, since the file is there.
void fsync_directory(const std::filesystem::path& dir) {
#if defined(_WIN32)
    const std::wstring wide = dir.wstring();
    HANDLE handle = CreateFileW(wide.c_str(), FILE_LIST_DIRECTORY,
                                FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                                OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS,
                                nullptr);
    if (handle != INVALID_HANDLE_VALUE) {
        (void)FlushFileBuffers(handle);
        CloseHandle(handle);
    }
#else
    const int fd = ::open(dir.c_str(), O_RDONLY);
    if (fd >= 0) {
        (void)::fsync(fd);
        ::close(fd);
    }
#endif
}

// Nothing if it does not say or cannot be read.
std::optional<int> existing_schema_version(const std::filesystem::path& path) {
    std::error_code ec;
    if (!std::filesystem::exists(path, ec) || ec) return std::nullopt;

    std::ifstream in(path, std::ios::binary);
    if (!in.is_open()) return std::nullopt;
    std::string text;
    {
        std::ostringstream buffer;
        buffer << in.rdbuf();
        text = buffer.str();
    }
    if (in.fail()) return std::nullopt;

    try {
        const nlohmann::json root = nlohmann::json::parse(text);
        if (!root.is_object() || !root.contains("schemaVersion")) {
            return std::nullopt;
        }
        const auto& version = root.at("schemaVersion");
        if (!version.is_number_integer() && !version.is_number_unsigned()) {
            return std::nullopt;
        }
        return version.get<int>();
    } catch (const nlohmann::json::exception&) {
        return std::nullopt;
    }
}

// Only what belongs to the file. A value from the environment or from the program itself must
// not get into it, because it would count from then on.
void write_field(nlohmann::json& doc, const HostConfig& cfg,
                 std::string_view key) {
    const auto filed = [](const auto& field) {
        return field.source == ValueSource::ConfigFile;
    };
    const auto assign = [&](std::string_view section, std::string_view member,
                            nlohmann::json value) {
        doc[std::string(section)][std::string(member)] = std::move(value);
    };

    if (key == "content.faPath") {
        if (filed(cfg.content.fa_path)) assign("content", "faPath", cfg.content.fa_path.value);
    } else if (key == "content.fafPath") {
        if (filed(cfg.content.faf_path)) assign("content", "fafPath", cfg.content.faf_path.value);
    } else if (key == "content.profile") {
        // The loader would not take it.
        if (filed(cfg.content.profile) &&
            cfg.content.profile.value != ContentProfile::Unknown) {
            assign("content", "profile",
                   profile_name(cfg.content.profile.value));
        }
    } else if (key == "display.mode") {
        if (filed(cfg.display.mode)) assign("display", "mode", window_mode_name(cfg.display.mode.value));
    } else if (key == "display.width") {
        if (filed(cfg.display.width)) assign("display", "width", cfg.display.width.value);
    } else if (key == "display.height") {
        if (filed(cfg.display.height)) assign("display", "height", cfg.display.height.value);
    } else if (key == "display.display") {
        if (filed(cfg.display.display)) assign("display", "display", cfg.display.display.value);
    } else if (key == "display.highDpi") {
        if (filed(cfg.display.high_dpi)) assign("display", "highDpi", tristate_name(cfg.display.high_dpi.value));
    } else if (key == "display.renderScale") {
        if (filed(cfg.display.render_scale)) assign("display", "renderScale", cfg.display.render_scale.value);
    } else if (key == "display.vsync") {
        if (filed(cfg.display.vsync)) assign("display", "vsync", cfg.display.vsync.value);
    } else if (key == "display.groundDetail") {
        if (filed(cfg.display.ground_detail)) assign("display", "groundDetail", ground_detail_name(cfg.display.ground_detail.value));
    } else if (key == "audio.enabled") {
        if (filed(cfg.audio.enabled)) assign("audio", "enabled", cfg.audio.enabled.value);
    } else if (key == "audio.masterVolume") {
        if (filed(cfg.audio.master_volume)) assign("audio", "masterVolume", cfg.audio.master_volume.value);
    } else if (key == "ui.scale") {
        if (filed(cfg.ui.scale)) assign("ui", "scale", cfg.ui.scale.value);
    } else if (key == "ui.language") {
        if (filed(cfg.ui.language)) assign("ui", "language", cfg.ui.language.value);
    } else if (key == "log.level") {
        // The loader would not take it.
        if (filed(cfg.log.level) && cfg.log.level.value != LogLevel::Unknown) {
            assign("log", "level", log_level_name(cfg.log.level.value));
        }
    } else if (key == "match.ownThread") {
        if (filed(cfg.match.own_thread)) assign("match", "ownThread", cfg.match.own_thread.value);
    } else if (key == "match.beginLater") {
        if (filed(cfg.match.begin_later)) assign("match", "beginLater", cfg.match.begin_later.value);
    }
}

}  // namespace

const char* load_status_name(LoadStatus status) {
    switch (status) {
        case LoadStatus::Absent:     return "absent";
        case LoadStatus::Loaded:     return "loaded";
        case LoadStatus::Migrated:   return "migrated";
        case LoadStatus::TooNew:     return "too-new";
        case LoadStatus::Malformed:  return "malformed";
        case LoadStatus::Unreadable: return "unreadable";
    }
    return "unknown";
}

const char* save_status_name(SaveStatus status) {
    switch (status) {
        case SaveStatus::Ok:              return "ok";
        case SaveStatus::RefusedTooNew:   return "refused-too-new";
        case SaveStatus::WriteFailed:     return "write-failed";
        case SaveStatus::DirectoryFailed: return "directory-failed";
    }
    return "unknown";
}

LoadResult load(const std::filesystem::path& path) {
    LoadResult result;
    // What the file does not say is as the program has it.
    result.config = compiled_defaults();

    std::error_code ec;
    if (!std::filesystem::exists(path, ec)) {
        if (ec) {
            // Whether there is one cannot be told, so this is no first start.
            result.status = LoadStatus::Unreadable;
            result.report.add({"", Severity::Error, "unreadable_file",
                               "config.json exists but could not be checked; "
                               "the file was left untouched",
                               ValueSource::Unset, ""});
            return result;
        }
        return result;  // Absent: the expected first-run state, not an error.
    }

    std::ifstream in(path, std::ios::binary);
    if (!in.is_open()) {
        result.status = LoadStatus::Unreadable;
        result.report.add({"", Severity::Error, "unreadable_file",
                           "config.json exists but could not be read; the "
                           "file was left untouched",
                           ValueSource::Unset, ""});
        return result;
    }
    std::string text;
    {
        std::ostringstream buffer;
        buffer << in.rdbuf();
        text = buffer.str();
    }
    if (in.fail()) {
        // A folder of that name, or one that ends too early.
        result.status = LoadStatus::Unreadable;
        result.report.add({"", Severity::Error, "unreadable_file",
                           "config.json exists but could not be read; the "
                           "file was left untouched",
                           ValueSource::Unset, ""});
        return result;
    }

    const auto malformed = [&](const char* message) {
        result.status = LoadStatus::Malformed;
        result.report.add({"", Severity::Error, "malformed_file", message,
                           ValueSource::Unset, ""});
        return result;
    };

    nlohmann::json root;
    try {
        root = nlohmann::json::parse(text);
    } catch (const nlohmann::json::exception&) {
        return malformed("config.json is not valid JSON; the file was left "
                         "untouched");
    }
    if (!root.is_object()) {
        return malformed("config.json must be a JSON object; the file was "
                         "left untouched");
    }

    int version = 0;
    if (root.contains("schemaVersion")) {
        const auto& version_value = root.at("schemaVersion");
        if (!version_value.is_number_integer() &&
            !version_value.is_number_unsigned()) {
            return malformed("config.json schemaVersion must be a whole "
                             "number; the file was left untouched");
        }
        try {
            version = version_value.get<int>();
        } catch (const nlohmann::json::exception&) {
            return malformed("config.json schemaVersion is out of range; the "
                             "file was left untouched");
        }
    }

    result.file_schema_version = version;
    if (version > HostConfig::kSchemaVersion) {
        // Written by a newer version, so it must not be overwritten. save() checks that again.
        result.status = LoadStatus::TooNew;
        result.report.add(
            {"", Severity::Error, "schema_too_new",
             "config.json schema version " + std::to_string(version) +
                 " is newer than this binary supports (" +
                 std::to_string(HostConfig::kSchemaVersion) +
                 "); the file will not be modified",
             ValueSource::Unset, ""});
        return result;
    }
    if (version < HostConfig::kSchemaVersion) {
        result.status = LoadStatus::Migrated;
        result.report.add(
            {"", Severity::Info, "schema_migrated",
             "config.json schema version " + std::to_string(version) +
                 " is older than the supported " +
                 std::to_string(HostConfig::kSchemaVersion) +
                 "; upgraded in memory",
             ValueSource::Unset, ""});
    } else {
        result.status = LoadStatus::Loaded;
    }

    // What we do not know, where it was found.
    nlohmann::json preserved = nlohmann::json::object();
    for (auto it = root.begin(); it != root.end(); ++it) {
        const bool is_section = [&]() {
            for (std::string_view section : kSections) {
                if (it.key() == section) return true;
            }
            return false;
        }();
        if (it.key() == "schemaVersion" || is_section) continue;
        preserved[it.key()] = it.value();
    }

    for (std::string_view section : kSections) {
        if (!root.contains(section)) continue;
        const auto& section_value = root.at(section);
        if (!section_value.is_object()) {
            // The rest of the file is still good.
            result.report.add(
                {std::string(section), Severity::Error, "wrong_json_type",
                 "config.json section '" + std::string(section) +
                     "' must be a JSON object; its contents were not read",
                 ValueSource::ConfigFile, std::string(section)});
            continue;
        }

        const std::string prefix = std::string(section) + ".";
        for (const FieldSpec& spec : field_registry()) {
            if (spec.key.rfind(prefix, 0) != 0) continue;
            const std::string_view member =
                std::string_view(spec.key).substr(prefix.size());
            if (!section_value.contains(member)) continue;

            const auto raw = scalar_to_string(section_value.at(member));
            if (!raw) {
                result.report.add(
                    {std::string(spec.key), Severity::Error,
                     "wrong_json_type",
                     "config.json field '" + std::string(spec.key) +
                         "' must be a string, number or boolean; the value "
                         "was not read",
                     ValueSource::ConfigFile, std::string(spec.key)});
                continue;
            }
            apply_raw(result.config, spec.key, *raw, result.report);
        }

        for (auto it = section_value.begin(); it != section_value.end(); ++it) {
            if (is_known_member(section, it.key())) continue;
            preserved[std::string(section)][it.key()] = it.value();
        }
    }

    if (!preserved.empty()) {
        result.preserved_unknown_fields = preserved.dump();
    }
    return result;
}

SaveStatus save(const std::filesystem::path& path, const HostConfig& config,
                const std::string& preserved_unknown_fields) {
    // Another program may have written a newer one since. One that cannot be read is
    // overwritten; load() has said so before.
    const auto existing = existing_schema_version(path);
    if (existing && *existing > HostConfig::kSchemaVersion) {
        return SaveStatus::RefusedTooNew;
    }

    const std::filesystem::path parent = path.parent_path();
    if (!parent.empty()) {
        std::error_code ec;
        std::filesystem::create_directories(parent, ec);
        if (ec) return SaveStatus::DirectoryFailed;
    }

    // The version, what load() kept, and what belongs to the file.
    nlohmann::json doc;
    if (!preserved_unknown_fields.empty()) {
        try {
            const nlohmann::json parsed = nlohmann::json::parse(preserved_unknown_fields);
            if (parsed.is_object()) doc = parsed;
        } catch (const nlohmann::json::exception&) {
            // Nothing we have kept.
        }
    }
    if (!doc.is_object()) doc = nlohmann::json::object();
    doc["schemaVersion"] = HostConfig::kSchemaVersion;

    for (const FieldSpec& spec : field_registry()) {
        const std::string section(spec.key.substr(0, spec.key.find('.')));
        if (!doc.contains(section) || !doc[section].is_object()) {
            doc[section] = nlohmann::json::object();
        }
        write_field(doc, config, spec.key);
    }
    const std::string body = doc.dump(2);

    // First to a second file in the same folder, then a rename, which is done at once only
    // there.
    static std::atomic<std::uint64_t> sequence{0};
    std::filesystem::path temp = path;
    temp += ".tmp" + std::to_string(++sequence);

#if defined(_WIN32)
    const std::wstring temp_wide = temp.wstring();
    const std::wstring path_wide = path.wstring();
    HANDLE handle = CreateFileW(temp_wide.c_str(), GENERIC_WRITE, 0, nullptr,
                                CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (handle == INVALID_HANDLE_VALUE) return SaveStatus::WriteFailed;
    DWORD written = 0;
    const BOOL ok = WriteFile(handle, body.data(), static_cast<DWORD>(body.size()),
                              &written, nullptr) &&
                    FlushFileBuffers(handle);
    CloseHandle(handle);
    if (!ok) {
        DeleteFileW(temp_wide.c_str());
        return SaveStatus::WriteFailed;
    }
    if (!MoveFileExW(temp_wide.c_str(), path_wide.c_str(),
                     MOVEFILE_REPLACE_EXISTING)) {
        DeleteFileW(temp_wide.c_str());
        return SaveStatus::WriteFailed;
    }
    fsync_directory(parent);
    return SaveStatus::Ok;
#else
    const int fd = ::open(temp.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0600);
    if (fd < 0) return SaveStatus::WriteFailed;
    const char* cursor = body.data();
    std::size_t remaining = body.size();
    while (remaining > 0) {
        const ssize_t written = ::write(fd, cursor, remaining);
        if (written < 0) {
            if (errno == EINTR) continue;
            ::close(fd);
            ::unlink(temp.c_str());
            return SaveStatus::WriteFailed;
        }
        cursor += written;
        remaining -= static_cast<std::size_t>(written);
    }
    if (::fsync(fd) != 0 || ::close(fd) != 0) {
        ::unlink(temp.c_str());
        return SaveStatus::WriteFailed;
    }
    if (::rename(temp.c_str(), path.c_str()) != 0) {
        ::unlink(temp.c_str());
        return SaveStatus::WriteFailed;
    }
    fsync_directory(parent);
    return SaveStatus::Ok;
#endif
}

ConfigFileLayer::ConfigFileLayer(HostConfig loaded) : loaded_(std::move(loaded)) {}

std::optional<std::string> ConfigFileLayer::lookup(std::string_view key) const {
    // Nothing if the file does not say. "" is a value, and a wrong one for most fields.
    return raw_string_for(loaded_, key);
}

std::string ConfigFileLayer::origin(std::string_view key) const {
    // The key is what one would look for in the file.
    return std::string(key);
}

}  // namespace osc::config
