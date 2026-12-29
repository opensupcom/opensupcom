// Text is drawn exactly as wide as layout measured it. Two classes do that over one font:
// FontMetricsProvider, which feeds TextAdvance and GetStringAdvance, and FontCache. By a font
// of this repository, so without a game; the hudui test does it for every font the skins name.
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "hostile_bytes.hpp"
#include "one_font.hpp"
#include "real_window.hpp"

#include "core/utf8.hpp"
#include "renderer/font_cache.hpp"
#include "ui/font_metrics_provider.hpp"
#include "ui/typeface.hpp"

#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

TEST_CASE("a string is drawn as wide as it was measured",
          "[ui][font]") {
    REQUIRE_FALSE(osc::test::repository_font().empty());
    osc::test::SomeFonts game;
    auto& files = game.files;

    auto& layout = osc::ui::FontMetricsProvider::instance();
    layout.set_vfs(&files);
    struct Reset {
        ~Reset() {
            osc::ui::FontMetricsProvider::instance().set_vfs(nullptr);
        }
    } reset;

    const std::string strings[] = {
        " ", "a b", "Construct a forward base", "  two  spaces  ",
        "r\xC3\xA4ksm\xC3\xB6rg\xC3\xA5s",
        "\xD0\x9C\xD0\xB8\xD1\x80",        // Cyrillic, which this font lacks
        "Copyright \xA9 2006", "\xE9 stray", // Latin-1
        "line\nbreak and\ttab"};

    // Arial is mounted. Calibri is a Windows font no /fonts has, so both sides
    // have to fall back, and to the same thing.
    for (const char* family : {"Arial", "Zeroes Three", "No Such Font"}) {
        // 1.5 makes odd sizes fractional in device pixels: 13 * 1.5 = 19.5.
        for (float render_scale : {1.0f, 1.5f, 2.0f}) {
            osc::renderer::FontCache drawing;
            drawing.set_vfs(&files);
            drawing.set_render_scale(render_scale);
            for (int size : {10, 13, 14, 22}) {
                auto* atlas = drawing.get(family, size);
                REQUIRE(atlas != nullptr);
                osc::ui::FontMetricsProvider::Metrics m{};
                REQUIRE(layout.get_metrics(family, size, m));
                CHECK(atlas->metrics.ascent == Catch::Approx(m.ascent));
                CHECK(atlas->metrics.descent == Catch::Approx(m.descent));
                for (const auto& s : strings) {
                    INFO(family << ' ' << size << "pt x" << render_scale
                                << " '" << s << "'");
                    const float measured =
                        layout.string_advance(family, size, s);
                    REQUIRE(measured > 0.0f);
                    CHECK(atlas->advance(s) == Catch::Approx(measured));
                    // What the glyph loop in ui_renderer.cpp adds up.
                    float drawn = 0.0f;
                    for (size_t pos = 0; pos < s.size();)
                        drawn += atlas->glyph(osc::utf8::next(s, pos)).x_advance;
                    CHECK(drawn == Catch::Approx(measured));
                    // And the caret, which goes from character to character.
                    float walked = 0.0f;
                    for (osc::i32 i = 0; i < osc::utf8::length(s); ++i)
                        walked += layout.string_advance(
                            family, size, osc::utf8::substr(s, i, 1));
                    CHECK(walked == Catch::Approx(measured));
                }
                // The space is IN the atlas: every other text path (HUD,
                // selection info, profiler) looks it up there.
                REQUIRE(atlas->glyphs.count(' ') == 1);
                CHECK(atlas->glyphs.at(' ').x_advance > 0.0f);
                CHECK(atlas->glyphs.at(' ').width == 0.0f);
            }
        }
    }
}

TEST_CASE("A letter the script's font lacks is Arial's", "[ui][font]") {
    osc::test::SomeFonts game;
    osc::ui::Typefaces faces;
    faces.set_vfs(&game.files);
    const auto arial = faces.get("Arial"), title = faces.get("Zeroes Three");
    REQUIRE(arial);
    REQUIRE(title);
    const auto same = [&](osc::u32 letter, osc::u32 other, const auto& a, const auto& b) {
        return a->advance(letter, 20) == b->advance(other, 20) &&
               a->draw(letter, 20).pixels == b->draw(other, 20).pixels;
    };
    CHECK_FALSE(same('A', 'A', title, arial)); // its own where it has one
    CHECK_FALSE(title->lacks(0xC5));
    CHECK(same(0xC5, 0xC5, title, arial)); // Å
    // Neither has Chinese: the sign for that is the script's font's own.
    CHECK(arial->lacks(0x4E2D));
    CHECK(title->lacks(0x4E2D));
    CHECK(same(0x4E2D, 0, title, title));
    CHECK_FALSE(title->draw(0x4E2D, 20).pixels.empty());
}

TEST_CASE("Text is as large as Windows makes it for the game", "[ui][font]") {
    using osc::ui::Typeface;
    const auto file = osc::test::repository_font();
    const auto face = Typeface::read(file, nullptr);
    REQUIRE(face);
    for (int size : {8, 10, 12, 14, 18, 24, 36}) {
        INFO(size);
        const auto m = face->metrics(size);
        // The size is the em's, and the line is higher.
        CHECK(m.ascent + m.descent - m.internal_leading == size);
        CHECK(m.internal_leading > 0);
        CHECK(m.ascent == std::floor(m.ascent));
        CHECK(face->advance('W', size) == std::floor(face->advance('W', size)));
        // The pictures are of the same size: no letter is outside the line.
        for (char letter : std::string("HApgq|")) {
            const auto picture = face->draw(static_cast<osc::u32>(letter), static_cast<float>(size));
            CHECK(-picture.y <= m.ascent + 1);
            CHECK(picture.y + static_cast<int>(picture.height) <= m.descent + 1);
        }
    }
    // At the size of the em square a pixel is a font unit, so the numbers are the
    // file's own: usWinAscent, usWinDescent and sCapHeight, and a width.
    using osc::test::number_in;
    using osc::test::table_in;
    const int em = number_in(file, table_in(file, "head") + 18);
    const size_t os2 = table_in(file, "OS/2");
    CHECK(face->metrics(em).ascent == number_in(file, os2 + 74));
    CHECK(face->metrics(em).descent == number_in(file, os2 + 76));
    CHECK(static_cast<int>(face->draw('H', static_cast<float>(em)).height) ==
          Catch::Approx(number_in(file, os2 + 88)).margin(2));
    const auto plain = osc::test::ascii_only_font(); // whose 'H' is glyph 80
    CHECK(Typeface::read(plain, nullptr)->advance('H', em) ==
          number_in(plain, table_in(plain, "hmtx") + 4 * 80));
    // Twice the size is twice as much of everything, but for the rounding.
    CHECK(face->advance("Construct", 40) == Catch::Approx(2 * face->advance("Construct", 20)).margin(9));
    const auto small = face->draw('H', 20), large = face->draw('H', 40);
    CHECK(static_cast<int>(large.height) == Catch::Approx(2 * small.height).margin(2));

    // What the font itself says of a size comes first. Two sizes in hdmx, each
    // with a width for every glyph; one in VDMX, for square pixels.
    const auto glyphs = static_cast<size_t>(
        osc::test::number_in(file, osc::test::table_in(file, "maxp") + 4));
    const size_t row = (glyphs + 2 + 3) / 4 * 4;
    std::vector<osc::u8> hdmx{0, 0, 0, 2, 0, 0, static_cast<osc::u8>(row >> 8), static_cast<osc::u8>(row)};
    for (osc::u8 size : {13, 16}) {
        const size_t begin = hdmx.size();
        hdmx.resize(begin + row, static_cast<osc::u8>(size + 20));
        hdmx[begin] = size;
    }
    const std::vector<osc::u8> vdmx{0, 1, 0, 1, 0, 1, 1, 1, 1, 1, 0, 12, 0, 1, 13, 13,
                                    0, 13, 0, 17, 0xFF, 0xFB}; // 13: 17 above, 5 below
    using osc::test::with_table;
    const auto hinted = Typeface::read(
        with_table(with_table(file, "hdmx", hdmx, "GPOS"), "VDMX", vdmx, "GSUB"), nullptr);
    REQUIRE(hinted);
    CHECK(hinted->advance('A', 13) == 33);
    CHECK(hinted->advance('A', 16) == 36);
    CHECK(hinted->advance('A', 14) == face->advance('A', 14));
    CHECK(hinted->metrics(13).ascent == 17);
    CHECK(hinted->metrics(13).descent == 5);
    CHECK(hinted->metrics(13).internal_leading == 9);
    CHECK(hinted->metrics(14).ascent == face->metrics(14).ascent);
}

TEST_CASE("A size no image can hold draws nothing", "[ui][font]") {
    osc::test::SomeFonts game;
    osc::renderer::FontCache drawing;
    drawing.set_vfs(&game.files);
    CHECK(drawing.get("Arial", 100) != nullptr);
    // 2^17 by 2^15 pixels, which is 0 in 32 bits: this wrote outside its buffer.
    CHECK(drawing.get("Arial", 4096) == nullptr);
    CHECK(drawing.get("Arial", 2147483647) == nullptr);
    drawing.set_render_scale(2.0f);
    CHECK(drawing.get("Arial", 2147483647) == nullptr);
}

TEST_CASE("Characters are counted, cut and put together again", "[core][utf8]") {
    using namespace osc::utf8;
    const std::string s = "a\xC3\xA5\xE2\x82\xAC\xF0\x9F\x98\x80z"; // a å € 😀 z
    CHECK(length(s) == 5);
    CHECK(byte_offset(s, 0) == 0);
    CHECK(byte_offset(s, 2) == 3);
    CHECK(byte_offset(s, 5) == s.size());
    CHECK(byte_offset(s, 99) == s.size());
    CHECK(substr(s, 1, 2) == "\xC3\xA5\xE2\x82\xAC");
    std::string built;
    for (size_t pos = 0; pos < s.size();) append(built, next(s, pos));
    CHECK(built == s);
    CHECK(length("") == 0);
}

namespace {
std::vector<osc::u32> code_points(std::string_view s) {
    std::vector<osc::u32> out;
    for (size_t pos = 0; pos < s.size();) out.push_back(osc::utf8::next(s, pos));
    return out;
}
} // namespace

TEST_CASE("Text that is not UTF-8 is read as retail reads it", "[core][utf8]") {
    using Points = std::vector<osc::u32>;
    // exe 0x0096e390. The copyright sign in the shipped mods' Latin-1 texts:
    CHECK(code_points("\xA9 2") == Points{0xFFA9, ' ', '2'});
    CHECK(code_points("\xFFz") == Points{0xFFFF, 'z'});
    // The start of a sequence keeps its bits and takes nothing it has no right to.
    CHECK(code_points("\xE9t\xE9") == Points{0x9000, 't', 0x9000});
    CHECK(code_points("\xC9t") == Points{0x240, 't'});
    CHECK(code_points("\xE2\x82z") == Points{0x2080, 'z'});
    CHECK(code_points("\xC3") == Points{0xC0});
    // Retail takes this 0 for the end of the text. Here the text goes on.
    CHECK(code_points("a\xC0z") == Points{'a', 0, 'z'});
    // A continuation byte belongs to the character before it (exe 0x0096e510).
    CHECK(osc::utf8::length("a\xA9z") == 2);
    CHECK(osc::utf8::length("\x82z") == 2);
    CHECK(osc::utf8::length("\xE2\x82") == 1);
}

TEST_CASE("Characters and code points divide any text at the same places",
          "[core][utf8]") {
    // Every text of four bytes, one of each kind there is.
    const std::string kinds = "z\x80\xA9\xBF\xC0\xC3\xE2\xF0\xF8\xFF";
    int texts = 0, wrong = 0;
    for (char a : kinds) for (char b : kinds) for (char c : kinds) for (char d : kinds) {
        const std::string text{a, b, c, d};
        std::vector<osc::u32> by_character;
        for (osc::i32 i = 0; i < osc::utf8::length(text); ++i)
            for (osc::u32 cp : code_points(osc::utf8::substr(text, i, 1)))
                by_character.push_back(cp);
        ++texts;
        if (by_character != code_points(text)) ++wrong;
    }
    CHECK(texts == 10000);
    CHECK(wrong == 0);
}

namespace {

/// The loading screen with a message, and how many pixels are lit in the room
/// of each of its code points.
std::vector<int> lit_pixels(osc::test::RealWindow& window, const std::string& message) {
    auto& renderer = window.renderer();
    renderer.present_loading_frame(message.c_str());
    const auto picture = window.picture();
    const auto* atlas = renderer.font_cache().get("Arial", 28);
    REQUIRE(atlas != nullptr);
    // The second of two lines that stand around the middle of the window.
    const auto top = static_cast<osc::u32>(renderer.ui_height() * 0.5f);
    const auto bottom = std::min(
        picture.height, top + static_cast<osc::u32>(atlas->metrics.line_height));
    float pen = renderer.ui_width() * 0.5f - atlas->advance(message) * 0.5f;
    REQUIRE(pen > 0.0f);
    std::vector<int> lit;
    for (osc::u32 cp : code_points(message)) {
        const float next = pen + atlas->advance(cp);
        int count = 0;
        for (auto y = top; y < bottom; ++y)
            for (auto x = static_cast<osc::u32>(pen); x < static_cast<osc::u32>(next); ++x)
                count += (picture.at(x, y) & 0xFF) > 0x60;
        lit.push_back(count);
        pen = next;
    }
    return lit;
}

} // namespace

TEST_CASE("Every letter of a name is drawn, and as many as there are",
          "[ui][font][gpu]") {
    if (!osc::test::GpuProbe::instance()) SKIP(osc::test::GpuProbe::reason());
    osc::test::SomeFonts game;
    osc::test::RealWindow window(1900, 200);
    window.renderer().init_ui_caches(&game.files);

    const auto name = lit_pixels(window, "\xC3\x85 \xC3\x84 \xC3\x96 \xC3\xA9 \xC3\x9F"); // Å Ä Ö é ß
    const auto plain = lit_pixels(window, "A A O e s");
    REQUIRE(name.size() == plain.size());
    for (size_t i = 0; i < name.size(); ++i) {
        INFO("letter " << i << ": " << name[i] << " pixels, " << plain[i] << " without its accent");
        if (i % 2) CHECK(name[i] == 0); // the spaces
        else CHECK(name[i] > plain[i]);
    }

    // A word in letters the font lacks is as many times the font's own sign.
    auto& atlas = *window.renderer().font_cache().get("Arial", 28);
    for (int lit : lit_pixels(window, "\xD0\x9C\xD0\xB8\xD1\x80")) CHECK(lit > 0);
    const auto same_picture = [&](osc::u32 a, osc::u32 b) {
        const auto &x = atlas.glyph(a), &y = atlas.glyph(b);
        return x.page == y.page && x.u0 == y.u0 && x.v0 == y.v0;
    };
    CHECK(same_picture(0x41C, 0x438));
    CHECK(same_picture(0x41C, 0xFFA9));
    CHECK_FALSE(same_picture(0x41C, 0xC5));

    // Bytes that are no UTF-8 take their own room and nothing after them.
    const auto broken = lit_pixels(window, "a \xA9 \xE9 b");
    REQUIRE(broken.size() == 7);
    for (size_t i = 0; i < broken.size(); i += 2) CHECK(broken[i] > 0);

    // More letters than the first image of a font has room for.
    std::string letters;
    for (osc::u32 cp = 0xC0; cp < 0x100; ++cp) osc::utf8::append(letters, cp);
    for (int lit : lit_pixels(window, letters)) CHECK(lit > 0);

    CHECK(atlas.glyph(0xFF).page != atlas.glyph('A').page); // one image was too small
    // No two of them are in the same place, also after many more.
    for (osc::u32 cp = 0x100; cp < 0x180; ++cp) atlas.glyph(cp);
    std::vector<osc::renderer::GlyphInfo> drawn;
    for (const auto& [cp, glyph] : atlas.glyphs)
        if (glyph.page && cp <= 0x17E) drawn.push_back(glyph);
    CHECK(drawn.size() > 250);
    int on_top = 0;
    for (size_t i = 0; i < drawn.size(); ++i) {
        const auto& a = drawn[i];
        CHECK((a.u0 >= 0 && a.v0 >= 0 && a.u1 <= 1 && a.v1 <= 1));
        for (size_t j = 0; j < i; ++j) {
            const auto& b = drawn[j];
            on_top += a.page == b.page && a.u0 < b.u1 && b.u0 < a.u1 &&
                      a.v0 < b.v1 && b.v0 < a.v1;
        }
    }
    CHECK(on_top == 0);
}

TEST_CASE("A file that is no font is not drawn with", "[hostile][ui][font]") {
    using osc::ui::Typeface;
    const auto good = osc::test::repository_font();
    const auto bytes = [](const std::string& text) {
        return std::vector<char>(text.begin(), text.end());
    };
    REQUIRE(Typeface::read(good, nullptr));
    CHECK_FALSE(Typeface::read({}, nullptr));
    CHECK_FALSE(Typeface::read(bytes("ttcf"), nullptr));
    CHECK_FALSE(Typeface::read(bytes("ttcf and ten m"), nullptr)); // no first font
    CHECK_FALSE(Typeface::read(bytes("Fancy Font 1.0. See readme.txt for the licence."), nullptr));
    for (size_t size : {size_t{11}, size_t{40}, good.size() / 2, good.size() - 4}) {
        CAPTURE(size);
        CHECK_FALSE(Typeface::read({good.begin(), good.begin() + static_cast<std::ptrdiff_t>(size)},
                                   nullptr));
    }
    // More letters than the tables have; a letter that lies behind them all.
    auto bad = good;
    bad[osc::test::table_in(good, "maxp") + 4] = '\x7f';
    CHECK_FALSE(Typeface::read(bad, nullptr));
    bad = good;
    bad[osc::test::table_in(good, "loca") + 4] = '\x7f';
    CHECK_FALSE(Typeface::read(bad, nullptr));

    // In the game's own folder: Arial stands in, and the log says for what.
    osc::test::SomeFonts game;
    osc::ui::Typefaces faces;
    faces.set_vfs(&game.files);
    osc::test::LogLines log;
    const auto notes = faces.get("notes");
    REQUIRE(notes);
    CHECK(notes == faces.get("Arial"));
    CHECK(log.naming("'notes' is no font", "Arial stands in") == 1);
}
