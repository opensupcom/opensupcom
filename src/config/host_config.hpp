#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "config/value_source.hpp"

// The program's own settings: what has to be known before any script of the game runs, which
// game to load and how to open the window. Everything else is among the game's settings
// (core/preferences.hpp), and nothing is in both.

namespace osc::config {

// What the user has chosen. GameProfile (core/game_profile.hpp) is what the files turn out to
// be; if the two do not agree the user is told.
enum class ContentProfile {
    Unknown,
    RetailOnly,  // Forged Alliance only. FAF must never block this route.
    Faf,         // FA + FAF data.
};

const char* profile_name(ContentProfile profile);
ContentProfile profile_from_name(std::string_view name);

// Unknown is for a text that is none of these.
enum class LogLevel {
    Unknown,
    Trace,
    Debug,
    Info,
    Warn,
    Error,
};

const char* log_level_name(LogLevel level);
LogLevel log_level_from_name(std::string_view name);

enum class WindowMode { Windowed, Borderless, Fullscreen };

// The other two are one and the same: the system's full screen is a window without a border.
constexpr bool fills_screen(WindowMode mode) { return mode != WindowMode::Windowed; }

// How near the ground is drawn to its heights. The game's options have no such choice.
enum class GroundDetail { Low, Normal, High };

const char* ground_detail_name(GroundDetail detail);
bool ground_detail_from_name(std::string_view name, GroundDetail& out);

// So that "auto" stays "auto" when it is saved.
enum class TriState { Auto, On, Off };

struct ContentConfig {
    Sourced<std::string> fa_path;
    Sourced<std::string> faf_path;
    Sourced<ContentProfile> profile;
};

struct DisplayConfig {
    Sourced<WindowMode> mode;
    Sourced<int> width;
    Sourced<int> height;
    Sourced<std::string> display;
    Sourced<TriState> high_dpi;
    Sourced<double> render_scale;
    Sourced<bool> vsync;
    Sourced<GroundDetail> ground_detail;
};

struct AudioConfig {
    Sourced<bool> enabled;
    Sourced<double> master_volume;
};

struct UiConfig {
    Sourced<std::string> scale;
    Sourced<std::string> language;
};

struct LogConfig {
    // `info` if nothing else is said.
    Sourced<LogLevel> level;
};

// The match beside the drawing, each on a thread of its own, so that no frame waits for the match.
struct MatchConfig {
    Sourced<bool> own_thread;
    // How many milliseconds after a beat is shown the next one begins, 0 to 90. More of them and orders
    // are carried out sooner, but the beat has less time to be ready.
    Sourced<int> begin_later;
};

struct HostConfig {
    // A larger one needs a step that brings old files up. A file with a larger one is never
    // overwritten.
    static constexpr int kSchemaVersion = 1;

    ContentConfig content;
    DisplayConfig display;
    AudioConfig audio;
    UiConfig ui;
    LogConfig log;
    MatchConfig match;
};

// What counts when nothing else is said. Has every field.
HostConfig compiled_defaults();

// One setting: its key, which is also its place in the file, its flag and its variable.
struct FieldSpec {
    std::string_view key;      // "content.faPath" -- canonical, and the JSON path
    std::string_view cli_flag;  // "--fa-path", or empty when not exposed on CLI
    std::string_view env_var;   // "OSC_FA_PATH", or empty when not exposed
};

// Always in this order.
const std::vector<FieldSpec>& field_registry();

// By any of the three names. Null if there is none.
const FieldSpec* find_field(std::string_view key);

}  // namespace osc::config
