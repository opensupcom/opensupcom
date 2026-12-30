#include <catch2/catch_test_macros.hpp>
#include "video/video_decoder.hpp"

#include <algorithm>
#include <cmath>
#include <iterator>
#include <string_view>

using namespace osc;

TEST_CASE("VideoDecoder basics", "[video]") {
    video::VideoDecoder decoder;

    SECTION("default state is closed") {
        REQUIRE_FALSE(decoder.is_open());
        REQUIRE(decoder.width() == 0);
        REQUIRE(decoder.height() == 0);
    }

    SECTION("open with null data fails gracefully") {
        REQUIRE_FALSE(decoder.open(nullptr, 0));
        REQUIRE_FALSE(decoder.is_open());
    }

    SECTION("open with garbage data fails gracefully") {
        u8 garbage[] = {0xDE, 0xAD, 0xBE, 0xEF};
        REQUIRE_FALSE(decoder.open(garbage, 4));
        REQUIRE_FALSE(decoder.is_open());
    }

    SECTION("decode_next_frame on closed decoder returns false") {
        REQUIRE_FALSE(decoder.decode_next_frame());
    }
}

TEST_CASE("SFD demuxer", "[video]") {
    SECTION("non-SFD data returns empty") {
        u8 data[] = {0x00, 0x01, 0x02, 0x03};
        auto result = video::demux_sfd(data, 4);
        REQUIRE(result.empty());
    }

    SECTION("null data returns empty") {
        auto result = video::demux_sfd(nullptr, 0);
        REQUIRE(result.empty());
    }
}

TEST_CASE("an SFD file says how long it is", "[video]") {
    std::vector<u8> film(0x1000, 0xff);
    CHECK(video::sfd_seconds(film.data(), film.size()) == 0.0);
    CHECK(video::sfd_seconds(nullptr, 0) == 0.0);
    const std::string_view name = "SofdecStream";
    std::copy(name.begin(), name.end(), film.begin() + 0x820);
    const u8 length[] = {0xc4, 0x09, 0, 0}; // 2500 milliseconds
    std::copy(std::begin(length), std::end(length), film.begin() + 0x820 + 0x9c);
    CHECK(video::sfd_seconds(film.data(), film.size()) == 2.5);
    CHECK(video::sfd_seconds(film.data(), 0x820 + 0x9c + 3) == 0.0); // cut off
}

// -- The game's own films --
// Skipped without the game.

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <vector>

namespace {

std::vector<u8> read_file(const std::string& path) {
    FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) return {};
    std::fseek(f, 0, SEEK_END);
    long sz = std::ftell(f);
    std::fseek(f, 0, SEEK_SET);
    std::vector<u8> data(static_cast<size_t>(sz));
    std::fread(data.data(), 1, data.size(), f);
    std::fclose(f);
    return data;
}

// By FA_PATH; empty without it.
std::string fa_movie(const char* name) {
    const char* fa = std::getenv("FA_PATH");
    if (!fa || !*fa) return {};
    return (std::filesystem::path(fa) / "movies" / name).string();
}
const std::string kIntroPath = fa_movie("FMV_SCX_Intro.sfd");
const std::string kPortraitPath = fa_movie("Abasi.sfd");

} // namespace

TEST_CASE("Retail .sfd decodes via pl_mpeg (plain MPEG-PS)", "[video]") {
    auto data = read_file(kIntroPath);
    if (data.empty()) {
        WARN("FA movies not present, skipping retail .sfd probe");
        return;
    }

    // They are ordinary MPEG streams and need no unpacking.
    REQUIRE(data[0] == 0x00);
    REQUIRE(data[1] == 0x00);
    REQUIRE(data[2] == 0x01);
    REQUIRE(data[3] == 0xBA);
    REQUIRE(video::demux_sfd(data.data(), data.size()).empty());

    video::VideoDecoder dec;
    REQUIRE(dec.open_file(data.data(), data.size()));
    CHECK(dec.width() == 1600);
    CHECK(dec.height() == 672);
    CHECK(dec.framerate() > 24.0);
    CHECK(dec.framerate() < 31.0);
    CHECK(dec.total_frames() > 1000);

    // The first pictures are black.
    for (int i = 0; i < 5; i++) REQUIRE(dec.decode_next_frame());
    long long sum = 0;
    for (size_t i = 0; i < static_cast<size_t>(dec.width()) * dec.height() * 4;
         i += 991) {
        sum += dec.rgba_data()[i];
    }
    CHECK(sum > 0);

    // 30 a second, so about 3 in 0.1 s.
    i32 before = dec.frames_decoded();
    CHECK(dec.advance(0.1));
    CHECK(dec.advance(0.1));
    i32 advanced = dec.frames_decoded() - before;
    CHECK(advanced >= 5);
    CHECK(advanced <= 8);
    // No time, no new one.
    CHECK_FALSE(dec.advance(0.0));
}

TEST_CASE("Retail portrait .sfd decodes", "[video]") {
    auto data = read_file(kPortraitPath);
    if (data.empty()) {
        WARN("FA movies not present, skipping portrait probe");
        return;
    }
    video::VideoDecoder dec;
    REQUIRE(dec.open_file(data.data(), data.size()));
    CHECK(dec.width() == 192);
    CHECK(dec.height() == 192);
    REQUIRE(dec.decode_next_frame());

    // What its head says is as long as its pictures take.
    const f64 seconds = video::sfd_seconds(data.data(), data.size());
    CHECK(std::abs(seconds - dec.total_frames() / dec.framerate()) < 0.2);
}
