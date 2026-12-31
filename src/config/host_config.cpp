#include "config/host_config.hpp"

#include <algorithm>

namespace osc::config {

const char* profile_name(ContentProfile profile) {
    switch (profile) {
        case ContentProfile::RetailOnly: return "retail";
        case ContentProfile::Faf:        return "faf";
        case ContentProfile::Unknown:    break;
    }
    return "unknown";
}

ContentProfile profile_from_name(std::string_view name) {
    if (name == "retail") return ContentProfile::RetailOnly;
    if (name == "faf")    return ContentProfile::Faf;
    return ContentProfile::Unknown;
}

const char* log_level_name(LogLevel level) {
    switch (level) {
        case LogLevel::Trace: return "trace";
        case LogLevel::Debug: return "debug";
        case LogLevel::Info:  return "info";
        case LogLevel::Warn:  return "warn";
        case LogLevel::Error: return "error";
        case LogLevel::Unknown: break;
    }
    return "unknown";
}

LogLevel log_level_from_name(std::string_view name) {
    if (name == "trace") return LogLevel::Trace;
    if (name == "debug") return LogLevel::Debug;
    if (name == "info")  return LogLevel::Info;
    if (name == "warn")  return LogLevel::Warn;
    if (name == "error") return LogLevel::Error;
    return LogLevel::Unknown;
}

const char* ground_detail_name(GroundDetail detail) {
    switch (detail) {
        case GroundDetail::Low:    return "low";
        case GroundDetail::Normal: return "normal";
        case GroundDetail::High:   return "high";
    }
    return "normal";
}

bool ground_detail_from_name(std::string_view name, GroundDetail& out) {
    for (const GroundDetail detail : {GroundDetail::Low, GroundDetail::Normal, GroundDetail::High})
        if (name == ground_detail_name(detail)) {
            out = detail;
            return true;
        }
    return false;
}

HostConfig compiled_defaults() {
    HostConfig cfg;

    const auto set = [](auto& field, auto value) {
        field.value = value;
        field.source = ValueSource::CompiledDefault;
        field.origin.clear();  // nothing for a user to go and edit
    };

    // No game is what a first start looks like.
    set(cfg.content.fa_path, std::string{});
    set(cfg.content.faf_path, std::string{});
    set(cfg.content.profile, ContentProfile::Unknown);

    // For a computer that we know nothing about. The mode counts for whoever has never touched
    // the box in the setup screen, and it stands here only: full screen once this is no beta any more.
    set(cfg.display.mode, WindowMode::Windowed);
    set(cfg.display.width, 1600);
    set(cfg.display.height, 900);
    set(cfg.display.display, std::string{"default"});
    set(cfg.display.high_dpi, TriState::Auto);
    set(cfg.display.render_scale, 1.0);
    set(cfg.display.vsync, true);
    set(cfg.display.ground_detail, GroundDetail::High);

    set(cfg.audio.enabled, true);
    set(cfg.audio.master_volume, 0.8);

    set(cfg.ui.scale, std::string{"auto"});
    set(cfg.ui.language, std::string{"auto"});

    // `debug` would write millions of lines.
    set(cfg.log.level, LogLevel::Info);

    // Off until it has been played enough.
    set(cfg.match.own_thread, false);
    set(cfg.match.begin_later, 0);

    return cfg;
}

const std::vector<FieldSpec>& field_registry() {
    // Only what somebody testing the program needs has a flag or a variable. It is
    // --content-profile because --profile is the profiler's.
    static const std::vector<FieldSpec> registry = {
        {"content.faPath",     "--fa-path",        "OSC_FA_PATH"},
        {"content.fafPath",    "--faf-data",       "OSC_FAF_PATH"},
        {"content.profile",    "--content-profile", "OSC_PROFILE"},

        // Enough for a picture from one command.
        {"display.mode",       "--window-mode", "OSC_WINDOW_MODE"},
        {"display.width",      "--width",       "OSC_WIDTH"},
        {"display.height",     "--height",      "OSC_HEIGHT"},

        // For pictures of every step.
        {"display.groundDetail", "", "OSC_GROUND_DETAIL"},

        // Only in the file.
        {"display.display",     "", ""},
        {"display.highDpi",     "", ""},
        {"display.renderScale", "", ""},
        {"display.vsync",       "", ""},
        {"audio.enabled",       "", ""},
        {"audio.masterVolume",  "", ""},
        {"ui.scale",            "", ""},
        {"ui.language",         "", ""},

        // In all three ways.
        {"log.level",       "--log-level", "OSC_LOG_LEVEL"},
        {"match.ownThread",  "--match-thread",      "OSC_MATCH_THREAD"},
        {"match.beginLater", "--match-begin-later", "OSC_MATCH_BEGIN_LATER"},
    };
    return registry;
}

const FieldSpec* find_field(std::string_view key) {
    const auto& registry = field_registry();
    const auto it = std::find_if(
        registry.begin(), registry.end(), [key](const FieldSpec& spec) {
            return spec.key == key ||
                   (!spec.cli_flag.empty() && spec.cli_flag == key) ||
                   (!spec.env_var.empty() && spec.env_var == key);
        });
    return it == registry.end() ? nullptr : &*it;
}

}  // namespace osc::config
