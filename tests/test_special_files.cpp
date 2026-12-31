// Saved games and replays, as the browsers of the interface show them: GetSpecialFiles,
// GetSpecialFileInfo, GetSpecialFilePath and others. A wrong table would not be an error but an
// empty browser, so what the scripts do with the answers is done here, too.
#include <catch2/catch_test_macros.hpp>

#include <chrono>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <vector>

#include "audio/sound_manager.hpp"
#include "core/preferences.hpp"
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

/// In a folder of its own, by __osc_user_dir, so that nobody's own files are touched.
struct SpecialFilesFixture {
    osc::lua::LuaState lua;
    osc::sim::SimState sim{lua.raw(), nullptr};
    osc::ui::UIControlRegistry registry;
    fs::path root;

    explicit SpecialFilesFixture(const std::string& name) {
        root = fs::path(OSC_TEST_TMP_DIR) / ("special-files-" + name);
        std::error_code ec;
        fs::remove_all(root, ec);
        fs::create_directories(root, ec);

        osc::lua::register_moho_bindings(lua, sim);
        osc::lua::register_ui_bindings(lua, registry);
        // In the program's order: the simple answers only fill gaps.
        osc::lua::register_front_end_fallback_bindings(lua);

        lua_State* L = lua.raw();
        lua_pushstring(L, "__osc_user_dir");
        lua_pushstring(L, root.string().c_str());
        lua_rawset(L, LUA_REGISTRYINDEX);
    }

    /// One in its folder, with its ending.
    void make_file(const std::string& folder, const std::string& profile,
                   const std::string& basename, const std::string& extension,
                   const std::string& body = "x") {
        std::error_code ec;
        fs::create_directories(root / folder / profile, ec);
        std::ofstream f(root / folder / profile /
                        (basename + "." + extension));
        f << body;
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

    /// The message of an error, or "" when there was none.
    std::string run_expect_error(const char* chunk) {
        lua_State* L = lua.raw();
        if (luaL_loadbuffer(L, chunk, std::strlen(chunk), "=test") != 0 ||
            lua_pcall(L, 0, 0, 0) != 0) {
            std::string msg = lua_tostring(L, -1) ? lua_tostring(L, -1)
                                                  : "(no message)";
            lua_pop(L, 1);
            return msg;
        }
        return "";
    }

    std::string global_string(const char* name) {
        lua_State* L = lua.raw();
        lua_pushstring(L, name);
        lua_rawget(L, LUA_GLOBALSINDEX);
        std::string out = lua_isstring(L, -1) ? lua_tostring(L, -1) : "";
        lua_pop(L, 1);
        return out;
    }

    double global_number(const char* name) {
        lua_State* L = lua.raw();
        lua_pushstring(L, name);
        lua_rawget(L, LUA_GLOBALSINDEX);
        double out = lua_isnumber(L, -1) ? lua_tonumber(L, -1) : -1.0;
        lua_pop(L, 1);
        return out;
    }
};

// -- What the scripts do with it --
// As filepicker.lua does it, written again with no more than the tests below need.
constexpr const char* kRepopulateList = R"LUA(
local function add(rows, profile, names)
    for _, name in names do
        table.insert(rows, {profile, name})
    end
end

local function key(self, row)
    if self._sortby == 'name' then return row[2] end
    if self._sortby == 'profile' then return row[1] end
    return GetSpecialFileInfo(row[1], row[2], self._fileType).TimeStamp
end

function RepopulateList(self)
    local answer = GetSpecialFiles(self._fileType)
    local rows = {}
    if self._onlyMine then
        local mine = answer.files[self._profileName]
        if mine then add(rows, self._profileName, mine) end
    else
        for profile, names in answer.files do add(rows, profile, names) end
    end
    table.sort(rows, function(x, y)
        local kx, ky = key(self, x), key(self, y)
        if self._ascending then return kx < ky end
        return kx > ky
    end)
    self._currentDir, self._currentExt = answer.directory, answer.extension
    self._currentFiles = rows
end

-- The text of a row. Even with a list, every VISIBLE row asks for the file's
-- info and indexes WriteTime at once, without looking whether it is there.
function RowText(self, row)
    local at = GetSpecialFileInfo(row[1], row[2], self._fileType).WriteTime
    return string.format('%02d/%02d/%02d %02d:%02d:%02d', at.month, at.mday,
                         at.year, at.hour, at.minute, at.second)
end

-- The path that saveload.lua and replay.lua hand to the engine is put together
-- here; gamemain.lua's QuickSave asks GetSpecialFilePath for it instead.
function GetFileInfo(self, name)
    local folder = self._currentDir .. self._profileName .. "/"
    return {fspec = folder .. name .. "." .. self._currentExt}
end
)LUA";

} // namespace

TEST_CASE("filepicker's RepopulateList runs on a profile with no saves",
          "[special-files][ui]") {
    // A new installation: no folders at all.
    SpecialFilesFixture f("empty");
    f.run(kRepopulateList);
    f.run(R"LUA(
        local self = {_fileType = 'SaveGame', _onlyMine = true,
                      _profileName = 'Default', _sortby = 'name',
                      _ascending = true}
        RepopulateList(self)
        DIR = self._currentDir
        EXT = self._currentExt
        COUNT = table.getn(self._currentFiles)
    )LUA");

    // Retail's own folder and ending (Moho 0x0048a940, 0x0048a9d0).
    REQUIRE(f.global_number("COUNT") == 0);
    REQUIRE(f.global_string("EXT") == "SCFASaveGame");
    REQUIRE(f.global_string("DIR") ==
            (f.root / "savegames").generic_string() + "/");
    // With a slash at the end, because the script joins directory .. profile .. "/".
    REQUIRE(f.global_string("DIR").back() == '/');
}

TEST_CASE("filepicker lists real saves and renders each row's date",
          "[special-files][ui]") {
    SpecialFilesFixture f("saves");
    f.make_file("savegames", "Default", "autosave", "SCFASaveGame");
    f.make_file("savegames", "Default", "seton showdown", "SCFASaveGame");
    // Games saved in the campaign are in the same folder with another ending.
    f.make_file("savegames", "Default", "op1", "SCFACampaignSave");
    // Another player's.
    f.make_file("savegames", "Someone Else", "theirs", "SCFASaveGame");

    f.run(kRepopulateList);
    f.run(R"LUA(
        local self = {_fileType = 'SaveGame', _onlyMine = true,
                      _profileName = 'Default', _sortby = 'name',
                      _ascending = true}
        RepopulateList(self)
        COUNT = table.getn(self._currentFiles)
        FIRST = self._currentFiles[1][2]
        SECOND = self._currentFiles[2][2]
        OWNER = self._currentFiles[1][1]
        DATE = RowText(self, self._currentFiles[1])
        FSPEC = GetFileInfo(self, FIRST).fspec

        local all = {_fileType = 'SaveGame', _onlyMine = false,
                     _profileName = 'Default', _sortby = 'profile',
                     _ascending = true}
        RepopulateList(all)
        ALLCOUNT = table.getn(all._currentFiles)

        local camp = {_fileType = 'CampaignSave', _onlyMine = true,
                      _profileName = 'Default', _sortby = 'name',
                      _ascending = true}
        RepopulateList(camp)
        CAMPCOUNT = table.getn(camp._currentFiles)
        CAMPNAME = camp._currentFiles[1][2]
    )LUA");

    // Two of them, without the ending, which the script adds itself.
    REQUIRE(f.global_number("COUNT") == 2);
    REQUIRE(f.global_string("FIRST") == "autosave");
    REQUIRE(f.global_string("SECOND") == "seton showdown");
    REQUIRE(f.global_string("OWNER") == "Default");

    // By filepicker.lua's own format. The month counts from 1, and the year is the whole one.
    const std::string date = f.global_string("DATE");
    // "MM/DD/YYYY HH:MM:SS".
    REQUIRE(date.size() == 19);
    REQUIRE(date.substr(2, 1) == "/");
    REQUIRE(date.substr(5, 1) == "/");
    const int year = std::atoi(date.substr(6, 4).c_str());
    REQUIRE(year >= 2020);        // full year, not tm_year and not 2 digits
    const int month = std::atoi(date.substr(0, 2).c_str());
    REQUIRE(month >= 1);
    REQUIRE(month <= 12);

    // Everybody's.
    REQUIRE(f.global_number("ALLCOUNT") == 3);

    // The campaign's are a list of their own.
    REQUIRE(f.global_number("CAMPCOUNT") == 1);
    REQUIRE(f.global_string("CAMPNAME") == "op1");

    REQUIRE(f.global_string("FSPEC") ==
            (f.root / "savegames" / "Default" / "autosave.SCFASaveGame")
                .generic_string());
}

TEST_CASE("GetSpecialFilePath agrees with the path filepicker builds itself",
          "[special-files][ui]") {
    // A quick save goes by GetSpecialFilePath, and the browser by its own joining: both have to
    // be the same place.
    SpecialFilesFixture f("path-agreement");
    f.run(kRepopulateList);
    f.run(R"LUA(
        local self = {_fileType = 'SaveGame', _onlyMine = true,
                      _profileName = 'Default', _sortby = 'name',
                      _ascending = true}
        RepopulateList(self)
        SCRIPT_PATH = GetFileInfo(self, 'quicksave').fspec
        ENGINE_PATH = GetSpecialFilePath('Default', 'quicksave', 'SaveGame')

        local rep = {_fileType = 'Replay', _onlyMine = true,
                     _profileName = 'Default', _sortby = 'name',
                     _ascending = true}
        RepopulateList(rep)
        REPLAY_SCRIPT = GetFileInfo(rep, 'lastgame').fspec
        REPLAY_ENGINE = GetSpecialFilePath('Default', 'lastgame', 'Replay')
    )LUA");

    REQUIRE(f.global_string("SCRIPT_PATH") == f.global_string("ENGINE_PATH"));
    REQUIRE(f.global_string("REPLAY_SCRIPT") == f.global_string("REPLAY_ENGINE"));
    // Ours for replays, whose format is another than the original's.
    REQUIRE(f.global_string("REPLAY_ENGINE") ==
            (f.root / "replays" / "Default" / "lastgame.OSCReplay")
                .generic_string());
}

TEST_CASE("GetSpecialFileInfo is the overwrite guard: nil when absent",
          "[special-files][ui]") {
    // The scripts ask by it whether a file is there, before they replace one: nil if not.
    SpecialFilesFixture f("overwrite-guard");
    f.make_file("savegames", "Default", "exists", "SCFASaveGame", "hello");

    f.run(R"LUA(
        PRESENT = GetSpecialFileInfo('Default', 'exists', 'SaveGame') and true or false
        ABSENT  = GetSpecialFileInfo('Default', 'nope', 'SaveGame') and true or false
        NOPROFILE = GetSpecialFileInfo('Nobody', 'exists', 'SaveGame') and true or false
        local info = GetSpecialFileInfo('Default', 'exists', 'SaveGame')
        SIZE = info.SizeBytes
        FOLDER = info.IsFolder and 1 or 0
        STAMP = info.TimeStamp
    )LUA");

    lua_State* L = f.lua.raw();
    lua_pushstring(L, "PRESENT");
    lua_rawget(L, LUA_GLOBALSINDEX);
    REQUIRE(lua_toboolean(L, -1) == 1);
    lua_pop(L, 1);
    lua_pushstring(L, "ABSENT");
    lua_rawget(L, LUA_GLOBALSINDEX);
    REQUIRE(lua_toboolean(L, -1) == 0);
    lua_pop(L, 1);
    lua_pushstring(L, "NOPROFILE");
    lua_rawget(L, LUA_GLOBALSINDEX);
    REQUIRE(lua_toboolean(L, -1) == 0);
    lua_pop(L, 1);

    REQUIRE(f.global_number("SIZE") == 5);
    REQUIRE(f.global_number("FOLDER") == 0);
    // TimeStamp is a text of 16 digits, as in retail, so that comparing texts compares times.
    REQUIRE(f.global_string("STAMP").size() == 16);
}

TEST_CASE("RemoveSpecialFile deletes nothing outside the folder of its type",
          "[special-files][sandbox]") {
    SpecialFilesFixture f("remove");
    f.make_file("replays", "Default", "mine", "OSCReplay");
    f.make_file("replays", "Default", "kept", "OSCReplay");
    f.make_file("elsewhere", "someone", "theirs", "OSCReplay");
    f.make_file("", "", "beside", "OSCReplay");
    const auto theirs = f.root / "elsewhere" / "someone" / "theirs.OSCReplay";
    REQUIRE(fs::exists(theirs));
    REQUIRE(fs::exists(f.root / "beside.OSCReplay"));

    f.run(("ABSOLUTE = [[" + (f.root / "elsewhere" / "someone").generic_string() + "]]").c_str());
    f.run(R"LUA(
        RemoveSpecialFile('Default', 'mine', 'Replay')
        RemoveSpecialFile('../elsewhere/someone', 'theirs', 'Replay')
        RemoveSpecialFile('Default', '../../elsewhere/someone/theirs', 'Replay')
        RemoveSpecialFile(ABSOLUTE, 'theirs', 'Replay')
        RemoveSpecialFile('Default', ABSOLUTE .. '/theirs', 'Replay')
        RemoveSpecialFile('..', 'beside', 'Replay')
        RemoveSpecialFile('Default', '..\\..\\beside', 'Replay')
    )LUA");
    CHECK_FALSE(fs::exists(f.root / "replays" / "Default" / "mine.OSCReplay"));
    CHECK(fs::exists(f.root / "replays" / "Default" / "kept.OSCReplay"));
    CHECK(fs::exists(theirs));
    CHECK(fs::exists(f.root / "beside.OSCReplay"));
}

TEST_CASE("RemoveProfileDirectories puts away the folders of one profile and no other",
          "[special-files][sandbox]") {
    SpecialFilesFixture f("remove-profile");
    f.make_file("savegames", "J\xc3\xb6rg \xc3\x85kesson", "a", "SCFASaveGame");
    f.make_file("replays", "J\xc3\xb6rg \xc3\x85kesson", "b", "OSCReplay");
    f.make_file("replays", "Somebody Else", "c", "OSCReplay");
    f.make_file("x", "", "beside", "OSCReplay");
    // What it says goes to the game's dialog, which is a script.
    f.run("function GetFrame() end "
          "function import() return { QuickDialog = function(_, text) SAID = text end } end "
          "function Remove(name) SAID = 'nothing' RemoveProfileDirectories(name) return SAID end");
    static std::vector<fs::path> trashed;
    trashed.clear();
    auto* const before = osc::lua::set_trash([](const fs::path& folder) {
        trashed.push_back(folder);
        std::error_code ec;
        return fs::remove_all(folder, ec) > 0;
    });

    // Ways out of the two folders, the folders themselves, and names that hide one.
    f.run(("ABSOLUTE = [[" + (f.root / "x").generic_string() + "]]").c_str());
    f.run(R"LUA(
        for _, name in {'../x', '..', '.', '', '../replays/Somebody Else', '..\\x', ABSOLUTE,
                        'C:x', 'x/../Somebody Else', 'Somebody Else\0', 'Somebody Else/', 'Somebody Else.',
                        'Somebody Else ', ' ', '...'} do
            local said = Remove(name)
            if not string.find(said, 'Nothing was removed') then
                error('"' .. name .. '": ' .. said)
            end
        end
    )LUA");
    CHECK(trashed.empty());

    f.run("SAID_NONE = Remove('Nobody')");
    CHECK(f.global_string("SAID_NONE").find("Nothing to remove") == 0);
    CHECK(trashed.empty());

    // A link is not a folder of the profile's, wherever it leads.
    std::error_code ec;
    fs::create_directory_symlink(f.root / "x", f.root / "replays" / "Linked", ec);
    if (!ec) {
        f.run("Remove('Linked')");
        CHECK(trashed.empty());
    }

    f.run("SAID_BOTH = Remove('J\xc3\xb6rg \xc3\x85kesson')");
    CHECK(f.global_string("SAID_BOTH") == "nothing");
    CHECK(trashed.size() == 2);
    CHECK_FALSE(fs::exists(f.root / "savegames" / fs::path("J\xc3\xb6rg \xc3\x85kesson")));
    CHECK_FALSE(fs::exists(f.root / "replays" / fs::path("J\xc3\xb6rg \xc3\x85kesson")));
    CHECK(fs::exists(f.root / "replays" / "Somebody Else" / "c.OSCReplay"));
    CHECK(fs::exists(f.root / "x" / "beside.OSCReplay"));

    // Two profiles, one folder. The disk decides: "Åsa" and "åsa" are the same to macOS and
    // Windows, and the game lets both be made.
    osc::core::Preferences prefs;
    lua_State* L = f.lua.raw();
    lua_pushstring(L, "__osc_preferences");
    lua_pushlightuserdata(L, &prefs);
    lua_rawset(L, LUA_REGISTRYINDEX);
    f.make_file("replays", "\xc3\x85sa", "d", "OSCReplay");
    trashed.clear();
    f.run("SetPreference('profile.profiles', {{Name = 'Player'}, {Name = '\xc3\xa5sa'}, {Name = 'Somebody Else'}}) "
          "SAID_SHARED = Remove('\xc3\x85sa') SAID_LIVING = Remove('Somebody Else')");
    if (fs::exists(f.root / "replays" / "\xc3\xa5sa")) {
        CHECK(f.global_string("SAID_SHARED").find("same folder") != std::string::npos);
        CHECK(trashed.empty());
        CHECK(fs::exists(f.root / "replays" / "\xc3\x85sa" / "d.OSCReplay"));
    }
    CHECK(f.global_string("SAID_LIVING").find("same folder") != std::string::npos);
    CHECK(fs::exists(f.root / "replays" / "Somebody Else" / "c.OSCReplay"));
    f.run("SetPreference('profile.profiles', {{Name = 'Player'}})");

    // Without a trash nothing goes, and the player is told where it is.
    osc::lua::set_trash(nullptr);
    f.run("SAID_LEFT = Remove('Somebody Else')");
    CHECK(f.global_string("SAID_LEFT").find("still there") != std::string::npos);
    CHECK(f.global_string("SAID_LEFT").find("Somebody Else") != std::string::npos);
    CHECK(fs::exists(f.root / "replays" / "Somebody Else" / "c.OSCReplay"));
    osc::lua::set_trash(before);
}

TEST_CASE("the last match goes into the folder of the profile that is in use", "[special-files]") {
    SpecialFilesFixture f("last-match");
    osc::core::Preferences prefs;
    lua_State* L = f.lua.raw();
    CHECK(osc::lua::last_replay_file(L) == f.root / "replays" / "Player" / "LastGame.OSCReplay");
    lua_pushstring(L, "__osc_preferences");
    lua_pushlightuserdata(L, &prefs);
    lua_rawset(L, LUA_REGISTRYINDEX);
    f.run("SetPreference('profile', {current = 2, profiles = {{Name = 'One'}, {Name = 'Max M'}, {Name = '../x'}}})");
    CHECK(osc::lua::last_replay_file(L) == f.root / "replays" / "Max M" / "LastGame.OSCReplay");
    f.run("SetPreference('profile.current', 3)");
    CHECK(osc::lua::last_replay_file(L).empty());
}

TEST_CASE("the last match has the name that the scripts protect, in any language", "[special-files]") {
    SpecialFilesFixture f("last-match-name");
    const auto name = [&] { return osc::lua::last_replay_file(f.lua.raw()).filename().string(); };
    f.run("function LOC(text) return text == '<LOC Engine0030>LastGame' and 'Letztes Spiel' or text end");
    CHECK(name() == "Letztes Spiel.OSCReplay");
    f.run("function LOC(text) return 'a/b' end"); // no name of a file
    CHECK(name() == "LastGame.OSCReplay");
    f.run("function LOC(text) error('no texts') end");
    CHECK(name() == "LastGame.OSCReplay");
}

namespace {
/// Says what the player is told, in place of the game's dialog.
constexpr const char* kTold = R"LUA(
    TOLD = ''
    function GetFrame() end
    function import() return {QuickDialog = function(_, text) TOLD = TOLD .. text end} end
)LUA";

struct Recorder final : osc::sim::MatchRecorder {
    std::vector<fs::path>& copies;
    bool works = true;
    explicit Recorder(std::vector<fs::path>& to) : copies(to) {}
    void sent(osc::u32, const osc::sim::SimInput&) override {}
    void ticked(const osc::sim::SimState&) override {}
    void left() override {}
    bool copy_to(const fs::path& file) const override {
        copies.push_back(file);
        return works;
    }
};
} // namespace

TEST_CASE("a replay that cannot be played says why, and only once", "[special-files]") {
    SpecialFilesFixture f("launch-replay");
    f.run(kTold);
    // As replay.lua:66, which has a dialog of its own for a no.
    const char* click = "THEIRS = LaunchReplaySession('x/Mine.OSCReplay') == true and 'played' or 'their dialog'";

    f.run(click); // nobody there to start a match
    CHECK(f.global_string("THEIRS") == "their dialog");

    std::string asked;
    osc::lua::set_replay_opener([&](const std::string& file) { return asked = file, std::string(); });
    f.run(click);
    CHECK(asked == "x/Mine.OSCReplay");
    CHECK(f.global_string("THEIRS") == "played");
    CHECK(f.global_string("TOLD").empty());

    f.run("THEIRS = 'nothing'");
    osc::lua::set_replay_opener([](const std::string&) { return std::string("Mine is damaged."); });
    CHECK(f.run_expect_error(click).find("Mine is damaged.") != std::string::npos);
    CHECK(f.global_string("THEIRS") == "nothing");
    CHECK(f.global_string("TOLD") == "Mine is damaged.");
    osc::lua::set_replay_opener({});
}

TEST_CASE("the match on the screen is saved under a name of the player's", "[special-files][sandbox]") {
    SpecialFilesFixture f("copy-replay");
    f.run(kTold);
    const auto told = [&] {
        const auto text = f.global_string("TOLD");
        f.run("TOLD = ''");
        return text;
    };
    f.make_file("replays", "Player", "LastGame", "OSCReplay");
    f.run("CopyCurrentReplay('Player', 'Mine')"); // of the match before, but not of this one
    CHECK_FALSE(told().empty());

    std::vector<fs::path> copies;
    auto recorder = std::make_unique<Recorder>(copies);
    auto& works = recorder->works;
    f.sim.set_recorder(std::move(recorder));
    f.run("CopyCurrentReplay('Player', 'Mine')");
    CHECK(copies == std::vector{f.root / "replays" / "Player" / "Mine.OSCReplay"});
    CHECK(told().empty());

    copies.clear();
    for (const char* call : {"CopyCurrentReplay('Player', 'LastGame')", "CopyCurrentReplay('Player', '../x')",
                             "CopyCurrentReplay('..', 'x')", "CopyCurrentReplay('Player', '')"}) {
        CAPTURE(call);
        f.run(call);
        CHECK(copies.empty());
        CHECK_FALSE(told().empty());
    }
    works = false;
    f.run("CopyCurrentReplay('Player', 'Mine')");
    CHECK_FALSE(told().empty());
}

TEST_CASE("a file from the list goes into the trash, if there is one", "[special-files]") {
    SpecialFilesFixture f("trash-file");
    f.run(kTold);
    f.make_file("replays", "Player", "old", "OSCReplay");
    const auto file = f.root / "replays" / "Player" / "old.OSCReplay";
    static fs::path trashed;
    const auto before = osc::lua::set_trash([](const fs::path& what) { return trashed = what, true; });
    f.run("RemoveSpecialFile('Player', 'old', 'Replay')");
    CHECK(trashed == file);
    osc::lua::set_trash([](const fs::path&) { return false; });
    f.run("RemoveSpecialFile('Player', 'old', 'Replay')");
    osc::lua::set_trash(before);
    CHECK(fs::exists(file));
    CHECK(f.global_string("TOLD").find("still there") != std::string::npos);
}

TEST_CASE("the date-sort comparator orders rows by write time",
          "[special-files][ui]") {
    // Sorted by date, as the browser does it.
    SpecialFilesFixture f("date-sort");
    f.make_file("savegames", "Default", "older", "SCFASaveGame");
    // Far enough apart for any disk.
    {
        std::error_code ec;
        const auto p = f.root / "savegames" / "Default" / "older.SCFASaveGame";
        fs::last_write_time(
            p, fs::last_write_time(p, ec) - std::chrono::hours(48), ec);
    }
    f.make_file("savegames", "Default", "newer", "SCFASaveGame");

    f.run(kRepopulateList);
    f.run(R"LUA(
        local self = {_fileType = 'SaveGame', _onlyMine = true,
                      _profileName = 'Default', _sortby = 'TimeStamp',
                      _ascending = true}
        RepopulateList(self)
        ASC_FIRST = self._currentFiles[1][2]
        self._ascending = false
        RepopulateList(self)
        DESC_FIRST = self._currentFiles[1][2]
    )LUA");

    REQUIRE(f.global_string("ASC_FIRST") == "older");
    REQUIRE(f.global_string("DESC_FIRST") == "newer");
}

TEST_CASE("the save and load paths answer through the shipped error strings",
          "[special-files][ui]") {
    // Saving a match does not work yet. The two functions say so in the way that the scripts
    // expect: InternalSaveGame calls the function it was given, once, with (worked, message),
    // and LoadSavedGame returns three values.
    SpecialFilesFixture f("save-load-contract");
    f.run(R"LUA(
        CALLS = 0
        WORKED = true
        MSG = ''
        InternalSaveGame('/tmp/x.SCFASaveGame', 'x', function(worked, errmsg)
            CALLS = CALLS + 1
            WORKED = worked
            MSG = errmsg
        end)

        -- The player reads the reason, and in a mission what is not lost.
        InternalSaveGame('/tmp/x.SCFACampaignSave', 'x', function(worked, errmsg) MISSION_MSG = errmsg end)

        -- The names that saveload.lua knows.
        local SaveErrors = {
            WrongVersion = 'x', CantOpen = 'x',
            InvalidFormat = 'x', InternalError = 'x',
        }
        local worked, err, detail = LoadSavedGame('/tmp/definitely-not-here.SCFASaveGame')
        LOADED = worked and 1 or 0
        ERRKEY = err
        KNOWN = SaveErrors[err] and 1 or 0
        DETAIL_TYPE = type(detail)
    )LUA");

    REQUIRE(f.global_number("CALLS") == 1);
    lua_State* L = f.lua.raw();
    lua_pushstring(L, "WORKED");
    lua_rawget(L, LUA_GLOBALSINDEX);
    REQUIRE(lua_toboolean(L, -1) == 0);
    lua_pop(L, 1);
    REQUIRE(!f.global_string("MSG").empty());
    CHECK(f.global_string("MISSION_MSG").find("mission") != std::string::npos);

    REQUIRE(f.global_number("LOADED") == 0);
    // The message is one that saveload.lua knows.
    REQUIRE(f.global_number("KNOWN") == 1);
    REQUIRE(f.global_string("ERRKEY") == "CantOpen");
    REQUIRE(f.global_string("DETAIL_TYPE") == "string");
}

TEST_CASE("RemoveSpecialFile deletes the row the Delete button names",
          "[special-files][ui]") {
    // After it is deleted it is not in the list any more.
    SpecialFilesFixture f("remove");
    f.make_file("savegames", "Default", "doomed", "SCFASaveGame");
    f.make_file("savegames", "Default", "keeper", "SCFASaveGame");

    f.run(kRepopulateList);
    f.run(R"LUA(
        local self = {_fileType = 'SaveGame', _onlyMine = true,
                      _profileName = 'Default', _sortby = 'name',
                      _ascending = true}
        RepopulateList(self)
        BEFORE = table.getn(self._currentFiles)
        RemoveSpecialFile('Default', 'doomed', 'SaveGame')
        RepopulateList(self)
        AFTER = table.getn(self._currentFiles)
        LEFT = self._currentFiles[1][2]
    )LUA");

    REQUIRE(f.global_number("BEFORE") == 2);
    REQUIRE(f.global_number("AFTER") == 1);
    REQUIRE(f.global_string("LEFT") == "keeper");
    REQUIRE_FALSE(
        fs::exists(f.root / "savegames" / "Default" / "doomed.SCFASaveGame"));
}

TEST_CASE("score.lua's CreateDialog preamble runs to completion",
          "[special-files][audio]") {
    // As the score screen begins.
    SpecialFilesFixture f("score-screen");
    const std::string err = f.run_expect_error(R"LUA(
        SessionEndGame()
        DisableWorldSounds()
        StopAllSounds()
        RAN = 1
    )LUA");
    REQUIRE(err.empty());
    REQUIRE(f.global_number("RAN") == 1);
}

TEST_CASE("StopAllSounds stops every active sound, not just one handle",
          "[special-files][audio]") {
    // StopAllSounds() really ends them. Needs the game's sounds, else skipped.
    const char* fa = std::getenv("FA_PATH");
    const fs::path sounds = (fa && *fa) ? fs::path(fa) / "sounds" : fs::path();

    osc::audio::SoundManager mgr(sounds, /*headless=*/false);
    // With nothing to stop it is fine, too.
    REQUIRE(mgr.stop_all() == 0);

    if (sounds.empty() || !fs::exists(sounds)) {
        WARN("FA_PATH unset or has no sounds/ — the live stop_all half of "
             "this case is skipped");
        return;
    }

    auto a = mgr.play_loop("Interface", "UI_Menu_Error_01");
    auto b = mgr.play_loop("Interface", "UI_Menu_Error_01");
    if (a == osc::audio::INVALID_SOUND || b == osc::audio::INVALID_SOUND) {
        WARN("Interface bank produced no playable cue — live half skipped");
        return;
    }
    REQUIRE(mgr.is_playing(a));
    REQUIRE(mgr.is_playing(b));

    REQUIRE(mgr.stop_all() == 2);
    REQUIRE_FALSE(mgr.is_playing(a));
    REQUIRE_FALSE(mgr.is_playing(b));
    REQUIRE(mgr.stop_all() == 0);
}

TEST_CASE("an unknown special file type is refused, not silently empty",
          "[special-files][ui]") {
    // A kind that does not exist is an error, as in retail, or it would look as if there were
    // no files.
    SpecialFilesFixture f("bad-type");
    const std::string err = f.run_expect_error("GetSpecialFiles('Nonsense')");
    REQUIRE(err.find("no special files of the kind") != std::string::npos);
}

TEST_CASE("the special-file root follows Game.prefs, as retail's does",
          "[special-files][ui]") {
    // As in the program: the folder comes from where Game.prefs is.
    SpecialFilesFixture f("prefs-derived");
    const fs::path prefs_dir = f.root / "user-data";
    std::error_code ec;
    fs::create_directories(prefs_dir, ec);

    lua_State* L = f.lua.raw();
    lua_pushstring(L, "__osc_user_dir");
    lua_pushnil(L);
    lua_rawset(L, LUA_REGISTRYINDEX);
    lua_pushstring(L, "__osc_preferences_path");
    lua_pushstring(L, (prefs_dir / "Game.prefs").string().c_str());
    lua_rawset(L, LUA_REGISTRYINDEX);

    f.run("DIR = GetSpecialFiles('SaveGame').directory");
    REQUIRE(f.global_string("DIR") ==
            (prefs_dir / "savegames").generic_string() + "/");
}

namespace {

/// For as long as it lives, and then as it was before. Null takes it away.
class ScopedEnv {
public:
    ScopedEnv(const char* name, const char* value) : name_(name) {
        if (const char* previous = std::getenv(name)) {
            had_ = true;
            previous_ = previous;
        }
        apply(value);
    }
    ~ScopedEnv() { apply(had_ ? previous_.c_str() : nullptr); }

    ScopedEnv(const ScopedEnv&) = delete;
    ScopedEnv& operator=(const ScopedEnv&) = delete;

private:
    void apply(const char* value) {
#ifdef _WIN32
        _putenv_s(name_, value ? value : "");
#else
        if (value) {
            ::setenv(name_, value, 1);
        } else {
            ::unsetenv(name_);
        }
#endif
    }

    const char* name_;
    bool had_ = false;
    std::string previous_;
};

}  // namespace

TEST_CASE("the platform-default root is the config dir, spelled correctly",
          "[special-files][ui]") {
    // Without either it is the system's own folder for settings, written down here again,
    // because osc_lua cannot ask osc_platform.
    SpecialFilesFixture f("platform-default");

    lua_State* L = f.lua.raw();
    for (const char* key : {"__osc_user_dir", "__osc_preferences_path"}) {
        lua_pushstring(L, key);
        lua_pushnil(L);
        lua_rawset(L, LUA_REGISTRYINDEX);
    }

    // A home folder of its own.
    const fs::path home = f.root / "fake-home";
    std::error_code ec;
    fs::create_directories(home, ec);

#if defined(_WIN32)
    ScopedEnv local_app_data("LOCALAPPDATA", home.string().c_str());
    const fs::path expected = home / "OpenSupcom";
#elif defined(__APPLE__)
    ScopedEnv home_env("HOME", home.string().c_str());
    const fs::path expected =
        home / "Library" / "Application Support" / "OpenSupcom";
#else
    // Not set, to see where it goes by itself.
    ScopedEnv xdg("XDG_CONFIG_HOME", nullptr);
    ScopedEnv home_env("HOME", home.string().c_str());
    const fs::path expected = home / ".config" / "opensupcom";
#endif

    f.run("DIR = GetSpecialFiles('SaveGame').directory");
    REQUIRE(f.global_string("DIR") ==
            (expected / "savegames").generic_string() + "/");
}
