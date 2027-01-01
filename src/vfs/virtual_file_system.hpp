#pragma once

#include "vfs/mount_point.hpp"

#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace osc::vfs {

/// The game's files, from folders and archives that lie over each other. The first one that has
/// a file wins, so FAF's patches are mounted before the game.
class VirtualFileSystem {
public:
    /// Add a mount. Earlier mounts have higher priority. `game_folder`: this is
    /// the game's own folder, or one of ours, not something a map or a mod came in.
    void mount(std::string mountpoint, std::unique_ptr<MountPoint> source,
               bool game_folder = false);

    std::optional<std::vector<char>> read_file(std::string_view path) const;

    /// read_file, from the game's own folder alone: for a file that is given
    /// to a library which trusts it.
    std::optional<std::vector<char>> read_game_file(std::string_view path) const;

    bool file_exists(std::string_view path) const;

    std::vector<std::string> find_files(
        std::string_view directory, std::string_view pattern) const;

    std::optional<FileInfo> get_file_info(std::string_view path) const;

    /// CRC-32 of the file that read_file would give.
    std::optional<u32> checksum(std::string_view path) const;

    /// For the log of loads: which one the file came from, and how many have it.
    struct Resolution {
        std::string provider;   // provider_id() of the winning mount
        std::string mountpoint;
        int candidates = 0;     // how many mounts contain this path
        bool game_folder = false; // as the mount was marked
    };
    std::optional<Resolution> resolve_provider(std::string_view path) const;

    /// All that have the file, in order. The same archive can be there several times.
    std::vector<std::string> provider_candidates(std::string_view path) const;

    size_t mount_count() const { return mounts_.size(); }

    void clear();

    /// Another number whenever something is mounted or taken away, for whoever keeps something
    /// that he has read from a file.
    u64 generation() const { return generation_; }

    /// Lower case, forward slashes, without "." and "..".
    static std::string normalize(std::string_view path);

private:
    struct MountEntry {
        std::string mountpoint; // Normalized, e.g., "/" or "/maps/mymap"
        std::unique_ptr<MountPoint> source;
        bool game_folder = false;
    };

    std::optional<std::vector<char>> read(std::string_view path,
                                          bool game_folder_only) const;

    std::vector<MountEntry> mounts_;

    /// What get_file_info() has found, and what it has not: asking the disk for a missing file
    /// takes long, and scripts do so in every frame. Emptied by mount() and clear().
    /// The match's scripts and the interface's may ask at the same time.
    std::unique_ptr<std::mutex> info_mutex_ = std::make_unique<std::mutex>();
    mutable std::unordered_map<std::string, std::optional<FileInfo>> info_cache_;

    u64 generation_ = 0;

    /// Nothing if the path does not begin with it.
    static std::optional<std::string> strip_mountpoint(
        std::string_view path, std::string_view mountpoint);
};

} // namespace osc::vfs
