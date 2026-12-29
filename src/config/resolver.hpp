#pragma once

#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "config/host_config.hpp"
#include "config/validation.hpp"
#include "config/value_source.hpp"

// Puts the settings together from where they can come from.

namespace osc::config {

// One place where settings come from: text by key. It does nothing else, so tests can have
// their own. Only resolve() says what a text means.
class ConfigLayer {
public:
    virtual ~ConfigLayer() = default;

    virtual ValueSource source() const = 0;

    // Nothing if it is not there. "" is a value, and a wrong one for most fields.
    virtual std::optional<std::string> lookup(std::string_view key) const = 0;

    // What one would have to change: "--fa-path", "OSC_FA_PATH", "content.faPath". Only for a
    // key that was found.
    virtual std::string origin(std::string_view key) const = 0;
};

// The first in `layers` counts most, and they have to be in that order. What none of them has
// comes from compiled_defaults(). A text that makes no sense is reported by where it came from;
// the search goes on below only if nobody has typed it on purpose.
HostConfig resolve(const std::vector<const ConfigLayer*>& layers,
                   ValidationReport& report);

// -- The places --

// The command line.
class CommandLineLayer : public ConfigLayer {
public:
    CommandLineLayer(int argc, const char* const* argv);

    ValueSource source() const override { return ValueSource::CommandLine; }
    std::optional<std::string> lookup(std::string_view key) const override;
    std::string origin(std::string_view key) const override;

    // All flags that are none of ours, for main.cpp.
    const std::vector<std::string>& unrecognized() const { return unrecognized_; }

private:
    std::vector<std::pair<std::string, std::string>> values_;
    std::vector<std::string> unrecognized_;
};

// The environment: the variables in field_registry() and no others. No file is read for them.
class EnvironmentLayer : public ConfigLayer {
public:
    // For tests. By default the real environment.
    using Getter = std::optional<std::string> (*)(const char* name);
    explicit EnvironmentLayer(Getter getter = nullptr);

    ValueSource source() const override { return ValueSource::Environment; }
    std::optional<std::string> lookup(std::string_view key) const override;
    std::string origin(std::string_view key) const override;

private:
    Getter getter_;
};

}  // namespace osc::config
