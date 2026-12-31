#pragma once

#include "vfs/mount_point.hpp"

#include <filesystem>
#include <mutex>
#include <set>
#include <unordered_map>

namespace osc::vfs {

/// An archive (.scd, .nx2, .zip).
class ZipMount : public MountPoint {
public:
    /// Opens the ZIP file and reads its central directory. An entry whose
    /// sizes cannot be true is logged and left out, as if it were missing.
    explicit ZipMount(const std::filesystem::path& archive_path);
    ~ZipMount() override;

    ZipMount(const ZipMount&) = delete;
    ZipMount& operator=(const ZipMount&) = delete;

    std::optional<std::vector<char>> read_file(
        std::string_view relative_path) const override;
    bool file_exists(std::string_view relative_path) const override;
    std::vector<std::string> find_files(
        std::string_view directory,
        std::string_view pattern) const override;
    std::optional<FileInfo> get_file_info(
        std::string_view relative_path) const override;
    std::optional<u32> checksum(std::string_view relative_path) const override;
    std::string provider_id() const override {
        return "zip:" + archive_path_.filename().string();
    }

private:
    struct ZipEntryInfo {
        std::string original_name; // as stored in the ZIP
        u64 uncompressed_size = 0;
        u32 crc = 0;

        /// Where the entry is in the archive's list, so that it need not be searched for by
        /// name.
        unsigned long pos_in_zip_directory = 0;
        unsigned long num_of_file = 0;
    };

    std::filesystem::path archive_path_;
    void* zip_handle_ = nullptr; // unzFile from minizip
    mutable std::mutex zip_mutex_; // protects zip_handle_ for concurrent reads
    mutable std::set<std::string> damaged_; // already logged; under zip_mutex_

    /// By normalized names.
    std::unordered_map<std::string, ZipEntryInfo> entries_;

    /// Lower case, forward slashes, no slash at the beginning.
    static std::string normalize_key(std::string_view path);
};

} // namespace osc::vfs
