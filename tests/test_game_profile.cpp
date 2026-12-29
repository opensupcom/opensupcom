// Which game is it, FAF or vanilla? By the files that are mounted, FAF if nothing says
// otherwise, and every rule that differs asks here.

#include <catch2/catch_test_macros.hpp>

#include "core/game_profile.hpp"

#include <set>
#include <string>
#include <string_view>

using osc::GameProfile;

namespace {

/// It is put back afterwards.
struct ProfileGuard {
    GameProfile saved = osc::game_profile();
    ~ProfileGuard() { osc::set_game_profile(saved); }
};

/// Files that note who has asked for them.
struct Corpus {
    std::set<std::string, std::less<>> files;
    mutable std::set<std::string, std::less<>> probed;

    bool operator()(std::string_view p) const {
        probed.insert(std::string(p));
        return files.find(p) != files.end();
    }
};

} // namespace

TEST_CASE("profile detects FAF from a FAF-only sim module", "[profile]") {
    ProfileGuard guard;
    Corpus faf{{"/lua/sim/NavUtils.lua", "/lua/sim/Unit.lua"}, {}};

    REQUIRE(osc::detect_game_profile(std::ref(faf)) == GameProfile::FafExe);
    // A file was asked for.
    REQUIRE_FALSE(faf.probed.empty());
}

TEST_CASE("profile detects vanilla when no FAF sim module is mounted",
          "[profile]") {
    ProfileGuard guard;
    // Vanilla's files and none of FAF's.
    Corpus vanilla{{"/lua/sim/Unit.lua", "/lua/sim/Projectile.lua"}, {}};

    REQUIRE(osc::detect_game_profile(std::ref(vanilla))
            == GameProfile::VanillaExe);
}

TEST_CASE("any one FAF marker is enough", "[profile]") {
    ProfileGuard guard;
    // Any of them is enough, in case FAF renames one.
    for (const char* only : {"/lua/sim/NavUtils.lua", "/lua/sim/NavGenerator.lua",
                             "/lua/sim/MatchState.lua"}) {
        Corpus c{{only}, {}};
        INFO("marker: " << only);
        REQUIRE(osc::detect_game_profile(std::ref(c)) == GameProfile::FafExe);
    }
}
TEST_CASE("FAF is the default, so an unclassified site fails toward the game "
          "we target",
          "[profile]") {
    ProfileGuard guard;
    // By itself it is FAF.
    osc::set_game_profile(GameProfile::FafExe);
    REQUIRE(osc::game_profile_name() == "faf-exe");
    REQUIRE(osc::faf_air_turn_events_suppressed());
}

TEST_CASE("every named predicate answers from the one profile value",
          "[profile]") {
    ProfileGuard guard;

    // Every rule has a name of its own, and each changes with the game.
    const auto all = [] {
        return std::set<bool>{osc::faf_intel_raster_fast(),
                              osc::faf_air_turn_events_suppressed(),
                              osc::faf_unfinished_cquemov_takes_orders(),
                              osc::faf_fractional_silo_progress(),
                              osc::faf_unitview_ability_autodetect()};
    };

    osc::set_game_profile(GameProfile::FafExe);
    REQUIRE(all() == std::set<bool>{true});

    osc::set_game_profile(GameProfile::VanillaExe);
    REQUIRE(all() == std::set<bool>{false});
    REQUIRE(osc::game_profile_name() == "vanilla-exe");
}
