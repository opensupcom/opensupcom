#pragma once

#include "core/result.hpp"
#include "core/types.hpp"

#include <string>
#include <unordered_map>
#include <vector>

namespace osc::audio {

/// A wave a track can play: an entry of one of the bank's wave banks.
struct CueWave {
    u8 wave_bank = 0; ///< Index into the bank's list of wave bank names
    u16 entry = 0;    ///< Index of the wave in that wave bank
    u8 weight = 0;    ///< How likely it is among the track's waves (all 0: the same)
};

/// One track of a cue. All tracks of a cue sound together.
struct CueTrack {
    /// One wave, or several of which each play takes one.
    std::vector<CueWave> waves;
    /// When it begins after the cue, in ms, and how much later at random.
    u16 delay_ms = 0;
    u16 delay_spread_ms = 0;
    /// Its volume byte, anything between these two, drawn for each play.
    u8 volume_min = 0;
    u8 volume_max = 0;
    /// Curves of this track alone: the attack and the release of a loop.
    std::vector<u32> rpc_codes;
};

/// What the bank says of a cue.
struct CueMapping {
    std::vector<CueTrack> tracks;

    /// Volume byte of the whole sound (sound header +3). See volume_of_byte().
    u8 volume = 0;

    // -- What the bank says beyond the wave --

    /// How many of this cue may sound at once; 0xFF for any number.
    u8 instance_limit = 0xFF;
    /// What happens beyond that: 0 = it is not played, 2 = the oldest goes, 4 = the one with
    /// the lowest priority goes.
    u8 max_instance_behavior = 0;

    /// In the category table of SupCom.xgs.
    u16 category_index = 0xFFFF;

    /// Only for 4.
    u8 priority = 0;

    /// The curves of SupCom.xgs that it goes by, see XgsParser.
    std::vector<u32> rpc_codes;
};

/// The amplitude a volume byte stands for, in a bank and in SupCom.xgs alike: the
/// square of it, and 255 is +6 dB. XACT looks it up in a table (xactengine2_9.dll
/// 0x00403230 for a sound, 0x00403bd0 for a track, 0x00402718 for a category; the
/// same in hundredths of a dB at 0x00401ec0), and this gives every entry of it.
f32 volume_of_byte(u8 volume);

/// Parses XACT .xsb (Xbox Sound Bank) files: what each cue plays and how loud.
class XsbParser {
public:
    Result<void> parse(const fs::path& xsb_path);

    /// Null if there is none.
    const CueMapping* find_cue(const std::string& name) const;

    /// By its number.
    const std::string& wavebank_name(u32 index) const {
        static const std::string empty;
        return index < wavebank_names_.size() ? wavebank_names_[index] : empty;
    }
    u32 wavebank_count() const { return static_cast<u32>(wavebank_names_.size()); }
    u32 cue_count() const { return static_cast<u32>(cue_map_.size()); }

private:
    std::unordered_map<std::string, CueMapping> cue_map_;
    std::vector<std::string> wavebank_names_;
};

} // namespace osc::audio
