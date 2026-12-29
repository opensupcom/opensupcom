// Where the engine finds the sounds, and the functions by which scripts control them. Retail
// reads all banks of sounds/ and of the folder of the language, sounds/Voice/<LANG>/, which
// AudioSetLanguage names, and knows them by name only. Eleven banks are only there. Four have
// their waves in a bank of another name.
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <vector>

#include "audio/sound_manager.hpp"
#include "audio/xsb_parser.hpp"
#include "lua/lua_state.hpp"
#include "lua/moho_bindings.hpp"
#include "sim/sim_state.hpp"
#include "ui/ui_control.hpp"

extern "C" {
#include <lauxlib.h>
#include <lua.h>
}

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

/// The interface's state with the functions for sound, as in the program.
struct AudioFixture {
    osc::lua::LuaState lua;
    osc::sim::SimState sim{lua.raw(), nullptr};
    osc::ui::UIControlRegistry registry;
    osc::audio::SoundManager mgr;

    explicit AudioFixture(const fs::path& sounds)
        : mgr(sounds, /*headless=*/false, osc::audio::SoundManager::Output::Memory) {
        osc::lua::register_moho_bindings(lua, sim);
        osc::lua::register_ui_bindings(lua, registry);
        // In the program's order: the simple answers only fill gaps.
        osc::lua::register_front_end_fallback_bindings(lua);

        lua_State* L = lua.raw();
        lua_pushstring(L, "osc_sound_manager");
        lua_pushlightuserdata(L, &mgr);
        lua_rawset(L, LUA_REGISTRYINDEX);
    }

    /// Fails with the message of Lua.
    void run(const char* chunk) {
        lua_State* L = lua.raw();
        if (luaL_loadbuffer(L, chunk, std::strlen(chunk), "=test") != 0 ||
            lua_pcall(L, 0, 0, 0) != 0) {
            std::string msg = lua_tostring(L, -1) ? lua_tostring(L, -1)
                                                  : "(no message)";
            lua_pop(L, 1);
            FAIL("the script of the test raised: " << msg);
        }
    }

    double global_number(const char* name) {
        lua_State* L = lua.raw();
        lua_getglobal(L, name);
        double v = lua_isnumber(L, -1) ? lua_tonumber(L, -1) : -1.0;
        lua_pop(L, 1);
        return v;
    }

    bool global_bool(const char* name) {
        lua_State* L = lua.raw();
        lua_getglobal(L, name);
        bool v = lua_toboolean(L, -1) != 0;
        lua_pop(L, 1);
        return v;
    }
};

struct DemandRow {
    std::string corpus, bank, cue;
};

/// What the blueprints and scripts ask for. Made by tools/audio_cue_demand.py.
std::vector<DemandRow> load_demand() {
    std::vector<DemandRow> rows;
    std::ifstream f(fs::path(OSC_TEST_SOURCE_DIR) / "data" /
                    "audio-cue-demand.tsv");
    std::string line;
    while (std::getline(f, line)) {
        if (line.empty() || line[0] == '#') continue;
        std::istringstream ss(line);
        DemandRow r;
        if (std::getline(ss, r.corpus, '\t') &&
            std::getline(ss, r.bank, '\t') && std::getline(ss, r.cue)) {
            rows.push_back(std::move(r));
        }
    }
    return rows;
}

} // namespace

TEST_CASE("Localization.lua's boot call selects the VO bank directory",
          "[audio][banks]") {
    // As Localization.lua does it: the player's language if the game has its voices, else 'us'.
    // Then the lobby's own call for the computer's voice, whose bank is only in the folder of
    // the language.
    const fs::path sounds = retail_sounds_dir();
    if (sounds.empty()) {
        WARN("FA_PATH unset or has no sounds/ — these cases need the "
             "shipped banks and are skipped");
        return;
    }

    AudioFixture f(sounds);
    if (f.mgr.is_headless()) {
        WARN("no audio device on this machine — SoundManager went headless, "
             "so PlayVoice cannot return a live handle; skipped");
        return;
    }

    f.run(R"LUA(
        local la = 'us'
        LOCALIZED = HasLocalizedVO(la)
        if LOCALIZED then
            AudioSetLanguage(la)
        else
            AudioSetLanguage('us')
        end
        HANDLE = PlayVoice(Sound{Bank = 'XGG', Cue = 'XGG_Computer__04716'}, true)
    )LUA");

    // Everybody has 'us'.
    REQUIRE(f.global_bool("LOCALIZED"));
    // 0 would mean that nothing was played.
    REQUIRE(f.global_number("HANDLE") > 0);
    REQUIRE(f.mgr.language() == "us");
}

TEST_CASE("banks under sounds/Voice/<lang> resolve by their bare name",
          "[audio][banks]") {
    const fs::path sounds = retail_sounds_dir();
    if (sounds.empty()) {
        WARN("FA_PATH unset or has no sounds/ — skipped");
        return;
    }
    osc::audio::SoundManager mgr(sounds, /*headless=*/true);

    // Needs only the files and no sound device.
    SECTION("the lobby computer voice") {
        REQUIRE(mgr.cue_resolves("XGG", "XGG_Computer__04716"));
    }
    SECTION("a T3 naval blueprint cue") {
        // units/UAS0304/UAS0304_unit.bp and units/XSB2401 both name this bank.
        REQUIRE(mgr.cue_resolves("XGG", "Computer_Computer_MissileLaunch_01351"));
    }
    SECTION("the campaign VO banks are in the same directory") {
        // Only maps use these two, and they are only in the folder of the language.
        REQUIRE(mgr.cue_resolves("Briefings", "X01_B01"));
        REQUIRE(mgr.cue_resolves("X_FMV", "SCX_Aeon_Credits_VO"));
    }
    SECTION("a real miss is still a miss") {
        // And one that cannot be found: the waves of XAS_Weapon are in no version of the game.
        REQUIRE_FALSE(mgr.cue_resolves("XAS_Weapon", "XAS0204_ChronoTorpedo"));
        REQUIRE_FALSE(mgr.cue_resolves("NoSuchBank", "NoSuchCue"));
        REQUIRE_FALSE(mgr.cue_resolves("XGG", "NoSuchCueInARealBank"));
    }
}

TEST_CASE("a soundbank whose waves live in a differently-named wave bank",
          "[audio][banks]") {
    // Their waves are in XEA_Weapons.xwb and XRL_Stream.xwb.
    const fs::path sounds = retail_sounds_dir();
    if (sounds.empty()) {
        WARN("FA_PATH unset or has no sounds/ — skipped");
        return;
    }
    osc::audio::SoundManager mgr(sounds, /*headless=*/true);
    REQUIRE(mgr.cue_resolves("XEA_Weapon", "XEA0306_Plasma_Cannon"));
    REQUIRE(mgr.cue_resolves("XRL_Destroy", "XRL0403_Death"));
}

TEST_CASE("the simple-cue table is read at its real 5-byte stride",
          "[audio][banks]") {
    // A simple cue is 5 bytes, flags u8 and offset u32. As many as the file's head says.
    const fs::path sounds = retail_sounds_dir();
    if (sounds.empty()) {
        WARN("FA_PATH unset or has no sounds/ — skipped");
        return;
    }
    const fs::path xgg = sounds / "Voice" / "US" / "XGG.xsb";
    if (!fs::exists(xgg)) {
        WARN("no Voice/US/XGG.xsb in this install — skipped");
        return;
    }

    std::ifstream f(xgg, std::ios::binary);
    std::vector<char> hdr(0x20);
    f.read(hdr.data(), static_cast<std::streamsize>(hdr.size()));
    const unsigned declared =
        static_cast<unsigned char>(hdr[0x13]) |
        (static_cast<unsigned>(static_cast<unsigned char>(hdr[0x14])) << 8);
    REQUIRE(declared > 200); // this bank is the one worth measuring

    osc::audio::XsbParser xsb;
    REQUIRE(xsb.parse(xgg));
    CHECK(xsb.cue_count() == declared);
}

TEST_CASE("changing the language re-points bank lookups",
          "[audio][banks]") {
    const fs::path sounds = retail_sounds_dir();
    if (sounds.empty()) {
        WARN("FA_PATH unset or has no sounds/ — skipped");
        return;
    }
    osc::audio::SoundManager mgr(sounds, /*headless=*/true);

    REQUIRE(mgr.language() == "us");
    REQUIRE(mgr.cue_resolves("XGG", "XGG_Computer__04716"));

    // Without such a folder the voices are gone, also those that had been found before.
    mgr.set_language("xx");
    REQUIRE(mgr.language() == "xx");
    REQUIRE_FALSE(mgr.has_localized_vo("xx"));
    REQUIRE_FALSE(mgr.cue_resolves("XGG", "XGG_Computer__04716"));
    // What is in sounds/ stays.
    REQUIRE(mgr.cue_resolves("Interface", "UI_Menu_Error_01"));

    mgr.set_language("us");
    REQUIRE(mgr.has_localized_vo("us"));
    REQUIRE(mgr.cue_resolves("XGG", "XGG_Computer__04716"));
}

TEST_CASE("every cue the shipped data asks for, by corpus",
          "[audio][banks]") {
    // All that the games ask for.
    const fs::path sounds = retail_sounds_dir();
    if (!fs::exists(fs::path(OSC_TEST_SOURCE_DIR) / "data" / "audio-cue-demand.tsv")) {
        WARN("tests/data/audio-cue-demand.tsv is a list out of the game's files, so everybody "
             "makes it from their own copy: python3 tools/audio_cue_demand.py --fa-path ... "
             "--faf-path ... --out tests/data/audio-cue-demand.tsv — skipped");
        return;
    }
    const auto demand = load_demand();
    REQUIRE(demand.size() > 3000); // the list itself must not go empty

    if (sounds.empty()) {
        WARN("FA_PATH unset or has no sounds/ — the resolution half is "
             "skipped; the demand list was still read");
        return;
    }
    osc::audio::SoundManager mgr(sounds, /*headless=*/true);

    std::map<std::string, int> total, resolved;
    std::map<std::string, std::set<std::string>> unresolved_banks;
    for (const auto& r : demand) {
        total[r.corpus]++;
        if (mgr.cue_resolves(r.bank, r.cue)) {
            resolved[r.corpus]++;
        } else {
            unresolved_banks[r.corpus].insert(r.bank);
        }
    }

    // Exactly so many are found.
    for (const auto& [corpus, n] : total) {
        std::string banks;
        for (const auto& b : unresolved_banks[corpus]) banks += b + " ";
        INFO(corpus << ": " << resolved[corpus] << " / " << n
                    << " resolve; unresolved banks: " << banks);
        CHECK(resolved[corpus] == (corpus == "vanilla" ? 1699 : 1705));
    }

    // And these are missing in the games' own files: the waves of XAS_Weapon, three banks that
    // vanilla names and does not have, and ten names that are not in their bank. Named, so that
    // an engine that finds everything would fail here.
    REQUIRE(unresolved_banks["faf"] == std::set<std::string>{"XAS_Weapon"});
    REQUIRE(unresolved_banks["vanilla"] ==
            std::set<std::string>{"COMPUTER_AEON_VO", "COMPUTER_CYBRAN_VO",
                                  "COMPUTER_UEF_VO", "Impacts", "UAL",
                                  "UESDestroy", "UESWeapon", "URA",
                                  "URADestroy", "XAS_Weapon", "XEA", "XSL"});
}

// -- What scripts control --
//   AudioSetLanguage                      the folder of the voices
//   PauseSound, PauseVoice                a category, not a bank
//   EnableWorldSounds, DisableWorldSounds without an argument
//   SoundIsPrepared                       yes, also for a sound that is not there
//   StartSound                            for one that was only prepared
// By the scripts that use them, because a wrong one would make no error.

TEST_CASE("gamemain.lua's pause holds the music instead of restarting it",
          "[audio][bindings]") {
    // As gamemain.lua does it when the game is paused and goes on.
    const fs::path sounds = retail_sounds_dir();
    if (sounds.empty()) {
        WARN("FA_PATH unset or has no sounds/ — skipped");
        return;
    }
    AudioFixture f(sounds);
    if (f.mgr.is_headless()) {
        WARN("no audio device — a pause has nothing to hold; skipped");
        return;
    }

    // By UserMusic.lua's own call.
    f.run("HANDLE = PlaySound(Sound({Cue = 'Battle', Bank = 'Music'}))");
    const auto music = static_cast<osc::audio::SoundHandle>(
        static_cast<osc::u32>(f.global_number("HANDLE")));
    if (music == osc::audio::INVALID_SOUND) {
        WARN("Music bank produced no playable cue — skipped");
        return;
    }
    REQUIRE(f.mgr.is_playing(music));

    f.run(R"LUA(
        PauseSound("World",true)
        PauseSound("Music",true)
        PauseVoice("VO",true)
    )LUA");
    CHECK(f.mgr.category_paused("Music"));
    CHECK(f.mgr.category_paused("World"));
    CHECK(f.mgr.category_paused("VO"));
    // It is held.
    CHECK_FALSE(f.mgr.is_playing(music));

    // And is still there: one that is held does not count as over.
    f.mgr.gc();

    f.run(R"LUA(
        PauseSound("World",false)
        PauseSound("Music",false)
        PauseVoice("VO",false)
    )LUA");
    CHECK_FALSE(f.mgr.category_paused("Music"));
    REQUIRE(f.mgr.is_playing(music));
}

TEST_CASE("a cue fired while its category is paused stays silent",
          "[audio][bindings]") {
    // A pause is for the category, also for sounds that begin later.
    const fs::path sounds = retail_sounds_dir();
    if (sounds.empty()) {
        WARN("FA_PATH unset or has no sounds/ — skipped");
        return;
    }
    osc::audio::SoundManager mgr(sounds, /*headless=*/false,
                                 osc::audio::SoundManager::Output::Memory);
    if (mgr.is_headless()) {
        WARN("no audio device — skipped");
        return;
    }

    mgr.set_category_paused("Interface", true);
    auto h = mgr.play("Interface", "UI_Menu_Error_01");
    if (h == osc::audio::INVALID_SOUND) {
        WARN("Interface bank produced no playable cue — skipped");
        return;
    }
    CHECK_FALSE(mgr.is_playing(h));
    mgr.set_category_paused("Interface", false);
    CHECK(mgr.is_playing(h));
}

TEST_CASE("score.lua's DisableWorldSounds silences the battle it ended",
          "[audio][bindings]") {
    // As score.lua does it at the end of a match. Without an argument.
    const fs::path sounds = retail_sounds_dir();
    if (sounds.empty()) {
        WARN("FA_PATH unset or has no sounds/ — skipped");
        return;
    }
    AudioFixture f(sounds);
    if (f.mgr.is_headless()) {
        WARN("no audio device — skipped");
        return;
    }

    REQUIRE(f.mgr.world_sounds_enabled()); // retail's ctor sets it

    f.run("DisableWorldSounds() StopAllSounds()");
    CHECK_FALSE(f.mgr.world_sounds_enabled());
    // Nor is one heard that begins afterwards.
    auto h = f.mgr.play("UEL", "UEL0001_Construct_Start");
    if (h != osc::audio::INVALID_SOUND) CHECK_FALSE(f.mgr.is_playing(h));

    // gamemain.lua's OnFirstUpdate brings it back for the next game.
    f.run("EnableWorldSounds()");
    CHECK(f.mgr.world_sounds_enabled());
    if (h != osc::audio::INVALID_SOUND) CHECK(f.mgr.is_playing(h));
}

TEST_CASE("movie.lua's prepare/poll/start sequence terminates and is ordered",
          "[audio][bindings]") {
    // As movie.lua does it: PlaySound with a second argument only prepares the sound, the
    // script waits until SoundIsPrepared says yes, and StartSound begins it.
    const fs::path sounds = retail_sounds_dir();
    if (sounds.empty()) {
        WARN("FA_PATH unset or has no sounds/ — skipped");
        return;
    }
    AudioFixture f(sounds);
    if (f.mgr.is_headless()) {
        WARN("no audio device — skipped");
        return;
    }

    // Only so many times, or a fault would hang the test.
    f.run(R"LUA(
        local sound = Sound({Cue = 'UI_Menu_Error_01', Bank = 'Interface'})
        HANDLE = PlaySound(sound, true)
        SPINS = 0
        while SPINS < 1000 do
            if not HANDLE or SoundIsPrepared(HANDLE) then break end
            SPINS = SPINS + 1
        end
        READY = (HANDLE == nil) or SoundIsPrepared(HANDLE)
    )LUA");

    const auto h = static_cast<osc::audio::SoundHandle>(
        static_cast<osc::u32>(f.global_number("HANDLE")));
    if (h == osc::audio::INVALID_SOUND) {
        WARN("Interface bank produced no playable cue — skipped");
        return;
    }
    // At the first look.
    CHECK(f.global_bool("READY"));
    CHECK(f.global_number("SPINS") == 0);

    // Ready, and not begun.
    CHECK_FALSE(f.mgr.is_playing(h));
    // And still there while it waits.
    f.mgr.gc();

    f.run("StartSound(HANDLE)");
    CHECK(f.mgr.is_playing(h));
}

TEST_CASE("SoundIsPrepared answers true for a handle it does not know",
          "[audio][bindings]") {
    // As in retail (exe 0x008b11b0), or movie.lua would wait for ever.
    osc::audio::SoundManager mgr(fs::path{}, /*headless=*/true);
    CHECK(mgr.is_prepared(osc::audio::INVALID_SOUND));
    CHECK(mgr.is_prepared(999999));
}

TEST_CASE("a slider acts on what is playing, and each sound has its own",
          "[audio][mixer]") {
    const fs::path sounds = retail_sounds_dir();
    if (sounds.empty()) {
        WARN("FA_PATH unset or has no sounds/ — skipped");
        return;
    }
    AudioFixture f(sounds);
    if (f.mgr.is_headless()) {
        WARN("no audio device — nothing plays; skipped");
        return;
    }
    f.run("AudioSetLanguage('us')");

    // What the options screen moves, and a sound of each: the music, the voice of
    // the computer (its own test sound for the slider, options.lua PlayTestVoice), a
    // button, and a shot on the map.
    const osc::Vector3 at{0, 0, 0};
    const std::map<std::string, osc::audio::SoundHandle> playing = {
        {"Music", f.mgr.play_loop("Music", "Battle")},
        {"VO", f.mgr.play("XGG", "Computer_Computer_MissileLaunch_01351")},
        {"Interface", f.mgr.play("Interface", "UI_Action_MouseDown")},
        {"World", f.mgr.play("UELWeapon", "UEB2101_Cannon_Sgl", &at)},
    };
    std::map<std::string, float> full;
    for (const auto& [slider, sound] : playing) {
        INFO(slider);
        REQUIRE(sound != osc::audio::INVALID_SOUND);
        full[slider] = f.mgr.voice_volume(sound);
        REQUIRE(full[slider] > 0.0f);
    }

    for (const auto& [slider, unused] : playing) {
        f.run(("SetVolume('" + slider + "', 0.25)").c_str());
        for (const auto& [other, sound] : playing) {
            INFO(slider << " at a quarter, " << other);
            CHECK(std::fabs(f.mgr.voice_volume(sound) / full[other] -
                            (other == slider ? 0.25f : 1.0f)) < 1e-3f);
        }
        f.run(("SetVolume('" + slider + "', 1)").c_str());
    }
    f.run("SetVolume('Global', 0.5)");
    for (const auto& [other, sound] : playing) {
        INFO("the master at half, " << other);
        CHECK(std::fabs(f.mgr.voice_volume(sound) / full[other] - 0.5f) < 1e-3f);
    }

    // What is prepared now starts as loud as the slider says then.
    f.run("PREPARED = PlaySound(Sound({Cue = 'UI_Action_MouseDown', Bank = 'Interface'}), true)");
    const auto prepared = static_cast<osc::audio::SoundHandle>(f.global_number("PREPARED"));
    f.run("SetVolume('Global', 0)");
    CHECK(f.mgr.voice_volume(prepared) == 0.0f);
}
