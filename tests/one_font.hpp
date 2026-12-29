#pragma once
// Fonts for tests that draw or measure text without the game's files.

#include "core/types.hpp"
#include "vfs/virtual_file_system.hpp"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace osc::test {

/// The one TTF of this repository. It has Latin letters and no Cyrillic.
inline std::vector<char> repository_font() {
    std::ifstream f(std::filesystem::path(OSC_TEST_SOURCE_DIR) /
                        "../src/bootstrap/assets/ChakraPetch-Regular.ttf",
                    std::ios::binary);
    return {std::istreambuf_iterator<char>(f), {}};
}

/// The same file with another table of characters: ASCII only, and other shapes
/// for that, so that it can be told from the first.
inline std::vector<char> ascii_only_font() {
    auto font = repository_font();
    const auto put = [&](size_t at, u32 value, int bytes) {
        for (int i = 0; i < bytes; ++i)
            font[at + i] = static_cast<char>(value >> (8 * (bytes - 1 - i)));
    };
    const size_t table = font.size();
    constexpr u32 kFirst = ' ', kCount = '~' - ' ' + 1;
    // cmap version 0 with one subtable, for Windows' Unicode, of format 6.
    const u32 numbers[] = {0, 1, 3, 1, 0, 12, 6, 10 + 2 * kCount, 0, kFirst, kCount};
    font.resize(table + 2 * (std::size(numbers) + kCount));
    size_t at = table;
    for (u32 n : numbers) put(at, n, 2), at += 2;
    // The third glyph is the space, in this file as in most.
    for (u32 i = 0; i < kCount; ++i) put(at, i ? 40 + i : 3, 2), at += 2;
    // The file's list of tables: 16 bytes each from byte 12 on.
    for (size_t entry = 12;; entry += 16)
        if (std::string(&font[entry], 4) == "cmap") {
            put(entry + 8, static_cast<u32>(table), 4);
            put(entry + 12, static_cast<u32>(font.size() - table), 4);
            return font;
        }
}

/// Two bytes of a font, and where a table of it begins.
inline int number_in(const std::vector<char>& font, size_t at) {
    return static_cast<u8>(font.at(at)) << 8 | static_cast<u8>(font.at(at + 1));
}
inline size_t table_in(const std::vector<char>& font, const std::string& name) {
    size_t entry = 12;
    while (std::string(&font.at(entry), 4) != name) entry += 16;
    return static_cast<size_t>(number_in(font, entry + 8)) << 16 |
           static_cast<size_t>(number_in(font, entry + 10));
}

/// The font with `table` in the place of the one called `instead_of`, which no
/// part of the engine reads.
inline std::vector<char> with_table(std::vector<char> font, const std::string& name,
                                    const std::vector<u8>& table,
                                    const std::string& instead_of) {
    while (font.size() % 4) font.push_back(0);
    const auto put = [&](size_t at, size_t value) {
        for (int i = 0; i < 4; ++i)
            font[at + i] = static_cast<char>(value >> (8 * (3 - i)));
    };
    for (size_t entry = 12;; entry += 16)
        if (std::string(&font[entry], 4) == instead_of) {
            std::copy(name.begin(), name.end(), font.begin() + static_cast<std::ptrdiff_t>(entry));
            put(entry + 8, font.size());
            put(entry + 12, table.size());
            font.insert(font.end(), table.begin(), table.end());
            return font;
        }
}

/// Serves fonts by the end of their path and nothing else.
class FontMount : public vfs::MountPoint {
public:
    explicit FontMount(std::map<std::string, std::vector<char>> fonts)
        : fonts_(std::move(fonts)) {}
    std::optional<std::vector<char>> read_file(
        std::string_view path) const override {
        for (const auto& [name, bytes] : fonts_)
            if (path.ends_with(name)) return bytes;
        return std::nullopt;
    }
    bool file_exists(std::string_view path) const override {
        return read_file(path).has_value();
    }
    std::vector<std::string> find_files(std::string_view,
                                        std::string_view) const override {
        return {};
    }
    std::optional<vfs::FileInfo> get_file_info(std::string_view) const override {
        return std::nullopt;
    }
    std::string provider_id() const override { return "some-fonts"; }

private:
    std::map<std::string, std::vector<char>> fonts_;
};

/// A file system with the repository's font as the game's Arial, and with one
/// that has ASCII only as its Zeroes Three.
struct SomeFonts {
    vfs::VirtualFileSystem files;
    /// What has the name of a font, and is none.
    static std::vector<char> notes() {
        const std::string text = "These are my notes, and not a font at all.";
        return {text.begin(), text.end()};
    }
    SomeFonts() {
        files.mount("/", std::make_unique<FontMount>(
                             std::map<std::string, std::vector<char>>{
                                 {"fonts/arial.ttf", repository_font()},
                                 {"fonts/zeroes_3.ttf", ascii_only_font()},
                                 {"fonts/notes.ttf", notes()}}),
                    /*game_folder=*/true);
    }
};

} // namespace osc::test
