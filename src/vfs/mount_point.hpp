#pragma once

#include "core/types.hpp"
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace osc::vfs {

struct FileInfo {
    u64 size_bytes = 0;
    bool is_folder = false;
};

/// A folder or an archive.
class MountPoint {
public:
    virtual ~MountPoint() = default;

    virtual std::optional<std::vector<char>> read_file(
        std::string_view relative_path) const = 0;

    virtual bool file_exists(std::string_view relative_path) const = 0;

    /// '*' stands for anything ("*.bp").
    virtual std::vector<std::string> find_files(
        std::string_view directory,
        std::string_view pattern) const = 0;

    virtual std::optional<FileInfo> get_file_info(
        std::string_view relative_path) const = 0;

    /// The CRC-32 of the file. It is read for that, but an archive has it in its list.
    virtual std::optional<u32> checksum(std::string_view relative_path) const;

    /// A name for the log of loads: the same file can be in several archives, and this says
    /// which one it came from.
    virtual std::string provider_id() const = 0;
};

} // namespace osc::vfs
