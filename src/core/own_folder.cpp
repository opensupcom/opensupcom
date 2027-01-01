#include "core/own_folder.hpp"

#include <algorithm>
#include <cwctype>
#include <string>
#include <string_view>
#include <system_error>
#include <type_traits>

namespace osc {

namespace fs = std::filesystem;

namespace {

/// Windows opens a device for "NUL.txt", another stream of a file for "a:b", and "a" for "a. ". The same names
/// are refused everywhere, so that every system has the same rule.
bool is_plain_name(const fs::path& file_name) {
    std::wstring name; // the characters beyond ASCII do not matter here, but that they are some does
    for (const auto c : file_name.native()) {
        const auto unit = static_cast<std::make_unsigned_t<decltype(c)>>(c);
        if (unit < 32 || unit == ':') return false;
        name += static_cast<wchar_t>(unit < 128 ? std::towupper(static_cast<wint_t>(unit)) : unit);
    }
    if (name.empty() || name.back() == L'.' || name.back() == L' ') return false;
    std::wstring_view stem(name);
    stem = stem.substr(0, stem.find(L'.'));
    while (!stem.empty() && stem.back() == L' ') stem.remove_suffix(1);
    for (const std::wstring_view device : {L"CON", L"PRN", L"AUX", L"NUL", L"CONIN$", L"CONOUT$"})
        if (stem == device) return false;
    // COM1, and also COM with a small raised 1.
    const bool port = stem.starts_with(L"COM") || stem.starts_with(L"LPT");
    return !(port && stem.size() > 3 && std::all_of(stem.begin() + 3, stem.end(), [](wchar_t c) {
        return (c >= L'0' && c <= L'9') || c >= 128;
    }));
}

fs::path find_place(const fs::path& own, const fs::path& path, Change what) {
    if (own.empty() || path.empty()) return {};
    const fs::path asked = fs::absolute(path);
    fs::path place;
    if (what == Change::Contents) {
        place = fs::weakly_canonical(asked);
    } else {
        // Windows has already left a "." at the end out of `asked`.
        for (const fs::path& last : {path.filename(), asked.filename()})
            if (last.empty() || last == "." || last == "..") return {};
        const fs::path name = asked.filename();
        place = fs::weakly_canonical(asked.parent_path()) / name;
    }

    // Upwards until the folder is ours. By what the system says of the two folders and not by their names,
    // which can differ in case and in much else.
    std::error_code ec;
    for (fs::path at = place; at.has_relative_path(); at = at.parent_path()) {
        if (!is_plain_name(at.filename())) return {};
        // weakly_canonical has followed every link but one that leads to nothing yet. To write there
        // would make a file at its other end.
        const bool last = at == place;
        if (!(last && what == Change::Entry) && fs::is_symlink(fs::symlink_status(at, ec))) return {};
        if (!fs::equivalent(at.parent_path(), own, ec)) continue;

        place = fs::canonical(own) / place.lexically_relative(at.parent_path());
        if (what == Change::Contents) {
            // A second name of the same file can be anywhere, and what is no file is a pipe or a device.
            const auto there = fs::symlink_status(place, ec);
            if (fs::exists(there) && (!fs::is_regular_file(there) || fs::hard_link_count(place, ec) != 1)) return {};
        }
        return place;
    }
    return {};
}

} // namespace

fs::path place_within(const fs::path& own, const fs::path& path, Change what) noexcept {
    try {
        return find_place(own, path, what);
    } catch (...) {
        return {}; // a path that the system cannot follow is not ours
    }
}

} // namespace osc
