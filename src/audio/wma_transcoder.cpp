#include "audio/wma_transcoder.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <array>
#include <cerrno>
#include <csignal>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <utility>

#if defined(__unix__) || defined(__APPLE__)
#include <fcntl.h>
#include <sys/wait.h>
#include <unistd.h>
#define OSC_HAVE_POSIX 1
#else
#define OSC_HAVE_POSIX 0
#endif

namespace osc::audio {

namespace {

bool read_file(const fs::path& p, std::vector<u8>& out) {
    std::ifstream f(p, std::ios::binary);
    if (!f) return false;
    f.seekg(0, std::ios::end);
    auto sz = f.tellg();
    if (sz < 0) return false;
    f.seekg(0, std::ios::beg);
    out.resize(static_cast<size_t>(sz));
    if (sz > 0) f.read(reinterpret_cast<char*>(out.data()), sz);
    return static_cast<bool>(f) || out.empty();
}

bool write_file(const fs::path& p, const u8* data, size_t size) {
    std::ofstream f(p, std::ios::binary | std::ios::trunc);
    if (!f) return false;
    if (size) f.write(reinterpret_cast<const char*>(data), static_cast<std::streamsize>(size));
    return static_cast<bool>(f);
}

void le_u16(std::vector<u8>& v, u16 x) {
    v.push_back(static_cast<u8>(x));
    v.push_back(static_cast<u8>(x >> 8));
}
void le_u32(std::vector<u8>& v, u32 x) {
    v.push_back(static_cast<u8>(x));
    v.push_back(static_cast<u8>(x >> 8));
    v.push_back(static_cast<u8>(x >> 16));
    v.push_back(static_cast<u8>(x >> 24));
}

/// RIFF or ASF, which ffmpeg reads as it is.
bool is_already_container(const u8* data, size_t size) {
    if (size >= 4 && std::memcmp(data, "RIFF", 4) == 0) return true;
    // ASF Header Object GUID: 30 26 B2 75 8E 66 CF 11 A6 D9 00 AA 00 62 CE 6C
    static const u8 asf_guid[16] = {0x30,0x26,0xB2,0x75,0x8E,0x66,0xCF,0x11,
                                    0xA6,0xD9,0x00,0xAA,0x00,0x62,0xCE,0x6C};
    if (size >= 16 && std::memcmp(data, asf_guid, 16) == 0) return true;
    return false;
}

#if OSC_HAVE_POSIX
/// Returns the exit code, or -1 if it could not be started. Without a shell.
int run_process(const std::vector<std::string>& argv, std::string& stderr_out) {
    int pipefd[2];
    if (::pipe(pipefd) != 0) return -1;

    pid_t pid = ::fork();
    if (pid < 0) {
        ::close(pipefd[0]); ::close(pipefd[1]);
        return -1;
    }
    if (pid == 0) {
        ::close(pipefd[0]);
        ::dup2(pipefd[1], STDERR_FILENO);
        ::dup2(pipefd[1], STDOUT_FILENO);
        ::close(pipefd[1]);
        ::signal(SIGPIPE, SIG_DFL);
        std::vector<char*> cargv;
        cargv.reserve(argv.size() + 1);
        for (auto& a : argv) cargv.push_back(const_cast<char*>(a.c_str()));
        cargv.push_back(nullptr);
        ::execvp(cargv[0], cargv.data());
        std::_Exit(127);
    }
    ::close(pipefd[1]);
    std::array<char, 4096> buf{};
    for (;;) {
        ssize_t n = ::read(pipefd[0], buf.data(), buf.size());
        if (n > 0) stderr_out.append(buf.data(), static_cast<size_t>(n));
        else if (n == 0) break;
        else if (errno != EINTR) break;
    }
    ::close(pipefd[0]);
    int status = 0;
    while (::waitpid(pid, &status, 0) < 0 && errno == EINTR) {}
    if (WIFEXITED(status)) return WEXITSTATUS(status);
    return -1;
}
#else
int run_process(const std::vector<std::string>& argv, std::string& stderr_out) {
    stderr_out = "subprocess unsupported on this platform";
    return -1;
}
#endif

} // namespace

fs::path find_ffmpeg() {
    if (const char* env = std::getenv("OSC_FFMPEG_PATH"); env && *env) {
        fs::path p(env);
        std::error_code ec;
        if (fs::exists(p, ec)) return p;
    }
    static const char* candidates[] = {
        "/opt/homebrew/bin/ffmpeg",
        "/usr/local/bin/ffmpeg",
        "/opt/local/bin/ffmpeg",
        "/usr/bin/ffmpeg",
        "/bin/ffmpeg",
    };
    std::error_code ec;
    for (auto* c : candidates) {
        fs::path p(c);
        if (fs::exists(p, ec)) return p;
    }
    if (const char* path = std::getenv("PATH"); path && *path) {
        std::string s(path);
        size_t beg = 0;
        while (beg <= s.size()) {
            size_t end = s.find(':', beg);
            std::string dir = (end == std::string::npos) ? s.substr(beg) : s.substr(beg, end - beg);
            if (!dir.empty()) {
                fs::path p = fs::path(dir) / "ffmpeg";
                if (fs::exists(p, ec)) return p;
            }
            if (end == std::string::npos) break;
            beg = end + 1;
        }
    }
    return {};
}

fs::path default_transcode_cache_dir() {
#if defined(__APPLE__)
    if (const char* home = std::getenv("HOME"); home && *home) {
        return fs::path(home) / "Library/Caches/OpenSupcom/transcoded";
    }
#endif
    if (const char* xdg = std::getenv("XDG_CACHE_HOME"); xdg && *xdg) {
        return fs::path(xdg) / "OpenSupcom/transcoded";
    }
    if (const char* home = std::getenv("HOME"); home && *home) {
        return fs::path(home) / ".cache/OpenSupcom/transcoded";
    }
    return fs::temp_directory_path() / "OpenSupcom/transcoded";
}

std::vector<u8> build_xwma_riff(const u8* data, size_t size, const WmaFormatHint& hint) {
    u32 channels = hint.channels ? hint.channels : 2;
    u32 sample_rate = hint.sample_rate ? hint.sample_rate : 44100;
    // Bytes in a packet. A small value if the bank does not say.
    u16 block_align = hint.block_align ? static_cast<u16>(hint.block_align) : u16(8192);
    u16 bits = 16;
    // Only for information.
    u32 samples_per_block = (block_align >= channels * bits / 8)
        ? (block_align / (channels * bits / 8))
        : 1;
    u32 avg_bps = samples_per_block > 0
        ? (sample_rate / std::max(1u, samples_per_block)) * block_align
        : sample_rate * channels * (bits / 8);

    // WAVEFORMATEX with 0x0161 (WMAudio2) and 10 bytes more
    constexpr u16 kFmtTagWmaV2 = 0x0161;
    constexpr u32 kCbSize = 10; // 2 + 4 + 4: wSamplesPerBlock, wEncodeOptions, padding
    u32 fmt_chunk_size = 18 + kCbSize; // 16 base + 2 cbSize field + cbSize bytes

    std::vector<u8> v;
    v.reserve(12 + 8 + fmt_chunk_size + 8 + size);
    v.insert(v.end(), {'R','I','F','F'});
    u32 riff_size = 4 + (8 + fmt_chunk_size) + (8 + static_cast<u32>(size));
    le_u32(v, riff_size);
    v.insert(v.end(), {'W','A','V','E'});

    v.insert(v.end(), {'f','m','t',' '});
    le_u32(v, fmt_chunk_size);
    le_u16(v, kFmtTagWmaV2);
    le_u16(v, static_cast<u16>(channels));
    le_u32(v, sample_rate);
    le_u32(v, avg_bps);
    le_u16(v, block_align);
    le_u16(v, bits);
    le_u16(v, static_cast<u16>(kCbSize));     // cbSize
    le_u16(v, static_cast<u16>(std::min<u32>(samples_per_block, 65535))); // wSamplesPerBlock
    le_u32(v, 0);                             // wEncodeOptions + padding
    le_u32(v, 0);                             // padding to reach cbSize=10 bytes

    v.insert(v.end(), {'d','a','t','a'});
    le_u32(v, static_cast<u32>(size));
    v.insert(v.end(), data, data + size);
    return v;
}

WmaTranscodeResult transcode_wma_to_pcm(const u8* data, size_t size,
                                        const WmaFormatHint& hint,
                                        const fs::path& cache_dir,
                                        const std::string& cache_key) {
    WmaTranscodeResult res;
    if (!data || size == 0) {
        res.error = "empty input";
        return res;
    }

    // The key contains the name a bank gives itself, and as a path that name
    // can lead out of the cache.
    if (cache_key.find_first_of("/\\:") != std::string::npos) {
        res.error = "'" + cache_key + "' is not a file name";
        return res;
    }

    std::error_code ec;
    fs::create_directories(cache_dir, ec);

    fs::path cache_file = cache_dir / (cache_key + ".wav");
    // 1. From the cache.
    if (read_file(cache_file, res.pcm_wav) && res.pcm_wav.size() >= 44 &&
        std::memcmp(res.pcm_wav.data(), "RIFF", 4) == 0) {
        res.ok = true;
        res.from_cache = true;
        return res;
    }
    res.pcm_wav.clear();

    // 2. By ffmpeg.
    auto ffmpeg = find_ffmpeg();
    if (ffmpeg.empty()) {
        res.error = "ffmpeg not found";
        return res;
    }

    // 3. What it reads, with a head if there is none.
    std::vector<u8> in_bytes;
    const u8* in_ptr = data;
    size_t in_size = size;
    std::vector<u8> wrapped;
    if (!is_already_container(data, size)) {
        wrapped = build_xwma_riff(data, size, hint);
        in_ptr = wrapped.data();
        in_size = wrapped.size();
    }

    // 4. Into a file beside the cache.
    fs::path in_tmp = cache_dir / (cache_key + ".in.tmp");
    fs::path out_tmp = cache_dir / (cache_key + ".out.tmp");
    if (!write_file(in_tmp, in_ptr, in_size)) {
        res.error = "failed to write temp input";
        return res;
    }

    // 5. To PCM.
    std::vector<std::string> argv = {
        ffmpeg.string(), "-hide_banner", "-y",
        "-i", in_tmp.string(),
        "-vn",
        "-acodec", "pcm_s16le",
        "-f", "wav",
        out_tmp.string(),
    };
    std::string err;
    int rc = run_process(argv, err);
    fs::remove(in_tmp, ec);

    if (rc != 0) {
        // Not all of it.
        if (err.size() > 400) err.resize(400);
        res.error = "ffmpeg exit " + std::to_string(rc) + ": " + err;
        fs::remove(out_tmp, ec);
        return res;
    }

    // 6. Into the cache, if it is good.
    if (!read_file(out_tmp, res.pcm_wav) || res.pcm_wav.size() < 44 ||
        std::memcmp(res.pcm_wav.data(), "RIFF", 4) != 0) {
        res.error = "ffmpeg output is not a valid RIFF/WAVE";
        fs::remove(out_tmp, ec);
        return res;
    }

    fs::rename(out_tmp, cache_file, ec);
    if (ec) {
        // rename can fail across devices; fall back to copy+remove.
        std::error_code ec2;
        fs::copy_file(out_tmp, cache_file, fs::copy_options::overwrite_existing, ec2);
        fs::remove(out_tmp, ec2);
    }
    res.ok = true;
    return res;
}

} // namespace osc::audio
