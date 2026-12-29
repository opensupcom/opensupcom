#pragma once

#include <string>
#include <string_view>

// Where a setting came from, kept with its value, so that a wrong one can be reported by its
// place.

namespace osc::config {

// The first counts most. resolve() compares the numbers, so the order must stay.
enum class ValueSource {
    CommandLine = 0,
    Environment = 1,
    ConfigFile = 2,
    Discovery = 3,
    CompiledDefault = 4,
    Unset = 5,
};

// "command-line", "environment" and so on.
const char* source_name(ValueSource source);

// `origin` is what one would have to change: "--fa-path", "OSC_FA_PATH", "content.faPath".
// Empty for what the program itself has.
template <typename T>
struct Sourced {
    T value{};
    ValueSource source = ValueSource::Unset;
    std::string origin;

    bool is_set() const { return source != ValueSource::Unset; }

    // Somebody has put it there on purpose. If it is wrong it has to be reported.
    bool is_explicit() const {
        return source == ValueSource::CommandLine ||
               source == ValueSource::Environment ||
               source == ValueSource::ConfigFile;
    }
};

}  // namespace osc::config
