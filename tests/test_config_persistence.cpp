// The settings file: where it is on each system, versions before and after ours, fields that we
// do not know, fields that are wrong, a write that is broken off, and odd names of folders.
// What cannot be read is never replaced. All of it in OSC_TEST_TMP_DIR.

#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#include "config/config_file.hpp"
#include "config/host_config.hpp"
#include "config/resolver.hpp"
#include "platform/platform_paths.hpp"

using namespace osc::config;
namespace fs = std::filesystem;

#if !defined(_WIN32)
#include <unistd.h>
#endif

namespace {

// A folder for one test, empty at first.
fs::path scratch_dir(const std::string& name) {
    const fs::path dir = fs::path(OSC_TEST_TMP_DIR) / name;
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir, ec);
    REQUIRE(ec == std::error_code{});
    return dir;
}

void write_file(const fs::path& path, const std::string& contents) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    REQUIRE(out.is_open());
    out << contents;
    REQUIRE(out.good());
}

std::string read_file(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    REQUIRE(in.is_open());
    std::ostringstream buffer;
    buffer << in.rdbuf();
    return buffer.str();
}

bool has_temp_litter(const fs::path& dir) {
    for (const fs::directory_entry& entry : fs::directory_iterator(dir)) {
        if (entry.path().filename().string().find(".tmp") != std::string::npos) {
            return true;
        }
    }
    return false;
}

// As in test_host_config_precedence.cpp.
ValueSource field_source(const HostConfig& cfg, std::string_view key) {
    if (key == "content.faPath")       return cfg.content.fa_path.source;
    if (key == "content.fafPath")      return cfg.content.faf_path.source;
    if (key == "content.profile")      return cfg.content.profile.source;
    if (key == "display.mode")         return cfg.display.mode.source;
    if (key == "display.width")        return cfg.display.width.source;
    if (key == "display.height")       return cfg.display.height.source;
    if (key == "display.display")      return cfg.display.display.source;
    if (key == "display.highDpi")      return cfg.display.high_dpi.source;
    if (key == "display.renderScale")  return cfg.display.render_scale.source;
    if (key == "display.vsync")        return cfg.display.vsync.source;
    if (key == "display.groundDetail") return cfg.display.ground_detail.source;
    if (key == "audio.enabled")        return cfg.audio.enabled.source;
    if (key == "audio.masterVolume")   return cfg.audio.master_volume.source;
    if (key == "ui.scale")             return cfg.ui.scale.source;
    if (key == "ui.language")          return cfg.ui.language.source;
    if (key == "log.level")            return cfg.log.level.source;
    if (key == "match.ownThread")      return cfg.match.own_thread.source;
    if (key == "match.beginLater")     return cfg.match.begin_later.source;
    return ValueSource::Unset;
}

std::string field_origin(const HostConfig& cfg, std::string_view key) {
    if (key == "content.faPath")       return cfg.content.fa_path.origin;
    if (key == "content.fafPath")      return cfg.content.faf_path.origin;
    if (key == "content.profile")      return cfg.content.profile.origin;
    if (key == "display.mode")         return cfg.display.mode.origin;
    if (key == "display.width")        return cfg.display.width.origin;
    if (key == "display.height")       return cfg.display.height.origin;
    if (key == "display.display")      return cfg.display.display.origin;
    if (key == "display.highDpi")      return cfg.display.high_dpi.origin;
    if (key == "display.renderScale")  return cfg.display.render_scale.origin;
    if (key == "display.vsync")        return cfg.display.vsync.origin;
    if (key == "display.groundDetail") return cfg.display.ground_detail.origin;
    if (key == "audio.enabled")        return cfg.audio.enabled.origin;
    if (key == "audio.masterVolume")   return cfg.audio.master_volume.origin;
    if (key == "ui.scale")             return cfg.ui.scale.origin;
    if (key == "ui.language")          return cfg.ui.language.origin;
    if (key == "log.level")            return cfg.log.level.origin;
    if (key == "match.ownThread")      return cfg.match.own_thread.origin;
    if (key == "match.beginLater")     return cfg.match.begin_later.origin;
    return {};
}

}  // namespace

TEST_CASE("fixed paths never consult the environment", "[first-run][persistence]") {
    // All tests here use this to keep away from anybody's own settings.
    const auto paths = osc::platform::make_fixed_paths("/tmp/osc-config",
                                                       "/tmp/osc-resources");
    REQUIRE(paths != nullptr);
    CHECK(paths->user_config_dir() == std::filesystem::path("/tmp/osc-config"));
    CHECK(paths->resource_dir() == std::filesystem::path("/tmp/osc-resources"));
    CHECK(paths->user_config_file() ==
          std::filesystem::path("/tmp/osc-config/config.json"));
}

TEST_CASE("an absent file is first run, not an error", "[first-run][persistence]") {
    const fs::path file = scratch_dir("absent") / "config.json";

    const LoadResult result = load(file);

    CHECK(result.status == LoadStatus::Absent);
    CHECK(load_status_name(result.status) == std::string("absent"));
    CHECK(result.file_schema_version == 0);
    CHECK(result.preserved_unknown_fields.empty());
    CHECK(result.report.ok());

    // With the program's own values it can start.
    CHECK(result.config.content.fa_path.source == ValueSource::CompiledDefault);
    CHECK(result.config.display.vsync.source == ValueSource::CompiledDefault);
    CHECK(result.config.content.profile.value == ContentProfile::Unknown);
}

TEST_CASE("every loaded field is attributed to the config file",
          "[first-run][persistence]") {
    // An error names the field and the file.
    const fs::path file = scratch_dir("attribution") / "config.json";
    write_file(file, R"({
        "schemaVersion": 1,
        "content": {"faPath": "/Games/FA", "fafPath": "/Games/FAF", "profile": "faf"},
        "display": {"mode": "borderless", "width": 2560, "height": 1440,
                    "display": "DP-1", "highDpi": "auto", "renderScale": 0.8,
                    "vsync": false, "groundDetail": "high"},
        "audio": {"enabled": true, "masterVolume": 0.65},
        "ui": {"scale": "on", "language": "en"},
        "log": {"level": "debug"},
        "match": {"ownThread": true, "beginLater": 40}
    })");

    const LoadResult result = load(file);

    REQUIRE(result.status == LoadStatus::Loaded);
    CHECK(result.report.ok());
    CHECK(result.file_schema_version == HostConfig::kSchemaVersion);

    for (const FieldSpec& spec : field_registry()) {
        INFO("field " << spec.key);
        CHECK(field_source(result.config, spec.key) == ValueSource::ConfigFile);
        CHECK(field_origin(result.config, spec.key) == spec.key);
    }

    // Typed once, at the load seam, into the types the resolver expects.
    CHECK(result.config.content.fa_path.value == "/Games/FA");
    CHECK(result.config.content.profile.value == ContentProfile::Faf);
    CHECK(result.config.display.mode.value == WindowMode::Borderless);
    CHECK(result.config.display.width.value == 2560);
    CHECK(result.config.display.height.value == 1440);
    CHECK(result.config.display.render_scale.value == 0.8);
    CHECK_FALSE(result.config.display.vsync.value);
    CHECK(result.config.display.ground_detail.value == GroundDetail::High);
    CHECK(result.config.audio.enabled.value);
    CHECK(result.config.audio.master_volume.value == 0.65);
    CHECK(result.config.ui.scale.value == "on");
    CHECK(result.config.ui.language.value == "en");
    CHECK(result.config.log.level.value == LogLevel::Debug);
    CHECK(result.config.match.own_thread.value);
    CHECK(result.config.match.begin_later.value == 40);
}

TEST_CASE("fields the file does not set stay compiled defaults",
          "[first-run][persistence]") {
    const fs::path file = scratch_dir("minimal") / "config.json";
    write_file(file, R"({"schemaVersion": 1, "display": {"width": 1920}})");

    const LoadResult result = load(file);
    REQUIRE(result.status == LoadStatus::Loaded);
    CHECK(result.report.ok());

    CHECK(result.config.display.width.value == 1920);
    CHECK(result.config.display.width.source == ValueSource::ConfigFile);

    CHECK(result.config.display.vsync.source == ValueSource::CompiledDefault);
    CHECK(result.config.content.fa_path.source == ValueSource::CompiledDefault);
    CHECK(result.config.display.render_scale.source == ValueSource::CompiledDefault);
    // As long as nobody says otherwise.
    CHECK(result.config.log.level.value == LogLevel::Info);
    CHECK(result.config.log.level.source == ValueSource::CompiledDefault);
}

TEST_CASE("a version-less file is treated as older and migrated in memory",
          "[first-run][persistence]") {
    // Without a version it is an older file, and is read.
    const fs::path file = scratch_dir("versionless") / "config.json";
    write_file(file, R"({"content": {"faPath": "/FA", "profile": "retail"}})");

    const LoadResult result = load(file);

    CHECK(result.status == LoadStatus::Migrated);
    CHECK(load_status_name(result.status) == std::string("migrated"));
    CHECK(result.file_schema_version == 0);
    CHECK(result.config.content.fa_path.value == "/FA");
    CHECK(result.config.content.profile.value == ContentProfile::RetailOnly);
    CHECK(result.report.has_code("schema_migrated"));
    CHECK(result.report.ok());
}

TEST_CASE("an older schema upgrades in memory and on the next save",
          "[first-run][persistence]") {
    const fs::path file = scratch_dir("migrate") / "config.json";
    write_file(file,
               R"({"schemaVersion": 0, "content": {"faPath": "/FA", "profile": "retail"}})");

    const LoadResult loaded = load(file);
    REQUIRE(loaded.status == LoadStatus::Migrated);
    CHECK(loaded.config.content.fa_path.value == "/FA");

    const SaveStatus saved = save(file, loaded.config, "");
    REQUIRE(saved == SaveStatus::Ok);

    // The next load sees the current schema and the same values.
    const LoadResult reloaded = load(file);
    CHECK(reloaded.status == LoadStatus::Loaded);
    CHECK(reloaded.file_schema_version == HostConfig::kSchemaVersion);
    CHECK(reloaded.config.content.fa_path.value == "/FA");
    CHECK(reloaded.config.content.profile.value == ContentProfile::RetailOnly);
}

TEST_CASE("a newer schema is refused at load and never overwritten at save",
          "[first-run][persistence]") {
    // A newer file is read as far as possible and never written, also when it was not read
    // before.
    const fs::path file = scratch_dir("toonew") / "config.json";
    write_file(file, R"({"schemaVersion": 9, "content": {"faPath": "/newer"}})");
    const std::string before = read_file(file);

    const LoadResult loaded = load(file);
    REQUIRE(loaded.status == LoadStatus::TooNew);
    CHECK(load_status_name(loaded.status) == std::string("too-new"));
    CHECK(loaded.file_schema_version == 9);
    CHECK_FALSE(loaded.report.ok());
    CHECK(loaded.report.has_code("schema_too_new"));
    CHECK(loaded.config.content.fa_path.source == ValueSource::CompiledDefault);

    // load() never touches the file.
    CHECK(read_file(file) == before);

    const SaveStatus saved = save(file, loaded.config, "");
    CHECK(saved == SaveStatus::RefusedTooNew);
    CHECK(save_status_name(saved) == std::string("refused-too-new"));
    CHECK(read_file(file) == before);
}

TEST_CASE("a schemaVersion that is not a whole number is malformed",
          "[first-run][persistence]") {
    const fs::path file = scratch_dir("badversion") / "config.json";
    write_file(file, R"({"schemaVersion": 1.5})");

    const LoadResult result = load(file);

    CHECK(result.status == LoadStatus::Malformed);
    CHECK_FALSE(result.report.ok());
    CHECK(result.report.has_code("malformed_file"));
}

TEST_CASE("unknown fields survive a load/save round trip within a schema version",
          "[first-run][persistence]") {
    // What we do not know comes back as it was, wherever it stands.
    const fs::path file = scratch_dir("roundtrip") / "config.json";
    write_file(file, R"({
        "schemaVersion": 1,
        "content": {"faPath": "/FA", "futureContentField": 42},
        "display": {"width": 1920},
        "futureSection": {"nested": [1, 2, 3]},
        "futureTopLevel": "keep me"
    })");

    const LoadResult first = load(file);
    REQUIRE(first.status == LoadStatus::Loaded);
    REQUIRE_FALSE(first.preserved_unknown_fields.empty());
    REQUIRE(first.config.content.fa_path.value == "/FA");

    const SaveStatus saved = save(file, first.config,
                                  first.preserved_unknown_fields);
    REQUIRE(saved == SaveStatus::Ok);

    const LoadResult second = load(file);
    REQUIRE(second.status == LoadStatus::Loaded);
    CHECK(second.preserved_unknown_fields == first.preserved_unknown_fields);

    // The known fields survived the trip too, alongside the unknown ones.
    CHECK(second.config.content.fa_path.value == "/FA");
    CHECK(second.config.display.width.value == 1920);

    for (const char* token : {"futureContentField", "futureSection",
                              "futureTopLevel", "\"keep me\"", "42"}) {
        INFO("preserved token " << token);
        CHECK(second.preserved_unknown_fields.find(token) != std::string::npos);
    }
}

TEST_CASE("log.level survives a load/save round trip",
          "[first-run][persistence]") {
    // A level that the file has is written again.
    const fs::path file = scratch_dir("loglevel-roundtrip") / "config.json";
    write_file(file, R"({
        "schemaVersion": 1,
        "log": {"level": "warn"}
    })");

    const LoadResult first = load(file);
    REQUIRE(first.status == LoadStatus::Loaded);
    REQUIRE(first.report.ok());
    CHECK(first.config.log.level.value == LogLevel::Warn);

    const SaveStatus saved = save(file, first.config,
                                  first.preserved_unknown_fields);
    REQUIRE(saved == SaveStatus::Ok);

    const LoadResult second = load(file);
    REQUIRE(second.status == LoadStatus::Loaded);
    CHECK(second.config.log.level.value == LogLevel::Warn);
    CHECK(second.config.log.level.source == ValueSource::ConfigFile);
    CHECK(second.preserved_unknown_fields.empty());
}

TEST_CASE("a malformed file is reported and left byte-identical",
          "[first-run][persistence]") {
    // A file that cannot be read stays as it is.
    const fs::path file = scratch_dir("malformed") / "config.json";
    const std::string garbage = R"({"schemaVersion": 1, "content": )";
    write_file(file, garbage);
    const std::string before = read_file(file);

    const LoadResult result = load(file);

    CHECK(result.status == LoadStatus::Malformed);
    CHECK(load_status_name(result.status) == std::string("malformed"));
    CHECK_FALSE(result.report.ok());
    CHECK(result.report.has_code("malformed_file"));

    // The program's own values, all of them.
    CHECK(result.config.content.fa_path.source == ValueSource::CompiledDefault);
    CHECK(result.config.display.width.source == ValueSource::CompiledDefault);
    CHECK(read_file(file) == before);
}

TEST_CASE("a document that is not an object is malformed", "[first-run][persistence]") {
    const fs::path file = scratch_dir("notobject") / "config.json";
    write_file(file, R"([1, 2, 3])");

    const LoadResult result = load(file);
    CHECK(result.status == LoadStatus::Malformed);
    CHECK_FALSE(result.report.ok());
}

TEST_CASE("a field holding a JSON object is reported and not read",
          "[first-run][persistence]") {
    // One field of a wrong kind does not spoil the others.
    const fs::path file = scratch_dir("wrongtype") / "config.json";
    write_file(file, R"({
        "schemaVersion": 1,
        "display": {"width": {"nested": true}, "height": 1080}
    })");

    const LoadResult result = load(file);

    CHECK(result.status == LoadStatus::Loaded);
    CHECK_FALSE(result.report.ok());
    CHECK(result.report.has_code("wrong_json_type"));
    CHECK(result.config.display.width.value == 1600);
    CHECK(result.config.display.width.source == ValueSource::CompiledDefault);
    CHECK(result.config.display.height.value == 1080);
    CHECK(result.config.display.height.source == ValueSource::ConfigFile);
}

TEST_CASE("a section that is not an object is reported and not read",
          "[first-run][persistence]") {
    const fs::path file = scratch_dir("badsection") / "config.json";
    write_file(file, R"({
        "schemaVersion": 1,
        "content": "not-an-object",
        "display": {"width": 1920}
    })");

    const LoadResult result = load(file);

    CHECK(result.status == LoadStatus::Loaded);
    CHECK_FALSE(result.report.ok());
    CHECK(result.report.has_code("wrong_json_type"));
    CHECK(result.config.content.fa_path.source == ValueSource::CompiledDefault);
    CHECK(result.config.display.width.value == 1920);
}

TEST_CASE("an unparseable value spelling is reported and the field keeps its default",
          "[first-run][persistence]") {
    const fs::path file = scratch_dir("badspelling") / "config.json";
    write_file(file, R"({
        "schemaVersion": 1,
        "display": {"width": "wide", "height": 1080}
    })");

    const LoadResult result = load(file);

    CHECK(result.status == LoadStatus::Loaded);
    CHECK_FALSE(result.report.ok());
    CHECK(result.report.has_code("invalid_value"));
    CHECK(result.config.display.width.value == 1600);
    CHECK(result.config.display.width.source == ValueSource::CompiledDefault);

    const auto hits = result.report.for_field("display.width");
    REQUIRE(hits.size() == 1);
    CHECK(hits[0]->source == ValueSource::ConfigFile);
    CHECK(hits[0]->origin == "display.width");

    // This one is all right.
    CHECK(result.config.display.height.value == 1080);
}

TEST_CASE("a value the resolver would reject is carried, not dropped",
          "[first-run][persistence]") {
    // Whether a number makes sense is asked later; here it is kept, with where it came from.
    const fs::path file = scratch_dir("range") / "config.json";
    write_file(file, R"({"schemaVersion": 1, "display": {"width": -5}})");

    const LoadResult loaded = load(file);
    REQUIRE(loaded.status == LoadStatus::Loaded);
    CHECK(loaded.config.display.width.value == -5);
    CHECK(loaded.config.display.width.source == ValueSource::ConfigFile);
    CHECK(loaded.config.display.width.origin == "display.width");

    const SaveStatus saved = save(file, loaded.config, "");
    REQUIRE(saved == SaveStatus::Ok);

    const LoadResult reloaded = load(file);
    CHECK(reloaded.status == LoadStatus::Loaded);
    CHECK(reloaded.config.display.width.value == -5);
}

TEST_CASE("ConfigFileLayer returns nullopt for unset fields, never an empty string",
          "[first-run][persistence]") {
    // A field that is not there is not the same as an empty one.
    const fs::path file = scratch_dir("layer") / "config.json";
    write_file(file, R"({
        "schemaVersion": 1,
        "content": {"faPath": "/FA"},
        "display": {"vsync": false}
    })");

    const ConfigFileLayer layer(load(file).config);

    CHECK(layer.source() == ValueSource::ConfigFile);
    CHECK(layer.lookup("content.faPath") == std::optional<std::string>{"/FA"});
    CHECK(layer.lookup("display.vsync") == std::optional<std::string>{"false"});
    CHECK(layer.lookup("display.width") == std::nullopt);
    CHECK(layer.lookup("audio.masterVolume") == std::nullopt);
    CHECK(layer.lookup("content.profile") == std::nullopt);
    CHECK(layer.origin("display.vsync") == "display.vsync");
    CHECK(layer.origin("content.faPath") == "content.faPath");
}

TEST_CASE("a supplied empty value is a supplied empty value, not an absent field",
          "[first-run][persistence]") {
    // An empty one is a mistake.
    const fs::path file = scratch_dir("emptyvalue") / "config.json";
    write_file(file, R"({"schemaVersion": 1, "content": {"faPath": ""}})");

    const LoadResult loaded = load(file);
    REQUIRE(loaded.status == LoadStatus::Loaded);

    const ConfigFileLayer layer(loaded.config);
    REQUIRE(layer.lookup("content.faPath").has_value());
    CHECK(layer.lookup("content.faPath")->empty());

    ValidationReport report;
    resolve({&layer}, report);
    CHECK_FALSE(report.ok());
    CHECK(report.has_code("empty_value"));
    const auto hits = report.for_field("content.faPath");
    REQUIRE(hits.size() == 1);
    CHECK(hits[0]->source == ValueSource::ConfigFile);
    CHECK(hits[0]->origin == "content.faPath");
}

TEST_CASE("a loaded file resolves as the config-file layer",
          "[first-run][persistence]") {
    // It says that it came from the file.
    const fs::path file = scratch_dir("resolved") / "config.json";
    write_file(file, R"({
        "schemaVersion": 1,
        "content": {"profile": "faf"},
        "display": {"width": 1920, "vsync": true}
    })");

    const LoadResult loaded = load(file);
    REQUIRE(loaded.status == LoadStatus::Loaded);

    const ConfigFileLayer layer(loaded.config);
    ValidationReport report;
    const HostConfig cfg = resolve({&layer}, report);

    CHECK(report.ok());
    CHECK(cfg.content.profile.value == ContentProfile::Faf);
    CHECK(cfg.content.profile.source == ValueSource::ConfigFile);
    CHECK(cfg.content.profile.origin == "content.profile");
    CHECK(cfg.display.width.value == 1920);
    CHECK(cfg.display.width.source == ValueSource::ConfigFile);
    CHECK(cfg.display.vsync.value);
    CHECK(cfg.display.vsync.origin == "display.vsync");
}

TEST_CASE("save writes only fields whose authority is the file",
          "[first-run][persistence]") {
    // What came from the environment is not written into the file.
    const fs::path file = scratch_dir("noleak") / "config.json";

    HostConfig cfg = compiled_defaults();
    cfg.content.fa_path = Sourced<std::string>{"/from/env", ValueSource::Environment,
                                               "OSC_FA_PATH"};
    cfg.display.width = Sourced<int>{3840, ValueSource::CommandLine, "--width"};

    const SaveStatus saved = save(file, cfg, "");
    REQUIRE(saved == SaveStatus::Ok);

    const std::string body = read_file(file);
    CHECK(body.find("schemaVersion") != std::string::npos);
    CHECK(body.find("faPath") == std::string::npos);
    CHECK(body.find("3840") == std::string::npos);
    CHECK(body.find("from/env") == std::string::npos);

    // The file that results is a clean, loadable document.
    const LoadResult reloaded = load(file);
    CHECK(reloaded.status == LoadStatus::Loaded);
    CHECK(reloaded.config.content.fa_path.source == ValueSource::CompiledDefault);
}

TEST_CASE("save writes through a same-directory temp file and leaves no litter",
          "[first-run][persistence]") {
    // Written beside it and then renamed. Nothing else is left.
    const fs::path dir = scratch_dir("nolitter");
    const fs::path file = dir / "config.json";

    HostConfig cfg = compiled_defaults();
    cfg.display.width = Sourced<int>{1920, ValueSource::ConfigFile, "display.width"};

    const SaveStatus saved = save(file, cfg, "");
    REQUIRE(saved == SaveStatus::Ok);

    std::vector<std::string> names;
    for (const fs::directory_entry& entry : fs::directory_iterator(dir)) {
        names.push_back(entry.path().filename().string());
    }
    REQUIRE(names.size() == 1);
    CHECK(names[0] == "config.json");
    CHECK_FALSE(has_temp_litter(dir));
}

TEST_CASE("a failed rename leaves the destination untouched",
          "[first-run][persistence]") {
    // A folder in its place: an error, and nothing has changed.
    const fs::path dir = scratch_dir("renamefails");
    const fs::path file = dir / "config.json";

    // With something in it.
    fs::create_directories(file);
    write_file(file / "marker.txt", "mine");

    HostConfig cfg = compiled_defaults();
    cfg.display.width = Sourced<int>{1920, ValueSource::ConfigFile, "display.width"};

    const SaveStatus saved = save(file, cfg, "");

    CHECK(saved == SaveStatus::WriteFailed);
    CHECK(save_status_name(saved) == std::string("write-failed"));
    CHECK(read_file(file / "marker.txt") == "mine");
    CHECK_FALSE(has_temp_litter(dir));
}

TEST_CASE("save creates the containing directory on demand",
          "[first-run][persistence]") {
    const fs::path file = scratch_dir("createdirs") / "new" / "sub" / "config.json";

    HostConfig cfg = compiled_defaults();
    cfg.content.fa_path = Sourced<std::string>{"/FA", ValueSource::ConfigFile,
                                               "content.faPath"};

    const SaveStatus saved = save(file, cfg, "");
    REQUIRE(saved == SaveStatus::Ok);

    const LoadResult result = load(file);
    CHECK(result.status == LoadStatus::Loaded);
    CHECK(result.config.content.fa_path.value == "/FA");
}

TEST_CASE("save reports DirectoryFailed when the parent cannot be created",
          "[first-run][persistence]") {
    // And a file in the place of the folder.
    const fs::path dir = scratch_dir("dirfailed");
    const fs::path blocker = dir / "blocker";
    write_file(blocker, "I am a file");

    HostConfig cfg = compiled_defaults();
    cfg.display.width = Sourced<int>{1920, ValueSource::ConfigFile, "display.width"};

    const SaveStatus saved = save(blocker / "config.json", cfg, "");

    CHECK(saved == SaveStatus::DirectoryFailed);
    CHECK(save_status_name(saved) == std::string("directory-failed"));
    CHECK(read_file(blocker) == "I am a file");
}

TEST_CASE("path round trips cover spaces, apostrophes and Unicode",
          "[first-run][persistence]") {
    // Blanks, quotes and other letters.
    const fs::path dir = scratch_dir("odd names") / "config 'dir' ünïcode — spaces";
    const fs::path file = dir / "config.json";

    HostConfig cfg = compiled_defaults();
    cfg.ui.language = Sourced<std::string>{"de", ValueSource::ConfigFile,
                                           "ui.language"};

    const SaveStatus saved = save(file, cfg, "");
    REQUIRE(saved == SaveStatus::Ok);

    const LoadResult result = load(file);
    CHECK(result.status == LoadStatus::Loaded);
    CHECK(result.config.ui.language.value == "de");
}

TEST_CASE("path round trips cover symlinks", "[first-run][persistence]") {
    // Through a link it is written where the link leads.
    const fs::path dir = scratch_dir("symlink");
    const fs::path real = dir / "real";
    const fs::path link = dir / "link";
    fs::create_directories(real);

    std::error_code ec;
    fs::create_directory_symlink(real, link, ec);
    if (ec) {
        SKIP("symlink creation not permitted in this environment");
    }

    HostConfig cfg = compiled_defaults();
    cfg.display.vsync = Sourced<bool>{true, ValueSource::ConfigFile,
                                      "display.vsync"};

    const fs::path through_link = link / "config.json";
    const SaveStatus saved = save(through_link, cfg, "");
    REQUIRE(saved == SaveStatus::Ok);

    const LoadResult via_link = load(through_link);
    CHECK(via_link.status == LoadStatus::Loaded);
    CHECK(via_link.config.display.vsync.value);

    // The file physically lives in the real directory.
    CHECK(fs::exists(real / "config.json"));
    const LoadResult via_real = load(real / "config.json");
    CHECK(via_real.status == LoadStatus::Loaded);
    CHECK(via_real.config.display.vsync.value);
}

#if !defined(_WIN32)
TEST_CASE("a read-only config directory fails the write without a partial file",
          "[first-run][persistence]") {
    // A folder that cannot be written to.
    const fs::path dir = scratch_dir("readonly");
    const fs::path file = dir / "config.json";
    write_file(file, R"({"schemaVersion": 1, "display": {"width": 1920}})");
    const std::string before = read_file(file);

    if (::geteuid() == 0) {
        SKIP("root bypasses directory permissions");
    }
    const fs::perms old = fs::status(dir).permissions();
    fs::permissions(dir, fs::perms::owner_read | fs::perms::owner_exec |
                             fs::perms::group_read | fs::perms::others_read);
    const SaveStatus saved = [&] {
        HostConfig cfg = compiled_defaults();
        cfg.display.width = Sourced<int>{3840, ValueSource::ConfigFile,
                                         "display.width"};
        return save(file, cfg, "");
    }();
    fs::permissions(dir, old);

    CHECK(saved == SaveStatus::WriteFailed);
    CHECK(read_file(file) == before);
    CHECK_FALSE(has_temp_litter(dir));
}
#endif  // !defined(_WIN32)

TEST_CASE("status names are stable and distinct", "[first-run][persistence]") {
    // Others look for these names.
    CHECK(std::string(load_status_name(LoadStatus::Absent)) == "absent");
    CHECK(std::string(load_status_name(LoadStatus::Loaded)) == "loaded");
    CHECK(std::string(load_status_name(LoadStatus::Migrated)) == "migrated");
    CHECK(std::string(load_status_name(LoadStatus::TooNew)) == "too-new");
    CHECK(std::string(load_status_name(LoadStatus::Malformed)) == "malformed");
    CHECK(std::string(load_status_name(LoadStatus::Unreadable)) == "unreadable");

    CHECK(std::string(save_status_name(SaveStatus::Ok)) == "ok");
    CHECK(std::string(save_status_name(SaveStatus::RefusedTooNew)) == "refused-too-new");
    CHECK(std::string(save_status_name(SaveStatus::WriteFailed)) == "write-failed");
    CHECK(std::string(save_status_name(SaveStatus::DirectoryFailed)) == "directory-failed");
}

#ifdef __APPLE__
// Only that macOS takes the setting. That the engine sets it before its first window is checked
// by run_first_run_frame.cmake.
TEST_CASE("macOS takes the setting that brings back no windows", "[platform]") {
    CHECK(osc::platform::keep_no_windows());
}
#endif
