#define NOMINMAX

// For Ogg Vorbis, which our own setup screen uses. It has to come before miniaudio's
// implementation, which is in this file.
#include "stb/stb_vorbis.c"

// stb_vorbis.c leaves these defined, and other headers use the same letters. Undone here,
// because the file itself stays as its authors made it.
#undef L
#undef C
#undef R
#undef EOP
#undef M_PI

#define MINIAUDIO_IMPLEMENTATION
#include <miniaudio.h>

#include "audio/sound_manager.hpp"
#include "audio/xwb_parser.hpp"
#include "audio/xsb_parser.hpp"
#include "audio/xgs_parser.hpp"
#ifdef OSC_ENABLE_WMA_TRANSCODE
#include "audio/wma_transcoder.hpp"
#endif

#include <spdlog/spdlog.h>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <random>
#include <thread>

namespace osc::audio {

// For the choice between several takes of a sound. Nothing of this gets into the simulation.
static std::mt19937& variation_rng() {
    static std::mt19937 rng{std::random_device{}()};
    return rng;
}

/// Anything from `from` to `to`, both included.
static u32 draw(u32 from, u32 to) {
    return std::uniform_int_distribution<u32>(from, to)(variation_rng());
}

/// One of a track's waves, by their weights (all the same when they are all 0).
static const CueWave& pick_wave(const std::vector<CueWave>& waves) {
    u32 total = 0;
    for (const auto& wave : waves) total += wave.weight;
    if (total == 0) return waves[draw(0, static_cast<u32>(waves.size()) - 1)];
    u32 r = draw(0, total - 1);
    for (const auto& wave : waves) {
        if (r < wave.weight) return wave;
        r -= wave.weight;
    }
    return waves.back();
}

static f32 dot(const Vector3& a, const Vector3& b) {
    return a.x * b.x + a.y * b.y + a.z * b.z;
}

static Vector3 cross(const Vector3& a, const Vector3& b) {
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}

/// Of hundredths of a dB: what counts as silence (XACT's floor, -96 dB).
constexpr f32 kSilence = -9600.0f;

struct SoundManager::AudioEngine {
    ma_engine engine;
    bool initialized = false;
};

struct SoundManager::ActiveSound {
    /// One of the waves that sound together; most cues have one.
    struct Wave {
        std::vector<u8> data; // must outlive the decoder
        ma_decoder decoder;
        ma_sound sound;
        bool decoder_initialized = false;
        bool sound_initialized = false;
        f32 volume = 1.0f; ///< its track's, drawn when it was made
        u32 delay_ms = 0;
        std::vector<const RpcCurve*> curves; ///< attack and release

        ~Wave() {
            if (sound_initialized) ma_sound_uninit(&sound);
            if (decoder_initialized) ma_decoder_uninit(&decoder);
        }
    };
    std::vector<std::unique_ptr<Wave>> waves;

    bool looping = false;
    bool spatial = false;      ///< has a place in the world; false = 2D (music/UI)
    std::string bank;          ///< Bank it came from; picks its mixer category
    std::string cue;           ///< Cue name; instance limits are per (bank, cue)

    /// False for one that is only prepared; gc() must not take it away then.
    bool started = false;
    /// Its category is paused. It goes on where it stopped.
    bool suspended = false;

    Vector3 position{};
    f32 distance = 0.0f; ///< to the listener
    f32 angle = 0.0f;    ///< at the listener, from straight down, in degrees
    f32 age_ms = 0.0f;
    f32 released_ms = -1.0f; ///< since release(); less than 0: it was not
    bool ducks = false;      ///< see duck_while()

    /// Its volume curves from the .xgs: Distance, Angle, Duck.
    std::vector<const RpcCurve*> curves;

    /// Not heard beyond this distance of the camera (LodCutoff). -1 for no limit.
    f32 cutoff_value = -1.0f;

    /// For the number of voices in it.
    u16 category_index = 0xFFFF;
    f32 volume = 1.0f;     ///< the bank's, for the whole cue
    f32 mixer_gain = 1.0f; ///< effective_gain(), renewed when a slider moves

    /// Only for REPLACE_LOWEST_PRIORITY.
    u8 priority = 0;
};

/// A WAV file around the raw data, for miniaudio.
static std::vector<u8> build_wav(const WaveInfo& info, const std::vector<u8>& raw) {
    // format_tag 0 is PCM and 2 is ADPCM.

    bool is_adpcm = (info.format_tag == 2);
    u16 wav_format_tag = is_adpcm ? 0x0002 : 0x0001;

    u32 channels = info.channels ? info.channels : 1;
    u32 sample_rate = info.sample_rate;
    u16 bits_per_sample = is_adpcm ? 4 : static_cast<u16>(info.bits_per_sample);
    u16 block_align = static_cast<u16>(info.block_align);
    u32 avg_bytes_per_sec;
    if (is_adpcm && block_align > 7 * channels) {
        u32 samples_per_block = (block_align - 7 * channels) * 2 / channels + 2;
        avg_bytes_per_sec = samples_per_block > 0
            ? (sample_rate / samples_per_block) * block_align
            : sample_rate;
    } else {
        avg_bytes_per_sec = sample_rate * channels * (info.bits_per_sample / 8);
    }

    // The seven pairs of MS-ADPCM.
    static const i16 adpcm_coeffs[7][2] = {
        {256, 0}, {512, -256}, {0, 0}, {192, 64},
        {240, 0}, {460, -208}, {392, -232}
    };

    u16 adpcm_samples_per_block = 0;
    if (is_adpcm && block_align > 0) {
        adpcm_samples_per_block = static_cast<u16>(
            (block_align - 7 * channels) * 2 / channels + 2);
    }

    u32 fmt_extra_size = is_adpcm ? (2 + 2 + 7 * 4) : 0; // cbSize data
    u32 fmt_chunk_size = 16 + (is_adpcm ? (2 + fmt_extra_size) : 0);
    u32 data_chunk_size = static_cast<u32>(raw.size());
    u32 riff_size = 4 + (8 + fmt_chunk_size) + (8 + data_chunk_size);

    std::vector<u8> wav;
    wav.reserve(12 + 8 + fmt_chunk_size + 8 + data_chunk_size);

    auto write_u16 = [&](u16 v) {
        wav.push_back(static_cast<u8>(v));
        wav.push_back(static_cast<u8>(v >> 8));
    };
    auto write_u32 = [&](u32 v) {
        wav.push_back(static_cast<u8>(v));
        wav.push_back(static_cast<u8>(v >> 8));
        wav.push_back(static_cast<u8>(v >> 16));
        wav.push_back(static_cast<u8>(v >> 24));
    };
    auto write_tag = [&](const char* tag) {
        wav.insert(wav.end(), tag, tag + 4);
    };
    auto write_i16 = [&](i16 v) {
        write_u16(static_cast<u16>(v));
    };

    write_tag("RIFF");
    write_u32(riff_size);
    write_tag("WAVE");

    write_tag("fmt ");
    write_u32(fmt_chunk_size);
    write_u16(wav_format_tag);
    write_u16(static_cast<u16>(channels));
    write_u32(sample_rate);
    write_u32(avg_bytes_per_sec);
    write_u16(block_align);
    write_u16(bits_per_sample);

    if (is_adpcm) {
        write_u16(static_cast<u16>(fmt_extra_size)); // cbSize
        write_u16(adpcm_samples_per_block);
        write_u16(7); // num coefficients
        for (int i = 0; i < 7; i++) {
            write_i16(adpcm_coeffs[i][0]);
            write_i16(adpcm_coeffs[i][1]);
        }
    }

    write_tag("data");
    write_u32(data_chunk_size);
    wav.insert(wav.end(), raw.begin(), raw.end());

    return wav;
}

SoundManager::SoundManager(const fs::path& sounds_dir, bool headless, Output output)
    : sounds_dir_(sounds_dir)
#ifdef OSC_ENABLE_WMA_TRANSCODE
    , transcode_cache_dir_(default_transcode_cache_dir())
#endif
    , output_(output)
    , engine_(std::make_unique<AudioEngine>())
{
    // Then nothing below does anything.
    if (headless) {
        headless_ = true;
        spdlog::info("Audio headless (no listener) — sound work skipped");
        return;
    }

    if (!fs::exists(sounds_dir_)) {
        spdlog::warn("Sound directory not found: {} — running headless",
                     sounds_dir_.string());
        headless_ = true;
        return;
    }

    ma_engine_config cfg = ma_engine_config_init();
    cfg.listenerCount = 1;
    if (output_ == Output::Memory) {
        cfg.noDevice = MA_TRUE;
        cfg.channels = 2;
        cfg.sampleRate = kMixRate;
    }

    ma_result result = ma_engine_init(&cfg, &engine_->engine);
    if (result != MA_SUCCESS) {
        spdlog::warn("Failed to initialize audio engine (error {}) — running headless",
                     static_cast<int>(result));
        headless_ = true;
        return;
    }
    engine_->initialized = true;
    spdlog::info("Audio engine initialized");

    // The file with the curves and limits, beside the banks. Without it there are none.
    ensure_xgs();
    if (output_ == Output::Memory) return;

    // OSC_MUTE_AUDIO=1 does everything and is not heard. For the tests, which must run all of
    // this code.
    if (const char* m = std::getenv("OSC_MUTE_AUDIO"); m && *m && *m != '0') {
        ma_engine_set_volume(&engine_->engine, 0.0f);
        master_volume_ = 0.0f;
        spdlog::info("Audio MUTED (OSC_MUTE_AUDIO)");
    }
}

std::vector<f32> SoundManager::mix(u32 frames) {
    std::vector<f32> out(size_t{frames} * 2);
    if (!headless_ && output_ == Output::Memory)
        ma_engine_read_pcm_frames(&engine_->engine, out.data(), frames, nullptr);
    return out;
}

void SoundManager::set_muted(bool muted) {
    if (headless_ || !engine_->initialized || output_ == Output::Memory) return;
    master_volume_ = muted ? 0.0f : 1.0f;
    ma_engine_set_volume(&engine_->engine, master_volume_);
    spdlog::info("Audio {}", muted ? "MUTED (self-test run)" : "unmuted");
}

SoundManager::~SoundManager() {
    // The volume goes down in steps while the device still runs, or the end would be a click.
    // Nothing here may log: spdlog may be gone already.
    if (!headless_ && output_ == Output::Device && engine_ && engine_->initialized) {
        const float start = master_volume_;
        if (start > 0.0f) {
            constexpr int kFadeSteps = 32;
            constexpr auto kStep = std::chrono::milliseconds(1); // 32 ms total
            for (int i = kFadeSteps - 1; i >= 0; --i) {
                ma_engine_set_volume(
                    &engine_->engine,
                    start * (static_cast<float>(i) / kFadeSteps));
                std::this_thread::sleep_for(kStep);
            }
            // So that the last of it gets to the device.
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
    }

    active_sounds_.clear(); // before the engine they play in

    if (engine_ && engine_->initialized) {
        ma_engine_uninit(&engine_->engine);
    }
}

/// In any case: the game's files are written for Windows, and their names do not agree.
static fs::path resolve_ci(const fs::path& parent, const std::string& name) {
    std::error_code ec;
    auto direct = parent / name;
    if (fs::exists(direct, ec)) return direct;
    if (!fs::is_directory(parent, ec)) return {};

    std::string want = name;
    std::transform(want.begin(), want.end(), want.begin(),
                   [](unsigned char c) { return std::tolower(c); });
    for (const auto& entry : fs::directory_iterator(parent, ec)) {
        std::string have = entry.path().filename().string();
        std::transform(have.begin(), have.end(), have.begin(),
                       [](unsigned char c) { return std::tolower(c); });
        if (have == want) return entry.path();
    }
    return {};
}

fs::path SoundManager::find_bank_file(const std::string& bank_name,
                                      const char* ext) const {
    // It comes from a script: a name, not a way out of the sounds folder.
    if (bank_name.find_first_of("/\\:") != std::string::npos) {
        spdlog::warn("Sound bank '{}' is refused: that is not a name", bank_name);
        return {};
    }
    const std::string filename = bank_name + ext;

    if (auto p = resolve_ci(sounds_dir_, filename); !p.empty()) return p;

    // The folder of the language, see set_language().
    auto voice = resolve_ci(sounds_dir_, "voice");
    if (voice.empty()) return {};
    auto lang = resolve_ci(voice, language_);
    if (lang.empty()) return {};
    return resolve_ci(lang, filename);
}

SoundManager::BankPair* SoundManager::ensure_bank(const std::string& bank_name) {
    auto it = banks_.find(bank_name);
    if (it != banks_.end()) {
        return it->second.get(); // may be nullptr (cached miss)
    }

    auto xwb_path = find_bank_file(bank_name, ".xwb");
    auto xsb_path = find_bank_file(bank_name, ".xsb");

    // No file has this name.
    if (xwb_path.empty() && xsb_path.empty()) {
        spdlog::debug("Audio bank not found: {} (searched {} and {}/voice/{})",
                      bank_name, sounds_dir_.string(), sounds_dir_.string(),
                      language_);
        banks_[bank_name] = nullptr;
        return nullptr;
    }

    auto pair = std::make_unique<BankPair>();
    pair->xwb = std::make_unique<XwbParser>();
    pair->xsb = std::make_unique<XsbParser>();

    // One of the two may be missing, because a cue names its wave bank by name, and that can
    // have another name than the sound bank.
    if (!xwb_path.empty()) {
        auto xwb_result = pair->xwb->parse(xwb_path);
        if (!xwb_result) {
            spdlog::warn("Failed to parse wave bank {}: {}",
                         bank_name, xwb_result.error().message);
        }
    }
    if (!xsb_path.empty()) {
        auto xsb_result = pair->xsb->parse(xsb_path);
        if (!xsb_result) {
            spdlog::warn("Failed to parse sound bank {}: {}",
                         bank_name, xsb_result.error().message);
        }
    }

    spdlog::info("Loaded audio bank: {} ({} waves, {} cues)",
                 bank_name, pair->xwb->entry_count(), pair->xsb->cue_count());

    auto* ptr = pair.get();
    banks_[bank_name] = std::move(pair);
    return ptr;
}

void SoundManager::set_language(const std::string& language) {
    if (language.empty() || language == language_) return;
    language_ = language;
    // The names may stand for other files now, also those that were not found before.
    banks_.clear();
    spdlog::info("Audio language set to '{}' (voice banks from {}/voice/{})",
                 language_, sounds_dir_.string(), language_);
}

bool SoundManager::has_localized_vo(const std::string& language) const {
    if (language.empty()) return false;
    auto voice = resolve_ci(sounds_dir_, "voice");
    if (voice.empty()) return false;
    auto dir = resolve_ci(voice, language);
    if (dir.empty()) return false;

    // A folder without a bank is no language.
    std::error_code ec;
    for (const auto& entry : fs::directory_iterator(dir, ec)) {
        std::string ext = entry.path().extension().string();
        std::transform(ext.begin(), ext.end(), ext.begin(),
                       [](unsigned char c) { return std::tolower(c); });
        if (ext == ".xsb" || ext == ".xwb") return true;
    }
    return false;
}

bool SoundManager::cue_resolves(const std::string& bank,
                                const std::string& cue) {
    auto* bp = ensure_bank(bank);
    if (!bp) return false;
    const auto* mapping = bp->xsb->find_cue(cue);
    if (!mapping) return false;

    // A cue may name a wave that is not there.
    const CueWave& wave = mapping->tracks.front().waves.front();
    const auto& wb_name = bp->xsb->wavebank_name(wave.wave_bank);
    XwbParser* xwb = bp->xwb.get();
    if (wb_name != bp->xwb->bank_name()) {
        auto* alt = ensure_bank(wb_name);
        if (!alt) return false;
        xwb = alt->xwb.get();
    }
    return wave.entry < xwb->entry_count();
}

std::vector<u8> SoundManager::wrap_as_wav(const WaveInfo& info,
                                           const std::vector<u8>& raw_data) {
    return build_wav(info, raw_data);
}

std::vector<u8> SoundManager::resolve_wav_audio(const std::string& bank, u32 track,
                                                const WaveInfo& info,
                                                const std::vector<u8>& raw) {
    // miniaudio cannot decode this kind. No shipped bank has it. 3 is CODEC_WMA of
    // wma_transcoder.hpp.
    constexpr u32 kXactCodecWma = 3;
    if (info.format_tag != kXactCodecWma) {
        return build_wav(info, raw);
    }

#ifdef OSC_ENABLE_WMA_TRANSCODE
    // By ffmpeg, once for each wave.
    const std::string key = bank + "_" + std::to_string(track) + "_" +
                            std::to_string(raw.size());
    WmaFormatHint hint{};
    hint.channels = info.channels ? info.channels : 2;
    hint.sample_rate = info.sample_rate ? info.sample_rate : 44100;
    hint.block_align = info.block_align;
    hint.bits_per_sample = info.bits_per_sample ? info.bits_per_sample : 16;

    auto r = transcode_wma_to_pcm(raw.data(), raw.size(), hint,
                                  transcode_cache_dir_, key);
    if (r.ok) {
        spdlog::debug("Transcoded WMA {}/{} ({} bytes){}", bank, track,
                      raw.size(), r.from_cache ? " [cached]" : "");
        return std::move(r.pcm_wav);
    }

    // Once for each.
    if (wma_warned_.insert(key).second) {
        spdlog::debug("WMA transcode failed for {}/{} ({} bytes): {} — silent",
                      bank, track, raw.size(), r.error);
    }
    return {};
#else
    // Not built in. Once for each wave, and it stays silent.
    const std::string key = bank + "_" + std::to_string(track) + "_" +
                            std::to_string(raw.size());
    if (wma_warned_.insert(key).second) {
        spdlog::warn("WMA wave {}/{} ({} bytes) needs the xWMA transcoder "
                     "(build with -DOSC_ENABLE_WMA_TRANSCODE=ON) — silent",
                     bank, track, raw.size());
    }
    return {};
#endif
}

SoundHandle SoundManager::play(const std::string& bank, const std::string& cue,
                                const Vector3* pos, bool prepare_only,
                                const char* cutoff_var_name) {
    return play_internal(bank, cue, pos, false, prepare_only,
                         cutoff_var_name);
}

SoundHandle SoundManager::play_loop(const std::string& bank, const std::string& cue,
                                     const Vector3* pos, bool prepare_only,
                                     const char* cutoff_var_name) {
    return play_internal(bank, cue, pos, true, prepare_only,
                         cutoff_var_name);
}

SoundHandle SoundManager::play_internal(const std::string& bank, const std::string& cue,
                                         const Vector3* pos, bool looping,
                                         bool prepare_only,
                                         const char* cutoff_var_name) {
    if (headless_) return INVALID_SOUND;

    // For --unitsound-test.
    plays_attempted_++;

    auto* bp = ensure_bank(bank);
    if (!bp) { plays_rejected_++; return INVALID_SOUND; }

    const auto* mapping = bp->xsb->find_cue(cue);
    if (!mapping) {
        plays_rejected_++;
        spdlog::debug("Cue not found: {}/{}", bank, cue);
        return INVALID_SOUND;
    }

    ensure_xgs();

    // What has a place is not begun with the camera beyond the cutoff its blueprint names (exe
    // 0x008b1950).
    f32 cutoff = -1.0f;
    if (pos && cutoff_var_name && *cutoff_var_name)
        if (const auto* var = xgs_->variable_by_name(cutoff_var_name)) cutoff = var->initial;
    if (cutoff > -1.0f && camera_distance_ > cutoff) return INVALID_SOUND;

    // The limits of the bank, before anything is decoded. As in retail the sound is not played
    // then.
    if (!check_voice_budgets(bank, cue, *mapping)) return INVALID_SOUND;

    auto active = std::make_unique<ActiveSound>();
    active->looping = looping;
    active->spatial = pos != nullptr;
    active->bank = bank;
    active->cue = cue;
    active->category_index = mapping->category_index;
    active->priority = mapping->priority;
    active->cutoff_value = cutoff;
    active->volume = volume_of_byte(mapping->volume);
    active->mixer_gain = effective_gain(bank, mapping->category_index);
    active->curves = volume_curves(mapping->rpc_codes);
    if (pos) active->position = *pos;

    for (const CueTrack& track : mapping->tracks) add_wave(*active, *bp, track);
    if (active->waves.empty()) return INVALID_SOUND;

    // Before it starts, so that a cue fired while the master is at zero is
    // silent from its first sample rather than clicking.
    if (pos) place(*active);
    update_gain(*active);

    // Not if it is only to be prepared, or while its category is paused; then it starts with
    // the others.
    active->started = !prepare_only;
    active->suspended = active->started &&
                        suppressed(categories_of(bank, mapping->category_index));
    if (active->started && !active->suspended) begin(*active);

    auto handle = next_handle_++;
    active_sounds_[handle] = std::move(active);
    plays_accepted_++;
    return handle;
}

bool SoundManager::add_wave(ActiveSound& voice, BankPair& bank, const CueTrack& track) {
    // A loop has to stay the same wave, or the music would change each time it begins again.
    const CueWave& which = voice.looping ? track.waves.front() : pick_wave(track.waves);

    const auto& wb_name = bank.xsb->wavebank_name(which.wave_bank);
    XwbParser* xwb = bank.xwb.get();
    if (wb_name != xwb->bank_name()) {
        auto* other = ensure_bank(wb_name);
        if (!other) return false;
        xwb = other->xwb.get();
    }
    if (which.entry >= xwb->entry_count()) {
        spdlog::debug("Wave {} out of range for bank {} ({} entries)", which.entry,
                      wb_name, xwb->entry_count());
        return false;
    }
    const auto raw = xwb->read_wave_data(which.entry);
    if (raw.empty()) {
        spdlog::debug("Empty wave data for {} of {}", which.entry, wb_name);
        return false;
    }

    // PCM and ADPCM as they are, WMA by ffmpeg.
    auto wave = std::make_unique<ActiveSound::Wave>();
    wave->data = resolve_wav_audio(wb_name, which.entry, xwb->entry(which.entry), raw);
    if (wave->data.empty()) return false;
    wave->volume = volume_of_byte(static_cast<u8>(draw(track.volume_min, track.volume_max)));
    wave->delay_ms = track.delay_ms + draw(0, track.delay_spread_ms);
    wave->curves = volume_curves(track.rpc_codes);

    const ma_decoder_config config = ma_decoder_config_init(ma_format_f32, 0, 0);
    ma_result r = ma_decoder_init_memory(wave->data.data(), wave->data.size(), &config,
                                         &wave->decoder);
    wave->decoder_initialized = r == MA_SUCCESS;
    if (wave->decoder_initialized) {
        // What has no place in the world is not placed, or it would be in the corner of the map
        // for miniaudio.
        r = ma_sound_init_from_data_source(&engine_->engine, &wave->decoder,
                                           voice.spatial ? 0 : MA_SOUND_FLAG_NO_SPATIALIZATION,
                                           nullptr, &wave->sound);
        wave->sound_initialized = r == MA_SUCCESS;
    }
    if (!wave->sound_initialized) {
        spdlog::debug("Failed to play {}/{} (error {})", voice.bank, voice.cue,
                      static_cast<int>(r));
        return false;
    }
    if (voice.spatial) {
        // Only left and right is miniaudio's; how loud it is where, the curves
        // say. So its own distance model gets a range that no place reaches.
        ma_sound_set_positioning(&wave->sound, ma_positioning_relative);
        ma_sound_set_attenuation_model(&wave->sound, ma_attenuation_model_linear);
        ma_sound_set_min_distance(&wave->sound, 0.0f);
        ma_sound_set_max_distance(&wave->sound, 1e9f);
        ma_sound_set_doppler_factor(&wave->sound, 0.0f);
    }
    if (voice.looping) ma_sound_set_looping(&wave->sound, MA_TRUE);
    voice.waves.push_back(std::move(wave));
    return true;
}

void SoundManager::begin(ActiveSound& voice) {
    const ma_uint64 now = ma_engine_get_time_in_pcm_frames(&engine_->engine);
    const ma_uint64 rate = ma_engine_get_sample_rate(&engine_->engine);
    for (auto& wave : voice.waves) {
        if (wave->delay_ms)
            ma_sound_set_start_time_in_pcm_frames(&wave->sound,
                                                  now + wave->delay_ms * rate / 1000);
        ma_sound_start(&wave->sound);
    }
}

SoundManager::Voices::iterator SoundManager::let_go(Voices::iterator voice) {
    if (voice->second->ducks) end_duck();
    return active_sounds_.erase(voice);
}

void SoundManager::stop(SoundHandle handle) {
    if (const auto it = active_sounds_.find(handle); it != active_sounds_.end()) let_go(it);
}

void SoundManager::release(SoundHandle handle) {
    const auto it = active_sounds_.find(handle);
    if (it == active_sounds_.end()) return;
    ActiveSound& voice = *it->second;
    const bool fades = std::any_of(voice.waves.begin(), voice.waves.end(), [&](const auto& w) {
        return std::any_of(w->curves.begin(), w->curves.end(),
                           [&](const RpcCurve* c) { return c->variable == variable_.release; });
    });
    if (!fades || !voice.started || voice.suspended) let_go(it);
    else if (voice.released_ms < 0.0f) voice.released_ms = 0.0f;
}

bool SoundManager::ended(const ActiveSound& voice) {
    return !voice.looping &&
           std::all_of(voice.waves.begin(), voice.waves.end(),
                       [](const auto& wave) { return ma_sound_at_end(&wave->sound); });
}

bool SoundManager::is_playing(SoundHandle handle) const {
    const auto it = active_sounds_.find(handle);
    return it != active_sounds_.end() && it->second->started && !it->second->suspended &&
           !ended(*it->second);
}

void SoundManager::set_listener_position(const Vector3& pos, f32 camera_distance,
                                         const Vector3& right, const Vector3& forward) {
    listener_pos_ = pos;
    listener_pos_.y -= 4.0f; // retail's own (exe 0x004e03c4)
    listener_right_ = right;
    listener_forward_ = forward;
    if (camera_distance > 1.0f) camera_distance_ = camera_distance;
    if (variable_.camera_distance < globals_.size())
        globals_[variable_.camera_distance] = camera_distance_;
    update_voice_gains();
}

void SoundManager::set_sound_position(SoundHandle handle, const Vector3& pos) {
    const auto it = active_sounds_.find(handle);
    if (it == active_sounds_.end() || !it->second->spatial) return;
    it->second->position = pos;
    place(*it->second);
    update_gain(*it->second);
}

void SoundManager::hear(const SoundOrders& orders) {
    for (const auto& order : orders.list) {
        if (const auto* once = std::get_if<SoundOrders::Once>(&order)) {
            const auto& [bank, cue, cutoff] = once->sound;
            play(bank, cue, &once->at, false, cutoff.empty() ? nullptr : cutoff.c_str());
        } else if (const auto* over = std::get_if<SoundOrders::LoopEnds>(&order)) {
            if (const auto loop = loop_of_entity_.extract(over->entity)) release(loop.mapped());
        } else {
            follow_loops(std::get<SoundOrders::Loops>(order).all);
        }
    }
}

void SoundManager::follow_loops(const std::vector<SoundOrders::Loop>& all) {
    std::map<u32, SoundHandle> going_on;
    for (const auto& loop : all) {
        SoundHandle playing = INVALID_SOUND;
        if (const auto known = loop_of_entity_.extract(loop.entity)) playing = known.mapped();
        if (playing != INVALID_SOUND && (!loop.in_sight || !is_active(playing))) {
            release(playing);
            continue; // it begins again with the next beat at the earliest
        }
        if (playing != INVALID_SOUND) {
            set_sound_position(playing, loop.at);
        } else if (loop.in_sight && camera_distance_ <= 200.0f &&
                   (!shows_ || shows_(loop.at, loop.radius))) {
            const auto& [bank, cue, cutoff] = *loop.sound;
            playing = play_loop(bank, cue, &loop.at, false,
                                cutoff.empty() ? nullptr : cutoff.c_str());
        }
        if (playing != INVALID_SOUND) going_on[loop.entity] = playing;
    }
    for (const auto& [entity, playing] : loop_of_entity_) release(playing); // the entity is gone
    loop_of_entity_ = std::move(going_on);
}

void SoundManager::frame(f32 dt) {
    if (headless_ || !engine_->initialized) return;
    if (duck_goes_ != Duck::Still) {
        const auto* length = xgs_ ? xgs_->variable_by_name("DuckLength") : nullptr;
        const f32 whole = length ? length->initial : 0.0f;
        duck_time_ = std::min(duck_time_ + dt, whole);
        const f32 part = whole > 0.0f ? duck_time_ / whole : 1.0f;
        duck_ = duck_goes_ == Duck::Down ? part : 1.0f - part;
        if (duck_time_ >= whole) duck_goes_ = Duck::Still;
    }
    for (auto& [handle, voice] : active_sounds_) {
        if (!voice->started || voice->suspended) continue;
        voice->age_ms += dt * 1000.0f;
        if (voice->released_ms >= 0.0f) voice->released_ms += dt * 1000.0f;
    }
    gc();
    update_voice_gains();
}

void SoundManager::duck_while(SoundHandle handle) {
    const auto it = active_sounds_.find(handle);
    if (it == active_sounds_.end() || it->second->ducks) return;
    it->second->ducks = true;
    if (++ducking_ > 1) return;
    duck_goes_ = Duck::Down;
    duck_time_ = 0.0f;
}

void SoundManager::end_duck() {
    if (ducking_ == 0 || --ducking_ > 0) return;
    duck_goes_ = Duck::Up;
    duck_time_ = 0.0f;
}

void SoundManager::ensure_xgs() {
    if (xgs_) return;
    auto xgs = std::make_unique<XgsParser>();
    auto path = sounds_dir_ / "SupCom.xgs";
    std::error_code ec;
    if (!fs::exists(path, ec)) {
        // No such file.
        spdlog::debug("No {} next to the banks — audio policy (distance "
                      "curves, instance limits, voice budgets) disabled",
                      path.string());
        xgs_ = std::move(xgs);
        return;
    }
    auto r = xgs->parse(path);
    if (!r) {
        spdlog::warn("Failed to parse {}: {}", path.string(),
                     r.error().message);
        xgs_ = std::move(xgs);
        return;
    }
    spdlog::debug("Audio policy from {} ({} categories, {} variables, {} RPCs)",
                  path.string(), xgs->categories().size(),
                  xgs->variables().size(), xgs->rpcs().size());
    xgs_ = std::move(xgs);
    variable_ = {xgs_->variable_index("Distance"), xgs_->variable_index("Angle"),
                 xgs_->variable_index("AttackTime"), xgs_->variable_index("ReleaseTime"),
                 xgs_->variable_index("Duck"), xgs_->variable_index("CameraDistance")};
    for (const auto& variable : xgs_->variables()) globals_.push_back(variable.initial);
}

f32 SoundManager::rpc_db_to_amplitude(f32 hundredths_db) {
    // Hundredths of a dB: 10^(value / 2000).
    return std::pow(10.0f, hundredths_db / 2000.0f);
}

bool SoundManager::check_voice_budgets(const std::string& bank,
                                       const std::string& cue,
                                       const CueMapping& mapping) {
    if (!xgs_) return true;

    // One that plays.
    const auto live = [&](const ActiveSound& s) { return s.started && !s.suspended; };

    // -- 1. How often this cue may sound at once --
    if (mapping.instance_limit != 0xFF) {
        size_t same_cue = 0;
        for (const auto& [h, s] : active_sounds_) {
            if (s->bank == bank && s->cue == cue && live(*s)) same_cue++;
        }
        if (same_cue >= mapping.instance_limit) {
            if (mapping.max_instance_behavior == 2 ||
                mapping.max_instance_behavior == 4) {
                // One of them makes room.
                SoundHandle victim = INVALID_SOUND;
                u8 lowest_prio = 0xFF;
                for (const auto& [h, s] : active_sounds_) {
                    if (s->bank != bank || s->cue != cue || !live(*s)) continue;
                    if (mapping.max_instance_behavior == 2) { victim = h; break; }
                    if (s->priority < lowest_prio) {
                        lowest_prio = s->priority;
                        victim = h;
                    }
                }
                if (victim != INVALID_SOUND) stop(victim);
                spdlog::debug("Voice budget {}/{}: instance limit {} hit — "
                              "evicting old voice",
                              bank, cue, mapping.instance_limit);
            } else {
                // Most cues are not played then.
                spdlog::debug("Voice budget {}/{}: instance limit {} hit — "
                              "play dropped (retail INSTANCELIMITFAILTOPLAY)",
                              bank, cue, mapping.instance_limit);
                return false;
            }
        }
    }

    // -- 2. How many voices its category may have --
    const auto* cat = xgs_->category(mapping.category_index);
    if (cat && cat->instance_limit != 0xFF) {
        size_t in_category = 0;
        for (const auto& [h, s] : active_sounds_) {
            if (s->category_index == mapping.category_index && live(*s))
                in_category++;
        }
        if (in_category >= cat->instance_limit) {
            if (cat->max_instance_behavior == 2 ||
                cat->max_instance_behavior == 4) {
                SoundHandle victim = INVALID_SOUND;
                u8 lowest_prio = 0xFF;
                for (const auto& [h, s] : active_sounds_) {
                    if (s->category_index != mapping.category_index ||
                        !live(*s)) continue;
                    if (cat->max_instance_behavior == 2) { victim = h; break; }
                    if (s->priority < lowest_prio) {
                        lowest_prio = s->priority;
                        victim = h;
                    }
                }
                if (victim != INVALID_SOUND) stop(victim);
                spdlog::debug("Voice budget category '{}' ({}): limit {} hit — "
                              "evicting old voice", cat->name,
                              mapping.category_index, cat->instance_limit);
            } else {
                spdlog::debug("Voice budget category '{}' ({}): limit {} hit — "
                              "play dropped", cat->name,
                              mapping.category_index, cat->instance_limit);
                return false;
            }
        }
    }
    return true;
}

void SoundManager::place(ActiveSound& voice) {
    const Vector3 way{voice.position.x - listener_pos_.x, voice.position.y - listener_pos_.y,
                      voice.position.z - listener_pos_.z};
    voice.distance = std::sqrt(dot(way, way));
    // 90 degrees and the pitch of the way there (exe 0x008b23ee): 0 is straight
    // down. This is what makes a fight at the other end of the map quiet while
    // the camera is near the ground: it is at the horizon then.
    const f32 down = voice.distance > 0.0f ? -way.y / voice.distance : 1.0f;
    voice.angle = std::acos(std::clamp(down, -1.0f, 1.0f)) * 57.29578f;

    const Vector3 up = cross(listener_right_, listener_forward_);
    for (auto& wave : voice.waves)
        ma_sound_set_position(&wave->sound, dot(way, listener_right_), dot(way, up),
                              -dot(way, listener_forward_));
}

std::vector<const RpcCurve*> SoundManager::volume_curves(const std::vector<u32>& codes) const {
    std::vector<const RpcCurve*> out;
    for (const u32 code : codes)
        if (const auto* curve = xgs_ ? xgs_->rpc_by_code(code) : nullptr;
            curve && curve->parameter == 0)
            out.push_back(curve);
    return out;
}

f32 SoundManager::curve_volume(const ActiveSound& voice,
                               const std::vector<const RpcCurve*>& curves) const {
    f32 sum = 0.0f;
    for (const RpcCurve* curve : curves) {
        const u16 v = curve->variable;
        const f32 x = v == variable_.distance  ? voice.distance
                      : v == variable_.angle   ? voice.angle
                      : v == variable_.duck    ? duck_
                      : v == variable_.attack  ? voice.age_ms
                      : v == variable_.release ? std::max(voice.released_ms, 0.0f)
                      : v < globals_.size()    ? globals_[v]
                                               : 0.0f;
        sum += XgsParser::evaluate(*curve, x);
    }
    return sum;
}

void SoundManager::update_gain(ActiveSound& voice) {
    // Everything multiplies: the sound's volume and its curves, the categories it
    // is in, up to the last, and the track's volume and curves (xactengine2_9.dll
    // 0x00418115, 0x00409172, 0x0041b706).
    const f32 of_all = curve_volume(voice, voice.curves);
    for (auto& wave : voice.waves)
        ma_sound_set_volume(&wave->sound,
                            voice.volume * voice.mixer_gain * wave->volume *
                                rpc_db_to_amplitude(of_all + curve_volume(voice, wave->curves)));
}

void SoundManager::update_voice_gains() {
    if (headless_ || !engine_->initialized) return;
    for (auto it = active_sounds_.begin(); it != active_sounds_.end();) {
        ActiveSound& voice = *it->second;
        if (voice.looping && voice.cutoff_value > -1.0f &&
            camera_distance_ > voice.cutoff_value) {
            spdlog::debug("Cutoff cull: {}/{} beyond cutoff {} (camera {})", voice.bank,
                          voice.cue, voice.cutoff_value, camera_distance_);
            it = let_go(it);
            continue;
        }
        if (voice.looping && voice.spatial) place(voice);
        update_gain(voice);
        ++it;
    }
}

f32 SoundManager::voice_volume(SoundHandle handle) const {
    const auto it = active_sounds_.find(handle);
    return it != active_sounds_.end()
               ? ma_sound_get_volume(&it->second->waves.front()->sound) : -1.0f;
}

size_t SoundManager::active_voice_count() const {
    size_t n = 0;
    for (const auto& [h, s] : active_sounds_)
        if (s->started && !s->suspended) n++;
    return n;
}

size_t SoundManager::audible_voice_count() const {
    size_t n = 0;
    for (const auto& [h, s] : active_sounds_)
        if (s->started && !s->suspended && curve_volume(*s, s->curves) > kSilence) n++;
    return n;
}

std::map<std::string, size_t> SoundManager::audible_voice_histogram() const {
    std::map<std::string, size_t> hist;
    for (const auto& [h, s] : active_sounds_)
        if (s->started && !s->suspended && curve_volume(*s, s->curves) > kSilence)
            hist[s->bank + "/" + s->cue]++;
    return hist;
}

size_t SoundManager::stop_all() {
    const size_t stopped = active_sounds_.size();
    for (auto it = active_sounds_.begin(); it != active_sounds_.end();) it = let_go(it);
    return stopped;
}

std::vector<std::string> SoundManager::categories_of(const std::string& bank, u16 index) const {
    std::vector<std::string> names;
    if (xgs_)
        for (const auto* c = xgs_->category(index);
             c && names.size() < xgs_->categories().size(); c = xgs_->category(c->parent))
            names.push_back(c->name);
    if (names.empty()) names = {category_for_bank(bank), "Global"};
    return names;
}

const char* SoundManager::category_for_bank(const std::string& bank) {
    // Without a .xgs, by the name of the bank: the interface, music and speech. Everything else
    // belongs to the world.
    if (bank == "Interface") return "Interface";
    if (bank == "Music") return "Music";
    if (bank == "Op_Briefing" || bank == "Briefings" || bank == "X_FMV")
        return "VO";
    return "World";
}

f32 SoundManager::effective_gain(const std::string& bank, u16 index) const {
    f32 gain = 1.0f;
    for (const auto& name : categories_of(bank, index)) gain *= category_volume(name);
    // What a slider says multiplies what the author set (IXACTEngine::SetVolume,
    // xactengine2_9.dll 0x00411ae2), in the category itself and in all above it.
    if (xgs_) {
        size_t steps = 0;
        for (const auto* c = xgs_->category(index); c && steps < xgs_->categories().size();
             c = xgs_->category(c->parent), ++steps)
            gain *= c->volume;
    }
    return gain;
}

f32 SoundManager::category_volume(const std::string& category) const {
    auto it = category_volume_.find(category);
    return it == category_volume_.end() ? 1.0f : it->second;
}

void SoundManager::set_category_volume(const std::string& category, f32 gain) {
    if (!(gain >= 0.0f)) gain = 0.0f;   // also catches NaN
    if (gain > 1.0f) gain = 1.0f;
    category_volume_[category] = gain;
    // Nothing steps back any more until the next voice (exe 0x008b0d10).
    ducking_ = 0;
    duck_goes_ = Duck::Still;
    duck_ = 0.0f;
    for (auto& [handle, snd] : active_sounds_)
        if (snd) snd->mixer_gain = effective_gain(snd->bank, snd->category_index);

    // Also for what is playing already.
    update_voice_gains();
}

void SoundManager::start(SoundHandle handle) {
    if (handle == INVALID_SOUND || headless_) return;
    auto it = active_sounds_.find(handle);
    if (it == active_sounds_.end()) return;
    auto& snd = it->second;
    if (snd->started) return;

    snd->started = true;
    snd->suspended = suppressed(categories_of(snd->bank, snd->category_index));
    if (!snd->suspended) begin(*snd);
}

bool SoundManager::is_prepared(SoundHandle handle) const {
    // Everything is decoded before a handle exists, so it is always ready. Retail says yes for
    // an unknown handle as well (exe 0x008b11b0); a no would keep maui/movie.lua waiting for
    // ever.
    (void)handle;
    return true;
}

bool SoundManager::suppressed(const std::vector<std::string>& names) const {
    return std::any_of(names.begin(), names.end(), [&](const std::string& name) {
        return paused_categories_.count(name) != 0 || (name == "World" && !world_sounds_enabled_);
    });
}

void SoundManager::apply_suppression() {
    if (headless_) return;
    for (auto& [handle, snd] : active_sounds_) {
        if (!snd->started) continue;
        const bool suppress = suppressed(categories_of(snd->bank, snd->category_index));
        if (suppress == snd->suspended) continue;
        snd->suspended = suppress;
        // It keeps its place and goes on from there.
        for (auto& wave : snd->waves) {
            if (suppress) ma_sound_stop(&wave->sound);
            else ma_sound_start(&wave->sound);
        }
    }
}

void SoundManager::set_category_paused(const std::string& category,
                                       bool paused) {
    if (category.empty()) return;
    if (paused) paused_categories_.insert(category);
    else paused_categories_.erase(category);
    apply_suppression();
}

bool SoundManager::category_paused(const std::string& category) const {
    return paused_categories_.count(category) != 0;
}

void SoundManager::set_world_sounds_enabled(bool enabled) {
    if (world_sounds_enabled_ == enabled) return;
    world_sounds_enabled_ = enabled;
    apply_suppression();
    spdlog::debug("World sounds {}", enabled ? "enabled" : "disabled");
}

void SoundManager::gc() {
    const auto released = [&](const ActiveSound& voice) {
        if (voice.released_ms < 0.0f) return false;
        for (const auto& wave : voice.waves)
            for (const RpcCurve* curve : wave->curves)
                if (curve->variable == variable_.release && !curve->points.empty() &&
                    voice.released_ms < curve->points.back().x)
                    return false;
        return true;
    };
    for (auto it = active_sounds_.begin(); it != active_sounds_.end();) {
        const ActiveSound& voice = *it->second;
        // One that is prepared or paused has not ended.
        const bool over = voice.started && !voice.suspended && (ended(voice) || released(voice));
        it = over ? let_go(it) : std::next(it);
    }
}

} // namespace osc::audio
