// What several parts of the first start rely on.

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <fstream>
#include <set>
#include <sstream>
#include <string>
#include <vector>

#include "config/host_config.hpp"
#include "config/validation.hpp"
#include "config/value_source.hpp"
#include "content/content_validation.hpp"

using namespace osc::config;

namespace {

std::string read_source_file(const std::string& relative) {
    const std::string path = std::string(OSC_SOURCE_DIR) + "/" + relative;
    std::ifstream in(path);
    REQUIRE(in.is_open());
    std::ostringstream buffer;
    buffer << in.rdbuf();
    return buffer.str();
}

}  // namespace

TEST_CASE("the required system-file list starts with init_loader's array",
          "[first-run][contracts]") {
    // The list of files that the game has to have stands in two places, because osc::content
    // must not use src/lua. So it is read out of init_loader.cpp and compared.
    const std::string source = read_source_file("src/lua/init_loader.cpp");

    const std::string marker = "const char* system_files[] = {";
    const auto begin = source.find(marker);
    REQUIRE(begin != std::string::npos);
    const auto end = source.find("};", begin);
    REQUIRE(end != std::string::npos);

    const std::string block = source.substr(begin + marker.size(),
                                            end - begin - marker.size());

    std::vector<std::string> found;
    for (std::size_t i = 0; i < block.size();) {
        const auto open = block.find('"', i);
        if (open == std::string::npos) break;
        const auto close = block.find('"', open + 1);
        if (close == std::string::npos) break;
        found.push_back(block.substr(open + 1, close - open - 1));
        i = close + 1;
    }

    const auto& declared = osc::content::required_system_files();

    INFO("init_loader.cpp lists " << found.size() << " files, "
         "content_validation.cpp declares " << declared.size());
    REQUIRE_FALSE(found.empty());
    REQUIRE(found.size() < declared.size());

    // In the same order. RuleInit.lua runs more of them itself, and those must not be in the
    // list.
    for (std::size_t i = 0; i < found.size(); ++i) {
        CHECK(found[i] == declared[i]);
    }
    for (std::size_t i = found.size(); i < declared.size(); ++i) {
        INFO(declared[i]);
        CHECK(std::find(found.begin(), found.end(), declared[i]) ==
              found.end());
    }
}

TEST_CASE("the field registry is internally consistent", "[first-run][contracts]") {
    const auto& registry = field_registry();
    REQUIRE_FALSE(registry.empty());

    std::set<std::string_view> keys, flags, vars;
    for (const FieldSpec& spec : registry) {
        INFO("field " << spec.key);

        // It is a path into the JSON as well, so it has a point in it.
        CHECK_FALSE(spec.key.empty());
        CHECK(spec.key.find('.') != std::string_view::npos);
        CHECK(keys.insert(spec.key).second);

        if (!spec.cli_flag.empty()) {
            CHECK(spec.cli_flag.rfind("--", 0) == 0);
            CHECK(flags.insert(spec.cli_flag).second);
        }
        if (!spec.env_var.empty()) {
            // All begin with OSC_.
            CHECK(spec.env_var.rfind("OSC_", 0) == 0);
            CHECK(vars.insert(spec.env_var).second);
        }
    }
}

TEST_CASE("every field is reachable by all three of its spellings",
          "[first-run][contracts]") {
    // The option, the variable and the field of the file are one.
    for (const FieldSpec& spec : field_registry()) {
        INFO("field " << spec.key);
        CHECK(find_field(spec.key) == &spec);
        if (!spec.cli_flag.empty()) CHECK(find_field(spec.cli_flag) == &spec);
        if (!spec.env_var.empty())  CHECK(find_field(spec.env_var) == &spec);
    }
    CHECK(find_field("no.such.field") == nullptr);
}

TEST_CASE("names OSC_FA_PATH, OSC_FAF_PATH and OSC_PROFILE",
          "[first-run][contracts]") {
    // These three are the least.
    for (const char* name : {"OSC_FA_PATH", "OSC_FAF_PATH", "OSC_PROFILE"}) {
        INFO(name);
        REQUIRE(find_field(name) != nullptr);
    }
}

TEST_CASE("compiled defaults are complete and safe", "[first-run][contracts]") {
    // Every field has a value from the beginning, so nobody needs another one.
    const HostConfig cfg = compiled_defaults();

    CHECK(cfg.content.fa_path.source == ValueSource::CompiledDefault);
    CHECK(cfg.content.faf_path.source == ValueSource::CompiledDefault);
    CHECK(cfg.content.profile.source == ValueSource::CompiledDefault);
    CHECK(cfg.display.mode.source == ValueSource::CompiledDefault);
    CHECK(cfg.display.width.source == ValueSource::CompiledDefault);
    CHECK(cfg.display.height.source == ValueSource::CompiledDefault);
    CHECK(cfg.display.display.source == ValueSource::CompiledDefault);
    CHECK(cfg.display.high_dpi.source == ValueSource::CompiledDefault);
    CHECK(cfg.display.render_scale.source == ValueSource::CompiledDefault);
    CHECK(cfg.display.vsync.source == ValueSource::CompiledDefault);
    CHECK(cfg.audio.enabled.source == ValueSource::CompiledDefault);
    CHECK(cfg.audio.master_volume.source == ValueSource::CompiledDefault);
    CHECK(cfg.ui.scale.source == ValueSource::CompiledDefault);
    CHECK(cfg.ui.language.source == ValueSource::CompiledDefault);

    // No game is fine.
    CHECK(cfg.content.fa_path.value.empty());
    CHECK(cfg.content.profile.value == ContentProfile::Unknown);

    // In a window that fits on any screen.
    CHECK(cfg.display.mode.value == WindowMode::Windowed);
    CHECK(cfg.display.width.value > 0);
    CHECK(cfg.display.height.value > 0);
    CHECK(cfg.display.width.value <= 1920);
    CHECK(cfg.display.height.value <= 1080);
}

TEST_CASE("ValueSource compares in precedence order", "[first-run][contracts]") {
    // The order of the enum says which counts more.
    CHECK(ValueSource::CommandLine < ValueSource::Environment);
    CHECK(ValueSource::Environment < ValueSource::ConfigFile);
    CHECK(ValueSource::ConfigFile < ValueSource::Discovery);
    CHECK(ValueSource::Discovery < ValueSource::CompiledDefault);
    CHECK(ValueSource::CompiledDefault < ValueSource::Unset);
}

TEST_CASE("a report with only warnings is still ok", "[first-run][contracts]") {
    // A warning does not stop anybody.
    ValidationReport report;
    report.add({"content.fafPath", Severity::Warning, "faf_absent",
                "no FAF data selected", ValueSource::Unset, ""});

    CHECK(report.ok());
    CHECK(report.summary().empty());

    report.add({"content.faPath", Severity::Error, "fa_missing",
                "no FA content", ValueSource::CommandLine, "--fa-path"});
    CHECK_FALSE(report.ok());
    CHECK_FALSE(report.summary().empty());
}
