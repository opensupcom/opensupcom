#pragma once

#include "core/types.hpp"

#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

struct stbtt_fontinfo;

namespace osc::vfs {
class VirtualFileSystem;
}

namespace osc::ui {

/// The font file for a family: the game's /fonts, the same in lower case, the computer's own
/// for fonts of Windows, and at last ARIAL. Nothing if there is no font at all. Only from the
/// game's own folder: stb_truetype trusts the offsets in a file, so a font that a map or a mod
/// brings is not used.
std::optional<std::vector<char>> load_font_file(
    const vfs::VirtualFileSystem* vfs, const std::string& family);

/// A font as the scripts name it, and all numbers that come out of it. Layout and drawing both
/// ask here, so a text is drawn as wide as it was measured.
class Typeface {
public:
    /// nullptr when the bytes are not a font. `stand_in` draws the letters this
    /// one lacks.
    static std::shared_ptr<const Typeface> read(
        std::vector<char> file, std::shared_ptr<const Typeface> stand_in);
    ~Typeface();

    /// What Windows' GetTextMetrics has for a font of `size`, by which the scripts lay out
    /// their text. `size` is the height of the em square, and a line is higher than that (exe
    /// 0x0042535b). Whole pixels, however many the screen has for each point.
    struct Metrics {
        f32 ascent;  // above the baseline
        f32 descent; // below it, positive
        f32 internal_leading; // the part of the two above that is not the em
        f32 external_leading;
    };
    Metrics metrics(i32 size) const;

    /// Whole pixels too: the width DrawText measures (EXE 0x425a7d).
    f32 advance(u32 codepoint, i32 size) const;
    f32 advance(std::string_view text, i32 size) const;

    /// Neither this font nor its stand-in has the character. What is drawn and
    /// measured then is this font's own sign for that: a box in Arial, nothing
    /// at all in Zeroes Three.
    bool lacks(u32 codepoint) const { return find(codepoint).glyph == 0; }

    /// How much of each pixel a character covers, 0 to 255, by rows. (x, y) is
    /// the first pixel's place from the pen on the baseline, y downwards. Empty
    /// for a character without a picture, such as the space.
    struct Picture {
        std::vector<u8> pixels;
        u32 width = 0, height = 0;
        i32 x = 0, y = 0;
    };
    Picture draw(u32 codepoint, f32 size) const;

private:
    Typeface();
    /// Where a table of the file begins, 0 without it; a number in it, 0 past
    /// the end of the file.
    size_t table(const char* name) const;
    i32 number(size_t at) const;      // two bytes, positive
    i32 signed_number(size_t at) const;
    i32 pixels(i32 font_units, i32 size) const;
    /// A glyph and the font it is in; 0 is a font's sign for what it lacks. Retail leaves such
    /// letters to Windows (exe 0x00425a7d). Here they come from ARIAL, so that FAF's Russian
    /// titles in Zeroes Three are not blank.
    struct Letter {
        const Typeface* face;
        int glyph;
    };
    Letter find(u32 codepoint) const;

    std::vector<char> file_;
    std::unique_ptr<stbtt_fontinfo> info_; // points into file_
    i32 em_ = 1; // font units
    std::shared_ptr<const Typeface> stand_in_;
};

/// The typefaces of one file system, each read when it is first asked for.
class Typefaces {
public:
    /// Also when the address is the same, for a new file system can have it.
    void set_vfs(const vfs::VirtualFileSystem* vfs) {
        faces_.clear();
        vfs_ = vfs;
    }
    /// nullptr when there is no font at all.
    std::shared_ptr<const Typeface> get(const std::string& family);

private:
    std::unordered_map<std::string, std::shared_ptr<const Typeface>> faces_;
    const vfs::VirtualFileSystem* vfs_ = nullptr;
};

} // namespace osc::ui
