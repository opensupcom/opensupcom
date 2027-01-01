// Are these the folders of the game and of FAF? What each wrong one is called, which of them
// stop the program and which do not, and what is found by itself. The folders are made by
// src/content/build_first_run_fixtures.py, with real archives and without anything of the game.

#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <fstream>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

#include "config/host_config.hpp"
#include "config/validation.hpp"
#include "content/content_validation.hpp"
#include "content/discovery.hpp"
#include "content/discovery_internal.hpp"
#include "scoped_env.hpp"

namespace fs = std::filesystem;

namespace {

// Names the one that is missing.
fs::path fixture(std::string_view name) {
    fs::path p = fs::path(OSC_TEST_TMP_DIR) / "fixtures" / name;
    REQUIRE(fs::exists(p));
    return p;
}

// A copy for tests that change something.
fs::path copy_fixture_to_scratch(std::string_view name,
                                   std::string_view scratch_name) {
    fs::path dst = fs::path(OSC_TEST_TMP_DIR) / "scratch" / scratch_name;
    std::error_code ec;
    fs::remove_all(dst, ec);
    fs::create_directories(dst, ec);
    fs::copy(fixture(name), dst,
             fs::copy_options::recursive | fs::copy_options::overwrite_existing,
             ec);
    REQUIRE_FALSE(ec);
    return dst;
}

// Whoever is root may read everything, so there the test is skipped.
bool host_enforces_permission_bits() {
    if (std::getenv("OSC_SKIP_PERMISSION_TESTS")) return false;
    const auto probe = fs::path(OSC_TEST_TMP_DIR) / "perm_probe";
    std::error_code ec;
    fs::remove_all(probe, ec);
    fs::create_directories(probe, ec);
    fs::permissions(probe, fs::perms::none, ec);
    auto it = fs::directory_iterator(probe, ec);
    const bool denied = ec == std::errc::permission_denied;
    fs::permissions(probe, fs::perms::owner_all, ec);
    fs::remove(probe, ec);
    return denied;
}

// Find a single diagnosis in a result by code, or nullptr.
const osc::config::FieldDiagnosis* find_diagnosis(
    const osc::content::RootValidation& r, std::string_view code) {
    for (const auto& d : r.diagnoses) {
        if (d.code == code) return &d;
    }
    return nullptr;
}

bool has_code(const osc::config::ValidationReport& r, std::string_view code) {
    return r.has_code(code);
}

}  // namespace

TEST_CASE("the engine-owned system-file set is non-empty and absolute",
          "[first-run][content]") {
    // That it is the list of init_loader.cpp is checked in test_first_run_contracts.cpp.
    const auto& files = osc::content::required_system_files();
    REQUIRE_FALSE(files.empty());
    for (const auto& file : files) {
        INFO(file);
        CHECK(file.rfind("/lua/", 0) == 0);
    }
}

// -- Six wrong folders --
// By the code of each message, on which the setup screen goes.

TEST_CASE("shape 1: nonexistent fa-path -> fa_path_not_found",
          "[first-run][content]") {
    const auto result = osc::content::validate_root(
        osc::content::RootKind::ForgedAlliance,
        fs::path(OSC_TEST_TMP_DIR) / "definitely_not_present_xyz");
    REQUIRE_FALSE(result.usable);
    REQUIRE(result.diagnoses.size() == 1);
    CHECK(result.diagnoses[0].code == "fa_path_not_found");
    CHECK(result.diagnoses[0].field == "content.faPath");
}

TEST_CASE("shape 2: empty directory -> fa_root_missing_gamedata",
          "[first-run][content]") {
    // An empty one has no gamedata/.
    const auto result = osc::content::validate_root(
        osc::content::RootKind::ForgedAlliance,
        fixture("fa_root_missing_gamedata"));
    REQUIRE_FALSE(result.usable);
    REQUIRE(result.diagnoses.size() == 1);
    CHECK(result.diagnoses[0].code == "fa_root_missing_gamedata");
}

TEST_CASE("shape 3: parent of FA -> fa_root_missing_gamedata",
          "[first-run][content]") {
    // One folder too high.
    const auto result = osc::content::validate_root(
        osc::content::RootKind::ForgedAlliance,
        fixture("fa_parent_dir"));
    REQUIRE_FALSE(result.usable);
    REQUIRE(find_diagnosis(result, "fa_root_missing_gamedata") != nullptr);
}

TEST_CASE("shape 4: <FA>/gamedata -> fa_root_missing_gamedata",
          "[first-run][content]") {
    // And one too low.
    const auto result = osc::content::validate_root(
        osc::content::RootKind::ForgedAlliance,
        fixture("fa_gamedata_as_root"));
    REQUIRE_FALSE(result.usable);
    REQUIRE(find_diagnosis(result, "fa_root_missing_gamedata") != nullptr);
}

TEST_CASE("shape 5: FAF root as FA path -> fa_root_actually_faf",
          "[first-run][content]") {
    // FAF's own in the place of the game's: it has the files, but it is FAF.
    const auto result = osc::content::validate_root(
        osc::content::RootKind::ForgedAlliance,
        fixture("valid_faf_root"));
    REQUIRE_FALSE(result.usable);
    REQUIRE(find_diagnosis(result, "fa_root_actually_faf") != nullptr);
    CHECK(result.detected_profile == osc::config::ContentProfile::Faf);
}

TEST_CASE("the first Supreme Commander is not Forged Alliance",
          "[first-run][content]") {
    const auto result = osc::content::validate_root(
        osc::content::RootKind::ForgedAlliance, fixture("first_game_root"));
    REQUIRE_FALSE(result.usable);
    REQUIRE(result.diagnoses.size() == 1);
    CHECK(result.diagnoses[0].code == "fa_root_not_forged_alliance");
}

TEST_CASE("FAF's archives without its bin folder cannot start",
          "[first-run][content]") {
    // It can be mounted and is still not all of the game.
    const auto result = osc::content::validate_root(
        osc::content::RootKind::FafData, fixture("faf_root_without_bin"));
    REQUIRE_FALSE(result.usable);
    REQUIRE(find_diagnosis(result, "faf_root_no_init") != nullptr);
    CHECK(result.detected_profile == osc::config::ContentProfile::Faf);
    CHECK(osc::content::validate_root(osc::content::RootKind::FafData,
                                      fixture("valid_faf_root")).usable);
}

TEST_CASE("a refusal is told from an absence, whichever way the system says it",
          "[first-run][content][validation]") {
    // No test can be refused by macOS's Privacy & Security, so its answer is put here.
    using osc::content::was_refused;
    CHECK(was_refused(std::make_error_code(std::errc::permission_denied)));
    CHECK(was_refused(std::make_error_code(std::errc::operation_not_permitted)));
    CHECK_FALSE(was_refused(std::make_error_code(std::errc::no_such_file_or_directory)));
    CHECK_FALSE(was_refused({}));
}

TEST_CASE("shape 6: chmod 000 fa-path -> fa_path_unreadable",
          "[first-run][content]") {
    if (!host_enforces_permission_bits()) {
        SKIP("host does not enforce permission bits (running as root, "
             "or OSC_SKIP_PERMISSION_TESTS is set)");
    }
    const auto dir = copy_fixture_to_scratch("fa_root_missing_gamedata",
                                              "shape6_unreadable");
    std::error_code ec;
    fs::permissions(dir, fs::perms::none, ec);
    REQUIRE_FALSE(ec);

    const auto result = osc::content::validate_root(
        osc::content::RootKind::ForgedAlliance, dir);

    // Restore so cleanup can remove it.
    fs::permissions(dir, fs::perms::owner_all, ec);

    REQUIRE_FALSE(result.usable);
    REQUIRE(result.diagnoses.size() == 1);
    CHECK(result.diagnoses[0].code == "fa_path_unreadable");

    // Both folders in one that may not be opened: they are there.
    const fs::path outer = fs::path(OSC_TEST_TMP_DIR) / "scratch" / "closed";
    fs::remove_all(outer, ec);
    fs::create_directories(outer);
    fs::copy(fixture("valid_fa_root"), outer / "game", fs::copy_options::recursive);
    fs::copy(fixture("valid_faf_root"), outer / "faf", fs::copy_options::recursive);
    fs::permissions(outer, fs::perms::none, ec);
    const auto game =
        osc::content::validate_root(osc::content::RootKind::ForgedAlliance, outer / "game");
    const auto faf = osc::content::validate_root(osc::content::RootKind::FafData, outer / "faf");
    fs::permissions(outer, fs::perms::owner_all, ec);
    REQUIRE(game.diagnoses.size() == 1);
    CHECK(game.diagnoses[0].code == "fa_path_unreadable");
    REQUIRE(faf.diagnoses.size() == 1);
    CHECK(faf.diagnoses[0].code == "faf_path_unreadable");
}

// -- What is right --

TEST_CASE("valid FA root without FAF reaches retail",
          "[first-run][content]") {
    // The game without FAF.
    const auto fa = osc::content::validate_root(
        osc::content::RootKind::ForgedAlliance, fixture("valid_fa_root"));
    REQUIRE(fa.usable);
    REQUIRE(fa.diagnoses.empty());
    CHECK(fa.detected_profile == osc::config::ContentProfile::RetailOnly);

    // Without FAF's folder that is fine.
    const auto faf = osc::content::validate_root(
        osc::content::RootKind::FafData,
        fs::path(OSC_TEST_TMP_DIR) / "faf_definitely_absent");
    REQUIRE_FALSE(faf.usable);

    auto report = osc::content::validate_pair(
        fa, faf, osc::config::ContentProfile::RetailOnly);
    CHECK(report.ok());
}

TEST_CASE("valid FA + valid FAF reaches FAF",
          "[first-run][content]") {
    const auto fa = osc::content::validate_root(
        osc::content::RootKind::ForgedAlliance, fixture("valid_fa_root"));
    const auto faf = osc::content::validate_root(
        osc::content::RootKind::FafData, fixture("valid_faf_root"));
    REQUIRE(fa.usable);
    REQUIRE(faf.usable);

    auto report = osc::content::validate_pair(
        fa, faf, osc::config::ContentProfile::Faf);
    CHECK(report.ok());
}

TEST_CASE("FAF never blocks the retail-only route",
          "[first-run][content]") {
    // And with it as well, perhaps with a word that it is not used.
    const auto fa = osc::content::validate_root(
        osc::content::RootKind::ForgedAlliance, fixture("valid_fa_root"));
    const auto faf = osc::content::validate_root(
        osc::content::RootKind::FafData, fixture("valid_faf_root"));
    REQUIRE(fa.usable);
    REQUIRE(faf.usable);

    auto report = osc::content::validate_pair(
        fa, faf, osc::config::ContentProfile::RetailOnly);
    CHECK(report.ok());
    CHECK_FALSE(has_code(report, "chosen_profile_missing_fa"));
    CHECK_FALSE(has_code(report, "chosen_profile_missing_faf"));
}

// -- Both together --

TEST_CASE("FAF chosen but unusable FAF root -> chosen_profile_missing_faf",
          "[first-run][content]") {
    const auto fa = osc::content::validate_root(
        osc::content::RootKind::ForgedAlliance, fixture("valid_fa_root"));
    const auto faf = osc::content::validate_root(
        osc::content::RootKind::FafData,
        fixture("faf_root_without_gamedata"));
    REQUIRE(fa.usable);
    REQUIRE_FALSE(faf.usable);

    auto report = osc::content::validate_pair(
        fa, faf, osc::config::ContentProfile::Faf);
    CHECK_FALSE(report.ok());
    CHECK(has_code(report, "chosen_profile_missing_faf"));
}

TEST_CASE("retail chosen but unusable FA root -> chosen_profile_missing_fa",
          "[first-run][content]") {
    const auto fa = osc::content::validate_root(
        osc::content::RootKind::ForgedAlliance,
        fixture("fa_root_missing_gamedata"));
    const auto faf = osc::content::validate_root(
        osc::content::RootKind::FafData,
        fs::path(OSC_TEST_TMP_DIR) / "faf_absent_retail_test");
    REQUIRE_FALSE(fa.usable);

    auto report = osc::content::validate_pair(
        fa, faf, osc::config::ContentProfile::RetailOnly);
    CHECK_FALSE(report.ok());
    CHECK(has_code(report, "chosen_profile_missing_fa"));
    // One message is enough.
    CHECK_FALSE(has_code(report, "chosen_profile_missing_faf"));
}

TEST_CASE("identical FA and FAF paths -> roots_identical",
          "[first-run][content]") {
    // The same folder for both is wrong.
    const auto same = fixture("valid_faf_root");
    const auto fa = osc::content::validate_root(
        osc::content::RootKind::ForgedAlliance, same);
    const auto faf = osc::content::validate_root(
        osc::content::RootKind::FafData, same);

    auto report = osc::content::validate_pair(
        fa, faf, osc::config::ContentProfile::Faf);
    CHECK(has_code(report, "roots_identical"));
}

TEST_CASE("FA and FAF roots swapped -> roots_swapped",
          "[first-run][content]") {
    // The two in each other's place have a message of their own.
    const auto fa_root = fixture("valid_fa_root");
    const auto faf_root = fixture("valid_faf_root");
    const auto fa = osc::content::validate_root(
        osc::content::RootKind::ForgedAlliance, faf_root);  // swapped
    const auto faf = osc::content::validate_root(
        osc::content::RootKind::FafData, fa_root);          // swapped
    REQUIRE(fa.detected_profile == osc::config::ContentProfile::Faf);
    REQUIRE(faf.detected_profile == osc::config::ContentProfile::RetailOnly);

    auto report = osc::content::validate_pair(
        fa, faf, osc::config::ContentProfile::Faf);
    CHECK(has_code(report, "roots_swapped"));
}

TEST_CASE("formerly-valid path that disappears takes the repair route",
          "[first-run][content]") {
    // One that has been moved is one that is not there.
    const auto fa = osc::content::validate_root(
        osc::content::RootKind::ForgedAlliance,
        fs::path(OSC_TEST_TMP_DIR) / "formerly_valid_now_gone");
    REQUIRE_FALSE(fa.usable);
    REQUIRE(fa.diagnoses.size() == 1);
    CHECK(fa.diagnoses[0].code == "fa_path_not_found");

    auto report = osc::content::validate_pair(
        fa, {}, osc::config::ContentProfile::RetailOnly);
    CHECK_FALSE(report.ok());
    CHECK(has_code(report, "chosen_profile_missing_fa"));
}

// -- FAF's folder --

TEST_CASE("a FAF folder that nobody may write to is a good one",
          "[first-run][content]") {
    // A copy, because it changes what may be done with it.
    const auto dir = copy_fixture_to_scratch("valid_faf_root", "write_protected_faf");
    std::error_code ec;
    const auto writing = fs::perms::owner_write | fs::perms::group_write | fs::perms::others_write;
    for (const auto& folder : {dir / "gamedata", dir / "bin", dir})
        fs::permissions(folder, writing, fs::perm_options::remove, ec);

    const auto result = osc::content::validate_root(
        osc::content::RootKind::FafData, dir);
    CHECK(result.usable);
    CHECK(result.diagnoses.empty());

    // So that it can be deleted.
    for (const auto& folder : {dir, dir / "bin", dir / "gamedata"})
        fs::permissions(folder, fs::perms::owner_write, fs::perm_options::add, ec);
}

TEST_CASE("FAF root pointing at FA-only archives -> faf_root_no_faf_markers",
          "[first-run][content]") {
    // The game's folder in the place of FAF's: it has the files, but it is not FAF.
    const auto result = osc::content::validate_root(
        osc::content::RootKind::FafData, fixture("faf_root_no_faf_markers"));
    REQUIRE_FALSE(result.usable);
    REQUIRE(find_diagnosis(result, "faf_root_no_faf_markers") != nullptr);
    CHECK(result.detected_profile == osc::config::ContentProfile::RetailOnly);
}

TEST_CASE("FAF root without gamedata -> faf_root_no_archives",
          "[first-run][content]") {
    const auto result = osc::content::validate_root(
        osc::content::RootKind::FafData, fixture("faf_root_without_gamedata"));
    REQUIRE_FALSE(result.usable);
    REQUIRE(find_diagnosis(result, "faf_root_no_archives") != nullptr);
}

// -- What is found by itself --
// The parts, because the whole goes by the computer it runs on.

TEST_CASE("parse_library_folders_vdf extracts every library path",
          "[first-run][content][discovery]") {
    using osc::content::internal::parse_library_folders_vdf;
    const auto vdf_path = fixture("discovery/libraryfolders.vdf");
    std::ifstream in(vdf_path);
    REQUIRE(in.is_open());
    std::ostringstream buf;
    buf << in.rdbuf();

    const auto libs = parse_library_folders_vdf(buf.str());
    REQUIRE(libs.size() == 2);
    CHECK(libs[0] == "/Users/example/Library/Application Support/Steam");
    CHECK(libs[1] == "/Volumes/External/SteamLibrary");
}

TEST_CASE("parse_library_folders_vdf handles Windows doubled backslashes",
          "[first-run][content][discovery]") {
    using osc::content::internal::parse_library_folders_vdf;
    const std::string text =
        "\"libraryfolders\"\n"
        "{\n"
        "\t\"0\"\n"
        "\t{\n"
        "\t\t\"path\"\t\t\"D:\\\\Games\\\\Steam\"\n"
        "\t}\n"
        "}\n";
    const auto libs = parse_library_folders_vdf(text);
    REQUIRE(libs.size() == 1);
    CHECK(libs[0] == "D:\\Games\\Steam");
}

TEST_CASE("parse_library_folders_vdf returns empty on malformed input",
          "[first-run][content][discovery]") {
    using osc::content::internal::parse_library_folders_vdf;
    CHECK(parse_library_folders_vdf("").empty());
    CHECK(parse_library_folders_vdf("not a vdf at all").empty());
}

TEST_CASE("read_fa_path_assignment pulls fa_path without executing the Lua",
          "[first-run][content][discovery]") {
    using osc::content::internal::read_fa_path_assignment;
    const auto lua_path = fixture("discovery/fa_path.lua");
    std::ifstream in(lua_path);
    REQUIRE(in.is_open());
    std::ostringstream buf;
    buf << in.rdbuf();

    const auto fa = read_fa_path_assignment(buf.str());
    REQUIRE(fa.has_value());
    CHECK(*fa == "/Users/example/dev/supcom/"
                 "Supreme Commander Forged Alliance");
}

TEST_CASE("read_fa_path_assignment tolerates leading whitespace",
          "[first-run][content][discovery]") {
    using osc::content::internal::read_fa_path_assignment;
    const std::string indented =
        "    fa_path = \"/some/where\"\n";
    CHECK(read_fa_path_assignment(indented).value() == "/some/where");

    // Other keys present, fa_path absent.
    CHECK_FALSE(read_fa_path_assignment(
        "GameType = \"faf\"\nClientVersion = \"x\"\n").has_value());

    // Malformed: no closing quote, no value, no equals.
    CHECK_FALSE(read_fa_path_assignment("fa_path = \n").has_value());
    CHECK_FALSE(read_fa_path_assignment("fa_path = /unquoted/path\n")
                    .has_value());
}

TEST_CASE("read_fa_path_assignment reads what THIS engine writes",
          "[first-run][content][discovery]") {
    // FAF's client writes the path with double quotes and we with single ones.
    using osc::content::internal::read_fa_path_assignment;

    // As we write it.
    const std::string ours =
        "-- Written by OpenSupcom. Do not edit by hand: the setup screen\n"
        "-- rewrites this file whenever the Forged Alliance location\n"
        "-- changes.\n"
        "fa_path = '/Users/example/Supreme Commander Forged Alliance'\n";
    REQUIRE(read_fa_path_assignment(ours).has_value());
    CHECK(*read_fa_path_assignment(ours) ==
          "/Users/example/Supreme Commander Forged Alliance");

    // A quote of one kind inside a literal of the other is not a terminator.
    CHECK(*read_fa_path_assignment("fa_path = '/it\"s/here'\n") ==
          "/it\"s/here");
    CHECK(*read_fa_path_assignment("fa_path = \"/it's/here\"\n") ==
          "/it's/here");

    // Still malformed: an unterminated single-quoted literal.
    CHECK_FALSE(read_fa_path_assignment("fa_path = '/no/end\n").has_value());
}

TEST_CASE("discover returns empty on a host with no install",
          "[first-run][content][discovery]") {
    // On any computer: no error, whatever there is.
    using osc::content::discover;
    const auto fa = discover(osc::content::RootKind::ForgedAlliance);
    const auto faf = discover(osc::content::RootKind::FafData);
    // Each says how it was found, and those that can be used come first.
    for (const auto& c : fa)  CHECK_FALSE(c.how_found.empty());
    for (const auto& c : faf) CHECK_FALSE(c.how_found.empty());

    // And each is really there.
    for (const auto& c : fa)  CHECK(fs::is_directory(c.path));
    for (const auto& c : faf) CHECK(fs::is_directory(c.path));
    auto usable_first = [](const auto& v) {
        bool seen_unusable = false;
        for (const auto& c : v) {
            if (!c.validation.usable) seen_unusable = true;
            if (c.validation.usable && seen_unusable) return false;
        }
        return true;
    };
    CHECK(usable_first(fa));
    CHECK(usable_first(faf));
}

TEST_CASE("FAF's usual folder is in ProgramData on Windows, and there is none elsewhere",
          "[first-run][content][discovery]") {
    const fs::path data = fs::path(OSC_TEST_TMP_DIR) / "scratch" / "program data";
    std::error_code ec;
    fs::remove_all(data, ec);
    fs::create_directories(data);
    fs::copy(fixture("valid_faf_root"), data / "FAForever", fs::copy_options::recursive);
    const osc::test::ScopedEnv there("ProgramData", data.string().c_str());
#ifdef _WIN32
    CHECK(osc::content::usual_faf_folder() == data / "FAForever");
    const auto found = osc::content::discover(osc::content::RootKind::FafData);
    REQUIRE_FALSE(found.empty());
    CHECK(found[0].path == data / "FAForever");
    CHECK(found[0].validation.usable);
    const osc::test::ScopedEnv not_set("ProgramData", nullptr);
    CHECK(osc::content::usual_faf_folder() == fs::path("C:/ProgramData/FAForever"));
#else
    CHECK(osc::content::usual_faf_folder().empty());
#endif
}

#ifndef _WIN32
TEST_CASE("discover finds the folder of FAF's client and a second Steam library",
          "[first-run][content][discovery]") {
    // FAF's client keeps its data in ~/.faforever, on macOS and on Linux.
    const fs::path home = fs::path(OSC_TEST_TMP_DIR) / "scratch" / "a home";
    std::error_code ec;
    fs::remove_all(home, ec);
    fs::create_directories(home);
    fs::copy(fixture("valid_faf_root"), home / ".faforever", fs::copy_options::recursive);
    const fs::path library = home / "library";
    const fs::path game = library / "steamapps" / "common" / "Supreme Commander Forged Alliance";
    fs::create_directories(game.parent_path());
    fs::copy(fixture("valid_fa_root"), game, fs::copy_options::recursive);
#ifdef __APPLE__
    const fs::path steam = home / "Library" / "Application Support" / "Steam";
#else
    const fs::path steam = home / ".local" / "share" / "Steam";
#endif
    fs::create_directories(steam / "config");
    std::ofstream(steam / "config" / "libraryfolders.vdf")
        << "\"libraryfolders\" { \"0\" { \"path\" \"" << library.string() << "\" } }\n";

    const char* had = std::getenv("HOME");
    const std::string before = had ? had : "";
    ::setenv("HOME", home.c_str(), 1);
    const auto faf = osc::content::discover(osc::content::RootKind::FafData);
    const auto fa = osc::content::discover(osc::content::RootKind::ForgedAlliance);
    ::setenv("HOME", before.c_str(), 1);

    REQUIRE(faf.size() == 1);
    CHECK(faf[0].path == home / ".faforever");
    CHECK(faf[0].validation.usable);
    REQUIRE(fa.size() == 1);
    CHECK(fa[0].path == game);
    CHECK(fa[0].validation.usable);
}
#endif
