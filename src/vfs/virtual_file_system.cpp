#include "vfs/virtual_file_system.hpp"

#include <algorithm>
#include <set>
#include <spdlog/spdlog.h>
#include <zlib.h>

namespace osc::vfs {

std::optional<u32> MountPoint::checksum(std::string_view relative_path) const {
    const auto data = read_file(relative_path);
    if (!data) return std::nullopt;
    return static_cast<u32>(crc32(0, reinterpret_cast<const Bytef*>(data->data()),
                                  static_cast<uInt>(data->size())));
}

std::string VirtualFileSystem::normalize(std::string_view path) {
    // Rebuilt one component at a time, so that ".." can only take back a folder
    // this path has named: at the root it has nothing to take, and no result
    // holds a ".." for a mount to follow out of its folder.
    std::string result;
    result.reserve(path.size() + 1);
    for (size_t start = 0; start <= path.size();) {
        const size_t end = std::min(path.find_first_of("/\\", start), path.size());
        const auto part = path.substr(start, end - start);
        start = end + 1;
        if (part.empty() || part == ".") continue;
        if (part == "..") {
            if (!result.empty()) result.erase(result.rfind('/'));
            continue;
        }
        result += '/';
        for (const char c : part)
            result += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return result.empty() ? "/" : result;
}

std::optional<std::string> VirtualFileSystem::strip_mountpoint(
    std::string_view path, std::string_view mountpoint) {
    if (mountpoint == "/") {
        return std::string(path);
    }

    if (path.size() >= mountpoint.size() &&
        path.compare(0, mountpoint.size(), mountpoint) == 0) {
        if (path.size() == mountpoint.size()) {
            return std::string("/");
        }
        if (path[mountpoint.size()] == '/') {
            return std::string(path.substr(mountpoint.size()));
        }
    }

    return std::nullopt;
}

void VirtualFileSystem::mount(std::string mountpoint,
                               std::unique_ptr<MountPoint> source,
                               bool game_folder) {
    auto mp = normalize(mountpoint);
    spdlog::debug("VFS: mounting at '{}'", mp);
    mounts_.push_back({std::move(mp), std::move(source), game_folder});
    // A file that was not there may be there now.
    info_cache_.clear();
    ++generation_;
}

std::optional<std::vector<char>> VirtualFileSystem::read_file(
    std::string_view path) const {
    return read(path, false);
}

std::optional<std::vector<char>> VirtualFileSystem::read_game_file(
    std::string_view path) const {
    return read(path, true);
}

std::optional<std::vector<char>> VirtualFileSystem::read(
    std::string_view path, bool game_folder_only) const {
    auto norm = normalize(path);

    // The first one that has it wins: FAF's patches come before the game.
    for (const auto& entry : mounts_) {
        if (game_folder_only && !entry.game_folder) continue;
        auto remainder = strip_mountpoint(norm, entry.mountpoint);
        if (remainder) {
            auto data = entry.source->read_file(*remainder);
            if (data) return data;
        }
    }

    return std::nullopt;
}

std::optional<u32> VirtualFileSystem::checksum(std::string_view path) const {
    const auto norm = normalize(path);
    for (const auto& entry : mounts_)
        if (const auto remainder = strip_mountpoint(norm, entry.mountpoint))
            if (const auto crc = entry.source->checksum(*remainder)) return crc;
    return std::nullopt;
}

bool VirtualFileSystem::file_exists(std::string_view path) const {
    auto norm = normalize(path);

    for (const auto& entry : mounts_) {
        auto remainder = strip_mountpoint(norm, entry.mountpoint);
        if (remainder && entry.source->file_exists(*remainder)) {
            return true;
        }
    }

    return false;
}

std::vector<std::string> VirtualFileSystem::find_files(
    std::string_view directory, std::string_view pattern) const {
    auto norm_dir = normalize(directory);
    std::set<std::string> seen;
    std::vector<std::string> results;

    for (const auto& entry : mounts_) {
        auto remainder = strip_mountpoint(norm_dir, entry.mountpoint);
        // Or all of it, when it is mounted somewhere below the directory: FAF
        // mounts each of the player's own maps and mods in a place of its own.
        if (!remainder && strip_mountpoint(entry.mountpoint, norm_dir))
            remainder = "/";
        if (!remainder) continue;

        auto found = entry.source->find_files(*remainder, pattern);
        for (auto& f : found) {
            std::string full_path;
            if (entry.mountpoint == "/") {
                full_path = f;
            } else {
                full_path = normalize(entry.mountpoint + f);
            }

            if (!seen.contains(full_path)) {
                seen.insert(full_path);
                results.push_back(std::move(full_path));
            }
        }
    }

    return results;
}

std::vector<std::string>
VirtualFileSystem::provider_candidates(std::string_view path) const {
    std::vector<std::string> out;
    const auto norm = normalize(path);
    for (const auto& entry : mounts_) {
        auto remainder = strip_mountpoint(norm, entry.mountpoint);
        if (!remainder) continue;
        if (!entry.source->file_exists(*remainder)) continue;
        out.push_back(entry.source->provider_id());
    }
    return out;
}

std::optional<VirtualFileSystem::Resolution>
VirtualFileSystem::resolve_provider(std::string_view path) const {
    const auto norm = normalize(path);
    std::optional<Resolution> first;
    int candidates = 0;
    for (const auto& entry : mounts_) {
        auto remainder = strip_mountpoint(norm, entry.mountpoint);
        if (!remainder) continue;
        if (!entry.source->file_exists(*remainder)) continue;
        ++candidates;
        if (!first)
            first = Resolution{entry.source->provider_id(), entry.mountpoint, 0,
                               entry.game_folder};
    }
    if (first) first->candidates = candidates;
    return first;
}

std::optional<FileInfo> VirtualFileSystem::get_file_info(
    std::string_view path) const {
    auto norm = normalize(path);

    {
        const std::lock_guard lock(*info_mutex_);
        auto cached = info_cache_.find(norm);
        if (cached != info_cache_.end()) return cached->second;
    }

    std::optional<FileInfo> found;
    for (const auto& entry : mounts_) {
        auto remainder = strip_mountpoint(norm, entry.mountpoint);
        if (remainder) {
            auto info = entry.source->get_file_info(*remainder);
            if (info) { found = info; break; }
        }
    }
    const std::lock_guard lock(*info_mutex_);
    info_cache_.emplace(norm, found);
    return found;
}

void VirtualFileSystem::clear() {
    mounts_.clear();
    info_cache_.clear();
    ++generation_;
}

} // namespace osc::vfs
