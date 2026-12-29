#include "audio/xwb_parser.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <cstring>
#include <fstream>

namespace osc::audio {

// XACT3
static constexpr char XWB_MAGIC[4] = {'W', 'B', 'N', 'D'};
static constexpr u32 XWB_MIN_VERSION = 42;

static constexpr u32 SEG_BANKDATA = 0;
static constexpr u32 SEG_ENTRYMETADATA = 1;
static constexpr u32 SEG_ENTRYWAVEDATA = 4;

static constexpr u32 BANKDATA_FLAGS_COMPACT = 0x00020000;

// Kinds of data
static constexpr u32 CODEC_PCM = 0;
static constexpr u32 CODEC_ADPCM = 2;

static u32 read_u32(const u8* p) {
    return static_cast<u32>(p[0]) |
           (static_cast<u32>(p[1]) << 8) |
           (static_cast<u32>(p[2]) << 16) |
           (static_cast<u32>(p[3]) << 24);
}

/// Several numbers in 32 bits.
static WaveInfo decode_miniwaveformat(u32 fmt) {
    WaveInfo info;
    info.format_tag     = fmt & 0x3;           // bits 0-1
    info.channels       = (fmt >> 2) & 0x7;    // bits 2-4
    info.sample_rate    = (fmt >> 5) & 0x3FFFF; // bits 5-22
    u32 raw_block_align = (fmt >> 23) & 0xFF;  // bits 23-30
    u32 bits_flag       = (fmt >> 31) & 0x1;   // bit 31

    info.bits_per_sample = bits_flag ? 16 : 8;

    // It means something else for each kind
    if (info.format_tag == CODEC_PCM) {
        info.block_align = info.channels * info.bits_per_sample / 8;
    } else if (info.format_tag == CODEC_ADPCM) {
        info.block_align = (raw_block_align + 22) * info.channels;
    } else {
        info.block_align = raw_block_align;
    }

    return info;
}

Result<void> XwbParser::parse(const fs::path& xwb_path) {
    path_ = xwb_path;
    file_size_ = 0;
    entries_.clear();
    bank_name_.clear();

    std::ifstream file(xwb_path, std::ios::binary);
    if (!file) {
        return Error("Failed to open XWB file: " + xwb_path.string());
    }
    file.seekg(0, std::ios::end);
    if (const auto end = file.tellg(); end > 0) file_size_ = static_cast<u64>(end);
    file.seekg(0);

    // The head: 4 bytes "WBND", 4 version, 4 version of the head, 5 * 8 for the segments
    u8 header[52];
    file.read(reinterpret_cast<char*>(header), 52);
    if (!file) {
        return Error("Failed to read XWB header");
    }

    if (std::memcmp(header, XWB_MAGIC, 4) != 0) {
        return Error("Invalid XWB magic");
    }

    u32 version = read_u32(header + 4);
    if (version < XWB_MIN_VERSION) {
        return Error("Unsupported XWB version: " + std::to_string(version));
    }

    // Offset and length of each
    struct Segment { u32 offset, length; };
    Segment segments[5];
    for (int i = 0; i < 5; i++) {
        segments[i].offset = read_u32(header + 12 + i * 8);
        segments[i].length = read_u32(header + 12 + i * 8 + 4);
    }

    // The three segments read here have to lie in the file before a buffer is
    // sized from their lengths.
    for (const u32 used : {SEG_BANKDATA, SEG_ENTRYMETADATA, SEG_ENTRYWAVEDATA}) {
        const auto& seg = segments[used];
        if (!in_file(seg.offset, seg.length))
            return Error("segment " + std::to_string(used) + " (" +
                         std::to_string(seg.length) + " bytes at " +
                         std::to_string(seg.offset) + ") is outside the " +
                         std::to_string(file_size_) + "-byte file");
    }

    // Read BANKDATA segment: 96 bytes, of which the last 8 (the build time)
    // are not used.
    auto& bd_seg = segments[SEG_BANKDATA];
    if (bd_seg.length < 88) {
        return Error("BANKDATA segment too small");
    }

    std::vector<u8> bankdata(bd_seg.length);
    file.seekg(bd_seg.offset);
    file.read(reinterpret_cast<char*>(bankdata.data()), bd_seg.length);
    if (!file) {
        return Error("Failed to read BANKDATA");
    }

    u32 flags = read_u32(bankdata.data());
    u32 entry_count = read_u32(bankdata.data() + 4);
    bool is_compact = (flags & BANKDATA_FLAGS_COMPACT) != 0;

    bank_name_.assign(reinterpret_cast<const char*>(bankdata.data() + 8), 64);
    auto null_pos = bank_name_.find('\0');
    if (null_pos != std::string::npos) bank_name_.resize(null_pos);

    const u32 entry_meta_size = read_u32(bankdata.data() + 72);
    const u32 compact_format = read_u32(bankdata.data() + 84);

    auto& wd_seg = segments[SEG_ENTRYWAVEDATA];

    auto& em_seg = segments[SEG_ENTRYMETADATA];
    if (em_seg.length == 0) {
        spdlog::warn("XWB {}: no entry metadata segment", bank_name_);
        return Result<void>();
    }

    std::vector<u8> entry_meta(em_seg.length);
    file.seekg(em_seg.offset);
    file.read(reinterpret_cast<char*>(entry_meta.data()), em_seg.length);
    if (!file) {
        return Error("Failed to read entry metadata");
    }

    // Compact entries are one packed u32, the others at least 24 bytes.
    const u32 stride = is_compact ? 4 : (entry_meta_size ? entry_meta_size : 24);
    if (!is_compact && stride < 24)
        return Error("entry size " + std::to_string(stride) + " is below 24");
    if (entry_count > em_seg.length / stride)
        return Error(std::to_string(entry_count) + " entries of " +
                     std::to_string(stride) + " bytes do not fit in " +
                     std::to_string(em_seg.length) + " bytes of metadata");
    entries_.resize(entry_count);

    // A wave that does not lie in the file keeps length 0, which plays as
    // silence. The sums are 64-bit: each part comes from the file.
    u32 outside = 0;
    const auto place = [&](WaveInfo& wave, u64 play_offset, u64 play_length) {
        const u64 start = wd_seg.offset + play_offset;
        if (in_file(start, play_length)) {
            wave.data_offset = static_cast<u32>(start);
            wave.data_length = static_cast<u32>(play_length);
        } else {
            outside++;
        }
    };

    if (is_compact) {
        // All entries have the same format
        WaveInfo shared = decode_miniwaveformat(compact_format);
        const u64 alignment = std::max(1u, read_u32(bankdata.data() + 80));

        // Compact entry: bits 0-20 = offset / alignment, bits 21-31 = length
        // deviation. A wave runs to the start of the next one.
        const auto offset_of = [&](u32 i) {
            return (read_u32(entry_meta.data() + size_t{i} * 4) & 0x1FFFFF) * alignment;
        };
        for (u32 i = 0; i < entry_count; i++) {
            entries_[i] = shared;
            const u64 start = offset_of(i);
            const u64 end = i + 1 < entry_count ? offset_of(i + 1) : wd_seg.length;
            place(entries_[i], start, end - start); // end < start: not in the file
        }
    } else {
        for (u32 i = 0; i < entry_count; i++) {
            const u8* p = entry_meta.data() + size_t{i} * stride;
            u32 flags_dur = read_u32(p);
            u32 format = read_u32(p + 4);
            u32 play_offset = read_u32(p + 8);
            u32 play_length = read_u32(p + 12);

            entries_[i] = decode_miniwaveformat(format);
            place(entries_[i], play_offset, play_length);
            entries_[i].duration_samples = flags_dur >> 4;
        }
    }

    if (outside)
        spdlog::warn("XWB '{}': {} of {} waves lie outside the file and are silent",
                     xwb_path.string(), outside, entry_count);

    spdlog::debug("XWB parsed: {} ({} entries, {})",
                  bank_name_, entry_count, is_compact ? "compact" : "non-compact");

    return Result<void>();
}

bool XwbParser::in_file(u64 offset, u64 length) const {
    return offset <= file_size_ && length <= file_size_ - offset;
}

std::vector<u8> XwbParser::read_wave_data(u32 index) const {
    if (index >= entries_.size()) return {};

    const auto& e = entries_[index];
    if (e.data_length == 0) return {};

    std::ifstream file(path_, std::ios::binary);
    if (!file) return {};

    file.seekg(e.data_offset);
    std::vector<u8> data(e.data_length);
    file.read(reinterpret_cast<char*>(data.data()), e.data_length);
    if (!file) return {};

    return data;
}

} // namespace osc::audio
