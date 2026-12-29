#pragma once

#include "vfs/mount_point.hpp"
#include <filesystem>

namespace osc::vfs {

/// A folder.
class DirectoryMount : public MountPoint {
public:
    explicit DirectoryMount(std::filesystem::path root);

    std::optional<std::vector<char>> read_file(
        std::string_view relative_path) const override;
    bool file_exists(std::string_view relative_path) const override;
    std::vector<std::string> find_files(
        std::string_view directory,
        std::string_view pattern) const override;
    std::optional<FileInfo> get_file_info(
        std::string_view relative_path) const override;
    std::string provider_id() const override {
        // Only the last two names, so that it is the same on every computer.
        const auto parent = root_.parent_path().filename().string();
        const auto leaf = root_.filename().string();
        return "dir:" + (parent.empty() ? leaf : parent + "/" + leaf);
    }

private:
    std::filesystem::path root_;

    /// The path on disk for a path inside the mount, or nullopt for one that
    /// is not inside it: "..", or an absolute path. A link on the disk is
    /// followed wherever it leads, as retail does: people link the map or mod
    /// they are working on into the game's folder.
    std::optional<std::filesystem::path> resolve(
        std::string_view relative_path) const;
};

} // namespace osc::vfs
