// The further up the camera, the fewer sounds are heard. In retail that comes from the game's
// files: how a sound fades with the distance (SupCom.xgs), how many of one kind may play at
// once (.xsb), and how many of a category (SupCom.xgs). A fixed scene is heard from several
// heights, and there has to be something to hear from close by.
#include <catch2/catch_test_macros.hpp>

#include <spdlog/spdlog.h>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <map>
#include <string>
#include <vector>

#include "audio/sound_manager.hpp"
#include "audio/xsb_parser.hpp"
#include "audio/xgs_parser.hpp"

namespace fs = std::filesystem;

namespace {

/// The game's sounds; empty without a game.
fs::path retail_sounds_dir() {
    const char* fa = std::getenv("FA_PATH");
    if (!fa || !*fa) fa = std::getenv("OSC_FA_PATH");
    if (!fa || !*fa) return {};
    fs::path p = fs::path(fa) / "sounds";
    return fs::exists(p) ? p : fs::path();
}

/// Sounds in fixed places round the middle: those of construction can be heard for 182 ogrids,
/// and those of weapons for 6501, but only so many of one kind.
struct CullingScene {
    struct Voice {
        std::string bank, cue;
        float x, z;
    };
    std::vector<Voice> voices;
};

CullingScene busy_scene() {
    CullingScene scene;
    // At 40 to 170, so not from far up.
    const std::vector<std::pair<std::string, std::string>> construct = {
        {"UAB", "UAB0102_Construct_Loop"}, {"UAB", "UAB0202_Construct_Loop"},
        {"UAB", "UAB0302_Construct_Loop"}, {"UAL", "UAL0001_Construct_Loop"},
        {"UAL", "UAL0105_Construct_Loop"}, {"UAL", "UAL0208_Construct_Loop"},
    };
    int i = 0;
    for (const auto& [bank, cue] : construct) {
        for (float r : {40.0f, 90.0f, 140.0f, 170.0f}) {
            scene.voices.push_back({bank, cue, r, (i++ % 2) ? 0.0f : r});
        }
    }
    // At 500 to 6000, from everywhere.
    const std::vector<std::pair<std::string, std::string>> weapons = {
        {"UELWeapon", "UEL0001_MachineGun"},  // limit 4
        {"UELWeapon", "UEL0201_Cannon_Sgl"},  // limit 4
        {"UELWeapon", "UEL0107_Plasma_Lgt"},  // limit 5
        {"XSL_Weapon", "XSL0401_Gatling_Cannon"},  // limit 4 (verified below)
    };
    i = 0;
    for (const auto& [bank, cue] : weapons) {
        for (float r : {500.0f, 1500.0f, 3000.0f, 4500.0f, 6000.0f}) {
            scene.voices.push_back({bank, cue, r, (i++ % 2) ? -r * 0.3f : r * 0.4f});
        }
    }
    return scene;
}

/// As a table.
void log_curve(osc::audio::SoundManager& mgr, const std::vector<float>& path) {
    INFO("camera_distance\taudible_voices\ttotal_voices");
    for (float h : path) {
        mgr.set_listener_position(osc::Vector3{0.0f, h, 0.0f}, h);
        const size_t audible = mgr.audible_voice_count();
        const size_t total = mgr.active_voice_count();
        spdlog::info("[culling-curve] camera_distance={}\taudible={}\ttotal={}",
                     h, audible, total);
        INFO(h << "\t" << audible << "\t" << total);
    }
}

} // namespace

TEST_CASE("voice counts drop as the camera pulls back",
          "[audio][culling]") {
    const fs::path sounds = retail_sounds_dir();
    if (sounds.empty()) {
        WARN("no FA install (FA_PATH/OSC_FA_PATH unset or no sounds/) — "
             "this test needs the shipped banks and is skipped");
        return;
    }
    osc::audio::SoundManager mgr(sounds, /*headless=*/false,
                                 osc::audio::SoundManager::Output::Memory);
    if (mgr.is_headless()) {
        WARN("no audio device on this machine — SoundManager went headless, "
             "so no voice can play and the count would be vacuously zero; "
             "skipped");
        return;
    }

    // Without SupCom.xgs there would be nothing to check.
    REQUIRE(mgr.xgs() != nullptr);
    REQUIRE(mgr.xgs()->variables().size() > 10);

    // All of them are found.
    const auto scene = busy_scene();
    for (const auto& v : scene.voices) {
        INFO("cue must resolve: " << v.bank << "/" << v.cue);
        REQUIRE(mgr.cue_resolves(v.bank, v.cue));
    }

    // From close by. One of a kind that has enough already does not begin, which is right.
    mgr.set_listener_position(osc::Vector3{0.0f, 30.0f, 0.0f}, 30.0f);
    size_t started = 0;
    for (const auto& v : scene.voices) {
        const osc::Vector3 pos{v.x, 0.0f, v.z};
        if (mgr.play_loop(v.bank, v.cue, &pos) != osc::audio::INVALID_SOUND) {
            started++;
        }
    }
    INFO("scene voices started: " << started << " of " << scene.voices.size());
    REQUIRE(started > 0);
    REQUIRE(started < scene.voices.size());  // the limits must have cut some

    const size_t close_audible = mgr.audible_voice_count();
    INFO("close zoom (30): audible=" << close_audible
         << " total=" << mgr.active_voice_count());
    // There is something to hear.
    REQUIRE(close_audible > 0);

    // Of each kind no more than its bank says.
    const auto hist = mgr.audible_voice_histogram();
    for (const auto& [key, n] : hist) {
        INFO("close-zoom histogram " << key << "=" << n);
    }
    REQUIRE(hist.at("UAB/UAB0102_Construct_Loop") <= 2);
    REQUIRE(hist.at("UELWeapon/UEL0001_MachineGun") <= 4);

    // Up from there.
    const std::vector<float> path = {30.0f, 100.0f, 300.0f, 600.0f, 1000.0f,
                                     1500.0f};
    log_curve(mgr, path);

    const size_t strategic_audible = mgr.audible_voice_count();
    INFO("strategic zoom (1500): audible=" << strategic_audible
         << " total=" << mgr.active_voice_count());

    // Fewer from far up.
    REQUIRE(strategic_audible < close_audible);
}

// No test: a table of how loud things are, by `osc_tests "[sound-table]"`. Each alone, its
// loudest tenth of a second (a minute of music), the mean of ten times.
TEST_CASE("how loud common sounds are", "[.][sound-table]") {
    using osc::audio::SoundManager;
    const fs::path sounds = retail_sounds_dir();
    if (sounds.empty()) return;
    struct Row { const char *what, *bank, *cue; bool placed; };
    const Row rows[] = {
        {"T1 tank's gun (UEF)", "UELWeapon", "UEL0201_Cannon_Sgl", true},
        {"T1 bot's machine gun", "UELWeapon", "UEL0106_MachineGun", true},
        {"commander's gun (UEF)", "UELWeapon", "UEL0001_MachineGun", true},
        {"T2 point defence", "UELWeapon", "UEB2301_Cannon", true},
        {"T1 artillery", "UELWeapon", "UEL0103_Mortar", true},
        {"T3 artillery building", "UELWeapon", "UEB2302_Artillery_AM", true},
        {"shell hits the ground", "Impacts", "Impact_Land_Gen_UEF", true},
        {"small land unit dies", "UELDestroy", "UEL_Destroy_Sml_Land", true},
        {"large building dies", "UELDestroy", "UEB_Destroy_Huge", true},
        {"medium explosion", "Explosions", "Explosion_Medium", true},
        {"factory at work", "UEB", "UEB0101_Construct_Loop", true},
        {"commander builds", "UEL", "UEL0001_Construct_Loop", true},
        {"generator runs", "UEB", "UEB1101_Active", true},
        {"unit is selected", "Interface", "UEF_Select_Tank", false},
        {"order is given", "Interface", "UI_Action_MouseDown", false},
        {"menu button", "Interface", "UI_Menu_MouseDown", false},
        {"computer's voice", "XGG", "Computer_Computer_MissileLaunch_01351", false},
        {"music, building", "Music", "Base_Building", false},
        {"music, battle", "Music", "Battle", false},
    };
    SoundManager mgr(sounds, false, SoundManager::Output::Memory);
    const auto loudest = [&](const Row& row, osc::Vector3 at, float zoom) {
        mgr.set_listener_position(osc::Vector3{500.0f, zoom, 500.0f}, zoom);
        const bool music = std::string(row.bank) == "Music";
        double mean = 0;
        const int times = music ? 1 : 10;
        for (int n = 0; n < times; ++n) {
            const auto h = music        ? mgr.play_loop(row.bank, row.cue)
                           : row.placed ? mgr.play(row.bank, row.cue, &at)
                                        : mgr.play(row.bank, row.cue);
            if (h == osc::audio::INVALID_SOUND) return -999.0f;
            double best = 0;
            for (int i = 0; i < (music ? 600 : 40); ++i) {
                double sum = 0;
                const auto pcm = mgr.mix(SoundManager::kMixRate / 10);
                for (const float v : pcm) sum += double{v} * v;
                best = std::max(best, sum / double(pcm.size()));
                mgr.frame(0.1f);
            }
            mean += best / times;
            mgr.stop_all();
        }
        return mean > 1e-12 ? float(10 * std::log10(mean)) : -120.0f;
    };
    spdlog::info("[sound-table] {:24} {:>9} {:>9} {:>9}", "", "near", "400 away", "far out");
    for (const Row& row : rows) {
        spdlog::info("[sound-table] {:24} {:9.1f} {:9.1f} {:9.1f}", row.what,
                     loudest(row, {500, 0, 500}, 60), loudest(row, {900, 0, 500}, 60),
                     loudest(row, {500, 0, 500}, 1000));
    }
}
