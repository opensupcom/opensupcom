// Which setting counts: the command line, the environment, the file, what was found, and what
// the program itself has. By places made here, so nothing of this computer matters.

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "config/host_config.hpp"
#include "config/resolver.hpp"
#include "config/validation.hpp"

using namespace osc::config;

namespace {

// One place, which notes what it was asked for.
class FakeLayer : public ConfigLayer {
public:
    FakeLayer(ValueSource source, std::map<std::string, std::string> values)
        : source_(source), values_(std::move(values)) {}

    ValueSource source() const override { return source_; }

    std::optional<std::string> lookup(std::string_view key) const override {
        ++lookups_;
        const auto it = values_.find(std::string(key));
        if (it == values_.end()) return std::nullopt;
        return it->second;
    }

    std::string origin(std::string_view key) const override {
        const FieldSpec* spec = find_field(key);
        if (spec == nullptr) return std::string(key);
        switch (source_) {
            case ValueSource::CommandLine: return std::string(spec->cli_flag);
            case ValueSource::Environment: return std::string(spec->env_var);
            default:                       return std::string(spec->key);
        }
    }

    // Nothing is written into it.
    const std::map<std::string, std::string>& values() const { return values_; }

private:
    ValueSource source_;
    std::map<std::string, std::string> values_;
    mutable int lookups_ = 0;
};

// As a text, for the table below.
std::string field_as_string(const HostConfig& cfg, std::string_view key) {
    if (key == "content.faPath")  return cfg.content.fa_path.value;
    if (key == "content.fafPath") return cfg.content.faf_path.value;
    if (key == "content.profile") return profile_name(cfg.content.profile.value);
    if (key == "display.width")   return std::to_string(cfg.display.width.value);
    if (key == "display.height")  return std::to_string(cfg.display.height.value);
    if (key == "display.mode") {
        switch (cfg.display.mode.value) {
            case WindowMode::Windowed:   return "windowed";
            case WindowMode::Borderless: return "borderless";
            case WindowMode::Fullscreen: return "fullscreen";
        }
    }
    if (key == "display.vsync") return cfg.display.vsync.value ? "true" : "false";
    if (key == "display.groundDetail") return ground_detail_name(cfg.display.ground_detail.value);
    if (key == "log.level")    return log_level_name(cfg.log.level.value);
    if (key == "match.ownThread")  return cfg.match.own_thread.value ? "true" : "false";
    if (key == "match.beginLater") return std::to_string(cfg.match.begin_later.value);
    return "<unhandled key in test>";
}

ValueSource field_source(const HostConfig& cfg, std::string_view key) {
    if (key == "content.faPath")  return cfg.content.fa_path.source;
    if (key == "content.fafPath") return cfg.content.faf_path.source;
    if (key == "content.profile") return cfg.content.profile.source;
    if (key == "display.width")   return cfg.display.width.source;
    if (key == "display.height")  return cfg.display.height.source;
    if (key == "display.mode")    return cfg.display.mode.source;
    if (key == "display.vsync")   return cfg.display.vsync.source;
    if (key == "display.groundDetail") return cfg.display.ground_detail.source;
    if (key == "log.level")       return cfg.log.level.source;
    if (key == "match.ownThread")  return cfg.match.own_thread.source;
    if (key == "match.beginLater") return cfg.match.begin_later.source;
    return ValueSource::Unset;
}

struct Row {
    const char* name;
    const char* key;
    // nullptr: it says nothing.
    const char* cli;
    const char* env;
    const char* json;
    const char* discovery;
    const char* expect_value;
    ValueSource expect_source;
};

HostConfig run(const Row& row, ValidationReport& report) {
    std::map<std::string, std::string> cli, env, json, discovery;
    if (row.cli != nullptr)       cli[row.key] = row.cli;
    if (row.env != nullptr)       env[row.key] = row.env;
    if (row.json != nullptr)      json[row.key] = row.json;
    if (row.discovery != nullptr) discovery[row.key] = row.discovery;

    const FakeLayer cli_layer{ValueSource::CommandLine, cli};
    const FakeLayer env_layer{ValueSource::Environment, env};
    const FakeLayer json_layer{ValueSource::ConfigFile, json};
    const FakeLayer discovery_layer{ValueSource::Discovery, discovery};

    return resolve({&cli_layer, &env_layer, &json_layer, &discovery_layer},
                   report);
}

}  // namespace

TEST_CASE("precedence matrix: CLI > environment > JSON > discovery > default",
          "[first-run][precedence]") {
    // These four places, and which one counts.
    const Row rows[] = {
        // -- the folders --
        {"cli beats everything", "content.faPath",
         "/cli/fa", "/env/fa", "/json/fa", "/disc/fa",
         "/cli/fa", ValueSource::CommandLine},
        {"env beats json and discovery", "content.faPath",
         nullptr, "/env/fa", "/json/fa", "/disc/fa",
         "/env/fa", ValueSource::Environment},
        {"json beats discovery", "content.faPath",
         nullptr, nullptr, "/json/fa", "/disc/fa",
         "/json/fa", ValueSource::ConfigFile},
        {"discovery beats the compiled default", "content.faPath",
         nullptr, nullptr, nullptr, "/disc/fa",
         "/disc/fa", ValueSource::Discovery},
        {"compiled default when nothing supplies it", "content.faPath",
         nullptr, nullptr, nullptr, nullptr,
         "", ValueSource::CompiledDefault},

        {"profile: cli wins", "content.profile",
         "retail", "faf", "faf", nullptr,
         "retail", ValueSource::CommandLine},
        {"profile: env wins over json", "content.profile",
         nullptr, "retail", "faf", nullptr,
         "retail", ValueSource::Environment},

        // -- the size --
        {"width: cli wins", "display.width",
         "3840", "2560", "1920", nullptr,
         "3840", ValueSource::CommandLine},
        {"width: env beats json", "display.width",
         nullptr, "2560", "1920", nullptr,
         "2560", ValueSource::Environment},
        {"width: json beats the default", "display.width",
         nullptr, nullptr, "1920", nullptr,
         "1920", ValueSource::ConfigFile},
        {"width: compiled default", "display.width",
         nullptr, nullptr, nullptr, nullptr,
         "1600", ValueSource::CompiledDefault},

        {"mode: cli wins", "display.mode",
         "fullscreen", "borderless", "windowed", nullptr,
         "fullscreen", ValueSource::CommandLine},
        {"mode: json beats the default", "display.mode",
         nullptr, nullptr, "borderless", nullptr,
         "borderless", ValueSource::ConfigFile},

        {"ground detail: the variable beats json", "display.groundDetail",
         nullptr, "high", "low", nullptr,
         "high", ValueSource::Environment},
        {"ground detail: json beats the default", "display.groundDetail",
         nullptr, nullptr, "low", nullptr,
         "low", ValueSource::ConfigFile},

        // vsync can only be set in the file.
        {"vsync: json wins", "display.vsync",
         nullptr, nullptr, "false", nullptr,
         "false", ValueSource::ConfigFile},

        // -- the log --
        {"log.level: cli wins", "log.level",
         "debug", "warn", "error", nullptr,
         "debug", ValueSource::CommandLine},
        {"log.level: env beats json", "log.level",
         nullptr, "warn", "error", nullptr,
         "warn", ValueSource::Environment},
        {"log.level: json beats the default", "log.level",
         nullptr, nullptr, "error", nullptr,
         "error", ValueSource::ConfigFile},
        {"log.level: compiled default is info", "log.level",
         nullptr, nullptr, nullptr, nullptr,
         "info", ValueSource::CompiledDefault},

        // -- the match beside the drawing --
        {"match.ownThread: cli wins", "match.ownThread",
         "off", "on", "true", nullptr,
         "false", ValueSource::CommandLine},
        {"match.ownThread: json beats the default", "match.ownThread",
         nullptr, nullptr, "false", nullptr,
         "false", ValueSource::ConfigFile},
        {"match.beginLater: json beats the default", "match.beginLater",
         nullptr, nullptr, "40", nullptr,
         "40", ValueSource::ConfigFile},
    };

    for (const Row& row : rows) {
        INFO(row.name << " [" << row.key << "]");
        ValidationReport report;
        const HostConfig cfg = run(row, report);

        CHECK(field_as_string(cfg, row.key) == row.expect_value);
        CHECK(field_source(cfg, row.key) == row.expect_source);
        CHECK(report.ok());
    }
}

TEST_CASE("the winning source is recorded with the token a user would edit",
          "[first-run][precedence]") {
    // A message names the place where it can be changed.
    ValidationReport report;

    const FakeLayer cli{ValueSource::CommandLine, {{"content.faPath", "/a"}}};
    const FakeLayer env{ValueSource::Environment, {{"content.faPath", "/b"}}};
    const HostConfig from_cli = resolve({&cli, &env}, report);
    CHECK(from_cli.content.fa_path.origin == "--fa-path");
    CHECK(from_cli.content.fa_path.is_explicit());

    const FakeLayer empty_cli{ValueSource::CommandLine, {}};
    const HostConfig from_env = resolve({&empty_cli, &env}, report);
    CHECK(from_env.content.fa_path.origin == "OSC_FA_PATH");

    // The program's own value has none.
    const FakeLayer silent{ValueSource::Environment, {}};
    const HostConfig defaulted = resolve({&empty_cli, &silent}, report);
    CHECK(defaulted.content.fa_path.origin.empty());
    CHECK_FALSE(defaulted.content.fa_path.is_explicit());
}

TEST_CASE("an invalid explicit override is reported, not silently replaced",
          "[first-run][precedence]") {
    // One that is wrong is reported, and the next place does not step in.
    ValidationReport report;

    const FakeLayer cli{ValueSource::CommandLine, {{"display.width", "wide"}}};
    const FakeLayer json{ValueSource::ConfigFile, {{"display.width", "1920"}}};
    const HostConfig cfg = resolve({&cli, &json}, report);

    CHECK_FALSE(report.ok());
    CHECK(report.has_code("invalid_value"));

    const auto hits = report.for_field("display.width");
    REQUIRE(hits.size() == 1);
    CHECK(hits[0]->source == ValueSource::CommandLine);
    CHECK(hits[0]->origin == "--width");

    // It has not.
    CHECK(cfg.display.width.value != 1920);
    CHECK(cfg.display.width.source == ValueSource::CompiledDefault);

    // The message has the value and the place.
    const std::string summary = report.summary();
    CHECK(summary.find("--width") != std::string::npos);
    CHECK(summary.find("command-line") != std::string::npos);
}

TEST_CASE("a non-explicit bad value DOES fall through", "[first-run][precedence]") {
    // What was only found is passed over when it is wrong.
    ValidationReport report;

    const FakeLayer discovery{ValueSource::Discovery, {{"display.width", "junk"}}};
    const HostConfig cfg = resolve({&discovery}, report);

    CHECK(cfg.display.width.value == 1600);
    CHECK(cfg.display.width.source == ValueSource::CompiledDefault);
}

TEST_CASE("an empty explicit path is a mistake, not an absent value",
          "[first-run][precedence]") {
    // An option without its value is a mistake.
    ValidationReport report;

    const FakeLayer cli{ValueSource::CommandLine, {{"content.faPath", ""}}};
    const FakeLayer json{ValueSource::ConfigFile, {{"content.faPath", "/json/fa"}}};
    resolve({&cli, &json}, report);

    CHECK_FALSE(report.ok());
    CHECK(report.has_code("empty_value"));
    const auto hits = report.for_field("content.faPath");
    REQUIRE(hits.size() == 1);
    CHECK(hits[0]->origin == "--fa-path");
}

TEST_CASE("an empty OPTIONAL path is absent, not a mistake",
          "[first-run][precedence]") {
    // But without FAF's folder the game can be played, so an empty one is fine there.
    ValidationReport report;
    const FakeLayer json{ValueSource::ConfigFile,
                         {{"content.faPath", "/json/fa"},
                          {"content.fafPath", ""}}};
    const HostConfig cfg = resolve({&json}, report);

    CHECK(report.ok());
    CHECK_FALSE(report.has_code("empty_value"));
    CHECK(cfg.content.fa_path.value == "/json/fa");
    CHECK(cfg.content.faf_path.value.empty());

    // And for the game's it is not.
    ValidationReport required;
    const FakeLayer bad{ValueSource::ConfigFile, {{"content.faPath", ""}}};
    resolve({&bad}, required);
    CHECK(required.has_code("empty_value"));
}

TEST_CASE("an explicitly cleared optional path stays cleared",
          "[first-run][precedence]") {
    // Empty is an answer: nothing else is put there.
    ValidationReport report;
    const FakeLayer cli{ValueSource::CommandLine, {{"content.fafPath", ""}}};
    const FakeLayer json{ValueSource::ConfigFile,
                         {{"content.fafPath", "/json/faf"}}};
    const HostConfig cfg = resolve({&cli, &json}, report);

    CHECK(report.ok());
    CHECK(cfg.content.faf_path.value.empty());
}

TEST_CASE("resolution never writes back into any layer", "[first-run][precedence]") {
    // What the command line says is not written into the file.
    const std::map<std::string, std::string> json_before = {
        {"content.faPath", "/json/fa"},
        {"display.width", "1920"},
    };

    const FakeLayer cli{ValueSource::CommandLine,
                        {{"content.faPath", "/cli/fa"}, {"display.width", "3840"}}};
    const FakeLayer json{ValueSource::ConfigFile, json_before};

    ValidationReport report;
    const HostConfig cfg = resolve({&cli, &json}, report);

    CHECK(cfg.content.fa_path.value == "/cli/fa");
    CHECK(json.values() == json_before);
}

TEST_CASE("layers supplied out of precedence order are refused",
          "[first-run][precedence]") {
    // In the wrong order they are refused.
    ValidationReport report;

    const FakeLayer cli{ValueSource::CommandLine, {{"content.faPath", "/cli"}}};
    const FakeLayer env{ValueSource::Environment, {{"content.faPath", "/env"}}};
    resolve({&env, &cli}, report);

    CHECK_FALSE(report.ok());
    CHECK(report.has_code("layers_out_of_order"));
}

TEST_CASE("an invalid log level is reported, not silently adopted",
          "[first-run][precedence]") {
    // A level that nobody knows is reported.
    ValidationReport report;
    const FakeLayer cli{ValueSource::CommandLine, {{"log.level", "loquacious"}}};
    const FakeLayer json{ValueSource::ConfigFile, {{"log.level", "debug"}}};
    const HostConfig cfg = resolve({&cli, &json}, report);

    CHECK_FALSE(report.ok());
    CHECK(report.has_code("invalid_value"));
    const auto hits = report.for_field("log.level");
    REQUIRE(hits.size() == 1);
    CHECK(hits[0]->source == ValueSource::CommandLine);
    CHECK(hits[0]->origin == "--log-level");

    // And the next place does not step in.
    CHECK(cfg.log.level.value == LogLevel::Info);
    CHECK(cfg.log.level.source == ValueSource::CompiledDefault);

    const std::string summary = report.summary();
    CHECK(summary.find("--log-level") != std::string::npos);
    CHECK(summary.find("trace, debug, info, warn or error") !=
          std::string::npos);
}

TEST_CASE("an invalid log level in config.json falls back to the default",
          "[first-run][precedence]") {
    // In the file as well, but the rest of the file still counts.
    ValidationReport report;
    const FakeLayer json{ValueSource::ConfigFile, {{"log.level", "shouty"}}};
    const HostConfig cfg = resolve({&json}, report);

    CHECK_FALSE(report.ok());
    CHECK(report.has_code("invalid_value"));
    CHECK(cfg.log.level.value == LogLevel::Info);
}

TEST_CASE("the command-line layer claims only registry flags",
          "[first-run][precedence]") {
    // Options that belong to others are left alone.
    const char* argv[] = {"opensupcom", "--fa-path", "/some/fa",
                          "--map",      "/maps/x",   "--ticks", "300"};
    const CommandLineLayer layer(7, argv);

    CHECK(layer.lookup("content.faPath") == std::optional<std::string>{"/some/fa"});

    const auto& rest = layer.unrecognized();
    CHECK(std::find(rest.begin(), rest.end(), "--map") != rest.end());
    CHECK(std::find(rest.begin(), rest.end(), "--ticks") != rest.end());
}

TEST_CASE("a value flag with no value is reported by name",
          "[first-run][precedence]") {
    // The last one without its value is a mistake, too.
    const char* argv[] = {"opensupcom", "--fa-path"};
    const CommandLineLayer layer(2, argv);

    REQUIRE(layer.lookup("content.faPath").has_value());
    CHECK(layer.lookup("content.faPath")->empty());

    ValidationReport report;
    resolve({&layer}, report);
    CHECK(report.has_code("empty_value"));
}
