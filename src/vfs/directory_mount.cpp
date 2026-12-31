#include "vfs/directory_mount.hpp"

#include <algorithm>
#include <fstream>
#include <spdlog/spdlog.h>

namespace osc::vfs {

namespace fs = std::filesystem;

namespace {

#if !defined(_WIN32) && !defined(__APPLE__)
std::string in_small_letters(std::string name) {
    std::transform(name.begin(), name.end(), name.begin(),
                   [](unsigned char c) { return std::tolower(c); });
    return name;
}
#endif

/// The scripts are written for Windows and the virtual file system has every path in small
/// letters, but a disk of Linux tells SCMP_009 from scmp_009. So: the path with the names that
/// the disk has, or as it came if there is none.
fs::path as_on_disk(const fs::path& root, const fs::path& relative) {
#if !defined(_WIN32) && !defined(__APPLE__)
    std::error_code ec;
    fs::path found = root;
    for (const auto& part : relative) {
        if (fs::path as_is = found / part; fs::exists(as_is, ec)) {
            found = std::move(as_is);
            continue;
        }
        const std::string wanted = in_small_letters(part.string());
        fs::path best;
        fs::directory_iterator it(found, ec);
        for (; !ec && it != fs::directory_iterator(); it.increment(ec)) {
            // The first by name, because the order of a folder differs from disk to disk.
            if (in_small_letters(it->path().filename().string()) == wanted &&
                (best.empty() || it->path() < best))
                best = it->path();
        }
        if (best.empty()) return root / relative;
        found = std::move(best);
    }
    return found;
#else
    return root / relative;
#endif
}

} // namespace

DirectoryMount::DirectoryMount(fs::path root) : root_(std::move(root)) {}

std::optional<fs::path> DirectoryMount::resolve(
    std::string_view relative_path) const {
    while (!relative_path.empty() && relative_path.front() == '/')
        relative_path.remove_prefix(1);
    const fs::path relative(relative_path);
    // `root_ / relative` is just `relative` when that names its own root.
    if (relative.has_root_path()) return std::nullopt;
    for (const auto& part : relative)
        if (part == "..") return std::nullopt;
    return as_on_disk(root_, relative);
}

std::optional<std::vector<char>> DirectoryMount::read_file(
    std::string_view relative_path) const {
    const auto full_path = resolve(relative_path);
    std::error_code ec;
    // Opening a folder or a pipe can succeed, and then has no size to read.
    if (!full_path || !fs::is_regular_file(*full_path, ec)) return std::nullopt;

    std::ifstream file(*full_path, std::ios::binary | std::ios::ate);
    if (!file.is_open()) {
        return std::nullopt;
    }

    const auto size = file.tellg();
    if (size < 0) return std::nullopt;
    file.seekg(0, std::ios::beg);

    std::vector<char> buffer(static_cast<size_t>(size));
    if (!file.read(buffer.data(), size)) {
        return std::nullopt;
    }

    return buffer;
}

bool DirectoryMount::file_exists(std::string_view relative_path) const {
    const auto full_path = resolve(relative_path);
    std::error_code ec; // a name too long for the disk is an error, not a "no"
    return full_path && fs::exists(*full_path, ec);
}

std::vector<std::string> DirectoryMount::find_files(
    std::string_view directory, std::string_view pattern) const {
    const auto dir_path = resolve(directory);
    std::vector<std::string> results;

    std::error_code ec;
    if (!dir_path || !fs::is_directory(*dir_path, ec)) {
        return results;
    }

    // Such as "*.bp" or "*_unit.bp": compared by the end.
    std::string pat(pattern);
    std::transform(pat.begin(), pat.end(), pat.begin(),
                   [](unsigned char c) { return std::tolower(c); });

    std::string suffix;
    if (!pat.empty() && pat[0] == '*') {
        suffix = pat.substr(1);
    }

    // Every step reports into `ec`: the throwing forms end the process on a
    // folder that cannot be read or a link that points at itself.
    fs::recursive_directory_iterator it(
        *dir_path, fs::directory_options::skip_permission_denied, ec);
    for (; !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
        const auto& entry = *it;
        std::error_code entry_ec;
        if (entry.is_regular_file(entry_ec)) {
            std::string filename = entry.path().filename().string();
            std::string filename_lower = filename;
            std::transform(filename_lower.begin(), filename_lower.end(),
                           filename_lower.begin(),
                           [](unsigned char c) { return std::tolower(c); });

            bool match = false;
            if (suffix.empty()) {
                match = true; // "*" matches everything
            } else if (filename_lower.size() >= suffix.size()) {
                match = filename_lower.compare(filename_lower.size() - suffix.size(),
                                                suffix.size(), suffix) == 0;
            }

            if (match) {
                const auto rel = entry.path().lexically_relative(root_);
                std::string virtual_path = "/" + rel.generic_string();
                std::transform(virtual_path.begin(), virtual_path.end(),
                               virtual_path.begin(),
                               [](unsigned char c) { return std::tolower(c); });
                results.push_back(std::move(virtual_path));
            }
        }
    }

    // Sorted, because the order differs from one file system to another, and scripts go by it:
    // the later file wins.
    std::sort(results.begin(), results.end());
    return results;
}

std::optional<FileInfo> DirectoryMount::get_file_info(
    std::string_view relative_path) const {
    const auto full_path = resolve(relative_path);
    std::error_code ec;

    if (!full_path || !fs::exists(*full_path, ec)) {
        return std::nullopt;
    }

    FileInfo info;
    info.is_folder = fs::is_directory(*full_path, ec);
    if (!info.is_folder) {
        info.size_bytes = fs::file_size(*full_path, ec);
    }
    return info;
}

} // namespace osc::vfs
