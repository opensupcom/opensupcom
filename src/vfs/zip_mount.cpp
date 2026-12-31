#include "vfs/zip_mount.hpp"

#include <algorithm>
#include <limits>
#include <spdlog/spdlog.h>
#include <minizip/unzip.h>

#ifdef _WIN32
#include <cstdio>
#include <fcntl.h>
#include <io.h>
#include <windows.h>
#endif

namespace osc::vfs {

std::string ZipMount::normalize_key(std::string_view path) {
    std::string result(path);
    std::replace(result.begin(), result.end(), '\\', '/');
    std::transform(result.begin(), result.end(), result.begin(),
                   [](unsigned char c) { return std::tolower(c); });
    if (!result.empty() && result[0] == '/') {
        result.erase(0, 1);
    }
    return result;
}

namespace {

// An archive is open as long as it is mounted, and FAF's client may update it meanwhile: it
// deletes the old file, or moves it away, and copies the new one to its name. What we have open
// is then still the old one, whole, and the next start gets the new one.
//   macOS, Linux  That is so by nature. Whoever writes into the file itself is not kept from it,
//                 and then we read at places that are no longer right.
//   Windows       It has to be allowed (FILE_SHARE_DELETE), which fopen() does not. Writing into
//                 the file is refused as long as we have it, since FILE_SHARE_WRITE is not given.
#ifdef _WIN32
voidpf ZCALLBACK open_replaceable(voidpf, const void* path, int) {
    const HANDLE handle = CreateFileW(static_cast<const wchar_t*>(path), GENERIC_READ,
                                      FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                                      FILE_ATTRIBUTE_NORMAL, nullptr);
    if (handle == INVALID_HANDLE_VALUE) return nullptr;
    // As a FILE, because minizip reads the list byte by byte, and a FILE has a buffer.
    const int fd = _open_osfhandle(reinterpret_cast<intptr_t>(handle), _O_RDONLY | _O_BINARY);
    if (fd == -1) {
        CloseHandle(handle);
        return nullptr;
    }
    std::FILE* file = _fdopen(fd, "rb");
    if (!file) _close(fd);
    return file;
}

unzFile open_archive(const std::filesystem::path& path) {
    zlib_filefunc64_def files{};
    fill_fopen64_filefunc(&files);
    files.zopen64_file = open_replaceable;
    return unzOpen2_64(path.c_str(), &files);
}
#else
unzFile open_archive(const std::filesystem::path& path) { return unzOpen(path.c_str()); }
#endif

/// Why an entry cannot be what its directory record says, or nullptr. The
/// record's sizes are the archive author's word, and the size of the read
/// buffer is taken from them.
const char* impossible(const unz_file_info64& info, u64 archive_size) {
    if (info.compressed_size > archive_size)
        return "is larger than the archive";
    // unzReadCurrentFile() returns the size it read as an int.
    if (info.uncompressed_size > static_cast<u64>(std::numeric_limits<int>::max()))
        return "is over 2 GB";
    switch (info.compression_method) {
    case 0: // stored
        return info.uncompressed_size > info.compressed_size
                   ? "claims more bytes than are stored" : nullptr;
    case Z_DEFLATED:
        // Deflate's best code is 2 bits for 258 bytes: 1032 to 1.
        return info.uncompressed_size > info.compressed_size * 1032
                   ? "claims more bytes than deflate can produce" : nullptr;
    default:
        return "uses an unsupported compression method";
    }
}

} // namespace

ZipMount::ZipMount(const std::filesystem::path& archive_path)
    : archive_path_(archive_path) {
    zip_handle_ = open_archive(archive_path);
    if (!zip_handle_) {
        spdlog::error("Failed to open ZIP archive: {}", archive_path.string());
        return;
    }

    std::error_code ec;
    const u64 archive_size = std::filesystem::file_size(archive_path, ec);
    // A name's length is a u16 in the format, so this takes any of them and
    // the terminator minizip adds only when there is room for it.
    std::vector<char> filename(size_t{1} << 16);

    unz_global_info64 global{};
    unzGetGlobalInfo64(static_cast<unzFile>(zip_handle_), &global);
    u64 walked = 0;

    int ret = unzGoToFirstFile(static_cast<unzFile>(zip_handle_));
    while (ret == UNZ_OK) {
        unz_file_info64 file_info{};
        if (unzGetCurrentFileInfo64(static_cast<unzFile>(zip_handle_),
                                    &file_info, filename.data(),
                                    static_cast<uLong>(filename.size()),
                                    nullptr, 0, nullptr, 0) != UNZ_OK)
            break;
        walked++;

        const std::string name(filename.data());
        const bool is_file = !name.empty() && name.back() != '/';
        const char* problem = is_file ? impossible(file_info, archive_size) : nullptr;
        if (problem) {
            spdlog::warn("File '{}' in '{}' refused: it {} ({} bytes from {})",
                         name, archive_path.string(), problem,
                         file_info.uncompressed_size, file_info.compressed_size);
        } else if (is_file) { // entries ending with / are directories
            ZipEntryInfo entry;
            entry.original_name = name;
            entry.uncompressed_size = file_info.uncompressed_size;
            entry.crc = static_cast<u32>(file_info.crc);
            // Noted, so that it need not be searched for again.
            unz_file_pos pos{};
            if (unzGetFilePos(static_cast<unzFile>(zip_handle_), &pos) == UNZ_OK) {
                entry.pos_in_zip_directory = pos.pos_in_zip_directory;
                entry.num_of_file = pos.num_of_file;
            }
            entries_[normalize_key(name)] = std::move(entry);
        }

        ret = unzGoToNextFile(static_cast<unzFile>(zip_handle_));
    }

    if (walked < global.number_entry)
        spdlog::warn("ZIP archive '{}' has a damaged directory: {} of its {} "
                     "entries can be read",
                     archive_path.string(), walked, global.number_entry);

    spdlog::debug("ZIP mount {}: {} files indexed",
                  archive_path.filename().string(), entries_.size());
}

ZipMount::~ZipMount() {
    if (zip_handle_) {
        unzClose(static_cast<unzFile>(zip_handle_));
    }
}

std::optional<std::vector<char>> ZipMount::read_file(
    std::string_view relative_path) const {
    if (!zip_handle_) return std::nullopt;

    auto key = normalize_key(relative_path);
    auto it = entries_.find(key);
    if (it == entries_.end()) {
        return std::nullopt;
    }

    // From finding it to closing it, for the handle can only do one at a time.
    std::lock_guard<std::mutex> lock(zip_mutex_);

    // Straight to where it is, or by its name if that is not known. By name would search the
    // whole archive each time.
    if (it->second.original_name.empty()) return std::nullopt;
    unz_file_pos pos{};
    pos.pos_in_zip_directory = it->second.pos_in_zip_directory;
    pos.num_of_file = it->second.num_of_file;
    const bool located =
        (pos.pos_in_zip_directory != 0 &&
         unzGoToFilePos(static_cast<unzFile>(zip_handle_), &pos) == UNZ_OK) ||
        unzLocateFile(static_cast<unzFile>(zip_handle_),
                      it->second.original_name.c_str(), 2) == UNZ_OK;
    if (!located) return std::nullopt;

    if (unzOpenCurrentFile(static_cast<unzFile>(zip_handle_)) != UNZ_OK) {
        return std::nullopt;
    }

    std::vector<char> buffer(it->second.uncompressed_size);
    int bytes_read = unzReadCurrentFile(static_cast<unzFile>(zip_handle_),
                                         buffer.data(),
                                         static_cast<unsigned>(buffer.size()));
    unzCloseCurrentFile(static_cast<unzFile>(zip_handle_));

    if (bytes_read < 0 ||
        static_cast<u64>(bytes_read) != it->second.uncompressed_size) {
        if (damaged_.insert(key).second)
            spdlog::warn("File '{}' in '{}' refused: its data is damaged",
                         it->second.original_name, archive_path_.string());
        return std::nullopt;
    }

    return buffer;
}

bool ZipMount::file_exists(std::string_view relative_path) const {
    return entries_.contains(normalize_key(relative_path));
}

std::vector<std::string> ZipMount::find_files(
    std::string_view directory, std::string_view pattern) const {
    std::vector<std::string> results;

    std::string dir_key = normalize_key(directory);
    if (!dir_key.empty() && dir_key.back() != '/') {
        dir_key += '/';
    }

    std::string pat(pattern);
    std::transform(pat.begin(), pat.end(), pat.begin(),
                   [](unsigned char c) { return std::tolower(c); });
    std::string suffix;
    if (!pat.empty() && pat[0] == '*') {
        suffix = pat.substr(1);
    }

    for (const auto& [key, entry] : entries_) {
        if (!dir_key.empty() && key.compare(0, dir_key.size(), dir_key) != 0) {
            continue;
        }

        bool match = false;
        if (suffix.empty()) {
            match = true;
        } else if (key.size() >= suffix.size()) {
            match = key.compare(key.size() - suffix.size(),
                                suffix.size(), suffix) == 0;
        }

        if (match) {
            results.push_back("/" + key);
        }
    }

    // Sorted, because scripts go by the order: the later file wins.
    std::sort(results.begin(), results.end());
    return results;
}

std::optional<FileInfo> ZipMount::get_file_info(
    std::string_view relative_path) const {
    auto key = normalize_key(relative_path);
    auto it = entries_.find(key);
    if (it == entries_.end()) {
        return std::nullopt;
    }

    FileInfo info;
    info.size_bytes = it->second.uncompressed_size;
    info.is_folder = false;
    return info;
}

std::optional<u32> ZipMount::checksum(std::string_view relative_path) const {
    const auto it = entries_.find(normalize_key(relative_path));
    if (it == entries_.end()) return std::nullopt;
    return it->second.crc;
}

} // namespace osc::vfs
