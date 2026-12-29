#pragma once

#include "core/result.hpp"
#include "core/types.hpp"

#include <string>
#include <vector>

namespace osc::audio {

/// What the bank says of one wave.
struct WaveInfo {
    u32 format_tag = 0;     ///< 0=PCM, 2=ADPCM
    u32 channels = 1;
    u32 sample_rate = 22050;
    u32 block_align = 0;
    u32 bits_per_sample = 16;
    u32 data_offset = 0;    ///< Absolute file offset of wave data
    u32 data_length = 0;    ///< Byte count of wave data
    u32 duration_samples = 0;
};

/// An XACT3 .xwb file. The waves themselves are read when they are asked for.
class XwbParser {
public:
    /// The head and the list of waves.
    Result<void> parse(const fs::path& xwb_path);

    const std::string& bank_name() const { return bank_name_; }
    u32 entry_count() const { return static_cast<u32>(entries_.size()); }
    const WaveInfo& entry(u32 index) const { return entries_[index]; }

    /// From the file.
    std::vector<u8> read_wave_data(u32 index) const;

private:
    /// Do `length` bytes at `offset` lie in the parsed file?
    bool in_file(u64 offset, u64 length) const;

    fs::path path_;
    u64 file_size_ = 0;
    std::string bank_name_;
    std::vector<WaveInfo> entries_;
};

} // namespace osc::audio
