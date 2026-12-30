#pragma once

#include <filesystem>
#include <optional>
#include <string>
#include <vector>

#include "bootstrap/boot_state.hpp"
#include "config/host_config.hpp"
#include "config/validation.hpp"
#include "content/content_validation.hpp"
#include "content/discovery.hpp"
#include "platform/directory_picker.hpp"

// Everything that the Lua of the setup screen may do. There is no way from here to the
// simulation, and tools/include_boundary.py keeps it so. Nothing waits, because the screen goes
// on being drawn.

namespace osc::bootstrap {

class BootstrapHost {
public:
    virtual ~BootstrapHost() = default;

    virtual BootState state() const = 0;

    // With where each value comes from, which the screen shows: a path from OSC_FA_PATH cannot
    // be changed here.
    virtual const config::HostConfig& config() const = 0;

    // What was wrong with the settings, from the first frame on.
    virtual const config::ValidationReport& report() const = 0;

    // As if it were in config.json, which is where it will be saved.
    virtual void set_field(std::string_view key, std::string value) = 0;

    // Saves nothing. Called while somebody types, so it has to be quick also for a path that is
    // not there.
    virtual content::RootValidation validate(
        content::RootKind kind, const std::filesystem::path& path) = 0;

    virtual const std::vector<content::DiscoveryCandidate>& candidates(
        content::RootKind kind) = 0;

    // Asynchronous browse. Returns false if a dialog is already open.
    virtual bool browse(content::RootKind kind) = 0;
    virtual platform::DirectoryPicker::Result poll_browse() = 0;

    // Saves and goes on: config.json, then <fafRoot>/fa_path.lua, by which FAF's init file
    // finds the game, then Validated. False if anything failed; report() says what, and the
    // screen stays.
    virtual bool apply() = 0;

    // Without FAF, which nobody has to have.
    virtual void choose_retail_only() = 0;

    // The log of the last match in the system's file manager. "", or the folder in which it is if that
    // cannot be opened.
    virtual std::string show_log() = 0;

    // Ticked for the game that begins with apply(), and saved nowhere: the start after that has it off.
    virtual bool detailed_log() const = 0;

    virtual void quit() = 0;

    // Out of a screen that was asked for, into the game as it was. Nothing is saved.
    virtual void back() = 0;
};

}  // namespace osc::bootstrap
