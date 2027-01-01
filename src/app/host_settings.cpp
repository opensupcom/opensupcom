#include "app/host_settings.hpp"

#include "bootstrap/bootstrap_resources.hpp"
#include "config/command_line.hpp"
#include "config/resolver.hpp"

#include <fstream>
#include <optional>
#include <spdlog/spdlog.h>
#include <string_view>
#include <utility>
#include <vector>

namespace osc {
namespace {

// FAF's fa_path.lua as a place for settings: what stands between two double quotes in the last
// line with `fa_path`, with forward slashes. Only a hint, so it is passed over if it is no
// good.
class FafPathLuaLayer : public osc::config::ConfigLayer {
public:
    explicit FafPathLuaLayer(osc::fs::path faf_root)
        : file_(std::move(faf_root) / "fa_path.lua") {}

    osc::config::ValueSource source() const override {
        return osc::config::ValueSource::Discovery;
    }

    std::optional<std::string> lookup(std::string_view key) const override {
        if (key != "content.faPath") return std::nullopt;
        if (!osc::fs::exists(file_)) return std::nullopt;

        std::ifstream f(file_);
        std::string line;
        std::optional<std::string> found;
        while (std::getline(f, line)) {
            const auto pos = line.find("fa_path");
            if (pos == std::string::npos) continue;
            const auto quote1 = line.find('"', pos);
            if (quote1 == std::string::npos) continue;
            const auto quote2 = line.find('"', quote1 + 1);
            if (quote2 == std::string::npos) continue;

            const auto path = line.substr(quote1 + 1, quote2 - quote1 - 1);
            std::string clean;
            for (std::size_t j = 0; j < path.size(); j++) {
                if (path[j] == '\\' && j + 1 < path.size() &&
                    path[j + 1] == '\\') {
                    clean += '/';
                    j++;
                } else if (path[j] == '\\') {
                    clean += '/';
                } else {
                    clean += path[j];
                }
            }
            found = clean;  // no break: last match wins, as before
        }
        return found;
    }

    std::string origin(std::string_view) const override {
        return file_.string();
    }

private:
    osc::fs::path file_;
};

class ConfigFileOverridePaths : public osc::platform::PlatformPaths {
public:
    ConfigFileOverridePaths(std::unique_ptr<PlatformPaths> inner,
                            osc::fs::path file)
        : inner_(std::move(inner)), file_(std::move(file)) {}

    std::filesystem::path user_config_dir() const override {
        return file_.parent_path();
    }
    // The log has begun already when --config is read.
    std::filesystem::path user_log_dir() const override { return inner_->user_log_dir(); }
    std::filesystem::path resource_dir() const override {
        return inner_->resource_dir();
    }
    std::filesystem::path user_config_file() const override { return file_; }

private:
    std::unique_ptr<PlatformPaths> inner_;
    osc::fs::path file_;
};

} // namespace

HostConfigResolution resolve_host_config(
    int argc, char* argv[], const osc::platform::PlatformPaths& paths,
    osc::config::ValidationReport& report) {
    HostConfigResolution out;
    out.config_file = paths.user_config_file();

    const osc::config::CommandLineLayer cli(argc, argv);
    const osc::config::EnvironmentLayer env;

    osc::config::LoadResult loaded = osc::config::load(out.config_file);
    out.load_status = loaded.status;
    out.preserved_unknown_fields = loaded.preserved_unknown_fields;

    switch (loaded.status) {
        case osc::config::LoadStatus::Absent:
            // A first start, which is no error.
            break;
        case osc::config::LoadStatus::Loaded:
        case osc::config::LoadStatus::Migrated:
            spdlog::info("config: {} ({})", out.config_file.string(),
                         osc::config::load_status_name(loaded.status));
            break;
        default:
            // The file is kept, and the others count, so that the setup screen can be reached.
            spdlog::warn("config: {} is {} — using it is not possible, the file "
                         "is left untouched",
                         out.config_file.string(),
                         osc::config::load_status_name(loaded.status));
            break;
    }

    const bool have_file = loaded.status == osc::config::LoadStatus::Loaded ||
                           loaded.status == osc::config::LoadStatus::Migrated;
    const osc::config::ConfigFileLayer json(loaded.config);

    // Twice, because FAF's fa_path.lua is in FAF's folder, which has to be known first.
    std::vector<const osc::config::ConfigLayer*> first_pass{&cli, &env};
    if (have_file) first_pass.push_back(&json);

    osc::config::ValidationReport probe;
    const osc::config::HostConfig first =
        osc::config::resolve(first_pass, probe);

    const osc::fs::path faf_folder = first.content.faf_path.value.empty()
                                         ? osc::content::usual_faf_folder()
                                         : osc::fs::path(first.content.faf_path.value);
    const FafPathLuaLayer faf_lua(faf_folder);

    std::vector<const osc::config::ConfigLayer*> layers{&cli, &env};
    if (have_file) layers.push_back(&json);
    // Without a folder it would be a fa_path.lua of whoever owns the working directory.
    if (!faf_folder.empty()) layers.push_back(&faf_lua);

    out.config = osc::config::resolve(layers, report);
    return out;
}

std::unique_ptr<platform::PlatformPaths> with_config_file(std::unique_ptr<platform::PlatformPaths> paths,
                                                          std::filesystem::path file) {
    return std::make_unique<ConfigFileOverridePaths>(std::move(paths), std::move(file));
}

osc::lua::InitConfig parse_args(const osc::cli::CommandLine& args) {
    osc::lua::InitConfig config;
    // Only for whoever is working on the program.
    const auto faf = osc::content::usual_faf_folder();
    config.init_file = args.text("--init", faf.empty() ? std::string{} : (faf / "bin" / "init_faf.lua").string());
    return config;
}

bool is_first_start(const cli::CommandLine& args, const HostConfigResolution& settings) {
    const bool tests_the_screen = args.has("--first-run-frames") || args.has("--first-run-autoapply") ||
                                  args.has("--first-run-back");
    if (!tests_the_screen && (args.screen() != cli::Screen::Shown || args.has("--capture-frames"))) return false;
    const auto named = [](const config::Sourced<std::string>& folder) {
        return folder.source == config::ValueSource::CommandLine || folder.source == config::ValueSource::Environment;
    };
    const auto& content = settings.config.content;
    return settings.load_status == config::LoadStatus::Absent && !args.has("--init") && !named(content.fa_path) &&
           !named(content.faf_path);
}

void fill_in_what_is_found(config::ContentConfig& content,
                           const std::function<std::vector<content::DiscoveryCandidate>(content::RootKind)>& discover) {
    // As from config.json, or Continue would not save it.
    const auto set = [](auto& field, auto value, const char* key) {
        field = {std::move(value), config::ValueSource::ConfigFile, key};
    };
    const auto fill = [&](content::RootKind kind, config::Sourced<std::string>& field, const char* key) {
        for (const auto& found : discover(kind)) {
            if (!found.validation.usable) continue;
            spdlog::info("first run: {} found in {} ({})", content::root_kind_name(kind), found.path.string(),
                         found.how_found);
            set(field, found.path.string(), key);
            return true;
        }
        return false;
    };
    fill(content::RootKind::ForgedAlliance, content.fa_path, "content.faPath");
    if (fill(content::RootKind::FafData, content.faf_path, "content.fafPath") && !content.profile.is_explicit())
        set(content.profile, config::ContentProfile::Faf, "content.profile");
}

bool starts_in_full_screen(const cli::CommandLine& args, const config::HostConfig& cfg) {
    return args.screen() == cli::Screen::Shown && !args.has("--capture-frames") &&
           config::fills_screen(cfg.display.mode.value);
}

f32 ground_error_scale(const config::HostConfig& cfg) {
    switch (cfg.display.ground_detail.value) {
    case config::GroundDetail::Low: return 2.0f;
    case config::GroundDetail::Normal: return 1.0f;
    case config::GroundDetail::High: return 0.5f;
    }
    return 1.0f;
}

std::filesystem::path derive_init_file(
    const osc::cli::CommandLine& args, const osc::config::HostConfig& cfg,
    const std::filesystem::path& resource_dir) {
    if (args.has("--init")) return {};
    // FAF only if it was chosen and its folder is known.
    if (cfg.content.profile.value == osc::config::ContentProfile::Faf &&
        !cfg.content.faf_path.value.empty()) {
        return std::filesystem::path(cfg.content.faf_path.value) / "bin" /
               "init_faf.lua";
    }
    return osc::bootstrap::bundled_retail_init(resource_dir);
}

} // namespace osc
