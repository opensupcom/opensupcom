#include "config/resolver.hpp"

#include <charconv>
#include <cstdlib>
#include <cstring>

namespace osc::config {
namespace {

template <typename T>
void assign(Sourced<T>& field, T value, ValueSource source, std::string origin) {
    field.value = std::move(value);
    field.source = source;
    field.origin = std::move(origin);
}

bool parse_int(const std::string& raw, int& out) {
    if (raw.empty()) return false;
    const char* begin = raw.data();
    const char* end = raw.data() + raw.size();
    const auto result = std::from_chars(begin, end, out);
    return result.ec == std::errc{} && result.ptr == end;
}

bool parse_double(const std::string& raw, double& out) {
    if (raw.empty()) return false;
    // strtod, because not every standard library has std::from_chars for this.
    char* end = nullptr;
    errno = 0;
    const double value = std::strtod(raw.c_str(), &end);
    if (errno != 0 || end != raw.c_str() + raw.size()) return false;
    out = value;
    return true;
}

bool parse_bool(const std::string& raw, bool& out) {
    // Only these words, and an error for anything else.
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

bool parse_window_mode(const std::string& raw, WindowMode& out) {
    if (raw == "windowed")   { out = WindowMode::Windowed;   return true; }
    if (raw == "borderless") { out = WindowMode::Borderless; return true; }
    if (raw == "fullscreen") { out = WindowMode::Fullscreen; return true; }
    return false;
}

bool parse_tristate(const std::string& raw, TriState& out) {
    if (raw == "auto") { out = TriState::Auto; return true; }
    bool flag = false;
    if (!parse_bool(raw, flag)) return false;
    out = flag ? TriState::On : TriState::Off;
    return true;
}

enum class Applied { Accepted, ParseFailed, UnknownKey };

// What would be right, for the message.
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
    if (key == "log.level")
        return "expected trace, debug, info, warn or error";
    return "value not accepted";
}

Applied apply_field(HostConfig& cfg, std::string_view key,
                    const std::string& raw, ValueSource source,
                    std::string origin) {
    if (key == "content.faPath") {
        assign(cfg.content.fa_path, raw, source, std::move(origin));
        return Applied::Accepted;
    }
    if (key == "content.fafPath") {
        assign(cfg.content.faf_path, raw, source, std::move(origin));
        return Applied::Accepted;
    }
    if (key == "content.profile") {
        const ContentProfile profile = profile_from_name(raw);
        if (profile == ContentProfile::Unknown) return Applied::ParseFailed;
        assign(cfg.content.profile, profile, source, std::move(origin));
        return Applied::Accepted;
    }
    if (key == "display.mode") {
        WindowMode mode{};
        if (!parse_window_mode(raw, mode)) return Applied::ParseFailed;
        assign(cfg.display.mode, mode, source, std::move(origin));
        return Applied::Accepted;
    }
    if (key == "display.groundDetail") {
        GroundDetail detail{};
        if (!ground_detail_from_name(raw, detail)) return Applied::ParseFailed;
        assign(cfg.display.ground_detail, detail, source, std::move(origin));
        return Applied::Accepted;
    }
    if (key == "display.width" || key == "display.height") {
        int value = 0;
        if (!parse_int(raw, value) || value <= 0) return Applied::ParseFailed;
        assign(key == "display.width" ? cfg.display.width : cfg.display.height,
               value, source, std::move(origin));
        return Applied::Accepted;
    }
    if (key == "display.display") {
        assign(cfg.display.display, raw, source, std::move(origin));
        return Applied::Accepted;
    }
    if (key == "display.highDpi") {
        TriState state{};
        if (!parse_tristate(raw, state)) return Applied::ParseFailed;
        assign(cfg.display.high_dpi, state, source, std::move(origin));
        return Applied::Accepted;
    }
    if (key == "display.renderScale") {
        double value = 0.0;
        if (!parse_double(raw, value) || value <= 0.0) return Applied::ParseFailed;
        assign(cfg.display.render_scale, value, source, std::move(origin));
        return Applied::Accepted;
    }
    if (key == "display.vsync" || key == "audio.enabled" || key == "match.ownThread") {
        bool value = false;
        if (!parse_bool(raw, value)) return Applied::ParseFailed;
        assign(key == "display.vsync"   ? cfg.display.vsync
               : key == "audio.enabled" ? cfg.audio.enabled
                                        : cfg.match.own_thread,
               value, source, std::move(origin));
        return Applied::Accepted;
    }
    if (key == "match.beginLater") {
        int value = 0;
        if (!parse_int(raw, value) || value < 0 || value > 90) return Applied::ParseFailed;
        assign(cfg.match.begin_later, value, source, std::move(origin));
        return Applied::Accepted;
    }
    if (key == "audio.masterVolume") {
        double value = 0.0;
        if (!parse_double(raw, value) || value < 0.0 || value > 1.0)
            return Applied::ParseFailed;
        assign(cfg.audio.master_volume, value, source, std::move(origin));
        return Applied::Accepted;
    }
    if (key == "ui.scale") {
        assign(cfg.ui.scale, raw, source, std::move(origin));
        return Applied::Accepted;
    }
    if (key == "ui.language") {
        assign(cfg.ui.language, raw, source, std::move(origin));
        return Applied::Accepted;
    }
    if (key == "log.level") {
        const LogLevel level = log_level_from_name(raw);
        if (level == LogLevel::Unknown) return Applied::ParseFailed;
        assign(cfg.log.level, level, source, std::move(origin));
        return Applied::Accepted;
    }
    return Applied::UnknownKey;
}

bool is_path_field(std::string_view key) {
    return key == "content.faPath" || key == "content.fafPath";
}

// Which of them may be empty. Without FAF its path is, and that is no fault.
bool is_optional_path_field(std::string_view key) {
    return key == "content.fafPath";
}

}  // namespace

HostConfig resolve(const std::vector<const ConfigLayer*>& layers,
                   ValidationReport& report) {
    HostConfig cfg = compiled_defaults();

    // They have to come in this order, so it is checked.
    for (std::size_t i = 1; i < layers.size(); ++i) {
        if (layers[i - 1] == nullptr || layers[i] == nullptr) continue;
        if (!(layers[i - 1]->source() < layers[i]->source())) {
            report.add({/*field=*/"", Severity::Error, "layers_out_of_order",
                        "internal: configuration layers were supplied out of "
                        "precedence order",
                        ValueSource::Unset, ""});
            return cfg;
        }
    }

    for (const FieldSpec& spec : field_registry()) {
        for (const ConfigLayer* layer : layers) {
            if (layer == nullptr) continue;

            const std::optional<std::string> raw = layer->lookup(spec.key);
            if (!raw) continue;

            const ValueSource source = layer->source();
            std::string origin = layer->origin(spec.key);

            if (raw->empty() && is_path_field(spec.key)) {
                // Empty is an answer, and a lower layer must not put something there.
                if (is_optional_path_field(spec.key)) break;

                // For all others it is a mistake, and not the same as leaving it out.
                report.add({std::string(spec.key), Severity::Error,
                            "empty_value", "no path given", source, origin});
                break;
            }

            const Applied applied =
                apply_field(cfg, spec.key, *raw, source, origin);

            if (applied == Applied::Accepted) break;

            if (applied == Applied::ParseFailed) {
                report.add({std::string(spec.key), Severity::Error,
                            "invalid_value",
                            std::string("'") + *raw + "' is not valid: " +
                                expectation_for(spec.key),
                            source, origin});

                // Something wrong on the command line or in the environment is reported and not
                // replaced by what a lower layer says, or nobody would find it.
                const bool was_explicit = source == ValueSource::CommandLine ||
                                          source == ValueSource::Environment ||
                                          source == ValueSource::ConfigFile;
                if (was_explicit) break;
            }
        }
    }

    return cfg;
}

CommandLineLayer::CommandLineLayer(int argc, const char* const* argv) {
    for (int i = 1; i < argc; ++i) {
        const char* arg = argv[i];
        if (arg == nullptr) continue;

        const FieldSpec* spec = nullptr;
        for (const FieldSpec& candidate : field_registry()) {
            if (!candidate.cli_flag.empty() && candidate.cli_flag == arg) {
                spec = &candidate;
                break;
            }
        }

        if (spec == nullptr) {
            // Not one of ours; main.cpp has it.
            unrecognized_.emplace_back(arg);
            continue;
        }

        if (i + 1 >= argc) {
            // A flag without its value at the end. Noted as empty, so that it is reported by
            // its name.
            values_.emplace_back(std::string(spec->key), std::string{});
            break;
        }
        values_.emplace_back(std::string(spec->key), std::string(argv[++i]));
    }
}

std::optional<std::string> CommandLineLayer::lookup(std::string_view key) const {
    // The last one counts.
    for (auto it = values_.rbegin(); it != values_.rend(); ++it) {
        if (it->first == key) return it->second;
    }
    return std::nullopt;
}

std::string CommandLineLayer::origin(std::string_view key) const {
    const FieldSpec* spec = find_field(key);
    return spec != nullptr ? std::string(spec->cli_flag) : std::string(key);
}

namespace {
std::optional<std::string> real_getenv(const char* name) {
    const char* value = std::getenv(name);
    if (value == nullptr) return std::nullopt;
    return std::string(value);
}
}  // namespace

EnvironmentLayer::EnvironmentLayer(Getter getter)
    : getter_(getter != nullptr ? getter : &real_getenv) {}

std::optional<std::string> EnvironmentLayer::lookup(std::string_view key) const {
    const FieldSpec* spec = find_field(key);
    if (spec == nullptr || spec->env_var.empty()) return std::nullopt;
    return getter_(std::string(spec->env_var).c_str());
}

std::string EnvironmentLayer::origin(std::string_view key) const {
    const FieldSpec* spec = find_field(key);
    return spec != nullptr ? std::string(spec->env_var) : std::string(key);
}

}  // namespace osc::config
