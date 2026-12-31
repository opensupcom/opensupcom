#include "bootstrap/bootstrap_host.hpp"

#include "core/log.hpp"

#include <utility>

#include <spdlog/spdlog.h>

namespace osc::bootstrap {

namespace {

constexpr const char* kFaKey = "content.faPath";
constexpr const char* kFafKey = "content.fafPath";
constexpr const char* kProfileKey = "content.profile";
constexpr const char* kModeKey = "display.mode";
constexpr const char* kGroundKey = "display.groundDetail";
constexpr const char* kDetailedLogKey = "log.detailed"; // no key of config.json

const char* key_for(content::RootKind kind) {
    return kind == content::RootKind::ForgedAlliance ? kFaKey : kFafKey;
}

int kind_index(content::RootKind kind) { return static_cast<int>(kind); }

PersistOutcome record_fa_path_not_implemented(
    const std::filesystem::path& faf_root,
    const std::filesystem::path& fa_path) {
    (void)faf_root;
    (void)fa_path;
    return {false, "record_fa_path_not_wired",
            "recording the FA location in fa_path.lua is not wired up"};
}

}  // namespace

PersistOutcome persist_config_not_implemented(
    const std::filesystem::path& path, const config::HostConfig& config) {
    (void)config;
    // It says so: a screen that reports success without having saved would be worse.
    return {false, "persist_not_implemented",
            "writing " + path.string() +
                " is not implemented yet"};
}

DefaultBootstrapHost::DefaultBootstrapHost(HostServices services,
                                           config::HostConfig config,
                                           config::ValidationReport report)
    : services_(std::move(services)),
      config_(std::move(config)),
      first_mode_(config_.display.mode),
      first_ground_detail_(config_.display.ground_detail),
      resolver_report_(std::move(report)) {
    if (!services_.persist_config) {
        services_.persist_config = persist_config_not_implemented;
    }
    if (!services_.record_fa_path) {
        services_.record_fa_path = record_fa_path_not_implemented;
    }
    if (!services_.validate_root) services_.validate_root = content::validate_root;
    if (!services_.validate_pair) services_.validate_pair = content::validate_pair;
    if (!services_.discover) services_.discover = content::discover;
    rebuild_report();
}

DefaultBootstrapHost::~DefaultBootstrapHost() = default;

BootState DefaultBootstrapHost::state() const { return state_; }

const config::HostConfig& DefaultBootstrapHost::config() const {
    return config_;
}

const config::ValidationReport& DefaultBootstrapHost::report() const {
    return report_;
}

std::filesystem::path DefaultBootstrapHost::config_path() const {
    if (!services_.paths) return {};
    return services_.paths->user_config_file();
}

std::string DefaultBootstrapHost::field_value(content::RootKind kind) const {
    return kind == content::RootKind::ForgedAlliance
               ? config_.content.fa_path.value
               : config_.content.faf_path.value;
}

void DefaultBootstrapHost::set_field(std::string_view key, std::string value) {
    // What has to be known before the game is loaded. All else is for the game's own options.
    const auto stamp = [](auto& field, auto v, const char* origin) {
        field.value = std::move(v);
        // As from config.json, where it will be.
        field.source = config::ValueSource::ConfigFile;
        field.origin = origin;
    };

    if (key == kFaKey) {
        stamp(config_.content.fa_path, std::move(value), kFaKey);
        memo_.clear();
        revalidate_field(content::RootKind::ForgedAlliance);
    } else if (key == kFafKey) {
        stamp(config_.content.faf_path, std::move(value), kFafKey);
        memo_.clear();
        revalidate_field(content::RootKind::FafData);
    } else if (key == kProfileKey) {
        config_.content.profile.value = config::profile_from_name(value);
        config_.content.profile.source = config::ValueSource::ConfigFile;
        config_.content.profile.origin = kProfileKey;
        rebuild_report();
    } else if (key == kModeKey) {
        // Ticked and cleared again is as it was, and not a choice: whoever has made none goes on
        // following the default.
        const bool full = value == "fullscreen";
        if (full == config::fills_screen(first_mode_.value)) config_.display.mode = first_mode_;
        else stamp(config_.display.mode, full ? config::WindowMode::Fullscreen : config::WindowMode::Windowed,
                   kModeKey);
    } else if (key == kGroundKey) {
        config::GroundDetail detail{};
        if (!config::ground_detail_from_name(value, detail)) return;
        if (detail == first_ground_detail_.value) config_.display.ground_detail = first_ground_detail_;
        else stamp(config_.display.ground_detail, detail, kGroundKey);
    } else if (key == kDetailedLogKey) {
        detailed_log_ = value == "on";
    } else {
        // A fault in the bundle's own Lua.
        spdlog::warn("bootstrap: set_field ignored unknown key '{}'",
                     std::string(key));
    }
}

content::RootValidation DefaultBootstrapHost::validate(
    content::RootKind kind, const std::filesystem::path& path) {
    const auto memo_key = std::make_pair(kind_index(kind), path.string());
    const auto it = memo_.find(memo_key);
    if (it != memo_.end()) return it->second;

    ++validator_calls_;
    content::RootValidation result = services_.validate_root(kind, path);
    memo_.emplace(memo_key, result);
    return result;
}

const std::vector<content::DiscoveryCandidate>&
DefaultBootstrapHost::candidates(content::RootKind kind) {
    const int index = kind_index(kind);
    const auto it = candidates_.find(index);
    if (it != candidates_.end()) return it->second;
    // Searched for once. An empty list is an answer as well.
    auto [inserted, _] = candidates_.emplace(index, services_.discover(kind));
    return inserted->second;
}

bool DefaultBootstrapHost::browse(content::RootKind kind) {
    if (!services_.picker) return false;
    if (pending_browse_) return false;  // one dialog at a time

    // The dialog opens where the field already points.
    const std::filesystem::path start = field_value(kind);
    const char* title = kind == content::RootKind::ForgedAlliance
                            ? "Select the Forged Alliance folder"
                            : "Select the FAF data folder";
    if (!services_.picker->open(title, start)) return false;
    pending_browse_ = kind;
    return true;
}

platform::DirectoryPicker::Result DefaultBootstrapHost::poll_browse() {
    if (!services_.picker) return {};
    auto result = services_.picker->poll();
    using Status = platform::DirectoryPicker::Status;

    if (result.status == Status::Pending || result.status == Status::Idle) {
        return result;
    }

    // However it ended. After a cancel the field stays as it was.
    const auto kind = pending_browse_;
    pending_browse_.reset();
    if (!kind) return result;

    if (result.status == Status::Chosen) {
        set_field(key_for(*kind), result.path.string());
    }
    return result;
}

void DefaultBootstrapHost::choose_retail_only() {
    config_.content.profile.value = config::ContentProfile::RetailOnly;
    config_.content.profile.source = config::ValueSource::ConfigFile;
    config_.content.profile.origin = kProfileKey;
    // A good folder of FAF's is kept, for whoever goes back to FAF. Another is cleared, so that
    // nothing more is said about it.
    auto& faf = config_.content.faf_path;
    if (!faf.value.empty() && !validate(content::RootKind::FafData, std::filesystem::path(faf.value)).usable) {
        faf.value.clear();
        faf.source = config::ValueSource::ConfigFile;
        faf.origin = kFafKey;
    }
    memo_.clear();
    rebuild_report();
}

std::string DefaultBootstrapHost::show_log() {
    const std::filesystem::path folder = services_.paths ? services_.paths->user_log_dir() : std::filesystem::path{};
    if (services_.show_in_folder && services_.show_in_folder(log::of_last_match(folder))) return {};
    return folder.string();
}

void DefaultBootstrapHost::quit() {
    quit_requested_ = true;
    // Whoever has quit is still in Configuring; there is no state for it.
    if (services_.on_quit) services_.on_quit();
}

void DefaultBootstrapHost::back() { back_requested_ = true; }

bool DefaultBootstrapHost::apply() {
    rebuild_report();
    if (!report_.ok()) {
        // The screen stays.
        return false;
    }

    const std::filesystem::path path = config_path();
    if (path.empty()) {
        config::FieldDiagnosis d;
        d.field = "config";
        d.severity = config::Severity::Error;
        d.code = "no_config_path";
        d.message = "no per-user configuration directory is available";
        report_.add(std::move(d));
        return false;
    }

    // config.json first: if the second fails, the first is still right.
    const PersistOutcome saved = services_.persist_config(path, config_);
    if (!saved.ok) {
        config::FieldDiagnosis d;
        d.field = "config";
        d.severity = config::Severity::Error;
        d.code = saved.code.empty() ? "config_write_failed" : saved.code;
        d.message = saved.message;
        d.source = config::ValueSource::ConfigFile;
        d.origin = path.string();
        report_.add(std::move(d));
        return false;
    }

    const bool wants_faf =
        config_.content.profile.value == config::ContentProfile::Faf &&
        !config_.content.faf_path.value.empty();
    if (wants_faf) {
        const PersistOutcome recorded = services_.record_fa_path(
            config_.content.faf_path.value, config_.content.fa_path.value);
        if (!recorded.ok) {
            config::FieldDiagnosis d;
            d.field = kFafKey;
            d.severity = config::Severity::Error;
            d.code = recorded.code.empty() ? "fa_path_record_failed"
                                           : recorded.code;
            d.message = recorded.message;
            d.source = config_.content.faf_path.source;
            d.origin = config_.content.faf_path.origin;
            report_.add(std::move(d));
            return false;
        }
    }

    state_ = BootState::Validated;
    spdlog::info("first run: configuration applied, handing off to normal boot");
    return true;
}

void DefaultBootstrapHost::revalidate_field(content::RootKind kind) {
    // All fields again, because one can be wrong only together with another.
    (void)validate(kind, std::filesystem::path(field_value(kind)));
    rebuild_report();
}

void DefaultBootstrapHost::rebuild_report() {
    config::ValidationReport fresh;

    // What was wrong with the settings stays, also when something right has been typed: a bad
    // OSC_FA_PATH would count again at the next start.
    for (const auto& d : resolver_report_.all()) fresh.add(d);

    const std::string fa = config_.content.fa_path.value;
    const std::string faf = config_.content.faf_path.value;
    const auto profile = config_.content.profile.value;

    if (fa.empty()) {
        config::FieldDiagnosis d;
        d.field = kFaKey;
        d.severity = config::Severity::Error;
        d.code = "fa_path_unset";
        d.message = "select the folder your Forged Alliance installation is in";
        d.source = config_.content.fa_path.source;
        d.origin = config_.content.fa_path.origin;
        fresh.add(std::move(d));
    }

    const content::RootValidation fa_result =
        fa.empty() ? content::RootValidation{}
                   : validate(content::RootKind::ForgedAlliance,
                              std::filesystem::path(fa));
    content::RootValidation faf_result;
    faf_result.kind = content::RootKind::FafData;
    if (!faf.empty()) {
        faf_result = validate(content::RootKind::FafData,
                              std::filesystem::path(faf));
    }

    if (!fa.empty()) {
        for (const auto& d : fa_result.diagnoses) fresh.add(d);
    }
    if (!faf.empty()) {
        for (const auto& d : faf_result.diagnoses) {
            // A fault with FAF is only a warning, unless FAF is what was chosen.
            config::FieldDiagnosis copy = d;
            if (profile != config::ContentProfile::Faf &&
                copy.severity == config::Severity::Error) {
                copy.severity = config::Severity::Warning;
            }
            fresh.add(std::move(copy));
        }
    }

    if (profile == config::ContentProfile::Faf) {
        if (faf.empty()) {
            config::FieldDiagnosis d;
            d.field = kFafKey;
            d.severity = config::Severity::Error;
            d.code = "faf_path_unset_for_faf_profile";
            d.message = "the FAF profile needs a FAF data folder, or choose "
                        "Forged Alliance only";
            d.source = config_.content.profile.source;
            d.origin = config_.content.profile.origin;
            fresh.add(std::move(d));
        } else if (!faf_result.can_record_fa_path) {
            config::FieldDiagnosis d;
            d.field = kFafKey;
            d.severity = config::Severity::Error;
            d.code = "faf_root_not_recordable";
            d.message = "OpenSupcom must write fa_path.lua in the FAF data "
                        "folder, and that folder is not writable";
            d.source = config_.content.faf_path.source;
            d.origin = config_.content.faf_path.origin;
            fresh.add(std::move(d));
        }
    }

    if (profile == config::ContentProfile::Unknown) {
        config::FieldDiagnosis d;
        d.field = kProfileKey;
        d.severity = config::Severity::Error;
        d.code = "profile_unchosen";
        d.message = "choose Forged Alliance only, or add FAF data";
        d.source = config_.content.profile.source;
        d.origin = config_.content.profile.origin;
        fresh.add(std::move(d));
    }

    // Last what only shows with both, such as the two folders swapped. By name and not from the
    // call within the loop, where it would be destroyed before the loop runs.
    if (!fa.empty()) {
        const config::ValidationReport pair =
            services_.validate_pair(fa_result, faf_result, profile);
        for (const auto& d : pair.all()) fresh.add(d);
    }

    report_ = std::move(fresh);
}

}  // namespace osc::bootstrap
