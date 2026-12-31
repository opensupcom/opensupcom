#pragma once

#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "bootstrap/bootstrap_api.hpp"
// bootstrap_api.hpp only brings the dialog.
#include "platform/platform_paths.hpp"

// The host of the setup screen. All it does by itself is handed in: the checks, the folder
// dialog and saving. So tests run without a real dialog and without touching anybody's
// settings.

namespace osc::bootstrap {

// How saving one thing went.
struct PersistOutcome {
    bool ok = false;
    // For programs, such as "config_write_failed".
    std::string code;
    std::string message;
};

// Writes config.json.
using PersistConfigFn = std::function<PersistOutcome(
    const std::filesystem::path& path, const config::HostConfig& config)>;

// Writes <fafRoot>/fa_path.lua, see fa_path_record.hpp.
using RecordFaPathFn = std::function<PersistOutcome(
    const std::filesystem::path& faf_root,
    const std::filesystem::path& fa_path)>;

// The questions about folders, from osc::content unless a test hands in others.
using ValidateRootFn = std::function<content::RootValidation(
    content::RootKind, const std::filesystem::path&)>;
using ValidatePairFn = std::function<config::ValidationReport(
    const content::RootValidation&, const content::RootValidation&,
    config::ContentProfile)>;
using DiscoverFn =
    std::function<std::vector<content::DiscoveryCandidate>(content::RootKind)>;

struct HostServices {
    // Required: where config.json and the bundle's files are.
    const platform::PlatformPaths* paths = nullptr;

    // Required: the dialog. A ScriptedPicker in tests.
    platform::DirectoryPicker* picker = nullptr;

    // If nothing is handed in these fail and say so.
    PersistConfigFn persist_config;
    RecordFaPathFn record_fa_path;

    // From osc::content unless something else is handed in.
    ValidateRootFn validate_root;
    ValidatePairFn validate_pair;
    DiscoverFn discover;

    // Shows this file in the system's file manager; false if it cannot. If it is missing nothing is opened.
    std::function<bool(const std::filesystem::path& file)> show_in_folder;

    // By quit(). May be missing.
    std::function<void()> on_quit;
};

// What stands there if nothing is handed in.
PersistOutcome persist_config_not_implemented(const std::filesystem::path& path,
                                              const config::HostConfig& config);

class DefaultBootstrapHost : public BootstrapHost {
public:
    // What the settings have already been found to be, so that the first frame shows it.
    DefaultBootstrapHost(HostServices services, config::HostConfig config,
                         config::ValidationReport report);
    ~DefaultBootstrapHost() override;

    BootState state() const override;
    const config::HostConfig& config() const override;
    const config::ValidationReport& report() const override;

    void set_field(std::string_view key, std::string value) override;
    content::RootValidation validate(
        content::RootKind kind, const std::filesystem::path& path) override;
    const std::vector<content::DiscoveryCandidate>& candidates(
        content::RootKind kind) override;

    bool browse(content::RootKind kind) override;
    platform::DirectoryPicker::Result poll_browse() override;

    bool apply() override;
    void choose_retail_only() override;
    std::string show_log() override;
    bool detailed_log() const override { return detailed_log_; }
    void quit() override;
    void back() override;

    // By back() and by quit(). The state alone does not tell.
    bool back_requested() const { return back_requested_; }
    bool quit_requested() const { return quit_requested_; }

    // -- For tests --

    // How often a folder was really looked at: the answers are remembered.
    int validator_calls() const { return validator_calls_; }

    // Which root kind the open dialog belongs to, if any.
    std::optional<content::RootKind> pending_browse() const {
        return pending_browse_;
    }

    // Where config.json goes.
    std::filesystem::path config_path() const;

private:
    void revalidate_field(content::RootKind kind);
    void rebuild_report();
    std::string field_value(content::RootKind kind) const;

    HostServices services_;
    config::HostConfig config_;
    config::Sourced<config::WindowMode> first_mode_; // before anybody touched it
    config::Sourced<config::GroundDetail> first_ground_detail_;
    config::ValidationReport resolver_report_;  // what resolution produced
    config::ValidationReport report_;           // resolution + live validation

    BootState state_ = BootState::Configuring;
    bool detailed_log_ = false;
    bool quit_requested_ = false;
    bool back_requested_ = false;

    // By kind and path. Forgotten when the path changes.
    std::map<std::pair<int, std::string>, content::RootValidation> memo_;
    int validator_calls_ = 0;

    std::map<int, std::vector<content::DiscoveryCandidate>> candidates_;

    std::optional<content::RootKind> pending_browse_;
};

}  // namespace osc::bootstrap
