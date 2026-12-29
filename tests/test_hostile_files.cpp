// Files that maps, mods and other computers hand us, with lengths and counts that lie. For
// errors of memory: tests/run_asan_smoke.sh.

#include "alloc_probe.hpp"
#include "hostile_bytes.hpp"

#include "audio/xsb_parser.hpp"
#include "audio/xwb_parser.hpp"
#include "map/scmap_parser.hpp"
#include "renderer/dds_parser.hpp"
#include "sim/sca_parser.hpp"
#include "sim/scm_parser.hpp"
#include "video/video_decoder.hpp"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <algorithm>
#include <bit>
#include <filesystem>
#include <fstream>
#include <limits>

using namespace osc;
using osc::test::AllocProbe;
using osc::test::Bytes;
using osc::test::LogLines;

namespace {

/// What an honest reader may ask for in one piece, whatever the file claims:
/// a small multiple of the bytes it was given. The 64 KB are for what is not
/// the reader's: stream buffers, and the time zone table of the first log line.
size_t fair_share(size_t file_size) { return 65536 + file_size * 32; }

/// For the readers that take a path.
fs::path on_disk(const Bytes& file, const std::string& name) {
    const fs::path dir = fs::path(OSC_TEST_TMP_DIR) / "hostile";
    fs::create_directories(dir);
    std::ofstream(dir / name, std::ios::binary | std::ios::trunc)
        .write(file.data.data(), static_cast<std::streamsize>(file.data.size()));
    return dir / name;
}

// --- DDS ------------------------------------------------------------------

constexpr u32 kFourCC = 0x4, kRgb = 0x40;

Bytes dds(u32 width, u32 height, u32 mips, u32 pixel_flags, u32 bits,
          size_t payload) {
    Bytes file(128 + payload);
    file.text(0, "DDS ").at<u32>(4, 124);
    file.at(12, height).at(16, width).at(28, mips);
    file.at(80, pixel_flags).at(88, bits);
    if (pixel_flags == kFourCC) file.text(84, "DXT1");
    file.at<u32>(92, 0xF800).at<u32>(96, 0x07E0).at<u32>(100, 0x001F);
    return file;
}

} // namespace

TEST_CASE("DDS: the mip count is limited by the chain, not trusted",
          "[hostile][dds]") {
    // 4x4 DXT1: levels of 4, 2 and 1 pixels, one 8-byte block each. Metal
    // aborts the process when asked for a fourth.
    for (const u32 claimed : {0xFFFFFFFFu, 0x40000000u, 30u}) {
        const auto file = dds(4, 4, claimed, kFourCC, 0, 30 * 8);
        AllocProbe probe;
        const auto tex = renderer::parse_dds(file.data, "mips.dds");
        CHECK(probe.largest() <= fair_share(file.data.size()));
        REQUIRE(tex);
        CHECK(tex->mip_count == std::bit_width(4u));
        CHECK(tex->mips.size() == tex->mip_count);
    }
}

TEST_CASE("DDS: dimensions whose byte count wraps are refused",
          "[hostile][dds]") {
    struct Case { u32 width, height, flags, bits; };
    const auto c = GENERATE(
        Case{0x40000, 0x40000, kFourCC, 0},        // 2^32 blocks
        Case{0xFFFFFFFF, 0xFFFFFFFF, kFourCC, 0},  // the +3 wraps as well
        Case{0x80000000, 0x80000000, kRgb, 24},    // 2^62 pixels, 2^64 bytes
        Case{0x80000000, 0x80000000, kRgb, 16},
        Case{0x10000, 0x10000, kRgb, 32},
        Case{0x10000, 0x10000, kRgb, 8});
    const auto file = dds(c.width, c.height, 1, c.flags, c.bits, 64);
    CAPTURE(c.width, c.height, c.bits);
    LogLines log;
    CHECK_FALSE(renderer::parse_dds(file.data, "/textures/wrap.dds"));
    CHECK(log.all().size() == 1);
    CHECK(log.naming("/textures/wrap.dds", "does not fit") == 1);
}

TEST_CASE("DDS: a file cut short keeps only the levels it holds",
          "[hostile][dds]") {
    // 8x8 A1R5G5B5-style: 128 bytes, then 32, then 8, then 2.
    const u32 levels = std::bit_width(8u);
    const auto whole = dds(8, 8, levels, kRgb, 16, 128 + 32 + 8 + 2);
    const auto full = renderer::parse_dds(whole.data);
    REQUIRE(full);
    CHECK(full->mips.size() == levels);
    CHECK(full->expanded.size() == (64 + 16 + 4 + 1) * 4);

    auto cut = whole.data;
    cut.resize(128 + 128 + 31);
    const auto partial = renderer::parse_dds(cut);
    REQUIRE(partial);
    CHECK(partial->mip_count == 1);
    CHECK(partial->expanded.size() == 64 * 4);

    cut.resize(128 + 127);
    CHECK_FALSE(renderer::parse_dds(cut));
}

TEST_CASE("DDS: an image larger than the device takes is refused",
          "[hostile][dds]") {
    // 70 KB on disk. MoltenVK passes the size on and Metal ends the process.
    const auto file = dds(70000, 1, 1, kRgb, 8, 70000);
    CHECK(renderer::parse_dds(file.data, "wide.dds", 70000));
    LogLines log;
    CHECK_FALSE(renderer::parse_dds(file.data, "wide.dds", 16384));
    CHECK(log.naming("wide.dds", "limit of 16384") == 1);
}

TEST_CASE("DDS: cube faces are square and all present", "[hostile][dds]") {
    const auto cube = [](u32 w, u32 h, size_t payload) {
        auto file = dds(w, h, 1, kFourCC, 0, payload);
        file.at<u32>(112, 0x200);
        return file.data;
    };
    const auto good = renderer::parse_dds(cube(4, 4, 6 * 8));
    REQUIRE(good);
    CHECK(good->faces.size() == 6);
    CHECK_FALSE(renderer::parse_dds(cube(4, 4, 6 * 8 - 1)));
    CHECK_FALSE(renderer::parse_dds(cube(8, 4, 6 * 16)));
    CHECK_FALSE(renderer::parse_dds(cube(0x40000, 0x40000, 64)));
}

TEST_CASE("DDS: a cube face begins after all levels of the one before", "[dds][cubemap]") {
    // 8x8, 4x4, 2x2 and 1x1 in BC1: 32, 8, 8 and 8 bytes for a face.
    constexpr size_t kFace = 56;
    auto file = dds(8, 8, 4, kFourCC, 0, 6 * kFace);
    file.at<u32>(112, 0x200);
    const auto cube = renderer::parse_dds(file.data);
    REQUIRE(cube);
    CHECK(cube->mip_count == 4);
    REQUIRE(cube->faces.size() == 24);
    for (size_t face = 0; face < 6; ++face) {
        const auto& largest = cube->faces[face * 4];
        CHECK(largest.data - cube->faces[0].data == static_cast<std::ptrdiff_t>(face * kFace));
        CHECK(largest.width == 8);
        CHECK(cube->faces[face * 4 + 3].width == 1);
    }
}

// --- SCA animation ----------------------------------------------------------

namespace {

// Byte offsets of the header fields the cases below change.
constexpr size_t kScaFrames = 8, kScaDuration = 12, kScaBones = 16,
                 kScaNames = 20, kScaLinks = 24, kScaAnim = 28,
                 kScaFrameSize = 32;

/// Two bones, two frames, sections in the order the game's files use.
Bytes sca() {
    Bytes file;
    file.text(0, "ANIM").at<u32>(4, 5);
    file.at<u32>(kScaFrames, 2).at<f32>(kScaDuration, 1.5f).at<u32>(kScaBones, 2);
    file.text(36, "NAME").at<u32>(kScaNames, 40);
    file.text(40, std::string("hip\0leg\0", 8)).text(48, "LINK");
    file.at<u32>(kScaLinks, 52).at<i32>(52, -1).at<i32>(56, 0);
    file.text(60, "DATA").at<u32>(kScaAnim, 64);
    file.at<u32>(kScaFrameSize, 2 * 28 + 8);
    // 28 bytes of root pose, then the frames.
    for (u32 f = 0; f < 2; f++)
        for (u32 b = 0; b < 2; b++)
            file.at<f32>(64 + 28 + f * 64 + 8 + b * 28, 10.0f * f + b);
    file.data.resize(64 + 28 + 2 * 64);
    return file;
}

} // namespace

TEST_CASE("SCA: a small animation reads back", "[hostile][sca]") {
    const auto anim = sim::parse_sca(sca().data);
    REQUIRE(anim);
    CHECK(anim->bone_names == std::vector<std::string>{"hip", "leg"});
    CHECK(anim->parent_indices == std::vector<i32>{-1, 0});
    REQUIRE(anim->frames.size() == 2);
    CHECK(anim->frames[1].bones[1].position.x == 11.0f);
}

TEST_CASE("SCA: offsets and counts outside the file are refused",
          "[hostile][sca]") {
    const auto good = sca();
    const u32 size = static_cast<u32>(good.data.size());
    auto bad = good;
    std::string reason;
    SECTION("link offset far outside: the tag before it was read") {
        bad.at<u32>(kScaLinks, 0xFFFFFFF0);
        reason = "section offsets";
    }
    SECTION("link offset before the names") {
        bad.at<u32>(kScaLinks, 40);
        reason = "section offsets";
    }
    SECTION("frame data starting past the end, and a frame too long") {
        // 4 x 64 bytes in a 220-byte file: the first frame was read from 36
        // bytes before the buffer.
        bad.at<u32>(kScaAnim, size + 100).at<u32>(kScaFrames, 4);
        reason = "section offsets";
    }
    SECTION("a bone count whose table size wraps to nothing") {
        bad.at<u32>(kScaBones, 0x40000000).at<u32>(kScaFrameSize, 8);
        reason = "frame_size";
    }
    SECTION("more frames than the file holds") {
        bad.at<u32>(kScaFrames, 0xFFFFFFFF);
        reason = "frames of 64 bytes do not fit";
    }
    SECTION("a parent table running off the end") {
        bad.at<u32>(kScaLinks, size - 4);
        reason = "parent table";
    }
    SECTION("a duration that is not a number") {
        bad.at<f32>(kScaDuration, std::numeric_limits<f32>::quiet_NaN());
        reason = "duration";
    }
    LogLines log;
    AllocProbe probe;
    CHECK_FALSE(sim::parse_sca(bad.data, "/anims/walk.sca"));
    CHECK(probe.largest() <= fair_share(size));
    CHECK(log.all().size() == 1);
    CHECK(log.naming("/anims/walk.sca", reason) == 1);
}

// --- SCM model --------------------------------------------------------------

namespace {

constexpr size_t kScmBoneOffset = 8, kScmWeighted = 12, kScmVerts = 16,
                 kScmVertCount = 24, kScmIndices = 28, kScmIndexCount = 32,
                 kScmBones = 44;

/// One bone, one triangle.
Bytes scm() {
    Bytes file;
    file.text(0, "MODL").at<u32>(4, 5).at<u32>(kScmBones, 1);
    file.text(48, std::string(12, '\xC5') + "NAME").text(64, std::string("hub", 4));
    file.at<u32>(kScmBoneOffset, 72).at<u32>(kScmWeighted, 1);
    const u32 verts = 72 + 108, indices = verts + 3 * 68;
    file.at<i32>(72 + 96, -1);
    file.at<u32>(kScmVerts, verts).at<u32>(kScmVertCount, 3);
    file.at<u32>(kScmIndices, indices).at<u32>(kScmIndexCount, 3);
    for (u16 i = 0; i < 3; i++) file.at<u16>(indices + i * 2, i);
    return file;
}

} // namespace

TEST_CASE("SCM: a small model reads back", "[hostile][scm]") {
    const auto file = scm();
    const auto bones = sim::parse_scm_bones(file.data);
    REQUIRE(bones);
    REQUIRE(bones->bones.size() == 1);
    CHECK(bones->bones[0].name == "hub");
    const auto mesh = sim::parse_scm_mesh(file.data);
    REQUIRE(mesh);
    CHECK(mesh->indices == std::vector<u32>{0, 1, 2});
}

TEST_CASE("SCM: the filler before the names is not looked at",
          "[hostile][scm]") {
    for (const char filler : {'\xC5', 'X', '\0'}) {
        auto file = scm();
        file.text(48, std::string(12, filler));
        const auto bones = sim::parse_scm_bones(file.data);
        REQUIRE(bones);
        CHECK(bones->bones[0].name == "hub");
    }
}

TEST_CASE("SCM: a triangle past the last vertex is left out", "[hostile][scm]") {
    // Three vertices: 0, 1 and 2. A second triangle asks for the fourth.
    auto file = scm();
    const size_t end = file.data.size();
    file.at<u16>(end, 2).at<u16>(end + 2, 3).at<u16>(end + 4, 1);
    file.at<u32>(kScmIndexCount, 6);
    LogLines log;
    const auto mesh = sim::parse_scm_mesh(file.data, "/units/x_lod0.scm");
    REQUIRE(mesh);
    CHECK(mesh->indices == std::vector<u32>{0, 1, 2});
    CHECK(log.naming("/units/x_lod0.scm", "1 of 2 triangles") == 1);

    // Nothing left to draw is no model.
    file.at<u16>(end - 2, 0xFFFF);
    CHECK_FALSE(sim::parse_scm_mesh(file.data, "/units/x_lod0.scm"));
    CHECK(log.naming("/units/x_lod0.scm", "rejected") == 1);
}

TEST_CASE("SCM: offsets and counts outside the file are refused",
          "[hostile][scm]") {
    auto file = scm();
    bool bones_bad = false;
    SECTION("bones inside the header") {
        file.at<u32>(kScmBoneOffset, 8);
        bones_bad = true;
    }
    SECTION("bones past the end") {
        file.at<u32>(kScmBoneOffset, 0xFFFFFFFF);
        bones_bad = true;
    }
    SECTION("too many bones") {
        file.at<u32>(kScmBones, 0xFFFFFFFF);
        bones_bad = true;
    }
    SECTION("too many vertices") { file.at<u32>(kScmVertCount, 0xFFFFFFFF); }
    SECTION("vertices past the end") { file.at<u32>(kScmVerts, 0xFFFFFFF0); }
    SECTION("too many indices") { file.at<u32>(kScmIndexCount, 0x80000000); }
    SECTION("indices past the end") { file.at<u32>(kScmIndices, 0xFFFFFFFF); }
    AllocProbe probe;
    if (bones_bad)
        CHECK_FALSE(sim::parse_scm_bones(file.data));
    else
        CHECK_FALSE(sim::parse_scm_mesh(file.data));
    CHECK(probe.largest() <= fair_share(file.data.size()));
}

// --- XWB wave bank ----------------------------------------------------------

namespace {

// The five (offset, length) pairs start at 12; bank data, metadata, waves.
constexpr size_t kBankData = 12, kMetadata = 20, kWaves = 44;
constexpr size_t kBankAt = 52, kEntriesAt = kBankAt + 96;

/// Two PCM waves of 8 bytes each.
Bytes xwb() {
    Bytes file;
    file.text(0, "WBND").at<u32>(4, 46);
    const u32 waves_at = kEntriesAt + 2 * 24;
    file.at<u32>(kBankData, kBankAt).at<u32>(kBankData + 4, 96);
    file.at<u32>(kMetadata, kEntriesAt).at<u32>(kMetadata + 4, 2 * 24);
    file.at<u32>(kWaves, waves_at).at<u32>(kWaves + 4, 16);
    file.at<u32>(kBankAt + 4, 2).text(kBankAt + 8, "Tiny");
    file.at<u32>(kBankAt + 72, 24).at<u32>(kBankAt + 80, 4);
    for (u32 i = 0; i < 2; i++)
        file.at<u32>(kEntriesAt + i * 24 + 8, i * 8).at<u32>(kEntriesAt + i * 24 + 12, 8);
    file.text(waves_at, "firstwavsecondwv");
    return file;
}

} // namespace

TEST_CASE("XWB: a small bank reads back", "[hostile][xwb]") {
    audio::XwbParser bank;
    REQUIRE(bank.parse(on_disk(xwb(), "good.xwb")));
    CHECK(bank.bank_name() == "Tiny");
    REQUIRE(bank.entry_count() == 2);
    const auto wave = bank.read_wave_data(1);
    CHECK(std::string(wave.begin(), wave.end()) == "secondwv");
}

TEST_CASE("XWB: segments and counts outside the file are refused",
          "[hostile][xwb]") {
    auto file = xwb();
    SECTION("bank data shorter than the name read from it") {
        file.at<u32>(kBankData + 4, 24);
    }
    SECTION("bank data longer than the file") {
        file.at<u32>(kBankData + 4, 0xFFFFFFFF);
    }
    SECTION("metadata longer than the file") {
        file.at<u32>(kMetadata + 4, 0xFFFFFFF0);
    }
    SECTION("more entries than the metadata holds") {
        file.at<u32>(kBankAt + 4, 0xFFFFFFFF);
    }
    SECTION("compact entries that need the one after the last") {
        file.at<u32>(kBankAt, 0x00020000).at<u32>(kMetadata + 4, 4);
    }
    AllocProbe probe;
    audio::XwbParser bank;
    const auto result = bank.parse(on_disk(file, "bad.xwb"));
    CHECK_FALSE(result);
    CHECK(bank.entry_count() == 0);
    CHECK(probe.largest() <= fair_share(file.data.size()));
}

TEST_CASE("XWB: a wave outside the file is silent, its neighbour plays",
          "[hostile][xwb]") {
    auto file = xwb();
    const bool compact = GENERATE(false, true);
    if (compact) {
        // Offsets in units of the alignment: the second is before the first.
        file.at<u32>(kBankAt, 0x00020000).at<u32>(kMetadata + 4, 8);
        file.at<u32>(kEntriesAt, 2).at<u32>(kEntriesAt + 4, 0);
    } else {
        file.at<u32>(kEntriesAt + 8, 0xFFFFFFF8); // start wraps
        SECTION("length") { file.at<u32>(kEntriesAt + 8, 0).at<u32>(kEntriesAt + 12, 0xF0000000); }
        SECTION("start") {}
    }
    LogLines log;
    AllocProbe probe;
    audio::XwbParser bank;
    REQUIRE(bank.parse(on_disk(file, "wave.xwb")));
    CHECK(bank.read_wave_data(0).empty());
    CHECK_FALSE(bank.read_wave_data(1).empty());
    CHECK(probe.largest() <= fair_share(file.data.size()));
    CHECK(log.naming("wave.xwb", "1 of 2 waves") == 1);
}

// --- XSB sound bank ---------------------------------------------------------

namespace {

constexpr size_t kXsbSimpleCues = 0x22, kXsbNames = 0x2A, kXsbBankNames = 0x3A;

/// One simple cue "Hit" that plays track 7 of wave bank "Tiny".
Bytes xsb() {
    Bytes file(0x4A + 64);
    file.text(0, "SDBK").at<u16>(4, 43).at<u16>(0x13, 1).at<u16>(0x19, 1);
    file.at<u8>(0x1B, 1);
    const u32 banks = 0x4A + 64, names = banks + 64, cue = names + 4, sound = cue + 5;
    file.at<u32>(kXsbBankNames, banks).text(banks, std::string("Tiny").append(60, '\0'));
    file.at<u32>(kXsbNames, names).text(names, std::string("Hit", 4));
    file.at<u32>(kXsbSimpleCues, cue).at<u32>(0x26, 0xFFFFFFFF);
    file.at<u8>(cue, 0x04).at<u32>(cue + 1, sound);
    file.at<u16>(sound + 9, 7).at<u8>(sound + 11, 0).at<u16>(sound + 12, 0);
    return file;
}

} // namespace

TEST_CASE("XSB: offsets near the top of the range do not wrap",
          "[hostile][xsb]") {
    audio::XsbParser bank;
    REQUIRE(bank.parse(on_disk(xsb(), "good.xsb")));
    REQUIRE(bank.find_cue("Hit"));
    CHECK(bank.find_cue("Hit")->tracks.at(0).waves.at(0).entry == 7);
    CHECK(bank.wavebank_name(0) == "Tiny");

    auto file = xsb();
    const u32 cue = 0x4A + 64 + 64 + 4;
    SECTION("wave bank name table") {
        file.at<u32>(kXsbBankNames, 0xFFFFFFC0);
        REQUIRE(bank.parse(on_disk(file, "bad.xsb")));
        CHECK(bank.wavebank_name(0).empty());
    }
    SECTION("a cue's sound entry") {
        file.at<u32>(cue + 1, 0xFFFFFFF8);
        REQUIRE(bank.parse(on_disk(file, "bad.xsb")));
        CHECK_FALSE(bank.find_cue("Hit"));
    }
}

// --- Movies -----------------------------------------------------------------

namespace {

/// Most significant bit first, as MPEG packs its fields.
struct Bits {
    std::vector<u8> data;
    int used = 8;
    Bits& put(int count, u32 value) {
        for (int i = count - 1; i >= 0; i--) {
            if (used == 8) { data.push_back(0); used = 0; }
            data.back() |= static_cast<u8>(((value >> i) & 1) << (7 - used++));
        }
        return *this;
    }
    Bits& code(const char* bits) {
        for (; *bits; bits++) if (*bits != ' ') put(1, *bits == '1');
        return *this;
    }
    Bits& start_code(u8 code) {
        used = 8;
        for (const u8 b : {u8{0}, u8{0}, u8{1}, code}) data.push_back(b);
        return *this;
    }
};

/// A program stream holding one video packet, which is how the game's .sfd
/// files are built.
std::vector<u8> movie(const Bits& video) {
    Bits out;
    out.start_code(0xBA).put(4, 2);
    for (int i = 0; i < 60; i++) out.put(1, 0);
    out.start_code(0xBB).put(16, 6).put(24, 0).put(6, 0).put(5, 0).put(5, 1).put(8, 0);
    out.start_code(0xE0).put(16, static_cast<u32>(video.data.size()) + 1);
    out.put(8, 0x0F);
    out.data.insert(out.data.end(), video.data.begin(), video.data.end());
    return out.data;
}

/// A 16x16 picture is a single macroblock.
Bits sequence_16x16() {
    Bits v;
    v.start_code(0xB3).put(12, 16).put(12, 16).put(4, 1).put(4, 5);
    v.put(18, 1000).put(1, 1).put(10, 10).put(1, 0).put(1, 0).put(1, 0);
    return v;
}

/// Six blocks at their predicted grey: size 0, then end of block.
constexpr const char* kGreyBlocks = "100 10 100 10 100 10 100 10 00 10 00 10";

void intra_picture(Bits& v, const char* address) {
    v.start_code(0x00).put(10, 0).put(3, 1).put(16, 0xFFFF).put(1, 0);
    v.start_code(0x01).put(5, 8).put(1, 0);
    v.code(address).code("1").code(kGreyBlocks);
}

void end_of_video(Bits& v) {
    v.start_code(0x00);
    v.data.resize(v.data.size() + 200, 0); // the decoder wants a full header's worth
}

} // namespace

TEST_CASE("SFD: a packet shorter than its own header is skipped",
          "[hostile][sfd]") {
    Bits file;
    file.data = {'C', 'R', 'I', 'D', 0, 0, 0, 0};
    // A one-byte packet whose only byte announces a five-byte time stamp.
    file.start_code(0xE0).put(16, 1).put(8, 0x21);
    file.data.resize(file.data.size() + 8, 0xAA);
    file.start_code(0xE1).put(16, 17).put(8, 0x0F);
    for (u8 i = 1; i <= 16; i++) file.data.push_back(i);
    const auto video = video::demux_sfd(file.data.data(), file.data.size());
    REQUIRE(video.size() == 16);
    CHECK(video.front() == 1);
    CHECK(video.back() == 16);
}

TEST_CASE("Movie: a slice that starts before the picture writes nothing",
          "[hostile][sfd]") {
    auto v = sequence_16x16();
    SECTION("valid") { intra_picture(v, "1"); }
    // Eight zero bits are no address code: the macroblock lands at -1.
    SECTION("invalid address") { intra_picture(v, "0000 0000"); }
    end_of_video(v);
    const auto file = movie(v);
    video::VideoDecoder decoder;
    REQUIRE(decoder.open_file(file.data(), file.size()));
    CHECK(decoder.width() == 16);
    CHECK(decoder.frames_decoded() > 0);
}

TEST_CASE("Movie: a half-pixel vector on the last row stays in the frames",
          "[hostile][sfd]") {
    auto v = sequence_16x16();
    intra_picture(v, "1");
    // Three predicted pictures, so that each of the decoder's three frame
    // buffers is the source once. Vector (0, 2): half a pixel for the chroma
    // planes, one row past their end.
    for (int i = 0; i < 3; i++) {
        v.start_code(0x00).put(10, 0).put(3, 2).put(16, 0xFFFF);
        v.put(1, 0).put(3, 1).put(1, 0);
        v.start_code(0x01).put(5, 8).put(1, 0).code("1 001 1 0010");
    }
    end_of_video(v);
    const auto file = movie(v);
    video::VideoDecoder decoder;
    REQUIRE(decoder.open_file(file.data(), file.size()));
    while (decoder.decode_next_frame() && decoder.frames_decoded() < 10) {}
    CHECK(decoder.frames_decoded() >= 3);
}

// --- .scmap -----------------------------------------------------------------

namespace {

/// A 2x2 map, version 56, with the given number of decals and decal groups
/// behind the counts it claims.
std::vector<u8> scmap(u32 decals, u32 groups, u32 claimed_decals,
                      u32 claimed_groups, u32 group_entries = 0) {
    std::vector<u8> out;
    const auto zeros = [&](size_t n) { out.insert(out.end(), n, u8{0}); };
    const auto word = [&](u32 v) {
        for (int i = 0; i < 4; i++) out.push_back(static_cast<u8>(v >> (8 * i)));
    };
    for (const u8 c : {u8{'M'}, u8{'a'}, u8{'p'}, u8{0x1a}}) out.push_back(c);
    word(2); zeros(4 + 4 + 4 + 4 + 4 + 2);
    word(0);                                  // preview
    word(56); word(2); word(2); word(0x3C000000);
    zeros(9 * 2);                             // heights
    zeros(1 + 3); word(0);                    // shader texts, cubemaps
    zeros(23 * 4);                            // light
    zeros(1 + 12 + 80 + 2 + 16 + 4 * 9);      // water
    word(0);                                  // wave generators
    zeros(24 + 19 * 5 + 8);                   // tileset, strata, unknown
    word(claimed_decals);
    zeros(size_t{decals} * 68);
    word(claimed_groups);
    for (u32 g = 0; g < groups; g++) { word(g); zeros(1); word(group_entries); }
    zeros(8 + 4 + 4 + 4);                     // normal maps, blend maps
    word(1); word(0);                         // one water map, empty
    zeros(3 + 4);                             // water maps, terrain types
    word(0);                                  // props
    return out;
}

} // namespace

TEST_CASE("SCMAP: a count is limited by the file, not by a guess",
          "[hostile][scmap]") {
    // More than the reader once allowed; these are really in the file.
    const auto big = map::parse_scmap(scmap(100001, 10001, 100001, 10001));
    REQUIRE(big);
    CHECK(big.value().decals.size() == 100001);
    CHECK(big.value().decal_groups.size() == 10001);
    CHECK(big.value().trailing_bytes == 0);
}

TEST_CASE("SCMAP: counts the file cannot hold leave the height field usable",
          "[hostile][scmap]") {
    std::vector<u8> file;
    SECTION("decals") { file = scmap(1, 0, 0xFFFFFFFF, 0); }
    SECTION("groups") { file = scmap(0, 1, 0, 0xFFFFFFFF); }
    // 2^30 entries of 4 bytes: 2^32, which is 0 in 32 bits.
    SECTION("entries in a group") { file = scmap(0, 1, 0, 1, 0x40000000); }
    AllocProbe probe;
    const auto map = map::parse_scmap(file);
    REQUIRE(map);
    CHECK(probe.largest() <= fair_share(file.size()));
    CHECK(map.value().heightmap.size() == 9);
    CHECK(map.value().trailing_bytes == -1); // the walk stopped early
}
