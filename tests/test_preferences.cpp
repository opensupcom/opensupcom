#include <catch2/catch_test_macros.hpp>
#include "core/preferences.hpp"
#include "lua/lua_state.hpp"
#include "lua/moho_bindings.hpp"
#include "ui/ui_control.hpp"
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <nlohmann/json.hpp>

extern "C" {
#include <lua.h>
}

TEST_CASE("Preferences get/set with defaults", "[preferences]") {
    osc::core::Preferences prefs;
    // Without a file it is what was given.
    REQUIRE(prefs.get_string("nonexistent", "fallback") == "fallback");
    REQUIRE(prefs.get_float("nonexistent", 3.14f) == 3.14f);
    REQUIRE(prefs.get_bool("nonexistent", true) == true);

    prefs.set_string("name", "test");
    REQUIRE(prefs.get_string("name", "") == "test");

    prefs.set_float("volume", 0.8f);
    REQUIRE(prefs.get_float("volume", 0.0f) == 0.8f);

    prefs.set_bool("fullscreen", false);
    REQUIRE(prefs.get_bool("fullscreen", true) == false);
}

TEST_CASE("Preferences save and load roundtrip", "[preferences]") {
    namespace fs = std::filesystem;
    auto tmp = fs::temp_directory_path() / "osc_test_prefs.json";

    {
        osc::core::Preferences prefs;
        prefs.set_string("map", "SCMP_009");
        prefs.set_float("zoom", 120.5f);
        prefs.set_bool("fog", true);
        prefs.save(tmp.string());
    }
    {
        osc::core::Preferences prefs;
        prefs.load(tmp.string());
        REQUIRE(prefs.get_string("map", "") == "SCMP_009");
        REQUIRE(prefs.get_float("zoom", 0.0f) == 120.5f);
        REQUIRE(prefs.get_bool("fog", false) == true);
    }

    fs::remove(tmp);
}

TEST_CASE("an option of the player is read from the profile in use", "[preferences]") {
    osc::core::Preferences prefs;
    CHECK(prefs.get_option("show_attached_unit_lifebars", true));
    prefs.set_table("profile.profiles", nlohmann::json::parse(
        R"([{"options": {"show_attached_unit_lifebars": true}},
            {"options": {"show_attached_unit_lifebars": false}}])"));
    CHECK(prefs.get_option("show_attached_unit_lifebars", true)); // no profile in use
    prefs.set_int("profile.current", 2);
    CHECK_FALSE(prefs.get_option("show_attached_unit_lifebars", true));
    prefs.set_int("profile.current", 1);
    CHECK(prefs.get_option("show_attached_unit_lifebars", false));
    CHECK_FALSE(prefs.get_option("another", false));
}

TEST_CASE("Preferences nested keys with dot notation", "[preferences]") {
    osc::core::Preferences prefs;
    prefs.set_string("options.graphics.quality", "high");
    REQUIRE(prefs.get_string("options.graphics.quality", "") == "high");
}

TEST_CASE("Preferences table values round-trip through save/load",
          "[preferences]") {
    namespace fs = std::filesystem;
    auto tmp = fs::temp_directory_path() / "osc_test_prefs_tables.json";

    nlohmann::json profile = {
        {"current", 1},
        {"profiles", nlohmann::json::array({
            {{"Name", "Player"},
             {"options", {{"foo", 1}, {"nested", {{"a", {1, 2}}}}}}},
            {{"Name", "AI"}, {"MenuTutorialPrompt", true}},
        })},
    };

    {
        osc::core::Preferences prefs;
        prefs.set_table("profile", profile);
        prefs.set_string("map", "SCMP_009");
        prefs.save(tmp.string());
    }
    {
        osc::core::Preferences prefs;
        prefs.load(tmp.string());

        nlohmann::json out;
        REQUIRE(prefs.get_table("profile", out));
        REQUIRE(out == profile);

        // A whole tree of tables.
        nlohmann::json profiles;
        REQUIRE(prefs.get_table("profile", profiles));
        REQUIRE(profiles["profiles"].size() == 2);
        REQUIRE(profiles["profiles"][0]["options"]["nested"]["a"][1] == 2);

        // Scalars alongside tables still load.
        REQUIRE(prefs.get_string("map", "") == "SCMP_009");
    }

    fs::remove(tmp);
}

TEST_CASE("Preferences scalar set clears table under same key",
          "[preferences]") {
    osc::core::Preferences prefs;
    prefs.set_table("profile", nlohmann::json::object({{"current", 1}}));
    prefs.set_float("profile", 2.0f);
    nlohmann::json out;
    REQUIRE_FALSE(prefs.get_table("profile", out));
    REQUIRE(prefs.get_float("profile", 0.0f) == 2.0f);
}

TEST_CASE("Preferences dotted writes compose into a nested tree (retail pattern)",
          "[preferences]") {
    // As the scripts do it: written in two parts, and read as one.
    osc::core::Preferences prefs;
    prefs.set_int("profile.current", 2);
    prefs.set_table("profile.profiles",
                    nlohmann::json::array({{{"Name", "A"}}, {{"Name", "B"}}}));

    nlohmann::json profile;
    REQUIRE(prefs.get_table("profile", profile));
    REQUIRE(profile["current"] == 2);
    REQUIRE(profile["profiles"].size() == 2);
    REQUIRE(profile["profiles"][1]["Name"] == "B");

    // By a path with points.
    nlohmann::json profiles;
    REQUIRE(prefs.get_table("profile.profiles", profiles));
    REQUIRE(profiles.size() == 2);
    REQUIRE(prefs.get_int("profile.current", 0) == 2);
}

TEST_CASE("DebugFacilitiesEnabled is a preference, off unless it is set", "[preferences][lua]") {
    osc::lua::LuaState lua;
    osc::ui::UIControlRegistry ui_registry;
    osc::lua::register_ui_bindings(lua, ui_registry);
    osc::core::Preferences prefs;
    lua_State* L = lua.raw();
    lua_pushstring(L, "__osc_preferences");
    lua_pushlightuserdata(L, &prefs);
    lua_rawset(L, LUA_REGISTRYINDEX);
    const auto r = lua.do_string(R"(
        assert(DebugFacilitiesEnabled() == false)
        SetPreference('debug.enable_debug_facilities', true)
        assert(DebugFacilitiesEnabled() == true)
    )");
    if (!r) INFO(r.error().message);
    CHECK(r.ok());
}

TEST_CASE("Preference bindings: table set/get + SavePreferences round-trip",
          "[preferences][lua]") {
    namespace fs = std::filesystem;
    auto tmp = fs::temp_directory_path() / "osc_test_prefs_binding.json";

    osc::lua::LuaState lua;
    osc::ui::UIControlRegistry ui_registry;
    osc::lua::register_ui_bindings(lua, ui_registry);

    osc::core::Preferences prefs;
    lua_State* L = lua.raw();
    lua_pushstring(L, "__osc_preferences");
    lua_pushlightuserdata(L, &prefs);
    lua_rawset(L, LUA_REGISTRYINDEX);
    lua_pushstring(L, "__osc_preferences_path");
    lua_pushstring(L, tmp.string().c_str());
    lua_rawset(L, LUA_REGISTRYINDEX);

    // As prefs.lua does it. The scripts count from 1.
    auto r = lua.do_string(R"(
        SetPreference('profile', {
            current = 1,
            profiles = {
                { Name = 'Player', options = { foo = 1, nested = { a = {1, 2} } } },
            },
        })
        -- as SetToCurrentProfile does it
        local profile = GetPreference('profile')
        assert(type(profile) == 'table', 'profile must come back as table')
        profile.profiles[profile.current].options.foo = 99
        SetPreference('profile', profile)
        SavePreferences()
    )");
    if (!r) printf("E2E lua error: %s\n", r.error().message.c_str());
    REQUIRE(r.ok());
    osc::core::Preferences reloaded;
    reloaded.load(tmp.string());
    nlohmann::json out;
    REQUIRE(reloaded.get_table("profile", out));
    REQUIRE(out["current"] == 1);
    REQUIRE(out["profiles"].size() == 1);
    REQUIRE(out["profiles"][0]["Name"] == "Player");
    REQUIRE(out["profiles"][0]["options"]["foo"] == 99);
    REQUIRE(out["profiles"][0]["options"]["nested"]["a"][1] == 2);

    fs::remove(tmp);
}

namespace {
std::string text_of(const std::filesystem::path& file) {
    std::ifstream in(file, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), {}};
}
} // namespace

TEST_CASE("settings that cannot be read are kept, and a save is whole or not at all",
          "[preferences]") {
    namespace fs = std::filesystem;
    const fs::path dir = fs::temp_directory_path() / "osc_test_prefs_kept";
    fs::remove_all(dir);
    fs::create_directories(dir);
    const fs::path file = dir / "Game.prefs";
    const fs::path kept = dir / "Game.prefs.unreadable";
    const auto write = [&](const std::string& text) {
        std::ofstream(file, std::ios::binary | std::ios::trunc) << text;
    };

    SECTION("the original game's, a cut off one, and one that is no object") {
        int copies = 0;
        for (const std::string text : {"profile = {\n    Name = 'Ren\xE9',\n}\n",
                                       "{\"profile\": {\"Name\": \"Ren\xE9\"}}",
                                       "{\"profile\": {\"current\": 1, \"profi", "[1, 2]", ""}) {
            INFO(text);
            write(text);
            osc::core::Preferences prefs;
            prefs.load(file.string());
            prefs.set_int("profile.current", 2);
            prefs.save(file.string());
            const fs::path copy =
                ++copies == 1 ? kept : fs::path(kept.string() + std::to_string(copies));
            CHECK(text_of(copy) == text);
            osc::core::Preferences again;
            again.load(file.string()); // ours now: no further copy
            CHECK(again.get_int("profile.current", 0) == 2);
            CHECK(std::distance(fs::directory_iterator(dir), {}) == copies + 1);
        }
    }
    SECTION("one that cannot even be copied is left alone") {
        write("not json");
        fs::permissions(file, fs::perms::none);
        osc::core::Preferences prefs;
        prefs.load(file.string());
        prefs.save(file.string());
        fs::permissions(file, fs::perms::owner_all);
        CHECK(text_of(file) == "not json");
    }
    SECTION("the old file stays when the new one cannot be written") {
        write("{\"volume\": 1}");
        osc::core::Preferences prefs;
        prefs.load(file.string());
        prefs.set_int("volume", 2);
        fs::create_directories(fs::path(file.string() + ".new")); // in the way
        prefs.save(file.string());
        CHECK(text_of(file) == "{\"volume\": 1}");
        fs::remove(fs::path(file.string() + ".new"));
        prefs.save(file.string());
        CHECK(text_of(file) != "{\"volume\": 1}");
        CHECK(std::distance(fs::directory_iterator(dir), {}) == 1); // nothing left beside it
    }
    SECTION("nothing is written when nothing changed") {
        osc::core::Preferences prefs;
        prefs.set_int("volume", 2);
        prefs.save(file.string());
        const auto long_ago = fs::file_time_type::clock::now() - std::chrono::hours(24);
        fs::last_write_time(file, long_ago);
        osc::core::Preferences next;
        next.load(file.string());
        next.set_int("volume", 2);
        next.save(file.string());
        CHECK((fs::last_write_time(file) == long_ago)); // a time of 128 bits cannot be printed
        next.set_int("volume", 3);
        next.save(file.string());
        CHECK((fs::last_write_time(file) != long_ago));
    }
    fs::remove_all(dir);
}

TEST_CASE("a name that is not UTF-8 is saved, and does not end the program", "[preferences][lua]") {
    namespace fs = std::filesystem;
    const fs::path file = fs::temp_directory_path() / "osc_test_prefs_latin1.json";
    fs::remove(file);

    osc::lua::LuaState lua;
    osc::ui::UIControlRegistry ui_registry;
    osc::lua::register_ui_bindings(lua, ui_registry);
    osc::core::Preferences prefs;
    lua_State* L = lua.raw();
    lua_pushstring(L, "__osc_preferences");
    lua_pushlightuserdata(L, &prefs);
    lua_rawset(L, LUA_REGISTRYINDEX);
    lua_pushstring(L, "__osc_preferences_path");
    lua_pushstring(L, file.string().c_str());
    lua_rawset(L, LUA_REGISTRYINDEX);

    // What the lobby does at Launch with a map whose author wrote its name in Latin-1.
    REQUIRE(lua.do_string(R"(
        SetPreference('profile', {
            current = 1,
            profiles = {{
                Name = 'Ren\233',
                options = {vsync = 1, note = 'caf\233'},
                LobbyPresets = {{MapName = 'Vall\233e', ['cl\233'] = 2}},
            }},
        })
        SetPreference('LastScenario', '/maps/vall\233e/vall\233e_scenario.lua')
        SavePreferences()
        SavePreferences()
    )").ok());

    osc::core::Preferences again;
    again.load(file.string());
    const std::string e = "\xEF\xBF\xBD"; // the character that says "one was here"
    nlohmann::json out;
    REQUIRE(again.get_table("profile", out));
    const auto& profile = out["profiles"][0];
    CHECK(profile["Name"] == "Ren" + e);
    CHECK(profile["options"]["note"] == "caf" + e);
    CHECK(profile["options"]["vsync"] == 1);
    CHECK(profile["LobbyPresets"][0]["MapName"] == "Vall" + e + "e");
    CHECK(profile["LobbyPresets"][0]["cl" + e] == 2);
    CHECK(again.get_string("LastScenario", "") == "/maps/vall" + e + "e/vall" + e + "e_scenario.lua");
    CHECK_FALSE(fs::exists(file.string() + ".unreadable"));

    // A place that cannot be written to is said, not thrown.
    prefs.set_int("profile.current", 2);
    CHECK_NOTHROW(prefs.save((fs::path("/no/such/folder") / "Game.prefs").string()));
    fs::remove(file);
}
