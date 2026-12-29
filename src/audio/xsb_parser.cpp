#include "audio/xsb_parser.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <cstring>
#include <fstream>
#include <optional>

namespace osc::audio {

static constexpr char XSB_MAGIC[4] = {'S', 'D', 'B', 'K'};
static constexpr u16 XSB_MIN_VERSION = 43;

static u16 read_u16(const u8* p) {
    return static_cast<u16>(p[0]) | (static_cast<u16>(p[1]) << 8);
}
static u32 read_u32(const u8* p) {
    return static_cast<u32>(p[0]) |
           (static_cast<u32>(p[1]) << 8) |
           (static_cast<u32>(p[2]) << 16) |
           (static_cast<u32>(p[3]) << 24);
}

f32 volume_of_byte(u8 volume) {
    const f32 part = static_cast<f32>(volume) / 255.0f;
    return part * part * 1.99526231f; // +6 dB
}

namespace {

/// Reads forward through the file. Past its end there are zeros, and ok says so.
struct Reader {
    const std::vector<u8>& data;
    u64 at = 0;
    bool ok = true;

    u8 byte() {
        if (at < data.size()) return data[at++];
        ok = false;
        return 0;
    }
    u16 word() { const u8 low = byte(); return static_cast<u16>(low | byte() << 8); }
    u32 dword() { const u32 low = word(); return low | static_cast<u32>(word()) << 16; }
};

/// For a sound without tracks, where XACT takes 1: the byte nearest to that.
constexpr u8 kVolumeUnity = 180;

/// The events of a track: a count, and for each its type and time u32 (5 and 24 bits), a random
/// delay u16 and 0xFF. In every shipped bank it is one, and one of the four that play a wave:
///   1, 4: flags u8, wave entry u16, wave bank u8, loop count u8, position and angle u16; 4 with a variation
///   3, 6: flags u8, loop count u8, position and angle u16; 6 with a variation; then the waves
///         to choose from: count u16, how u16, last u32, and for each entry u16, wave bank u8,
///         the range of its weight 2 x u8
/// The variation is pitch s16 from and to, volume u8 from and to, flags u8: with 0x80 the
/// volume is drawn, and with 0 in its low two bits, as shipped, it takes the place of the
/// track's (xactengine2_9.dll 0x0040e698).
void read_events(Reader r, CueTrack& track) {
    if (r.byte() == 0) return;
    const u32 info = r.dword();
    const u32 type = info & 0x1F;
    if (type != 1 && type != 3 && type != 4 && type != 6) return;
    track.delay_ms = static_cast<u16>(info >> 5);
    track.delay_spread_ms = r.word();
    r.word(); // separator, flags
    CueWave wave;
    if (type == 1 || type == 4) {
        wave.entry = r.word();
        wave.wave_bank = r.byte();
    }
    r.byte();
    r.dword();
    if (type == 4 || type == 6) {
        r.dword();
        const u8 from = r.byte(), to = r.byte(), flags = r.byte();
        if ((flags & 0x80) && (flags & 0x03) == 0) {
            track.volume_min = std::min(from, to);
            track.volume_max = std::max(from, to);
        }
    }
    if (type == 1 || type == 4) {
        track.waves = {wave};
    } else {
        const u16 count = r.word();
        r.word();
        r.dword();
        for (u16 i = 0; i < count && r.ok; ++i) {
            wave.entry = r.word();
            wave.wave_bank = r.byte();
            const u8 from = r.byte(), to = r.byte();
            wave.weight = static_cast<u8>(to > from ? to - from : 0);
            track.waves.push_back(wave);
        }
    }
    if (!r.ok) track.waves.clear();
}

} // namespace

Result<void> XsbParser::parse(const fs::path& xsb_path) {
    cue_map_.clear();
    wavebank_names_.clear();

    std::ifstream file(xsb_path, std::ios::binary);
    if (!file) {
        return Error("Failed to open XSB file: " + xsb_path.string());
    }

    file.seekg(0, std::ios::end);
    const auto end = file.tellg();
    if (end < 0) return Error("Failed to size XSB file");
    // Offsets into the file are u32 and are added to below; 64 bits keep an
    // offset near the top of the range from wrapping back under file_size.
    const u64 file_size = static_cast<u64>(end);
    file.seekg(0);

    std::vector<u8> data(file_size);
    file.read(reinterpret_cast<char*>(data.data()),
              static_cast<std::streamsize>(file_size));
    if (!file) {
        return Error("Failed to read XSB file");
    }

    const u8* d = data.data();

    if (file_size < 0x4A + 64) {
        return Error("XSB file too small");
    }
    if (std::memcmp(d, XSB_MAGIC, 4) != 0) {
        return Error("Invalid XSB magic");
    }

    u16 tool_version = read_u16(d + 0x04);
    if (tool_version < XSB_MIN_VERSION) {
        return Error("Unsupported XSB version: " + std::to_string(tool_version));
    }

    u16 simple_cue_count    = read_u16(d + 0x13);
    u16 complex_cue_count   = read_u16(d + 0x15);
    u16 total_cue_count     = read_u16(d + 0x19);
    u8  wavebank_count      = d[0x1B];
    u32 simple_cues_off     = read_u32(d + 0x22);
    u32 complex_cues_off    = read_u32(d + 0x26);
    u32 cue_names_off       = read_u32(d + 0x2A);
    u32 wavebank_names_off  = read_u32(d + 0x3A);

    wavebank_names_.resize(wavebank_count);
    for (u32 i = 0; i < wavebank_count; i++) {
        const u64 off = u64{wavebank_names_off} + i * 64;
        if (off + 64 > file_size) break;
        std::string name(reinterpret_cast<const char*>(d + off), 64);
        auto null_pos = name.find('\0');
        if (null_pos != std::string::npos) name.resize(null_pos);
        wavebank_names_[i] = std::move(name);
    }

    // One after the other, in the order of the cues.
    std::vector<std::string> cue_names(total_cue_count);

    if (cue_names_off != 0xFFFFFFFF && cue_names_off < file_size) {
        u64 pos = cue_names_off;
        for (u16 i = 0; i < total_cue_count && pos < file_size; i++) {
            std::string name;
            while (pos < file_size && d[pos] != 0) {
                name += static_cast<char>(d[pos++]);
            }
            pos++; // skip null terminator
            cue_names[i] = std::move(name);
        }
    }

    // A sound, at an offset from the beginning of the file:
    //   flags u8, category u16, volume u8, pitch s16, priority u8, length u16
    //   flags & 0x01, a complex sound: track count u8
    //   otherwise: wave entry u16, wave bank u8
    //   flags & 0x0E: curve codes: length u16 (itself included), then with 0x02 those of the sound
    //       and with 0x04 those of each track, each a count u8 and u32 offsets into SupCom.xgs
    //   flags & 0x10: effects: length u16 (itself included)
    //   complex: for each track: volume u8, offset of its events u32
    const auto codes = [](Reader& r) {
        std::vector<u32> list(r.byte());
        for (u32& code : list) code = r.dword();
        return list;
    };
    const auto resolve_sound = [&](u64 target) -> std::optional<CueMapping> {
        Reader r{data, target};
        CueMapping m;
        const u8 flags = r.byte();
        const bool complex = (flags & 0x01) != 0;
        m.category_index = r.word();
        m.volume = r.byte();
        r.word();
        m.priority = r.byte();
        r.word();

        std::vector<CueTrack> tracks(complex ? r.byte() : 1);
        if (!complex) {
            CueWave wave;
            wave.entry = r.word();
            wave.wave_bank = r.byte();
            tracks[0].waves = {wave};
            tracks[0].volume_min = tracks[0].volume_max = kVolumeUnity;
        }
        if (flags & 0x0E) {
            const u64 block = r.at;
            const u64 end = block + r.word();
            if (flags & 0x02) m.rpc_codes = codes(r);
            if (flags & 0x04)
                for (CueTrack& track : tracks) track.rpc_codes = codes(r);
            r.at = end;
        }
        if (flags & 0x10) {
            const u64 block = r.at;
            r.at = block + r.word();
        }
        if (complex) {
            for (CueTrack& track : tracks) {
                track.volume_min = track.volume_max = r.byte();
                read_events(Reader{data, r.dword()}, track);
            }
        }
        if (!r.ok) return std::nullopt;

        for (CueTrack& track : tracks) {
            std::erase_if(track.waves, [&](const CueWave& wave) {
                return wave.wave_bank >= wavebank_count;
            });
            if (!track.waves.empty()) m.tracks.push_back(std::move(track));
        }
        if (m.tracks.empty()) return std::nullopt;
        return m;
    };

    // The simple cues, five bytes each: flags u8, offset of the sound u32.
    if (simple_cues_off != 0xFFFFFFFF && simple_cues_off < file_size) {
        for (u16 i = 0; i < simple_cue_count; i++) {
            const u64 off = u64{simple_cues_off} + i * 5u;
            if (off + 5 > file_size) break;

            u8 cue_flags = d[off];
            if (cue_flags & 0x04) {
                u32 snd_off = read_u32(d + off + 1); // absolute file offset
                auto m = resolve_sound(snd_off);
                if (m && i < cue_names.size() && !cue_names[i].empty()) {
                    cue_map_[cue_names[i]] = std::move(*m);
                }
            }
        }
    }

    // The complex cues, 15 bytes each: flags u8, offset of the sound u32, offset of the
    // transition u32, how many at once u8, fade in u16, fade out u16, what happens beyond that
    // u8.
    if (complex_cues_off != 0xFFFFFFFF && complex_cues_off < file_size) {
        for (u16 i = 0; i < complex_cue_count; i++) {
            u16 cue_idx = simple_cue_count + i;
            const u64 off = u64{complex_cues_off} + i * 15u;
            if (off + 5 > file_size) break;

            u8 cue_flags = d[off];
            if (cue_flags & 0x04) {
                // From the beginning of the file.
                u32 snd_off = read_u32(d + off + 1);
                auto m = resolve_sound(snd_off);
                if (m && off + 15 <= file_size) {
                    // The top 3 bits.
                    m->instance_limit = d[off + 9];
                    m->max_instance_behavior = d[off + 14] >> 3;
                }
                if (m && cue_idx < cue_names.size() &&
                    !cue_names[cue_idx].empty()) {
                    cue_map_[cue_names[cue_idx]] = std::move(*m);
                } else if (cue_idx < cue_names.size() &&
                           !cue_names[cue_idx].empty()) {
                    spdlog::debug("XSB: could not resolve cue '{}' (idx {})",
                                  cue_names[cue_idx], cue_idx);
                }
            }
        }
    }

    spdlog::debug("XSB parsed: {} cues mapped (simple={}, complex={}, total={})",
                  cue_map_.size(), simple_cue_count, complex_cue_count, total_cue_count);

    return Result<void>();
}

const CueMapping* XsbParser::find_cue(const std::string& name) const {
    auto it = cue_map_.find(name);
    return (it != cue_map_.end()) ? &it->second : nullptr;
}

} // namespace osc::audio
