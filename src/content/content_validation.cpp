#include "content/content_validation.hpp"

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <functional>
#include <string>
#include <system_error>
#include <vector>

#ifdef _WIN32
#include <io.h>
#include <windows.h>
#else
#include <unistd.h>
#endif

#include "core/game_profile.hpp"
#include "vfs/virtual_file_system.hpp"
#include "vfs/zip_mount.hpp"

namespace osc::content {

const char* root_kind_name(RootKind kind) {
    switch (kind) {
        case RootKind::ForgedAlliance: return "Forged Alliance";
        case RootKind::FafData:        return "FAF data";
    }
    return "unknown";
}

bool was_refused(const std::error_code& ec) {
    return ec == std::errc::permission_denied || ec == std::errc::operation_not_permitted;
}

const std::vector<std::string_view>& required_system_files() {
    // First the files that InitLoader::load_blueprints loads by name, which
    // tests/test_first_run_contracts.cpp compares, then those that retail's RuleInit.lua loads.
    // The game does not start without any of them.
    static const std::vector<std::string_view> files = {
        "/lua/RuleInit.lua",
        "/lua/system/class.lua",
        "/lua/system/import.lua",
        "/lua/system/config.lua",
        "/lua/system/repr.lua",
        "/lua/system/utils.lua",
        "/lua/footprints.lua",
        "/lua/system/Blueprints.lua",
    };
    return files;
}

namespace {

namespace fs = std::filesystem;

// As init_loader.cpp.
bool is_recognised_archive(const fs::path& entry) {
    std::string ext = entry.extension().string();
    std::transform(ext.begin(), ext.end(), ext.begin(),
                   [](unsigned char c) { return std::tolower(c); });
    return ext == ".scd" || ext == ".nx2" ||
           ext == ".nx5" || ext == ".zip";
}

config::FieldDiagnosis make_error(std::string field,
                                    std::string code,
                                    std::string message) {
    return {std::move(field), config::Severity::Error, std::move(code),
            std::move(message), config::ValueSource::Unset, ""};
}

// Asks without writing anything. If the file is not there yet its folder is asked.
bool can_write_file(const fs::path& target) {
    std::error_code ec;
#ifdef _WIN32
    auto to_wide = [](const std::string& s) {
        std::wstring w;
        w.resize(s.size());
        int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(),
                                     static_cast<int>(s.size()), w.data(),
                                     static_cast<int>(w.size()));
        w.resize(n > 0 ? n : 0);
        return w;
    };
    if (fs::exists(target, ec)) {
        return _waccess(to_wide(target.string()).c_str(), 2) == 0;
    }
    const auto parent = target.parent_path();
    if (parent.empty()) return false;
    return _waccess(to_wide(parent.string()).c_str(), 2) == 0;
#else
    if (fs::exists(target, ec)) {
        return access(target.c_str(), W_OK) == 0;
    }
    const auto parent = target.parent_path();
    if (parent.empty()) return false;
    return access(parent.c_str(), W_OK) == 0;
#endif
}

// Mounts every archive of <root>/gamedata. In which order does not matter for what is asked
// here. Also returns what was mounted, because no archives and a missing file are two different
// faults.
struct MountedRoot {
    vfs::VirtualFileSystem vfs;
    std::vector<std::string> mounted_archives;
    // The folder could not be read, which is not the same as not being there.
    bool permission_denied = false;
};

MountedRoot mount_gamedata(const fs::path& root) {
    MountedRoot result;
    std::error_code ec;
    const auto gamedata = root / "gamedata";

    std::vector<fs::path> archives;
    std::error_code iter_ec;
    // On an error the loop does not run, and iter_ec says why.
    for (auto it = fs::directory_iterator(gamedata, iter_ec);
         it != fs::directory_iterator(); ++it) {
        if (!it->exists()) continue;
        if (it->is_regular_file() && is_recognised_archive(it->path())) {
            archives.push_back(it->path());
        }
    }
    result.permission_denied = was_refused(iter_ec);

    std::sort(archives.begin(), archives.end());
    for (const auto& archive : archives) {
        // A damaged archive is logged and has no files.
        result.vfs.mount("/", std::make_unique<vfs::ZipMount>(archive));
        result.mounted_archives.push_back(archive.filename().string());
    }
    return result;
}

// By the engine's own question.
config::ContentProfile profile_from_corpus(const vfs::VirtualFileSystem& vfs) {
    const std::function<bool(std::string_view)> predicate =
        [&vfs](std::string_view p) { return vfs.file_exists(p); };
    const auto detected = osc::detect_game_profile(predicate);
    return detected == osc::GameProfile::FafExe
               ? config::ContentProfile::Faf
               : config::ContentProfile::RetailOnly;
}

RootValidation validate_forged_alliance(const fs::path& path) {
    RootValidation result;
    result.kind = RootKind::ForgedAlliance;
    result.path = path;
    const std::string field = "content.faPath";

    std::error_code ec;
    if (!fs::exists(path, ec)) {
        result.diagnoses.push_back(
            was_refused(ec)
                ? make_error(field, "fa_path_unreadable",
                             "FA path cannot be read: " + path.string())
                : make_error(field, "fa_path_not_found",
                             "FA path does not exist: " + path.string()));
        return result;
    }
    if (!fs::is_directory(path, ec)) {
        result.diagnoses.push_back(
            make_error(field, "fa_path_not_directory",
                       "FA path is not a directory: " + path.string()));
        return result;
    }

    const auto gamedata = path / "gamedata";
    // Not being allowed is another fault than not being there.
    {
        std::error_code sec;
        const auto status = fs::status(gamedata, sec);
        if (was_refused(sec)) {
            result.diagnoses.push_back(
                make_error(field, "fa_path_unreadable",
                           "FA path exists but cannot be read"));
            return result;
        }
        if (!fs::is_directory(status)) {
            result.diagnoses.push_back(
                make_error(field, "fa_root_missing_gamedata",
                           "FA root must contain a gamedata/ directory"));
            return result;
        }
    }

    auto mounted = mount_gamedata(path);
    if (mounted.permission_denied) {
        result.diagnoses.push_back(
            make_error(field, "fa_path_unreadable",
                       "FA gamedata/ exists but cannot be read"));
        return result;
    }
    if (mounted.mounted_archives.empty()) {
        result.diagnoses.push_back(
            make_error(field, "fa_root_no_archives",
                       "FA gamedata/ contains no .scd/.nx2/.nx5/.zip archives"));
        return result;
    }

    // All that are missing, not only the first.
    std::vector<std::string> missing;
    for (auto file : required_system_files()) {
        if (!mounted.vfs.file_exists(std::string(file))) {
            missing.emplace_back(file);
        }
    }
    // The first Supreme Commander (2007) has the same folders and most of the same files, and
    // is on sale beside this one. What it has not is the fourth faction.
    const auto commander = [&](const std::string& id) {
        return mounted.vfs.file_exists("/units/" + id + "/" + id + "_unit.bp");
    };
    if (commander("uel0001") && !commander("xsl0001")) {
        result.diagnoses.push_back(
            make_error(field, "fa_root_not_forged_alliance",
                       "this is Supreme Commander without Forged Alliance: the "
                       "Seraphim are missing in " + path.string()));
        return result;
    }
    if (!commander("uel0001")) missing.emplace_back("the units (units.scd)");
    if (!missing.empty()) {
        std::string msg =
            "FA root is missing required system files (loaded by name "
            "in init_loader.cpp or by /lua/RuleInit.lua): ";
        for (std::size_t i = 0; i < missing.size(); ++i) {
            if (i) msg += ", ";
            msg += missing[i];
        }
        result.diagnoses.push_back(
            make_error(field, "fa_root_missing_system_files", std::move(msg)));
        return result;
    }

    // If this is FAF's folder it is no use here.
    result.detected_profile = profile_from_corpus(mounted.vfs);
    if (result.detected_profile == config::ContentProfile::Faf) {
        result.diagnoses.push_back(
            make_error(field, "fa_root_actually_faf",
                       "the FA path resolves to FAF data, not retail FA; "
                       "check whether the FA and FAF paths are swapped"));
        return result;
    }

    result.usable = true;
    return result;
}

RootValidation validate_faf_data(const fs::path& path) {
    RootValidation result;
    result.kind = RootKind::FafData;
    result.path = path;
    const std::string field = "content.fafPath";

    std::error_code ec;
    if (!fs::exists(path, ec)) {
        result.diagnoses.push_back(
            was_refused(ec)
                ? make_error(field, "faf_path_unreadable",
                             "FAF data path cannot be read: " + path.string())
                : make_error(field, "faf_path_not_found",
                             "FAF data path does not exist: " + path.string()));
        // Without a folder there is nothing to write to.
        return result;
    }
    if (!fs::is_directory(path, ec)) {
        result.diagnoses.push_back(
            make_error(field, "faf_path_not_directory",
                       "FAF data path is not a directory"));
        return result;
    }

    // FAF may be missing, but a folder that is none is reported for this field.
    auto mounted = mount_gamedata(path);
    if (mounted.permission_denied) {
        result.diagnoses.push_back(
            make_error(field, "faf_path_unreadable",
                       "FAF gamedata/ exists but cannot be read"));
        result.can_record_fa_path = can_write_file(path / "fa_path.lua");
        return result;
    }
    if (mounted.mounted_archives.empty()) {
        result.diagnoses.push_back(
            make_error(field, "faf_root_no_archives",
                       "FAF data root must contain a gamedata/ directory "
                       "with archives"));
        result.can_record_fa_path = can_write_file(path / "fa_path.lua");
        return result;
    }

    result.detected_profile = profile_from_corpus(mounted.vfs);
    if (result.detected_profile != config::ContentProfile::Faf) {
        result.diagnoses.push_back(
            make_error(field, "faf_root_no_faf_markers",
                       "FAF data root archives do not contain any FAF sim "
                       "module (NavUtils/NavGenerator/MatchState)"));
        result.can_record_fa_path = can_write_file(path / "fa_path.lua");
        return result;
    }

    // FAF's own init file is what starts it.
    if (!fs::is_regular_file(path / "bin" / "init_faf.lua", ec)) {
        result.diagnoses.push_back(
            make_error(field, "faf_root_no_init",
                       "the FAF data root has no bin/init_faf.lua: " + path.string()));
        result.can_record_fa_path = can_write_file(path / "fa_path.lua");
        return result;
    }

    // The path to the game has to be written to fa_path.lua. Whether that is possible is asked
    // now, so that the screen can say so. The folder is good in any case.
    result.can_record_fa_path = can_write_file(path / "fa_path.lua");
    if (!result.can_record_fa_path) {
        result.diagnoses.push_back(
            make_error(field, "faf_path_not_recordable",
                       "cannot write <FAF>/fa_path.lua; the selected FA path "
                       "cannot take effect"));
    }
    result.usable = true;
    return result;
}

}  // namespace

RootValidation validate_root(RootKind kind, const fs::path& path) {
    return kind == RootKind::ForgedAlliance
               ? validate_forged_alliance(path)
               : validate_faf_data(path);
}

config::ValidationReport validate_pair(const RootValidation& fa,
                                        const RootValidation& faf,
                                        config::ContentProfile chosen) {
    config::ValidationReport report;

    // Only what is wrong with the two together; the rest is reported for each by itself.

    // The same folder for both cannot be right.
    if (fa.kind == RootKind::ForgedAlliance &&
        faf.kind == RootKind::FafData &&
        !fa.path.empty() && fa.path == faf.path) {
        report.add({"content.fafPath", config::Severity::Error,
                    "roots_identical",
                    "FA and FAF paths are the same directory; FAF overlays FA, "
                    "it does not replace it",
                    config::ValueSource::Unset, ""});
    }

    // Each is the other: the two have been swapped.
    if (fa.kind == RootKind::ForgedAlliance &&
        faf.kind == RootKind::FafData &&
        fa.detected_profile == config::ContentProfile::Faf &&
        faf.detected_profile == config::ContentProfile::RetailOnly) {
        report.add({"content.faPath", config::Severity::Error,
                    "roots_swapped",
                    "FA path resolves to FAF data and FAF path resolves to "
                    "retail data; the two paths look swapped",
                    config::ValueSource::Unset, ""});
    }

    // Unknown means that nothing has been chosen yet.
    if (chosen == config::ContentProfile::Faf) {
        if (!fa.usable) {
            report.add({"content.profile", config::Severity::Error,
                        "chosen_profile_missing_fa",
                        "chosen profile 'faf' requires a usable FA root",
                        config::ValueSource::Unset, ""});
        }
        if (!faf.usable) {
            report.add({"content.profile", config::Severity::Error,
                        "chosen_profile_missing_faf",
                        "chosen profile 'faf' requires a usable FAF data root; "
                        "switch to 'retail' for the retail-only route",
                        config::ValueSource::Unset, ""});
        }
    } else if (chosen == config::ContentProfile::RetailOnly) {
        if (!fa.usable) {
            report.add({"content.profile", config::Severity::Error,
                        "chosen_profile_missing_fa",
                        "chosen profile 'retail' requires a usable FA root",
                        config::ValueSource::Unset, ""});
        }
        // Without FAF its folder does not matter; a good one that is not used is a warning.
        if (faf.usable) {
            report.add({"content.profile", config::Severity::Warning,
                        "retail_profile_ignores_faf",
                        "FAF data root is selected but ignored under the "
                        "retail profile",
                        config::ValueSource::Unset, ""});
        }
    }

    return report;
}

}  // namespace osc::content
