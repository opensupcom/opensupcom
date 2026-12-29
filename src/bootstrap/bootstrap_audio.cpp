#include "bootstrap/bootstrap_audio.hpp"

#include <filesystem>
#include <map>

#include <spdlog/spdlog.h>

#include "audio/music_player.hpp"

namespace osc::bootstrap {
namespace {

class ManifestAudio final : public FallbackAudio {
public:
    // The paths are copied, because SetupShell::create moves from the resources.
    ManifestAudio(std::map<std::string, std::filesystem::path> beds, float gain,
                  bool headless)
        : beds_(std::move(beds)), gain_(gain), player_(headless) {}

    ~ManifestAudio() override { player_.stop(); }

    void cue(const std::string& name) override {
        // There are no such sounds yet.
        (void)name;
    }

    void music(const std::string& name) override {
        // Called every frame. By the name, so that another piece would be started.
        if (name == playing_) return;

        const auto it = beds_.find(name);
        if (it == beds_.end()) {
            if (!missing_reported_) {
                missing_reported_ = true;
                spdlog::info("first run: no '{}' music in the bundle — silent",
                             name);
            }
            return;
        }
        // Also when it failed, or a computer without sound would be asked again in every frame.
        playing_ = name;
        player_.play(it->second, gain_, /*loop=*/true);
    }

    void stop_all() override {
        player_.stop();
        playing_.clear();
    }

private:
    std::map<std::string, std::filesystem::path> beds_;
    float gain_;
    audio::MusicPlayer player_;
    std::string playing_;
    bool missing_reported_ = false;
};

}  // namespace

std::unique_ptr<FallbackAudio> make_bootstrap_audio(
    const BootstrapResources& resources, float gain, bool headless) {
    std::map<std::string, std::filesystem::path> beds;
    for (const BootstrapAsset& a : resources.assets) {
        if (a.role == "music") beds[a.name] = a.path;
    }
    // No music, no object: null means silence.
    if (beds.find(kMusicAmbient) == beds.end()) return nullptr;
    return std::make_unique<ManifestAudio>(std::move(beds), gain, headless);
}

}  // namespace osc::bootstrap
