#pragma once

#include "core/types.hpp"

#include <filesystem>
#include <string>
#include <vector>

namespace osc::audio {

/// 0 = PCM, 1 = XMA, 2 = MS-ADPCM, 3 = xWMA/WMA.
inline constexpr u32 CODEC_WMA = 3;

/// For the head of the file.
struct WmaFormatHint {
    u32 channels = 2;
    u32 sample_rate = 44100;
    u32 block_align = 0;       ///< WMA packet size (from MINIWAVEFORMAT)
    u32 bits_per_sample = 16;
};

struct WmaTranscodeResult {
    bool ok = false;
    bool from_cache = false;   ///< true if served from the on-disk cache
    std::vector<u8> pcm_wav;   ///< Full RIFF/WAVE PCM (s16le) on success
    std::string error;         ///< Diagnostic on failure
};

/// $OSC_FFMPEG_PATH, the usual places, then $PATH. Empty if there is none.
fs::path find_ffmpeg();

/// ~/Library/Caches/OpenSupcom/transcoded/ on macOS, $XDG_CACHE_HOME/OpenSupcom/transcoded/ or
/// ~/.cache/... on Linux
fs::path default_transcode_cache_dir();

/// Puts bare packets into a RIFF/xWMA file (0x0161), which ffmpeg can read. Here for a test.
std::vector<u8> build_xwma_riff(const u8* data, size_t size, const WmaFormatHint& hint);

/// To PCM by the system's ffmpeg. `data` are bare packets or a whole ASF or RIFF file. The
/// result is kept as cache_dir/<cache_key>.wav and taken from there the next time (from_cache).
/// On failure `ok` is false and `error` says why. Never throws.
WmaTranscodeResult transcode_wma_to_pcm(const u8* data, size_t size,
                                        const WmaFormatHint& hint,
                                        const fs::path& cache_dir,
                                        const std::string& cache_key);

} // namespace osc::audio
