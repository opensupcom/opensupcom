#pragma once

#include "core/types.hpp"
#include "core/math_types.hpp"

#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace osc::audio {

class XwbParser;
class XsbParser;
class XgsParser;
struct WaveInfo;
struct RpcCurve;
struct CueMapping;
struct CueTrack;

using SoundHandle = u32;
constexpr SoundHandle INVALID_SOUND = 0;

/// Plays the game's sounds from its XACT banks, by miniaudio. Silent if there is no device or
/// no sounds.
class SoundManager {
public:
    /// `headless`: opens no device and decodes nothing, for runs that nobody listens to. Every
    /// function still answers as usual. Output::Memory opens no device either, but the sounds
    /// go on and can be read by mix().
    enum class Output { Device, Memory };
    explicit SoundManager(const fs::path& sounds_dir, bool headless = false,
                          Output output = Output::Device);
    ~SoundManager();

    SoundManager(const SoundManager&) = delete;
    SoundManager& operator=(const SoundManager&) = delete;

    bool is_headless() const { return headless_; }

    /// What the speakers would get next, with Output::Memory: `frames` of them,
    /// left and right in turn.
    static constexpr u32 kMixRate = 48000;
    std::vector<f32> mix(u32 frames);

    /// Silent, but everything is done as usual, for tests. `headless` does none of it.
    void set_muted(bool muted);

    /// `prepare_only` makes it ready and does not start it; start() does (exe 0x004e0630).
    /// `cutoff_var_name` is the blueprint's LodCutoff: a variable of the .xgs file that says
    /// beyond which distance of the camera it is not heard. Null for no limit.
    SoundHandle play(const std::string& bank, const std::string& cue,
                     const Vector3* pos = nullptr, bool prepare_only = false,
                     const char* cutoff_var_name = nullptr);

    /// For stop(). `owner_entity_id` is the entity whose loop it is, or 0: the loop goes where
    /// that goes, and ends with it.
    SoundHandle play_loop(const std::string& bank, const std::string& cue,
                          const Vector3* pos = nullptr,
                          u32 owner_entity_id = 0,
                          bool prepare_only = false,
                          const char* cutoff_var_name = nullptr);

    /// What was made with `prepare_only` (exe 0x008b31b0). Nothing for an unknown handle.
    void start(SoundHandle handle);

    /// Always true: what exists is decoded already, and retail says yes for an unknown handle
    /// as well (exe 0x008b11b0). maui/movie.lua waits until it is.
    bool is_prepared(SoundHandle handle) const;

    // -- Pausing --
    // PauseSound and PauseVoice take the name of a category, such as "World", "Music" or "VO".
    // Retail has an engine for each of the two, and here both do the same.

    /// Also for sounds that begin while it is paused. They go on where they stopped.
    void set_category_paused(const std::string& category, bool paused);
    bool category_paused(const std::string& category) const;

    /// EnableWorldSounds() and DisableWorldSounds() (exe 0x008b38e0, 0x008b3800). On at first.
    /// The score screen switches them off.
    void set_world_sounds_enabled(bool enabled);
    bool world_sounds_enabled() const { return world_sounds_enabled_; }

    /// Stop a sound, at once.
    void stop(SoundHandle handle);

    /// Stop it the way its author meant it: with the fade of its ReleaseTime
    /// curve if it has one. What the original does with a loop that is filtered
    /// out or no longer wanted (exe 0x008b0220, IXACTCue::Stop(0)).
    void release(SoundHandle handle);

    /// For the scripts' WaitFor(handle). Also false when it has never been there.
    bool is_playing(SoundHandle handle) const;

    /// Is it there still, paused or not?
    bool is_active(SoundHandle handle) const { return active_sounds_.count(handle) != 0; }

    /// Update the 3D listener from the camera (call once per frame): above the
    /// point it looks at, by the camera's zoom, and turned as the camera is.
    /// \p camera_distance is that zoom — retail's `CameraDistance` value:
    /// FilterSound culls a sound whose cutoff is exceeded when the camera pulls
    /// back past it. Loops follow the listener. What plays once keeps the place
    /// it had when it began, as in the original, which works that out only then
    /// (exe 0x008b237c; the loops in every frame, 0x008b0322).
    void set_listener_position(const Vector3& pos, f32 camera_distance = 0.0f,
                               const Vector3& right = {1.0f, 0.0f, 0.0f},
                               const Vector3& forward = {0.0f, 0.0f, -1.0f});

    /// Time passes: fades, ducking, and what has ended is let go. Every frame.
    void frame(f32 dt);

    /// What the camera shows, a place and a size around it. The loops of units
    /// begin only there and with the camera near; see may_start_loop().
    void set_view(std::function<bool(const Vector3&, f32)> shows) { shows_ = std::move(shows); }

    /// Does the original begin the loop of a unit there now? Every beat it goes
    /// over the units in the camera's view, unless that is more than 200 away
    /// (exe 0x008b279c). What plays already goes on out of view.
    bool may_start_loop(const Vector3& at, f32 radius) const;

    /// While this sound lasts, those with a Duck curve step back: retail's
    /// PlayVoice(params, duck). In half a second, and back in as much (PushDuck,
    /// UpdateDuck and PopDuck, exe 0x008b0dd0, 0x008b1420, 0x008b0e20).
    void duck_while(SoundHandle handle);
    /// 0 for not at all, 1 for all the way.
    f32 duck() const { return duck_; }

    /// For a loop that goes with its unit. Nothing for any other.
    void set_sound_position(SoundHandle handle, const Vector3& pos);

    /// Ends the loops whose entity is gone. `live_handles` are those that some entity still
    /// has. Loops without an entity, such as music, are left alone.
    void sweep_entity_loops(const std::unordered_set<SoundHandle>& live_handles);

    /// Ends every sound, loops too, and returns how many. StopAllSounds() of the score screen.
    size_t stop_all();

    /// Clean up what has ended. frame() does it.
    void gc();

    // -- How many are heard --
    // For tests: fewer when the camera is far away.

    /// However loud they are.
    size_t active_voice_count() const;

    /// Those that are louder than -96 dB.
    size_t audible_voice_count() const;

    /// "Bank/Cue" and how many.
    std::map<std::string, size_t> audible_voice_histogram() const;

    /// Null if there is no .xgs file.
    const XgsParser* xgs() const { return xgs_.get(); }

    // -- The language of the voices --
    // Retail reads all banks of <game>/sounds and of the folder /sounds/voice/<language>, and
    // AudioSetLanguage says which language. A bank is known by its name, whichever of the two
    // folders it is in, and some are only in the second. Localization.lua sets the language at
    // the start; it is "us" until then.

    /// The banks found so far are forgotten.
    void set_language(const std::string& language);
    const std::string& language() const { return language_; }

    /// Is there such a folder with a bank in it? HasLocalizedVO(language).
    bool has_localized_vo(const std::string& language) const;

    /// Is there such a sound? For checks: a script gets a handle in any case. Needs no device.
    bool cue_resolves(const std::string& bank, const std::string& cue);

    // -- What was asked for --
    // How many sounds were asked for, how many were not found, and how many were played. For
    // --unitsound-test. Not counted when `headless`.
    size_t plays_attempted() const { return plays_attempted_; }
    size_t plays_rejected() const { return plays_rejected_; }
    size_t plays_accepted() const { return plays_accepted_; }

    // -- The mixer --
    // The options screen has five categories: "Global", "World", "Interface", "Music", "VO".
    // SupCom.xgs has them in a tree with "Global" at the top: the voices are US, DE and so on
    // under VO, a weapon is under World. A sound is as loud as all of them together say, and
    // pausing one pauses what is under it.

    /// 0 to 1. Also for what is playing, because the slider calls this while it is moved.
    void set_category_volume(const std::string& category, f32 gain);

    /// 1 for a name that nobody knows.
    f32 category_volume(const std::string& category) const;

    /// The mixer categories a cue is in, its own first and "Global" last: `index` is
    /// what its bank says, and without a .xgs the bank's name has to do.
    std::vector<std::string> categories_of(const std::string& bank, u16 index) const;
    static const char* category_for_bank(const std::string& bank);

    /// How loud a voice is right now: its own volume, its curves and its
    /// categories, but not where it is left and right. 1 is as recorded, and more
    /// is possible. -1 for none.
    f32 voice_volume(SoundHandle handle) const;

private:
    struct BankPair {
        std::unique_ptr<XwbParser> xwb;
        std::unique_ptr<XsbParser> xsb;
    };

    struct AudioEngine;
    struct ActiveSound;

    BankPair* ensure_bank(const std::string& bank_name);

    /// In sounds/, then in sounds/voice/<language>/. Empty if in neither. The .xsb and the .xwb
    /// each by themselves, because a cue names its wave bank by name.
    fs::path find_bank_file(const std::string& bank_name,
                            const char* ext) const;

    /// A WAV file around it, for miniaudio.
    std::vector<u8> wrap_as_wav(const struct WaveInfo& info,
                                const std::vector<u8>& raw_data);

    /// What miniaudio can play: WMA by ffmpeg, all else as it is. Empty on failure, which is
    /// logged once.
    std::vector<u8> resolve_wav_audio(const std::string& bank, u32 track,
                                      const WaveInfo& info,
                                      const std::vector<u8>& raw);

    SoundHandle play_internal(const std::string& bank, const std::string& cue,
                              const Vector3* pos, bool looping,
                              u32 owner_entity_id = 0,
                              bool prepare_only = false,
                              const char* cutoff_var_name = nullptr);

    /// Paused by its category, or because the sounds of the world are off. It is made all the
    /// same and starts with the others.
    bool suppressed(const std::vector<std::string>& names) const;

    /// After either of the two has changed.
    void apply_suppression();

    // -- How loud each is --

    /// By its curves, and ends the loops that are too far away.
    void update_voice_gains();
    void update_gain(ActiveSound& voice);
    /// Where the listener has it: distance, angle, and left or right.
    void place(ActiveSound& voice);
    /// The sum of its volume curves, in hundredths of a dB.
    f32 curve_volume(const ActiveSound& voice, const std::vector<const RpcCurve*>& curves) const;
    std::vector<const RpcCurve*> volume_curves(const std::vector<u32>& codes) const;
    /// Add the wave this track plays this time. False if it cannot be played.
    bool add_wave(ActiveSound& voice, BankPair& bank, const CueTrack& track);
    /// Run what is prepared, each wave with its delay.
    void begin(ActiveSound& voice);
    /// Has it reached its end by itself?
    static bool ended(const ActiveSound& voice);
    using Voices = std::unordered_map<SoundHandle, std::unique_ptr<ActiveSound>>;
    Voices::iterator let_go(Voices::iterator voice);
    void end_duck();

    /// The limits of the bank and of the category. False if it must not be played. May end
    /// another one first.
    bool check_voice_budgets(const std::string& bank, const std::string& cue,
                             const CueMapping& mapping);

    /// With the first sound. Without the file there are no curves and no limits.
    void ensure_xgs();

    /// From hundredths of a dB (xactengine2_9.dll 0x0040e229).
    static f32 rpc_db_to_amplitude(f32 hundredths_db);

    fs::path sounds_dir_;
    fs::path transcode_cache_dir_;
    bool headless_ = false;
    Output output_ = Output::Device;

    /// As we have set it, for the fade at the end; 0 when muted.
    float master_volume_ = 1.0f;

    /// See set_language().
    std::string language_ = "us";

    /// By PauseSound and PauseVoice.
    std::unordered_set<std::string> paused_categories_;

    /// On at first, as in retail.
    bool world_sounds_enabled_ = true;

    std::unique_ptr<AudioEngine> engine_;
    std::unordered_map<std::string, std::unique_ptr<BankPair>> banks_;

    /// Those that have been logged.
    std::unordered_set<std::string> wma_warned_;

    u32 next_handle_ = 1;
    Voices active_sounds_;

    /// See plays_attempted().
    size_t plays_attempted_ = 0;
    size_t plays_rejected_ = 0;
    size_t plays_accepted_ = 0;

    /// The listener, and which way is right and ahead for it.
    Vector3 listener_pos_{};
    Vector3 listener_right_{1.0f, 0.0f, 0.0f};
    Vector3 listener_forward_{0.0f, 0.0f, -1.0f};
    /// The camera's zoom, see set_listener_position.
    f32 camera_distance_ = 0.0f;

    /// SupCom.xgs. Null until the first sound, and without the file.
    std::unique_ptr<XgsParser> xgs_;
    /// Which of its variables are not the same for every voice, or are ours to
    /// set (0xFFFF: it has none), and the value of the others.
    struct {
        u16 distance = 0xFFFF, angle = 0xFFFF, attack = 0xFFFF, release = 0xFFFF;
        u16 duck = 0xFFFF, camera_distance = 0xFFFF;
    } variable_;
    std::vector<f32> globals_;

    std::function<bool(const Vector3&, f32)> shows_;

    /// How many voices ask the others to step back, and how far that has come.
    int ducking_ = 0;
    enum class Duck { Still, Down, Up } duck_goes_ = Duck::Still;
    f32 duck_time_ = 0.0f;
    f32 duck_ = 0.0f;

    /// 1 if it is not here.
    std::unordered_map<std::string, f32> category_volume_;

    /// What miniaudio gets.
    f32 effective_gain(const std::string& bank, u16 category_index) const;
};

} // namespace osc::audio
