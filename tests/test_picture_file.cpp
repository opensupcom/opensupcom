// The picture files that scripts name, and what stands in for a picture that is not there. The
// bytes may be a mod's, so half of this is files that lie.

#include "alloc_probe.hpp"
#include "hostile_bytes.hpp"
#include "real_window.hpp"

#include "core/picture_file.hpp"
#include "lua/lua_state.hpp"
#include "lua/moho_bindings.hpp"
#include "sim/sim_state.hpp"
#include "ui/ui_control.hpp"
#include "vfs/directory_mount.hpp"
#include "vfs/virtual_file_system.hpp"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <zlib.h>

#include <array>
#include <filesystem>
#include <fstream>
#include <limits>

extern "C" {
#include <lua.h>
}

using namespace osc;
using osc::test::AllocProbe;
using osc::test::Bytes;
using osc::test::LogLines;
using osc::test::RealWindow;

namespace {

namespace fs = std::filesystem;
using Colour = std::array<int, 4>;

struct Png {
    u32 width, height;
    u8 depth, colour, interlace = 0;
    std::string palette = {}, clear = {};
};

/// A PNG whose unpacked bytes, filter bytes included, are `rows`.
std::vector<char> png(const Png& head, const std::string& rows, size_t cut = 0) {
    std::string out("\x89PNG\r\n\x1a\n", 8);
    const auto number = [](u32 v) {
        return std::string{static_cast<char>(v >> 24), static_cast<char>(v >> 16),
                           static_cast<char>(v >> 8), static_cast<char>(v)};
    };
    const auto chunk = [&](const std::string& body) {
        out += number(static_cast<u32>(body.size() - 4)) + body;
        out += number(static_cast<u32>(crc32(
            0, reinterpret_cast<const Bytef*>(body.data()), static_cast<uInt>(body.size()))));
    };
    chunk("IHDR" + number(head.width) + number(head.height) +
          std::string{static_cast<char>(head.depth), static_cast<char>(head.colour), 0, 0,
                      static_cast<char>(head.interlace)});
    if (!head.palette.empty()) chunk("PLTE" + head.palette);
    if (!head.clear.empty()) chunk("tRNS" + head.clear);
    uLongf size = compressBound(static_cast<uLong>(rows.size()));
    std::string packed(size, '\0');
    REQUIRE(compress(reinterpret_cast<Bytef*>(packed.data()), &size,
                     reinterpret_cast<const Bytef*>(rows.data()),
                     static_cast<uLong>(rows.size())) == Z_OK);
    packed.resize(size - cut);
    // In two chunks, with an empty one between them, as a file may.
    chunk("IDAT" + packed.substr(0, packed.size() / 2));
    chunk("IDAT");
    chunk("IDAT" + packed.substr(packed.size() / 2));
    chunk("IEND");
    return {out.begin(), out.end()};
}

Colour at(const Picture& p, u32 x, u32 y) {
    const u8* c = p.rgba.data() + (size_t{y} * p.width + x) * 4;
    return {c[0], c[1], c[2], c[3]};
}

std::string text(std::initializer_list<int> bytes) {
    std::string out;
    for (int b : bytes) out += static_cast<char>(b);
    return out;
}

/// A TGA of `kind` with 18 bytes of header and `body` behind it.
std::vector<char> tga(u8 kind, u16 width, u16 height, u8 bits, u8 descriptor,
                      const std::string& body, u16 palette = 0, u8 palette_bits = 0) {
    Bytes file(18);
    file.at<u8>(1, palette ? 1 : 0).at<u8>(2, kind).at<u16>(5, palette);
    file.at<u8>(7, palette_bits).at<u16>(12, width).at<u16>(14, height);
    file.at<u8>(16, bits).at<u8>(17, descriptor).text(18, body);
    return file.data;
}

std::vector<char> stored(const std::string& name) {
    std::ifstream f(fs::path(OSC_TEST_SOURCE_DIR) / "data/pictures" / name, std::ios::binary);
    return {std::istreambuf_iterator<char>(f), {}};
}

/// A BMP: `body` is everything behind the first 40 bytes of the second header.
std::vector<char> bmp(i32 width, i32 height, u16 bits, u32 packing, u32 pixels_at,
                      const std::string& body, u32 header = 40) {
    Bytes file(54);
    file.text(0, "BM").at<u32>(10, pixels_at).at<u32>(14, header).at<i32>(18, width);
    file.at<i32>(22, height).at<u16>(26, 1).at<u16>(28, bits).at<u32>(30, packing);
    file.text(54, body);
    return file.data;
}

} // namespace

TEST_CASE("PNG: every colour type and depth", "[picture]") {
    using Size = std::pair<u32, u32>;
    // FAF's faction icons: 16 bits, of which the upper ones are the byte.
    auto file = png({1, 1, 16, 6}, text({0, 200, 1, 100, 2, 50, 3, 128, 4}));
    CHECK(picture_kind(file) == PictureKind::Png);
    CHECK(picture_size(file) == Size{1, 1});
    auto p = decode_picture(file, "t.png");
    REQUIRE(p);
    CHECK(at(*p, 0, 0) == Colour{200, 100, 50, 128});

    p = decode_picture(png({2, 1, 8, 2, 0, {}, text({0, 4, 0, 5, 0, 6})},
                           text({0, 1, 2, 3, 4, 5, 6})), "t.png");
    REQUIRE(p);
    CHECK(at(*p, 0, 0) == Colour{1, 2, 3, 255});
    CHECK(at(*p, 1, 0) == Colour{4, 5, 6, 0}); // the colour that is not there

    p = decode_picture(png({2, 1, 8, 4}, text({0, 7, 8, 9, 10})), "t.png");
    REQUIRE(p);
    CHECK(at(*p, 0, 0) == Colour{7, 7, 7, 8});
    CHECK(at(*p, 1, 0) == Colour{9, 9, 9, 10});

    // Small samples lie in a byte from the left, and a row ends on a byte.
    p = decode_picture(png({3, 2, 1, 0}, text({0, 0b10100000, 0, 0b01000000})), "t.png");
    REQUIRE(p);
    CHECK(at(*p, 0, 0)[0] == 255);
    CHECK(at(*p, 1, 0)[0] == 0);
    CHECK(at(*p, 2, 0)[0] == 255);
    CHECK(at(*p, 1, 1)[0] == 255);
    p = decode_picture(png({3, 1, 4, 0}, text({0, 0x0f, 0x80})), "t.png");
    REQUIRE(p);
    CHECK(at(*p, 1, 0)[0] == 255);
    CHECK(at(*p, 2, 0)[0] == 8 * 255 / 15);

    p = decode_picture(png({4, 1, 2, 3, 0, text({10, 20, 30, 40, 50, 60}), text({255, 99})},
                           text({0, 0b00011000})), "t.png");
    REQUIRE(p);
    CHECK(at(*p, 0, 0) == Colour{10, 20, 30, 255});
    CHECK(at(*p, 1, 0) == Colour{40, 50, 60, 99});
    CHECK(at(*p, 2, 0) == Colour{0, 0, 0, 255}); // the palette has no third entry
}

TEST_CASE("PNG: an interlaced picture is the same picture", "[picture]") {
    const u32 w = GENERATE(1u, 3u, 8u, 13u), h = GENERATE(1u, 5u, 16u);
    CAPTURE(w, h);
    const auto pixel = [](u32 x, u32 y) { return static_cast<char>(x * 16 + y); };
    std::string plain, laced;
    for (u32 y = 0; y < h; ++y) {
        plain += '\0';
        for (u32 x = 0; x < w; ++x) plain += pixel(x, y);
    }
    constexpr u32 kX[] = {0, 4, 0, 2, 0, 1, 0}, kY[] = {0, 0, 4, 0, 2, 0, 1};
    constexpr u32 kDx[] = {8, 8, 4, 4, 2, 2, 1}, kDy[] = {8, 8, 8, 4, 4, 2, 2};
    for (int pass = 0; pass < 7; ++pass)
        for (u32 y = kY[pass]; y < h && kX[pass] < w; y += kDy[pass]) {
            laced += '\0';
            for (u32 x = kX[pass]; x < w; x += kDx[pass]) laced += pixel(x, y);
        }
    const auto a = decode_picture(png({w, h, 8, 0}, plain), "a.png");
    const auto b = decode_picture(png({w, h, 8, 0, 1}, laced), "b.png");
    REQUIRE(a);
    REQUIRE(b);
    CHECK(a->rgba.size() == size_t{w} * h * 4);
    CHECK(a->rgba == b->rgba);
}

TEST_CASE("TGA: as FAF's cursor has it, and the other ways", "[picture]") {
    using Size = std::pair<u32, u32>;
    // 32 bits, eight of them alpha, the lowest row first: blue, green, red, alpha.
    const std::string two = text({1, 2, 3, 4, 5, 6, 7, 8});
    const auto file = tga(2, 1, 2, 32, 8, two);
    CHECK(picture_kind(file) == PictureKind::Tga);
    CHECK(picture_size(file) == Size{1, 2});
    auto p = decode_picture(file, "t.tga");
    REQUIRE(p);
    CHECK(at(*p, 0, 0) == Colour{7, 6, 5, 8});
    CHECK(at(*p, 0, 1) == Colour{3, 2, 1, 4});
    // The highest row first, and alpha that the file says it does not use.
    p = decode_picture(tga(2, 1, 2, 32, 0x20, two), "t.tga");
    REQUIRE(p);
    CHECK(at(*p, 0, 0) == Colour{3, 2, 1, 255});

    // Packed: three of one colour, then two as they are.
    p = decode_picture(tga(10, 5, 1, 24, 0x20,
                           text({0x82, 9, 8, 7, 0x01, 1, 2, 3, 4, 5, 6})), "t.tga");
    REQUIRE(p);
    CHECK(at(*p, 2, 0) == Colour{7, 8, 9, 255});
    CHECK(at(*p, 3, 0) == Colour{3, 2, 1, 255});
    CHECK(at(*p, 4, 0) == Colour{6, 5, 4, 255});

    p = decode_picture(tga(1, 3, 1, 8, 0x20, text({1, 2, 3, 4, 5, 6, 1, 0, 2}), 2, 24),
                       "t.tga");
    REQUIRE(p);
    CHECK(at(*p, 0, 0) == Colour{6, 5, 4, 255});
    CHECK(at(*p, 1, 0) == Colour{3, 2, 1, 255});
    CHECK(at(*p, 2, 0) == Colour{0, 0, 0, 255});
    p = decode_picture(tga(2, 1, 1, 16, 0x21, text({0x1f, 0x80})), "t.tga");
    REQUIRE(p);
    CHECK(at(*p, 0, 0) == Colour{0, 0, 255, 255});
    p = decode_picture(tga(3, 1, 1, 8, 0x20, text({77})), "t.tga");
    REQUIRE(p);
    CHECK(at(*p, 0, 0) == Colour{77, 77, 77, 255});
}

TEST_CASE("JPEG: one stroke of the brush or many, with half the colours or all",
          "[picture]") {
    // cjpeg's of one picture, (12x, 17y, 255 - 6x - 6y): baseline, baseline with new
    // starts and optimized codes, progressive with all colours and with a quarter.
    for (const char* name : {"baseline.jpg", "restart.jpg", "progressive-444.jpg", "progressive.jpg"}) {
        CAPTURE(name);
        const auto file = stored(name);
        REQUIRE(file.size() > 300);
        CHECK(picture_kind(file) == PictureKind::Jpeg);
        CHECK(picture_size(file) == std::pair{20u, 14u});
        const auto p = decode_picture(file, name);
        REQUIRE(p);
        int worst = 0;
        for (u32 y = 0; y < 14; ++y)
            for (u32 x = 0; x < 20; ++x) {
                const Colour c = at(*p, x, y);
                const int sx = static_cast<int>(x), sy = static_cast<int>(y);
                worst = std::max({worst, std::abs(c[0] - 12 * sx), std::abs(c[1] - 17 * sy),
                                  std::abs(c[2] - (255 - 6 * sx - 6 * sy))});
                CHECK(c[3] == 255);
            }
        // What the encoder loses: djpeg is off by 13, 8, 4 and 13.
        CHECK(worst <= 16);
    }
    const auto grey = decode_picture(stored("grey.jpg"), "grey.jpg");
    REQUIRE(grey);
    const Colour c = at(*grey, 19, 13);
    CHECK(c[0] == c[1]);
    CHECK(c[0] == c[2]);
    CHECK(std::abs(c[0] - 205) < 4); // .299 * 228 + .587 * 221 + .114 * 63
}

TEST_CASE("BMP: the depths there are, from below and from above", "[picture]") {
    // 24 bits, a row ends on four bytes, the lowest first.
    const auto file = bmp(1, 2, 24, 0, 54, text({1, 2, 3, 0, 4, 5, 6, 0}));
    CHECK(picture_kind(file) == PictureKind::Bmp);
    CHECK(picture_size(file) == std::pair{1u, 2u});
    auto p = decode_picture(file, "t.bmp");
    REQUIRE(p);
    CHECK(at(*p, 0, 0) == Colour{6, 5, 4, 255});
    CHECK(at(*p, 0, 1) == Colour{3, 2, 1, 255});
    p = decode_picture(bmp(1, -2, 24, 0, 54, text({1, 2, 3, 0, 4, 5, 6, 0})), "t.bmp");
    REQUIRE(p);
    CHECK(at(*p, 0, 0) == Colour{3, 2, 1, 255});
    // Two colours; the palette lies between the header and the pixels.
    p = decode_picture(bmp(9, 1, 1, 0, 62, text({1, 2, 3, 0, 7, 8, 9, 0, 0x40, 0x80, 0, 0})), "t.bmp");
    REQUIRE(p);
    CHECK(at(*p, 0, 0) == Colour{3, 2, 1, 255});
    CHECK(at(*p, 1, 0) == Colour{9, 8, 7, 255});
    CHECK(at(*p, 8, 0) == Colour{9, 8, 7, 255});
    // 16 bits: five each, or as the masks say. 32: what is left over is not used.
    p = decode_picture(bmp(1, 1, 16, 0, 54, text({0x1f, 0x7c, 0, 0})), "t.bmp");
    REQUIRE(p);
    CHECK(at(*p, 0, 0) == Colour{255, 0, 255, 255});
    p = decode_picture(bmp(1, 1, 16, 3, 66, text({0, 0xf8, 0, 0, 0xe0, 7, 0, 0, 0x1f, 0, 0, 0,
                                                  0xe0, 7, 0, 0})), "t.bmp");
    REQUIRE(p);
    CHECK(at(*p, 0, 0) == Colour{0, 255, 0, 255});
    p = decode_picture(bmp(1, 1, 32, 0, 54, text({1, 2, 3, 0})), "t.bmp");
    REQUIRE(p);
    CHECK(at(*p, 0, 0) == Colour{3, 2, 1, 255});
}

TEST_CASE("Pictures that lie are refused, in one line and in little memory",
          "[hostile][picture]") {
    const std::string row(9, '\0');
    std::vector<std::pair<const char*, std::vector<char>>> files{
        {"wide", png({4096, 4096, 16, 6}, row)},
        {"over the limit", png({MAX_PICTURE_SIDE + 1, 1, 1, 0}, std::string(600, '\0'))},
        {"wider", png({0x7fffffff, 1, 8, 6}, row)},
        {"nothing", png({0, 1, 8, 6}, row)},
        {"depth", png({1, 1, 7, 6}, row)},
        {"colour", png({1, 1, 8, 5}, row)},
        {"laces", png({1, 1, 8, 6, 2}, row)},
        {"filter", png({2, 1, 8, 6}, text({9, 0, 0, 0, 0, 0, 0, 0, 0}))},
        {"short", png({2, 2, 8, 6}, row)},
        {"cut", png({16, 1, 8, 0}, "\1 The quick brown", 12)},
        {"tga short", tga(2, 200, 200, 32, 8, "abc")},
        {"tga packed", tga(10, 0xffff, 0x1fff, 32, 8, "abc")},
        {"tga runs out", tga(10, 200, 1, 32, 8, text({0xff, 1, 2, 3, 4, 0x7f, 1, 2}))},
        {"tga palette", tga(1, 1, 1, 8, 8, "abc", 0xffff, 32)},
    };
    files.insert(files.end(), {
        {"bmp short", bmp(4096, 4096, 32, 0, 54, "abcdefgh")},
        {"bmp nowhere", bmp(1, 1, 32, 0, 0xfffffff0, "abcd")},
        {"bmp packed", bmp(1, 1, 8, 1, 54, "abcd")},
        {"bmp least", bmp(1, std::numeric_limits<i32>::min(), 24, 0, 54, "abcd")},
    });
    const auto jpeg = [&](const char* name, size_t at, std::initializer_list<int> bytes,
                          size_t cut = 0) {
        auto file = stored("progressive.jpg");
        const std::string frame("\xff\xc2", 2);
        const auto header = std::search(file.begin(), file.end(), frame.begin(), frame.end());
        std::copy_n(text(bytes).begin(), bytes.size(), header + static_cast<std::ptrdiff_t>(at));
        file.resize(file.size() - cut);
        files.emplace_back(name, file);
    };
    // Behind the mark and the length: bits, height, width, parts, and three bytes
    // for each part.
    jpeg("jpeg large", 5, {0x10, 0, 0x10, 0});
    jpeg("jpeg over", 5, {0xff, 0xff, 0, 1});
    jpeg("jpeg empty", 5, {0, 0, 0, 20});
    jpeg("jpeg deep", 4, {12});
    jpeg("jpeg ink", 9, {4});
    jpeg("jpeg part", 11, {0x50});
    jpeg("jpeg table", 12, {4});
    jpeg("jpeg kind", 1, {0xca});
    jpeg("jpeg cut", 4, {8}, 60);
    jpeg("jpeg long", 2, {0xff, 0xff});
    // The same part of a baseline picture twice.
    const auto twice = [] {
        auto file = stored("baseline.jpg");
        const std::string mark("\xff\xda", 2);
        const auto scan = std::search(file.begin(), file.end(), mark.begin(), mark.end());
        const std::vector<char> again(scan, file.end() - 2);
        file.insert(file.end() - 2, again.begin(), again.end());
        return file;
    };
    files.emplace_back("jpeg twice", twice());
    // A chunk that says it is longer than the file.
    auto chunk = png({1, 1, 8, 6}, text({0, 1, 2, 3, 4}));
    chunk[33] = static_cast<char>(0xff);
    files.emplace_back("chunk", chunk);
    for (const auto& [name, file] : files) {
        INFO(name);
        LogLines log;
        AllocProbe probe;
        CHECK_FALSE(decode_picture(file, name));
        CHECK(probe.largest() < 65536 + file.size() * 32);
        CHECK(log.all().size() == 1);
        CHECK(log.naming(name, "rejected") == 1);
    }
    CHECK(picture_kind({}) == PictureKind::Unknown);
    CHECK_FALSE(picture_size({'n', 'o'}));
    // Every place to cut a good file, and every place to damage it.
    for (const auto& good : {stored("baseline.jpg"), stored("restart.jpg"), stored("progressive.jpg"),
                             bmp(3, 2, 8, 0, 62, text({1, 2, 3, 0, 7, 8, 9, 0, 0, 1, 1, 0, 1, 0, 1, 0})),
                             png({3, 3, 8, 6}, std::string(3 * 13, '\1')),
                             tga(10, 5, 1, 24, 0, text({0x82, 9, 8, 7, 1, 1, 2, 3, 4, 5, 6}))}) {
        const auto level = spdlog::get_level();
        spdlog::set_level(spdlog::level::off);
        for (size_t i = 0; i < good.size(); ++i) {
            (void)decode_picture({good.begin(), good.begin() + static_cast<std::ptrdiff_t>(i)}, "cut");
            for (const char value : {'\0', '\x7f', '\xff'}) {
                auto bad = good;
                bad[i] = value;
                AllocProbe probe;
                (void)decode_picture(bad, "damaged");
                CHECK(probe.largest() < size_t{1} << 20);
            }
        }
        spdlog::set_level(level);
    }
}

TEST_CASE("A JPEG that asks for walk after walk is stopped", "[hostile][picture]") {
    // 4096 by 4096 in grey, progressive. A bit a block for the first scan, which is
    // 32 KB, and then under 30 bytes for every further walk over all 262,144 blocks: codes
    // 0xe0, "nothing in this block and in 32,766 that follow".
    std::string file = text({0xff, 0xd8, 0xff, 0xdb, 0, 67, 0}) + std::string(64, '\1');
    file += text({0xff, 0xc2, 0, 11, 8, 0x10, 0, 0x10, 0, 1, 1, 0x11, 0});
    for (const int table : {0x00, 0x10})
        file += text({0xff, 0xc4, 0, 20, table, 1}) + std::string(15, '\0') +
                text({table ? 0xe0 : 0});
    file += text({0xff, 0xda, 0, 8, 1, 1, 0, 0, 0, 0}) + std::string(32768, '\0');
    std::string walk = text({0xff, 0xda, 0, 8, 1, 1, 0, 1, 63, 0});
    // 0 and fourteen ones, nine times: 135 bits. A 0xff has a zero behind it.
    std::string bits;
    for (int i = 0; i < 9; ++i) bits += "0" + std::string(14, '1');
    bits += std::string((8 - bits.size() % 8) % 8, '1');
    for (size_t i = 0; i < bits.size(); i += 8) {
        const int byte = std::stoi(bits.substr(i, 8), nullptr, 2);
        walk += text({byte});
        if (byte == 0xff) walk += '\0';
    }
    const auto with = [&](int walks) {
        std::string all = file;
        for (int i = 0; i < walks; ++i) all += walk;
        all += text({0xff, 0xd9});
        return std::vector<char>(all.begin(), all.end());
    };
    const auto few = decode_picture(with(9), "few");
    REQUIRE(few);
    CHECK(few->rgba.size() == size_t{4096} * 4096 * 4);
    LogLines log;
    CHECK_FALSE(decode_picture(with(90), "many"));
    CHECK(log.naming("many", "scans walk over") == 1);
}

TEST_CASE("A bitmap shows its PNG, its TGA, or the engine's stand-in",
          "[ui][picture][gpu]") {
    if (!osc::test::GpuProbe::instance()) SKIP(osc::test::GpuProbe::reason());
    const fs::path dir = fs::path(OSC_TEST_TMP_DIR) / "pictures";
    fs::create_directories(dir);
    const auto put = [&](const char* name, const std::vector<char>& file) {
        std::ofstream(dir / name, std::ios::binary | std::ios::trunc)
            .write(file.data(), static_cast<std::streamsize>(file.size()));
    };
    put("red.png", png({3, 1, 8, 2}, text({0, 255, 0, 0, 255, 0, 0, 255, 0, 0})));
    put("green.tga", tga(2, 1, 4, 24, 0x20, text({0, 255, 0, 0, 255, 0, 0, 255, 0, 0, 255, 0})));
    put("broken.png", {'n', 'o', 't', ' ', 'o', 'n', 'e'});
    put("preview.jpg", stored("progressive.jpg"));
    auto cut = stored("progressive.jpg");
    cut.resize(232); // in the head of its first scan
    put("cut.jpg", cut);
    vfs::VirtualFileSystem files;
    files.mount("/", std::make_unique<vfs::DirectoryMount>(dir));

    RealWindow window(320, 200);
    window.renderer().init_ui_caches(&files);
    lua::LuaState lua;
    lua.set_vfs(&files);
    ui::UIControlRegistry registry;
    sim::SimState sim{lua.raw(), nullptr};
    lua::register_moho_bindings(lua, sim);
    lua::register_ui_bindings(lua, registry);
    lua_pushstring(lua.raw(), "__osc_renderer");
    lua_pushlightuserdata(lua.raw(), &window.renderer());
    lua_rawset(lua.raw(), LUA_REGISTRYINDEX);
    const auto run = lua.do_string(R"(
        root = GetFrame(0)
        function place(c, left, top, width, height, depth)
            c.Left[1], c.Top[1], c.Width[1], c.Height[1] = left, top, width, height
            c.Right[1], c.Bottom[1], c.Depth[1] = left + width, top + height, depth
        end
        place(root, 0, 0, 320, 200, 0)
        function show(file, left)
            local c = {}
            InternalCreateBitmap(c, root)
            moho.bitmap_methods.SetNewTexture(c, file, 0) -- all of the file
            place(c, left, 0, 40, 200, 1)
            return c.BitmapWidth() .. 'x' .. c.BitmapHeight()
        end
        assert(show('/red.png', 0) == '3x1')
        assert(show('/green.tga', 50) == '1x4')
        assert(show('/broken.png', 100) == '2x2')
        assert(show('/none.dds', 150) == '2x2')
        assert(show({'/none.dds', '/red.png'}, 200) == '2x2')
        assert(show('/preview.jpg', 250) == '20x14')
        assert(GetTextureDimensions('/green.tga', 0) == 1)
        -- mapselect.lua asks for the picture in the map itself when this is false.
        local preview = {}
        InternalCreateMapPreview(preview, root)
        place(preview, 0, 0, 0, 0, 1)
        for file, there in { ['/preview.jpg'] = true, ['/red.png'] = true, ['/cut.jpg'] = false,
                             ['/broken.png'] = false, ['/none.dds'] = false } do
            assert(moho.ui_map_preview_methods.SetTexture(preview, file) == there, file)
        end
        assert(GetTextureDimensions('/none.dds') == nil)
    )");
    INFO((run ? std::string() : run.error().message));
    REQUIRE(run.ok());
    // The files are read beside the frames.
    RealWindow::Picture seen;
    for (int frame = 0; frame < 200; ++frame) {
        window.renderer().render_ui_only(lua.raw(), &registry);
        seen = window.picture();
        if (seen.at(20, 100) && seen.at(70, 100) && seen.at(120, 100) &&
            seen.at(170, 100) && seen.at(220, 100) && seen.at(270, 5))
            break;
    }
    CHECK(seen.at(20, 100) == 0xff0000);
    CHECK(seen.at(70, 100) == 0x00ff00);
    CHECK(seen.at(120, 100) == 0xaaaa00);
    CHECK(seen.at(170, 100) == 0xaaaa00);
    CHECK(seen.at(220, 100) == 0xaaaa00);
    CHECK((seen.at(255, 5) & 0xff) > 200);        // the upper left corner is blue
    CHECK((seen.at(285, 5) >> 16 & 0xff) > 150); // and the right one is red
    CHECK(seen.at(300, 100) == 0x000000);
}
