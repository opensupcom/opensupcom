#include <catch2/catch_test_macros.hpp>

#include "renderer/dds_decode.hpp"

#include "renderer/dds_parser.hpp"

#include <cstring>

using namespace osc;
using namespace osc::renderer;

// A block of BC3 from its two halves.
static void make_bc3_block(const u8 alpha_block[8], const u8 color_block[8], u8 out[16]) {
    std::memcpy(out, alpha_block, 8);
    std::memcpy(out + 8, color_block, 8);
}

TEST_CASE("decode_bc3_block: solid white opaque", "[dds_decode]") {
    // 255 everywhere.
    u8 alpha_blk[8] = {255, 255, 0, 0, 0, 0, 0, 0};

    // White is 0xFFFF.
    u8 color_blk[8] = {0xFF, 0xFF, 0xFF, 0xFF, 0, 0, 0, 0};

    u8 block[16];
    make_bc3_block(alpha_blk, color_blk, block);

    u8 pixels[64];
    decode_bc3_block(block, pixels);

    for (u32 i = 0; i < 16; ++i) {
        INFO("pixel " << i);
        CHECK(pixels[i * 4 + 0] == 255); // R
        CHECK(pixels[i * 4 + 1] == 255); // G
        CHECK(pixels[i * 4 + 2] == 255); // B
        CHECK(pixels[i * 4 + 3] == 255); // A
    }
}

TEST_CASE("decode_bc3_block: neutral normal (DXT5nm G=128 A=128)", "[dds_decode]") {

    // 128 everywhere.
    u8 alpha_blk[8] = {128, 128, 0, 0, 0, 0, 0, 0};

    // Green as near to 128 as it gets: 32 of 63, which is 130.
    u8 color_blk[8] = {0x00, 0x04, 0x00, 0x04, 0, 0, 0, 0};

    u8 block[16];
    make_bc3_block(alpha_blk, color_blk, block);

    u8 pixels[64];
    decode_bc3_block(block, pixels);

    for (u32 i = 0; i < 16; ++i) {
        INFO("pixel " << i);
        // 130.
        CHECK(pixels[i * 4 + 1] >= 125);
        CHECK(pixels[i * 4 + 1] <= 132);
        // Alpha should be exactly 128
        CHECK(pixels[i * 4 + 3] == 128);
    }
}

TEST_CASE("decode_bc3_to_rgba: 4x4 single block", "[dds_decode]") {
    // Black, with an alpha of 200.
    u8 alpha_blk[8] = {200, 200, 0, 0, 0, 0, 0, 0};
    u8 color_blk[8] = {0, 0, 0, 0, 0, 0, 0, 0}; // black

    u8 block[16];
    make_bc3_block(alpha_blk, color_blk, block);

    auto pixels = decode_bc3_to_rgba(block, 4, 4);
    REQUIRE(pixels.size() == 4 * 4 * 4);

    for (u32 i = 0; i < 16; ++i) {
        CHECK(pixels[i * 4 + 0] == 0);   // R
        CHECK(pixels[i * 4 + 1] == 0);   // G
        CHECK(pixels[i * 4 + 2] == 0);   // B
        CHECK(pixels[i * 4 + 3] == 200); // A
    }
}

TEST_CASE("decode_bc3_to_rgba: non-multiple-of-4 dimensions", "[dds_decode]") {
    // 5 by 5 pixels are four blocks. All white.
    u8 alpha_blk[8] = {255, 255, 0, 0, 0, 0, 0, 0};
    u8 color_blk[8] = {0xFF, 0xFF, 0xFF, 0xFF, 0, 0, 0, 0};

    u8 blocks[4 * 16]; // 4 blocks
    for (u32 i = 0; i < 4; ++i) {
        make_bc3_block(alpha_blk, color_blk, blocks + i * 16);
    }

    auto pixels = decode_bc3_to_rgba(blocks, 5, 5);
    REQUIRE(pixels.size() == 5 * 5 * 4);

    // The first pixel,
    CHECK(pixels[0] == 255);
    CHECK(pixels[3] == 255);
    // and the last.
    u32 off = (4 * 5 + 4) * 4;
    CHECK(pixels[off + 0] == 255);
    CHECK(pixels[off + 3] == 255);
}

TEST_CASE("parse_dds: 24-bit RGB expands to opaque RGBA", "[dds_decode]") {
    // 2 by 2, with 24 bits.
    std::vector<char> dds(128 + 2 * 2 * 3, 0);
    auto put32 = [&](size_t off, u32 v) {
        std::memcpy(dds.data() + off, &v, 4);
    };
    put32(0, 0x20534444);        // magic "DDS "
    put32(12, 2);                // height
    put32(16, 2);                // width
    put32(28, 1);                // mip count
    put32(80, 0x40);             // ddspf flags = DDPF_RGB
    put32(88, 24);               // bit count
    put32(92, 0x00FF0000);       // R mask (BGR order)
    put32(96, 0x0000FF00);       // G mask
    put32(100, 0x000000FF);      // B mask
    put32(104, 0x00000000);      // A mask
    // blue, green, red, white
    const u8 px[12] = {255,0,0, 0,255,0, 0,0,255, 255,255,255};
    std::memcpy(dds.data() + 128, px, 12);

    auto tex = parse_dds(dds);
    REQUIRE(tex.has_value());
    CHECK(tex->width == 2);
    CHECK(tex->height == 2);
    CHECK(tex->mip_count == 1);
    CHECK(tex->mips[0].size == 16);
    const u8* d = reinterpret_cast<const u8*>(tex->mips[0].data);
    // In the order B, G, R, A.
    CHECK(d[0] == 255); CHECK(d[1] == 0);   CHECK(d[2] == 0);   CHECK(d[3] == 255);
    CHECK(d[4] == 0);   CHECK(d[5] == 255); CHECK(d[6] == 0);   CHECK(d[7] == 255);
    CHECK(d[8] == 0);   CHECK(d[9] == 0);   CHECK(d[10] == 255); CHECK(d[11] == 255);
    CHECK(d[12] == 255); CHECK(d[13] == 255); CHECK(d[14] == 255); CHECK(d[15] == 255);
}

TEST_CASE("parse_dds: a picture that is only an alpha is black with that alpha", "[dds_decode]") {
    std::vector<char> dds(128 + 2 * 2 + 1, 0);
    auto put32 = [&](size_t off, u32 v) { std::memcpy(dds.data() + off, &v, 4); };
    put32(0, 0x20534444); // magic "DDS "
    put32(12, 2);         // height
    put32(16, 2);         // width
    put32(28, 2);         // mip count
    put32(80, 0x2);       // ddspf flags = DDPF_ALPHA
    put32(88, 8);         // bit count
    put32(104, 0xFF);     // A mask
    const u8 px[5] = {0, 10, 200, 255, 77}; // and the smaller level
    std::memcpy(dds.data() + 128, px, 5);

    const auto tex = parse_dds(dds);
    REQUIRE(tex.has_value());
    REQUIRE(tex->mip_count == 2);
    CHECK((tex->mips[0].size == 16 && tex->mips[1].size == 4));
    for (size_t p = 0; p < 5; ++p) {
        const auto* d = reinterpret_cast<const u8*>(p < 4 ? tex->mips[0].data + p * 4 : tex->mips[1].data);
        CHECK((d[0] == 0 && d[1] == 0 && d[2] == 0 && d[3] == px[p]));
    }
}
