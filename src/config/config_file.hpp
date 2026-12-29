#pragma once

#include <filesystem>
#include <optional>
#include <string>

#include "config/host_config.hpp"
#include "config/resolver.hpp"
#include "config/validation.hpp"

// config.json: the program's own settings, with a version. Not the game's
// (core/preferences.hpp).

namespace osc::config {

// No file is a first start. One that cannot be used is something to report, and it is kept.
enum class LoadStatus {
    Absent,       // No file. First run. NOT an error.
    Loaded,       // Parsed and validated at the current schema version.
    Migrated,     // Parsed at an older version and upgraded in memory.
    TooNew,       // schemaVersion exceeds kSchemaVersion. Never overwrite this.
    Malformed,    // Present but unparseable. Preserve it; do not overwrite.
    Unreadable,   // Present but permission denied or an I/O error.
};

const char* load_status_name(LoadStatus status);

struct LoadResult {
    LoadStatus status = LoadStatus::Absent;

    // For Loaded and Migrated.
    HostConfig config;

    // What this version does not know, to be written back as it was.
    std::string preserved_unknown_fields;

    // As found in the file.
    int file_schema_version = 0;

    ValidationReport report;
};

// Never throws.
LoadResult load(const std::filesystem::path& path);

enum class SaveStatus {
    Ok,
    RefusedTooNew,    // The on-disk file is a newer schema. Refuse, do not clobber.
    WriteFailed,      // Temp write, fsync or rename failed. Original intact.
    DirectoryFailed,  // Could not create the containing directory.
};

const char* save_status_name(SaveStatus status);

// To a second file first and then by a rename, so that a whole one is always there.
// `preserved_unknown_fields` is what load() has kept.
SaveStatus save(const std::filesystem::path& path, const HostConfig& config,
                const std::string& preserved_unknown_fields);

class ConfigFileLayer : public ConfigLayer {
public:
    explicit ConfigFileLayer(HostConfig loaded);

    ValueSource source() const override { return ValueSource::ConfigFile; }
    std::optional<std::string> lookup(std::string_view key) const override;
    std::string origin(std::string_view key) const override;

private:
    HostConfig loaded_;
};

}  // namespace osc::config
