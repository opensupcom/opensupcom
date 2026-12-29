#pragma once

#include <filesystem>
#include <memory>
#include <string>

// Plays one music file over and over, for the setup screen, where there are no sound banks and
// no world. It is read while it plays. For all other sounds see SoundManager.

namespace osc::audio {

class MusicPlayer {
public:
    // `headless` opens no device; everything else goes on as usual.
    explicit MusicPlayer(bool headless = false);
    ~MusicPlayer();

    MusicPlayer(const MusicPlayer&) = delete;
    MusicPlayer& operator=(const MusicPlayer&) = delete;

    // Instead of what is playing. `gain` is 0 to 1. False if it cannot be played, which must
    // never be a reason to stop.
    bool play(const std::filesystem::path& path, float gain = 1.0f,
              bool loop = true);

    // Also when nothing plays.
    void stop();

    bool playing() const;

    // Why the last play() failed, or empty.
    const std::string& error() const { return error_; }

private:
    struct Impl;                     // keeps miniaudio.h out of this header
    std::unique_ptr<Impl> impl_;
    bool headless_ = false;
    std::string error_;
};

}  // namespace osc::audio
