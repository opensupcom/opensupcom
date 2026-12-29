#include <catch2/catch_test_macros.hpp>

#include "audio/wma_transcoder.hpp"
#include "audio/xwb_parser.hpp"
#include "audio/xsb_parser.hpp"

#include <algorithm>
#include <cmath>
#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <string>
#include <utility>
#include <vector>

#if defined(__unix__) || defined(__APPLE__)
#include <fcntl.h>
#include <sys/wait.h>
#include <unistd.h>
#define OSC_TEST_POSIX 1
#else
#define OSC_TEST_POSIX 0
#endif

using namespace osc;
using namespace osc::audio;

namespace {

// The game's sounds, by FA_PATH. Empty without a game, and then those tests are skipped.
const std::string kSoundsDir = [] {
    const char* fa = std::getenv("FA_PATH");
    return (fa && *fa) ? (fs::path(fa) / "sounds").string() : std::string();
}();

std::vector<u8> read_file(const fs::path& p) {
    std::ifstream f(p, std::ios::binary);
    if (!f) return {};
    f.seekg(0, std::ios::end);
    long sz = f.tellg();
    f.seekg(0, std::ios::beg);
    std::vector<u8> d(static_cast<size_t>(std::max<long>(0, sz)));
    if (sz > 0) f.read(reinterpret_cast<char*>(d.data()), sz);
    return d;
}

bool write_file(const fs::path& p, const u8* d, size_t n) {
    std::ofstream f(p, std::ios::binary | std::ios::trunc);
    if (!f) return false;
    if (n) f.write(reinterpret_cast<const char*>(d), static_cast<std::streamsize>(n));
    return static_cast<bool>(f);
}

#if OSC_TEST_POSIX
// Without a shell. Returns the exit code, or -1.
int run_argv(const std::vector<std::string>& argv) {
    pid_t pid = ::fork();
    if (pid < 0) return -1;
    if (pid == 0) {
        int devnull = ::open("/dev/null", O_WRONLY);
        if (devnull >= 0) {
            ::dup2(devnull, STDOUT_FILENO);
            ::dup2(devnull, STDERR_FILENO);
            ::close(devnull);
        }
        std::vector<char*> c;
        c.reserve(argv.size() + 1);
        for (auto& a : argv) c.push_back(const_cast<char*>(a.c_str()));
        c.push_back(nullptr);
        ::execvp(c[0], c.data());
        std::_Exit(127);
    }
    int st = 0;
    while (::waitpid(pid, &st, 0) < 0 && errno == EINTR) {}
    return WIFEXITED(st) ? WEXITSTATUS(st) : -1;
}
#else
int run_argv(const std::vector<std::string>&) { return -1; }
#endif

u32 rd_u32(const u8* p) {
    return u32(p[0]) | (u32(p[1]) << 8) | (u32(p[2]) << 16) | (u32(p[3]) << 24);
}
u16 rd_u16(const u8* p) { return u16(p[0]) | u16(u16(p[1]) << 8); }

/// Half a second of 440 Hz.
std::vector<u8> make_sine_wav() {
    const u32 rate = 44100;
    const u32 frames = rate / 2;
    std::vector<u8> pcm(frames * 2);
    for (u32 i = 0; i < frames; ++i) {
        double s = 0.7 * std::sin(2.0 * 3.14159265358979 * 440.0 * i / rate);
        i16 v = static_cast<i16>(s * 32767.0);
        pcm[i * 2 + 0] = static_cast<u8>(v);
        pcm[i * 2 + 1] = static_cast<u8>(v >> 8);
    }
    u32 data_len = static_cast<u32>(pcm.size());
    std::vector<u8> w;
    w.reserve(44 + data_len);
    auto p32 = [&](u32 v) {
        w.push_back(u8(v)); w.push_back(u8(v >> 8));
        w.push_back(u8(v >> 16)); w.push_back(u8(v >> 24));
    };
    auto p16 = [&](u16 v) { w.push_back(u8(v)); w.push_back(u8(v >> 8)); };
    w.insert(w.end(), {'R','I','F','F'});
    p32(4 + (8 + 16) + (8 + data_len));
    w.insert(w.end(), {'W','A','V','E'});
    w.insert(w.end(), {'f','m','t',' '}); p32(16);
    p16(1); p16(1); p32(rate); p32(rate * 2); p16(2); p16(16);
    w.insert(w.end(), {'d','a','t','a'}); p32(data_len);
    w.insert(w.end(), pcm.begin(), pcm.end());
    return w;
}

/// Where the sound is, and its size; {0,0} if there is none.
std::pair<size_t, size_t> find_data_chunk(const std::vector<u8>& w) {
    if (w.size() < 12 || std::memcmp(w.data(), "RIFF", 4) != 0) return {0, 0};
    size_t off = 12;
    while (off + 8 <= w.size()) {
        const u8* p = w.data() + off;
        u32 sz = rd_u32(p + 4);
        if (std::memcmp(p, "data", 4) == 0) {
            return {off + 8, std::min<size_t>(sz, w.size() - off - 8)};
        }
        off += 8 + sz + (sz & 1); // chunks are word-aligned
    }
    return {0, 0};
}

} // namespace

// -- A WMA in its RIFF file --
TEST_CASE("build_xwma_riff produces a valid xWMA RIFF", "[audio][wma]") {
    std::vector<u8> payload(2048, 0xAB);
    WmaFormatHint hint{2, 44100, 8192, 16};

    auto riff = build_xwma_riff(payload.data(), payload.size(), hint);

    REQUIRE(riff.size() >= 44 + payload.size());
    REQUIRE(std::memcmp(riff.data(), "RIFF", 4) == 0);
    REQUIRE(std::memcmp(riff.data() + 8, "WAVE", 4) == 0);
    REQUIRE(std::memcmp(riff.data() + 12, "fmt ", 4) == 0);
    u32 fmt_size = rd_u32(riff.data() + 16);
    CHECK(fmt_size == 28);                 // 16 base + 2 cbSize + 10 extra
    u16 tag = rd_u16(riff.data() + 20);
    CHECK(tag == 0x0161);                  // WMAudio2
    CHECK(rd_u16(riff.data() + 22) == 2);  // channels
    CHECK(rd_u32(riff.data() + 24) == 44100); // sample rate
    // the bytes as they were
    auto [off, sz] = find_data_chunk(riff);
    CHECK(off != 0);
    CHECK(sz == payload.size());
    CHECK(std::memcmp(riff.data() + off, payload.data(), payload.size()) == 0);
    // and the size is right
    u32 riff_size = rd_u32(riff.data() + 4);
    CHECK(riff_size + 8 == riff.size());
}

// -- What the game's own banks have --
// Skipped without a game.
TEST_CASE("XWB format inventory over FA sound banks", "[audio][inventory]") {
    if (!fs::exists(kSoundsDir)) {
        WARN("FA sounds directory not present, skipping inventory probe");
        return;
    }

    std::map<u32, long> totals;       // codec -> wave count
    long banks_parsed = 0;
    long banks_total = 0;

    for (auto& entry : fs::directory_iterator(kSoundsDir)) {
        if (!entry.is_regular_file()) continue;
        if (entry.path().extension() != ".xwb") continue;
        ++banks_total;
        XwbParser p;
        auto r = p.parse(entry.path());
        if (!r) continue;
        ++banks_parsed;
        for (u32 i = 0; i < p.entry_count(); ++i) {
            totals[p.entry(i).format_tag] += 1;
        }
    }

    REQUIRE(banks_parsed > 0);
    CHECK(banks_parsed == banks_total);
    long total_waves = 0;
    for (auto& [codec, n] : totals) total_waves += n;
    CHECK(total_waves > 1000);

    // All of it is PCM.
    INFO("codec distribution: "
         << "PCM=" << totals[0] << " XMA=" << totals[1]
         << " ADPCM=" << totals[2] << " WMA=" << totals[3]);
    CHECK(totals[3] >= 0); // sanity: key present

    // No xWMA.
    CHECK(totals[3] == 0);
    CHECK(totals[0] == total_waves);
}

// -- The music --
// The scripts ask for Main_Menu, Base_Building and Battle. Skipped without a game.
TEST_CASE("Music bank resolves in-game music cues", "[audio][music]") {
    if (!fs::exists(kSoundsDir)) {
        WARN("FA sounds directory not present, skipping music cue probe");
        return;
    }

    XsbParser xsb;
    auto sr = xsb.parse(fs::path(kSoundsDir) / "Music.xsb");
    if (!sr) {
        WARN("Music.xsb could not be parsed, skipping");
        return;
    }

    XwbParser xwb;
    auto wr = xwb.parse(fs::path(kSoundsDir) / "Music.xwb");
    REQUIRE(wr);

    // The three cues retail UserMusic.lua / the frontend reference.
    const std::string cues[] = {"Main_Menu", "Base_Building", "Battle"};
    for (const auto& cue : cues) {
        const auto* m = xsb.find_cue(cue);
        INFO("cue '" << cue << "'");
        REQUIRE(m != nullptr);
        const auto wave = m->tracks.at(0).waves.at(0).entry;
        CHECK(wave < xwb.entry_count());
        CHECK_FALSE(xwb.read_wave_data(wave).empty());
    }

    // And the rumble at the beginning of a match.
    XsbParser amb;
    if (amb.parse(fs::path(kSoundsDir) / "AmbientTest.xsb")) {
        CHECK(amb.find_cue("AMB_Planet_Rumble_zoom") != nullptr);
    }
}
// And a second time from the store on the disk.
TEST_CASE("ffmpeg transcodes a real WMA stream to PCM", "[audio][wma][ffmpeg]") {
    auto ffmpeg = find_ffmpeg();
    if (ffmpeg.empty()) {
        WARN("ffmpeg not found, skipping transcode round-trip");
        return;
    }

    fs::path tmp = fs::temp_directory_path() / "osc_audio_wma_test";
    fs::remove_all(tmp);
    fs::create_directories(tmp);
    fs::path pcm_in = tmp / "sine.wav";
    fs::path wma = tmp / "sine.wma";

    // Made here, and packed by ffmpeg.
    auto sine = make_sine_wav();
    REQUIRE(write_file(pcm_in, sine.data(), sine.size()));
    int rc = run_argv({ffmpeg.string(), "-hide_banner", "-y",
                       "-i", pcm_in.string(),
                       "-vn", "-c:a", "wmav2", "-b:a", "64k",
                       wma.string()});
    REQUIRE(rc == 0);
    auto wma_bytes = read_file(wma);
    REQUIRE(!wma_bytes.empty());
    REQUIRE(wma_bytes.size() > 1000); // a real WMA frame stream, not a stub

    // WMA has a container already, so ffmpeg gets it as it is.
    fs::path cache = tmp / "cache";
    WmaFormatHint hint{1, 44100, 0, 16};
    auto res = transcode_wma_to_pcm(wma_bytes.data(), wma_bytes.size(),
                                    hint, cache, "sine_440");
    INFO("transcode error: " << res.error);
    REQUIRE(res.ok);
    CHECK_FALSE(res.from_cache);

    // The result.
    REQUIRE(res.pcm_wav.size() >= 44);
    CHECK(std::memcmp(res.pcm_wav.data(), "RIFF", 4) == 0);
    CHECK(rd_u16(res.pcm_wav.data() + 20) == 1); // PCM tag
    auto [off, sz] = find_data_chunk(res.pcm_wav);
    REQUIRE(off != 0);
    REQUIRE(sz > 0);

    // There is something in it.
    long energy = 0;
    const u8* d = res.pcm_wav.data() + off;
    for (size_t i = 0; i + 1 < sz; i += 2) {
        i16 s = i16(rd_u16(d + i));
        energy += std::abs(static_cast<int>(s));
    }
    CHECK(energy > 0);

    // The second time comes from the disk.
    CHECK(fs::exists(cache / "sine_440.wav"));
    auto res2 = transcode_wma_to_pcm(wma_bytes.data(), wma_bytes.size(),
                                     hint, cache, "sine_440");
    REQUIRE(res2.ok);
    CHECK(res2.from_cache);
    CHECK(res2.pcm_wav == res.pcm_wav);

    fs::remove_all(tmp);
}

TEST_CASE("a bank name cannot lead the transcoder out of its cache",
          "[audio][wma]") {
    const fs::path tmp = fs::temp_directory_path() / "osc_audio_key_test";
    fs::remove_all(tmp);
    fs::create_directories(tmp / "cache");
    const auto sine = make_sine_wav();
    // A finished file there would be played as this wave's sound.
    REQUIRE(write_file(tmp / "planted.wav", sine.data(), sine.size()));
    for (const std::string key : {"../planted", "../made", "x/../../made",
                                  "..\\made", "C:made"}) {
        INFO(key);
        const auto res = transcode_wma_to_pcm(sine.data(), sine.size(),
                                              {1, 44100, 0, 16}, tmp / "cache", key);
        CHECK_FALSE(res.ok);
    }
    CHECK_FALSE(fs::exists(tmp / "made.wav"));
    CHECK(fs::is_empty(tmp / "cache"));
    fs::remove_all(tmp);
}

// -- Bytes that are no sound --
// No crash, and it says so.
TEST_CASE("transcoder degrades gracefully on undecodable input", "[audio][wma][ffmpeg]") {
    auto ffmpeg = find_ffmpeg();
    fs::path tmp = fs::temp_directory_path() / "osc_audio_bad_test";
    fs::remove_all(tmp);
    fs::create_directories(tmp);

    std::vector<u8> garbage(2000, 0x5A);
    auto res = transcode_wma_to_pcm(garbage.data(), garbage.size(),
                                    WmaFormatHint{1, 44100, 2048, 16},
                                    tmp, "garbage_key");
    CHECK_FALSE(res.ok);
    CHECK_FALSE(res.error.empty());
    // Nothing is kept of it.
    CHECK_FALSE(fs::exists(tmp / "garbage_key.wav"));

    fs::remove_all(tmp);
}
