// The pictures of --capture-frames without a GPU: the PNG that is written, its signature, and
// how much of it is black. What was written is unpacked again and compared.

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <vector>

#include <zlib.h>

#include "renderer/frame_capture.hpp"

using osc::u32;
using osc::u8;
using namespace osc::renderer;

namespace {

std::vector<u8> read_file(const std::string& path) {
    std::FILE* f = std::fopen(path.c_str(), "rb");
    REQUIRE(f != nullptr);
    std::vector<u8> out;
    u8 buf[4096];
    size_t n;
    while ((n = std::fread(buf, 1, sizeof(buf), f)) > 0)
        out.insert(out.end(), buf, buf + n);
    std::fclose(f);
    return out;
}

u32 be32(const u8* p) {
    return (u32(p[0]) << 24) | (u32(p[1]) << 16) | (u32(p[2]) << 8) | p[3];
}

/// A solid-colour RGBA image.
std::vector<u8> solid(u32 w, u32 h, u8 r, u8 g, u8 b) {
    std::vector<u8> px(size_t(w) * h * 4);
    for (size_t i = 0; i < px.size(); i += 4) {
        px[i] = r; px[i + 1] = g; px[i + 2] = b; px[i + 3] = 255;
    }
    return px;
}

/// In the folder of the build.
std::string tmp_path(const char* name) {
    std::filesystem::create_directories(OSC_TEST_TMP_DIR);
    return (std::filesystem::path(OSC_TEST_TMP_DIR) / name).string();
}

} // namespace

TEST_CASE("write_png emits a structurally valid PNG", "[capture]") {
    const u32 w = 7, h = 5;                 // deliberately not a round number
    auto px = solid(w, h, 10, 20, 30);
    const std::string path = tmp_path("osc_capture_valid.png");
    REQUIRE(write_png(path, px, w, h));

    auto file = read_file(path);
    std::filesystem::remove(path);

    const u8 sig[8] = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};
    REQUIRE(file.size() > 8);
    REQUIRE(std::equal(sig, sig + 8, file.begin()));

    // Every checksum is right, IHDR is first and IEND last.
    size_t off = 8;
    bool saw_ihdr = false, saw_idat = false, saw_iend = false;
    std::vector<u8> idat;
    u32 ihdr_w = 0, ihdr_h = 0;
    while (off + 12 <= file.size()) {
        const u32 len = be32(&file[off]);
        const std::string type(reinterpret_cast<const char*>(&file[off + 4]), 4);
        REQUIRE(off + 12 + len <= file.size());

        uLong crc = crc32(0L, Z_NULL, 0);
        crc = crc32(crc, &file[off + 4], uInt(4 + len));
        REQUIRE(u32(crc) == be32(&file[off + 8 + len]));

        if (type == "IHDR") {
            REQUIRE_FALSE(saw_ihdr);
            REQUIRE(off == 8);              // IHDR must come first
            REQUIRE(len == 13);
            ihdr_w = be32(&file[off + 8]);
            ihdr_h = be32(&file[off + 12]);
            CHECK(file[off + 16] == 8);     // bit depth
            CHECK(file[off + 17] == 6);     // colour type RGBA
            saw_ihdr = true;
        } else if (type == "IDAT") {
            idat.insert(idat.end(), &file[off + 8], &file[off + 8 + len]);
            saw_idat = true;
        } else if (type == "IEND") {
            saw_iend = true;
        }
        off += 12 + len;
    }
    CHECK(off == file.size());              // no trailing garbage
    CHECK(saw_ihdr);
    CHECK(saw_idat);
    CHECK(saw_iend);
    CHECK(ihdr_w == w);
    CHECK(ihdr_h == h);

    // Every pixel, and the filter of each row.
    std::vector<u8> raw(size_t(h) * (1 + size_t(w) * 4));
    uLongf raw_len = uLongf(raw.size());
    REQUIRE(uncompress(raw.data(), &raw_len, idat.data(), uLong(idat.size()))
            == Z_OK);
    REQUIRE(raw_len == raw.size());
    for (u32 y = 0; y < h; ++y) {
        const u8* row = raw.data() + size_t(y) * (1 + size_t(w) * 4);
        REQUIRE(row[0] == 0);               // filter type None
        for (u32 x = 0; x < w; ++x) {
            CHECK(row[1 + x * 4 + 0] == 10);
            CHECK(row[1 + x * 4 + 1] == 20);
            CHECK(row[1 + x * 4 + 2] == 30);
        }
    }
}

TEST_CASE("write_png refuses a buffer too small for the stated size",
          "[capture]") {
    // Refused before it would read beyond the end.
    auto px = solid(4, 4, 1, 2, 3);
    const std::string path = tmp_path("osc_capture_short.png");
    CHECK_FALSE(write_png(path, px, 64, 64));
    CHECK_FALSE(std::filesystem::exists(path));
}

TEST_CASE("read_png round-trips what write_png produced", "[capture]") {
    // A gradient, because one colour would come out right with nearly any fault.
    const u32 w = 61, h = 37;                    // deliberately not round
    std::vector<u8> px(size_t(w) * h * 4);
    for (u32 y = 0; y < h; ++y)
        for (u32 x = 0; x < w; ++x) {
            u8* p = px.data() + (size_t(y) * w + x) * 4;
            p[0] = u8(x * 4); p[1] = u8(y * 7); p[2] = u8((x * y) & 0xFF);
            p[3] = 255;
        }

    const std::string path = tmp_path("osc_roundtrip.png");
    REQUIRE(write_png(path, px, w, h));

    std::vector<u8> back;
    u32 bw = 0, bh = 0;
    REQUIRE(read_png(path, back, bw, bh));
    std::filesystem::remove(path);

    CHECK(bw == w);
    CHECK(bh == h);
    REQUIRE(back.size() == px.size());
    CHECK(back == px);
}

TEST_CASE("read_png handles all five PNG scanline filters", "[capture]") {
    // Ours only writes filter 0, and other files use all five. So one is made by hand, each row
    // with another.
    const u32 w = 16, h = 10;
    std::vector<u8> px(size_t(w) * h * 4);
    for (u32 y = 0; y < h; ++y)
        for (u32 x = 0; x < w; ++x) {
            u8* p = px.data() + (size_t(y) * w + x) * 4;
            p[0] = u8(x * 13 + y);  p[1] = u8(y * 29 + x);
            p[2] = u8((x ^ y) * 7); p[3] = u8(200 + ((x + y) % 40));
        }

    const size_t stride = size_t(w) * 4, bpp = 4;
    std::vector<u8> raw;
    std::vector<u8> prev(stride, 0);
    for (u32 y = 0; y < h; ++y) {
        const u8 ft = u8(y % 5);            // cycle 0..4
        const u8* src = px.data() + size_t(y) * stride;
        raw.push_back(ft);
        for (size_t i = 0; i < stride; ++i) {
            const int a = i >= bpp ? src[i - bpp] : 0;
            const int b = prev[i];
            const int c = i >= bpp ? prev[i - bpp] : 0;
            int out = src[i];
            switch (ft) {
                case 1: out = src[i] - a; break;
                case 2: out = src[i] - b; break;
                case 3: out = src[i] - ((a + b) >> 1); break;
                case 4: {
                    const int p = a + b - c;
                    const int pa = std::abs(p - a), pb = std::abs(p - b),
                              pc = std::abs(p - c);
                    const int pred = (pa <= pb && pa <= pc) ? a
                                     : (pb <= pc)           ? b : c;
                    out = src[i] - pred;
                    break;
                }
                default: break;
            }
            raw.push_back(u8(out));
        }
        std::memcpy(prev.data(), src, stride);
    }

    uLongf clen = compressBound(uLong(raw.size()));
    std::vector<u8> comp(clen);
    REQUIRE(compress2(comp.data(), &clen, raw.data(), uLong(raw.size()),
                      Z_BEST_SPEED) == Z_OK);
    comp.resize(clen);

    auto be32w = [](std::vector<u8>& v, u32 x) {
        v.push_back(u8(x >> 24)); v.push_back(u8(x >> 16));
        v.push_back(u8(x >> 8));  v.push_back(u8(x));
    };
    auto chunk = [&](std::vector<u8>& v, const char t[4],
                     const std::vector<u8>& d) {
        be32w(v, u32(d.size()));
        const size_t b0 = v.size();
        v.insert(v.end(), t, t + 4);
        v.insert(v.end(), d.begin(), d.end());
        uLong crc = crc32(0L, Z_NULL, 0);
        crc = crc32(crc, v.data() + b0, uInt(4 + d.size()));
        be32w(v, u32(crc));
    };

    std::vector<u8> png = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};
    std::vector<u8> ihdr;
    be32w(ihdr, w); be32w(ihdr, h);
    ihdr.push_back(8); ihdr.push_back(6);
    ihdr.push_back(0); ihdr.push_back(0); ihdr.push_back(0);
    chunk(png, "IHDR", ihdr);
    chunk(png, "IDAT", comp);
    chunk(png, "IEND", {});

    const std::string path = tmp_path("osc_all_filters.png");
    {
        std::FILE* f = std::fopen(path.c_str(), "wb");
        REQUIRE(f != nullptr);
        std::fwrite(png.data(), 1, png.size(), f);
        std::fclose(f);
    }

    std::vector<u8> back;
    u32 bw = 0, bh = 0;
    REQUIRE(read_png(path, back, bw, bh));
    std::filesystem::remove(path);
    CHECK(bw == w);
    CHECK(bh == h);
    REQUIRE(back.size() == px.size());
    CHECK(back == px);
}

TEST_CASE("read_png refuses what it cannot decode instead of guessing",
          "[capture]") {
    // A kind that is not known is refused, or the picture would be scrambled.
    const std::string path = tmp_path("osc_notapng.bin");
    {
        std::FILE* f = std::fopen(path.c_str(), "wb");
        REQUIRE(f != nullptr);
        const char junk[] = "this is definitely not a png";
        std::fwrite(junk, 1, sizeof(junk), f);
        std::fclose(f);
    }
    std::vector<u8> out{1, 2, 3};
    u32 w = 0, h = 0;
    CHECK_FALSE(read_png(path, out, w, h));
    CHECK(out.size() == 3);          // untouched on failure
    std::filesystem::remove(path);

    CHECK_FALSE(read_png(tmp_path("osc_does_not_exist.png"), out, w, h));
}

TEST_CASE("black_fraction is the nothing-drew detector", "[capture]") {
    CHECK(black_fraction(solid(8, 8, 0, 0, 0)) == 1.0);
    CHECK(black_fraction(solid(8, 8, 255, 255, 255)) == 0.0);

    // Half black, half not.
    auto half = solid(8, 8, 0, 0, 0);
    for (size_t i = 0; i < half.size() / 2; i += 4) half[i + 1] = 200;
    CHECK_THAT(black_fraction(half),
               Catch::Matchers::WithinAbs(0.5, 1e-9));

    // Nearly black is not black.
    CHECK(black_fraction(solid(8, 8, 1, 1, 1)) == 0.0);
}

TEST_CASE("frame_signature separates images and matches identical ones",
          "[capture]") {
    const u32 w = 64, h = 64;
    const auto black = solid(w, h, 0, 0, 0);
    const auto white = solid(w, h, 255, 255, 255);

    const auto sig_black = frame_signature(black, w, h);
    const auto sig_white = frame_signature(white, w, h);

    // 16x16 cells, two hex digits each.
    CHECK(sig_black.size() == size_t(kSignatureGrid) * kSignatureGrid * 2);
    CHECK(sig_black == std::string(sig_black.size(), '0'));
    CHECK(sig_white != sig_black);

    // Always the same.
    CHECK(frame_signature(black, w, h) == sig_black);

    // A change in one corner changes one cell.
    auto corner = black;
    for (u32 y = 0; y < h / kSignatureGrid; ++y)
        for (u32 x = 0; x < w / kSignatureGrid; ++x)
            corner[(size_t(y) * w + x) * 4 + 1] = 255;
    const auto sig_corner = frame_signature(corner, w, h);
    REQUIRE(sig_corner.size() == sig_black.size());
    size_t differing = 0;
    for (size_t i = 0; i < sig_corner.size(); i += 2)
        if (sig_corner.compare(i, 2, sig_black, i, 2) != 0) ++differing;
    CHECK(differing == 1);
}

TEST_CASE("frame_signature is comparable across resolutions", "[capture]") {
    // At another size of the window it is nearly the same.
    auto make = [](u32 w, u32 h) {
        auto px = solid(w, h, 0, 0, 0);
        for (u32 y = 0; y < h; ++y)
            for (u32 x = 0; x < w / 2; ++x)
                px[(size_t(y) * w + x) * 4 + 1] = 255;
        return frame_signature(px, w, h);
    };
    CHECK(make(64, 64) == make(256, 256));
}

TEST_CASE("frame_signature rejects a mismatched buffer", "[capture]") {
    CHECK(frame_signature({}, 0, 0).empty());
    CHECK(frame_signature(solid(4, 4, 1, 1, 1), 64, 64).empty());
}
