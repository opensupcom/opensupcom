#define STB_TRUETYPE_IMPLEMENTATION
#include "stb/stb_truetype.h"

#include "ui/typeface.hpp"

#include "core/utf8.hpp"
#include "vfs/virtual_file_system.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <cmath>
#include <fstream>
#include <map>
#include <set>

namespace osc::ui {

namespace {

/// Retail's fonts are in /fonts, and ARIAL is the one for everything else.
const char* const kFallbackFont = "/fonts/ARIAL.TTF";

/// Fonts of Windows that the scripts ask for, and what macOS has instead. FAF wants Calibri for
/// one sign.
struct HostFontAlias { const char* family; const char* path; };
const HostFontAlias kHostFontAliases[] = {
#if defined(__APPLE__)
    {"calibri", "/System/Library/Fonts/Supplemental/Seravek.ttc"},
#endif
    {nullptr, nullptr},
};

/// From the computer's own folders, not from the game's files.
std::optional<std::vector<char>> read_host_font(const std::string& family) {
    std::string lower = family;
    std::transform(lower.begin(), lower.end(), lower.begin(), ::tolower);
    for (const HostFontAlias* a = kHostFontAliases; a->family; ++a) {
        if (lower != a->family) continue;
        std::ifstream f(a->path, std::ios::binary | std::ios::ate);
        if (!f.is_open()) return std::nullopt;
        const auto size = f.tellg();
        if (size <= 0) return std::nullopt;
        f.seekg(0, std::ios::beg);
        std::vector<char> buf(static_cast<size_t>(size));
        if (!f.read(buf.data(), size)) return std::nullopt;
        spdlog::info("Fonts: '{}' is not in /fonts; using the host font {}",
                     family, a->path);
        return buf;
    }
    return std::nullopt;
}

/// The file in the game's /fonts directory a family name stands for.
std::string font_file_path(const std::string& family) {
    std::string lower = family;
    std::transform(lower.begin(), lower.end(), lower.begin(), ::tolower);

    if (lower == "arial" || lower.empty())
        return "/fonts/ARIAL.TTF";
    if (lower == "arial bold" || lower == "arial bd" || lower == "arial gras")
        return "/fonts/ARIALBD.TTF";
    if (lower == "arial italic")
        return "/fonts/ARIALI.TTF";
    if (lower == "arial narrow")
        return "/fonts/ARIALN.TTF";
    if (lower == "arial black")
        return "/fonts/ARIBLK.TTF";
    if (lower == "butterbe")
        return "/fonts/BUTTERBE.TTF";
    if (lower == "zeroes three" || lower == "zeroes_3")
        return "/fonts/zeroes_3.ttf";
    if (lower == "wintermu" || lower == "wintermute")
        return "/fonts/wintermu.ttf";
    if (lower == "arlrdbd")
        return "/fonts/ARLRDBD.TTF";
    if (lower == "vdub")
        return "/fonts/vdub.ttf";
    if (lower == "chakra petch") // the setup screen's, for our own box in the menu (app/menu_corner.hpp)
        return "/opensupcom/ChakraPetch-Regular.ttf";

    return "/fonts/" + family + ".TTF";
}

/// stb_truetype believes a file: it is not told how long the bytes are. So this
/// asks first where the font begins, that every table lies in the file, and that
/// the tables of the letters go together. -1 for what is no font.
int font_offset(const std::vector<char>& file) {
    const auto number = [&file](u64 at, u32 bytes) -> u64 {
        u64 value = 0;
        if (at > file.size() || bytes > file.size() - at)
            return ~u64{0}; // no length and no place, not even for this
        for (u32 i = 0; i < bytes; ++i) value = value << 8 | static_cast<u8>(file[at + i]);
        return value;
    };
    u64 begin = 0;
    if (number(0, 4) == 0x74746366) begin = number(12, 4); // 'ttcf', several fonts
    const u64 kind = number(begin, 4);
    if (kind != 0x00010000 && kind != 0x74727565 && kind != 0x4f54544f) // or 'true', 'OTTO'
        return -1;
    struct Table { u64 at = 0, length = 0; };
    std::map<std::string, Table> tables;
    const u64 count = number(begin + 4, 2);
    if (begin + 12 + count * 16 > file.size()) return -1;
    for (u64 i = 0; i < count; ++i) {
        const u64 entry = begin + 12 + i * 16;
        const Table table{number(entry + 8, 4), number(entry + 12, 4)};
        if (table.at + table.length > file.size()) return -1;
        tables[std::string(file.data() + entry, 4)] = table;
    }
    const auto has = [&tables](const char* name, u64 length) {
        const auto it = tables.find(name);
        return it != tables.end() && it->second.length >= length;
    };
    if (!has("cmap", 4) || !has("head", 54) || !has("hhea", 36) || !has("maxp", 6))
        return -1;
    const u64 letters = number(tables["maxp"].at + 4, 2);
    const u64 widths = number(tables["hhea"].at + 34, 2);
    if (letters == 0 || widths == 0 || widths > letters ||
        !has("hmtx", widths * 4 + (letters - widths) * 2))
        return -1;
    if (has("CFF ", 4)) return static_cast<int>(begin); // outlines of the other kind
    const u32 wide = number(tables["head"].at + 50, 2) ? 4 : 2;
    if (!has("glyf", 1) || !has("loca", (letters + 1) * wide)) return -1;
    for (u64 i = 0, last = 0; i <= letters; ++i) {
        const u64 at = number(tables["loca"].at + i * wide, wide) * (wide == 2 ? 2 : 1);
        if (at < last || at > tables["glyf"].length) return -1;
        last = at;
    }
    return static_cast<int>(begin);
}

} // namespace

std::optional<std::vector<char>> load_font_file(
        const vfs::VirtualFileSystem* vfs, const std::string& family) {
    if (!vfs) return std::nullopt;
    // A family is a name. "../mods/x/font" would be a file outside /fonts.
    const bool is_name = family.find_first_of("/\\") == std::string::npos;
    const std::string path = is_name ? font_file_path(family) : family;
    if (is_name) {
        if (auto data = vfs->read_game_file(path); data && !data->empty()) return data;
        std::string lower = path;
        std::transform(lower.begin(), lower.end(), lower.begin(), ::tolower);
        if (auto data = vfs->read_game_file(lower); data && !data->empty()) return data;
        if (auto host = read_host_font(family)) return host;
    }

    // Once for each family, for this is asked every frame.
    static std::set<std::string> warned;
    if (warned.insert(path).second) {
        const auto found = vfs->resolve_provider(path);
        spdlog::warn("Fonts: {} {}, falling back to {} (warning once)", path,
                     found && !found->game_folder
                         ? "is from " + found->provider +
                               " and not from the game's own folder"
                         : "not found",
                     kFallbackFont);
    }
    if (auto fb = vfs->read_game_file(kFallbackFont); fb && !fb->empty()) return fb;
    return std::nullopt;
}

Typeface::Typeface() = default;
Typeface::~Typeface() = default;

std::shared_ptr<const Typeface> Typeface::read(
        std::vector<char> file, std::shared_ptr<const Typeface> stand_in) {
    std::shared_ptr<Typeface> face(new Typeface);
    face->file_ = std::move(file);
    face->info_ = std::make_unique<stbtt_fontinfo>();
    face->stand_in_ = std::move(stand_in);
    const int offset = font_offset(face->file_);
    if (offset < 0 ||
        !stbtt_InitFont(face->info_.get(),
                        reinterpret_cast<const unsigned char*>(face->file_.data()),
                        offset))
        return nullptr;
    face->em_ = std::max(1, face->number(face->table("head") + 18));
    return face;
}

size_t Typeface::table(const char* name) const {
    return stbtt__find_table(info_->data,
                             static_cast<stbtt_uint32>(info_->fontstart), name);
}

i32 Typeface::number(size_t at) const {
    if (at + 2 > file_.size()) return 0;
    return static_cast<u8>(file_[at]) << 8 | static_cast<u8>(file_[at + 1]);
}

i32 Typeface::signed_number(size_t at) const {
    return static_cast<i16>(number(at));
}

i32 Typeface::pixels(i32 font_units, i32 size) const {
    return static_cast<i32>(std::floor(
        static_cast<f64>(font_units) * size / em_ + 0.5));
}

Typeface::Letter Typeface::find(u32 codepoint) const {
    // 0 is what some broken UTF-8 gives, and no letter.
    if (codepoint == 0) return {this, 0};
    const int character = static_cast<int>(codepoint);
    if (const int own = stbtt_FindGlyphIndex(info_.get(), character))
        return {this, own};
    if (stand_in_)
        if (const int other =
                stbtt_FindGlyphIndex(stand_in_->info_.get(), character))
            return {stand_in_.get(), other};
    return {this, 0};
}

Typeface::Metrics Typeface::metrics(i32 size) const {
    // The line of a Windows font is from the OS/2 table (usWinAscent and
    // usWinDescent), which is not always the one hhea names: 1295 against 951
    // thousandths of the em in Zeroes Three.
    const size_t hhea = table("hhea"), os2 = table("OS/2");
    const i32 above = signed_number(hhea + 4), below = -signed_number(hhea + 6);
    const i32 win_above = os2 ? number(os2 + 74) : above;
    const i32 win_below = os2 ? number(os2 + 76) : below;
    i32 ascent = pixels(win_above, size), descent = pixels(win_below, size);

    // A VDMX table says what the hinted letters really take at each size.
    if (const size_t vdmx = table("VDMX")) {
        const i32 ratios = number(vdmx + 4);
        for (i32 i = 0; i < ratios; ++i) {
            // Character set, x, first y, last y: for square pixels, or for any.
            const i32 x = number(vdmx + 6 + 4 * i) & 0xFF;
            const i32 y = number(vdmx + 8 + 4 * i);
            if (x == 0 ? y != 0 : (x != 1 || y >> 8 > 1 || (y & 0xFF) < 1)) continue;
            const size_t group = vdmx + number(vdmx + 6 + 4 * ratios + 2 * i);
            for (i32 k = 0, n = number(group); k < n; ++k) {
                const size_t row = group + 4 + 6 * k;
                if (number(row) != size) continue;
                ascent = signed_number(row + 2);
                descent = -signed_number(row + 4);
            }
            break;
        }
    }
    const i32 gap = signed_number(hhea + 8) - ((win_above + win_below) - (above + below));
    return {static_cast<f32>(ascent), static_cast<f32>(descent),
            static_cast<f32>(ascent + descent - size),
            static_cast<f32>(pixels(std::max(0, gap), size))};
}

f32 Typeface::advance(u32 codepoint, i32 size) const {
    const auto [face, glyph] = find(codepoint);
    // The widths of the hinted letters, for the sizes the font lists.
    if (const size_t hdmx = face->table("hdmx")) {
        const size_t row_bytes = size_t(face->number(hdmx + 4)) << 16 |
                                 size_t(face->number(hdmx + 6));
        for (i32 i = 0, rows = face->number(hdmx + 2); i < rows; ++i) {
            const size_t row = hdmx + 8 + i * row_bytes;
            const size_t at = row + 2 + glyph;
            if (face->number(row) >> 8 != size) continue;
            if (at >= row + row_bytes || at >= face->file_.size()) break;
            return static_cast<f32>(static_cast<u8>(face->file_[at]));
        }
    }
    int width = 0, bearing = 0;
    stbtt_GetGlyphHMetrics(face->info_.get(), glyph, &width, &bearing);
    return static_cast<f32>(face->pixels(width, size));
}

f32 Typeface::advance(std::string_view text, i32 size) const {
    f32 total = 0.0f;
    for (size_t pos = 0; pos < text.size();)
        total += advance(utf8::next(text, pos), size);
    return total;
}

Typeface::Picture Typeface::draw(u32 codepoint, f32 size) const {
    const Letter letter = find(codepoint);
    const stbtt_fontinfo* info = letter.face->info_.get();
    const f32 s = stbtt_ScaleForMappingEmToPixels(info, size);
    int x0 = 0, y0 = 0, x1 = 0, y1 = 0;
    stbtt_GetGlyphBitmapBox(info, letter.glyph, s, s, &x0, &y0, &x1, &y1);
    Picture picture;
    if (x1 <= x0 || y1 <= y0) return picture;
    picture.width = static_cast<u32>(x1 - x0);
    picture.height = static_cast<u32>(y1 - y0);
    picture.x = x0;
    picture.y = y0;
    picture.pixels.resize(size_t{picture.width} * picture.height);
    stbtt_MakeGlyphBitmap(info, picture.pixels.data(), x1 - x0, y1 - y0, x1 - x0,
                          s, s, letter.glyph);
    return picture;
}

std::shared_ptr<const Typeface> Typefaces::get(const std::string& family) {
    if (const auto it = faces_.find(family); it != faces_.end()) return it->second;
    // Remembered either way: a missing font costs one lookup, not one a frame.
    std::shared_ptr<const Typeface> face;
    if (auto file = load_font_file(vfs_, family)) {
        static const std::string arial = "Arial";
        const auto stand_in = family == arial ? nullptr : get(arial);
        face = Typeface::read(std::move(*file), stand_in);
        if (!face) {
            spdlog::error("Fonts: '{}' is no font, or a broken one{}", family,
                          stand_in ? "; Arial stands in for it" : "");
            face = stand_in;
        }
    }
    return faces_[family] = std::move(face);
}

} // namespace osc::ui
