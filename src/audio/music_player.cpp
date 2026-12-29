#define NOMINMAX
#include <miniaudio.h>   // declarations only; sound_manager.cpp is the impl TU

#include "audio/music_player.hpp"

#include <spdlog/spdlog.h>

namespace osc::audio {

// The sound must not outlive its engine.
struct MusicPlayer::Impl {
    ma_engine engine{};
    ma_sound sound{};
    bool engine_ready = false;
    bool sound_ready = false;
};

MusicPlayer::MusicPlayer(bool headless)
    : impl_(std::make_unique<Impl>()), headless_(headless) {}

MusicPlayer::~MusicPlayer() {
    stop();
    if (impl_->engine_ready) {
        ma_engine_uninit(&impl_->engine);
        impl_->engine_ready = false;
    }
}

bool MusicPlayer::play(const std::filesystem::path& path, float gain,
                       bool loop) {
    error_.clear();
    if (headless_) return true;   // nobody is listening; not an error

    stop();

    // The device is opened with the first piece and not before, for there may be none to play.
    if (!impl_->engine_ready) {
        ma_engine_config cfg = ma_engine_config_init();
        if (ma_engine_init(&cfg, &impl_->engine) != MA_SUCCESS) {
            error_ = "no audio device available";
            spdlog::info("music: {} — continuing in silence", error_);
            return false;
        }
        impl_->engine_ready = true;
    }

    const std::string name = path.string();
    const ma_result r =
        ma_sound_init_from_file(&impl_->engine, name.c_str(),
                                MA_SOUND_FLAG_STREAM, nullptr, nullptr,
                                &impl_->sound);
    if (r != MA_SUCCESS) {
        error_ = "cannot decode " + name;
        spdlog::info("music: {} (miniaudio {}) — continuing in silence",
                     error_, static_cast<int>(r));
        return false;
    }
    impl_->sound_ready = true;

    ma_sound_set_looping(&impl_->sound, loop ? MA_TRUE : MA_FALSE);
    ma_sound_set_volume(&impl_->sound, gain);
    if (ma_sound_start(&impl_->sound) != MA_SUCCESS) {
        error_ = "cannot start " + name;
        stop();
        return false;
    }
    spdlog::info("music: playing {} (gain {:.2f}, {})", name, gain,
                 loop ? "looping" : "once");
    return true;
}

void MusicPlayer::stop() {
    if (!impl_->sound_ready) return;
    ma_sound_stop(&impl_->sound);
    ma_sound_uninit(&impl_->sound);
    impl_->sound_ready = false;
}

bool MusicPlayer::playing() const {
    if (!impl_->sound_ready) return false;
    return ma_sound_is_playing(&impl_->sound) == MA_TRUE;
}

}  // namespace osc::audio
