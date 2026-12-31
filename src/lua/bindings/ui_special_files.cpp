/// The files that the windows for loading, saving and replays show.
///   GetSpecialFiles(type) -> {extension, directory, files = {profile = {name, ...}}}
///   GetSpecialFileInfo(profile, name, type) -> {IsFolder, ReadOnly, SizeBytes, TimeStamp, WriteTime}, or nil
///   GetSpecialFilePath(profile, name, type) -> string
/// WriteTime has the full year, months from 1 and weekdays from Sunday = 0. The path must be
/// the one that filepicker.lua puts together itself.
/// Types (exe 0x00849bf0): SaveGame (savegames, .SCFASaveGame), CampaignSave (savegames,
/// .SCFACampaignSave) and Replay (replays, in the original .SCFAReplay). The folders are beside
/// the file with the settings.
#include "lua/bindings/moho_internal.hpp"

#include "audio/sound_manager.hpp"
#include "lua/lua_state.hpp"
#include "lua/moho_bindings.hpp"
#include "sim/sim_state.hpp"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <map>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace fs = std::filesystem;

namespace osc::lua {

namespace {

struct SpecialFileType {
    const char* type;       // the name the shipped Lua passes
    const char* folder;     // subfolder of the user data root
    const char* extension;  // no leading dot, exactly as Lua concatenates it
};

constexpr SpecialFileType kSpecialFileTypes[] = {
    {"SaveGame",     "savegames", "SCFASaveGame"},
    // Not the original's: its replays are another format, and no program can play the other's.
    {"Replay",       "replays",   "OSCReplay"},
    {"CampaignSave", "savegames", "SCFACampaignSave"},
};

const SpecialFileType* lookup_type(const char* type) {
    if (!type) return nullptr;
    for (const auto& row : kSpecialFileTypes) {
        if (std::string(type) == row.type) return &row;
    }
    return nullptr;
}

/// Where savegames and replays are: what a test has set, else beside the settings, else the
/// usual place of the system.
fs::path user_data_root(lua_State* L) {
    lua_pushstring(L, "__osc_user_dir");
    lua_rawget(L, LUA_REGISTRYINDEX);
    if (lua_isstring(L, -1)) {
        fs::path p = lua_tostring(L, -1);
        lua_pop(L, 1);
        if (!p.empty()) return p;
    } else {
        lua_pop(L, 1);
    }

    lua_pushstring(L, "__osc_preferences_path");
    lua_rawget(L, LUA_REGISTRYINDEX);
    if (lua_isstring(L, -1)) {
        fs::path p = lua_tostring(L, -1);
        lua_pop(L, 1);
        if (!p.empty() && p.has_parent_path()) return p.parent_path();
    } else {
        lua_pop(L, 1);
    }

    // The same places as platform_paths_*, which cannot be called from here. "opensupcom" on
    // Linux, "OpenSupcom" elsewhere.
#if defined(_WIN32)
    if (const char* local = std::getenv("LOCALAPPDATA"); local && *local) {
        return fs::path(local) / "OpenSupcom";
    }
#elif defined(__APPLE__)
    if (const char* home = std::getenv("HOME"); home && *home) {
        return fs::path(home) / "Library" / "Application Support" /
               "OpenSupcom";
    }
#else
    // A relative one does not count.
    if (const char* xdg = std::getenv("XDG_CONFIG_HOME");
        xdg && *xdg && fs::path(xdg).is_absolute()) {
        return fs::path(xdg) / "opensupcom";
    }
    if (const char* home = std::getenv("HOME"); home && *home) {
        return fs::path(home) / ".config" / "opensupcom";
    }
#endif
    std::error_code ec;
    return fs::temp_directory_path(ec) / "OpenSupcom";
}

/// The Lua-visible `directory` for a type: forward slashes, trailing slash.
///
/// Retail hands back a native path with a trailing separator (the accessors
/// append "\\"), and filepicker.lua:678 concatenates `directory .. profile ..
/// "/" ..` — so the trailing separator is load-bearing and the script itself
/// already mixes in forward slashes. We normalise to '/' throughout, which is
/// both native here and what the shipped script writes.
std::string type_directory(lua_State* L, const SpecialFileType& t) {
    std::string dir = (user_data_root(L) / t.folder).generic_string();
    if (dir.empty() || dir.back() != '/') dir += '/';
    return dir;
}

/// Whatever the case, as on Windows.
bool extension_matches(const fs::path& file, const char* extension) {
    std::string ext = file.extension().string();
    if (ext.empty() || ext[0] != '.') return false;
    ext.erase(0, 1);
    std::string want(extension);
    if (ext.size() != want.size()) return false;
    for (size_t i = 0; i < ext.size(); ++i) {
        if (std::tolower(static_cast<unsigned char>(ext[i])) !=
            std::tolower(static_cast<unsigned char>(want[i]))) {
            return false;
        }
    }
    return true;
}

/// Seconds since 1970, or 0. By the difference from now, since the clock of the files has no
/// fixed beginning.
long long file_write_time_unix(const fs::path& p) {
    std::error_code ec;
    auto ft = fs::last_write_time(p, ec);
    if (ec) return 0;
    const auto now_ft = fs::file_time_type::clock::now();
    const auto now_sys = std::chrono::system_clock::now();
    const auto delta =
        std::chrono::duration_cast<std::chrono::seconds>(ft - now_ft);
    return static_cast<long long>(
        std::chrono::system_clock::to_time_t(now_sys) + delta.count());
}

/// As retail has it: a Windows FILETIME (100 ns since 1601) as 16 hexadecimal digits, so that
/// sorting the text sorts by time.
std::string filetime_hex(long long unix_seconds) {
    // 11644473600 = seconds between 1601-01-01 and 1970-01-01.
    const unsigned long long ticks =
        static_cast<unsigned long long>(unix_seconds + 11644473600LL) *
        10000000ULL;
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%016llx", ticks);
    return buf;
}

void push_write_time(lua_State* L, long long unix_seconds) {
    std::time_t t = static_cast<std::time_t>(unix_seconds);
    std::tm tm{};
#ifdef _WIN32
    localtime_s(&tm, &t);
#else
    localtime_r(&t, &tm);
#endif
    lua_newtable(L);
    // struct tm counts years from 1900 and months from 0.
    const struct { const char* key; int value; } fields[] = {
        {"year",   tm.tm_year + 1900},
        {"month",  tm.tm_mon + 1},
        {"mday",   tm.tm_mday},
        {"wday",   tm.tm_wday},
        {"hour",   tm.tm_hour},
        {"minute", tm.tm_min},
        {"second", tm.tm_sec},
    };
    for (const auto& f : fields) {
        lua_pushstring(L, f.key);
        lua_pushnumber(L, f.value);
        lua_settable(L, -3);
    }
}

/// Calls `oncompletion(worked, errmsg)` if there is one.
void fire_save_completion(lua_State* L, int callback_index, bool worked,
                          const char* errmsg) {
    if (!lua_isfunction(L, callback_index)) return;
    lua_pushvalue(L, callback_index);
    lua_pushboolean(L, worked ? 1 : 0);
    lua_pushstring(L, errmsg);
    if (lua_pcall(L, 2, 0, 0) != 0) {
        spdlog::warn("InternalSaveGame completion callback error: {}",
                     lua_tostring(L, -1));
        lua_pop(L, 1);
    }
}

/// Whether `name` names something IN a folder, and is no way out of it or the folder
/// itself. Such names come from Lua, and that can be a mod. A blank or a dot at an end
/// the game does not allow either (filepicker.lua, IsFilenameInvalid): Windows drops
/// the last ones, and "Max." would be the folder of Max.
bool is_plain_name(std::string_view name) {
    const auto edge = [](char c) { return c == ' ' || c == '.'; };
    return !name.empty() && !edge(name.front()) && !edge(name.back()) &&
           std::none_of(name.begin(), name.end(), [](char c) {
               return c == '/' || c == '\\' || c == ':' || static_cast<unsigned char>(c) < ' ';
           });
}

/// Whether a profile that is in the settings keeps its files in `folder`, by whatever
/// spelling: macOS and Windows open "Åsa" for "åsa" too, and the game's own check for
/// a name that is taken knows the case of A to Z only (profile.lua:263).
std::string profile_living_in(lua_State* L, const fs::path& folder) {
    for (const auto& name : profile_names(L)) {
        std::error_code ec;
        if (is_plain_name(name) && fs::equivalent(folder.parent_path() / name, folder, ec)) return name;
    }
    return {};
}

Trash s_trash = nullptr;
ReplayOpener s_open_replay;

} // namespace

Trash set_trash(Trash trash) { return std::exchange(s_trash, trash); }
void set_replay_opener(ReplayOpener open) { s_open_replay = std::move(open); }

fs::path last_replay_file(lua_State* ui_L) {
    std::string profile = current_profile_name(ui_L);
    if (profile.empty()) profile = "Player"; // the name of the first one that the program makes
    if (!is_plain_name(profile)) {
        spdlog::warn("The match is not written down: '{}' is no name of a folder", profile);
        return {};
    }
    // In the language of the game, as in the original (exe 0x0084be2d): the scripts protect the file by
    // this name.
    std::string name = game_text(ui_L, "Engine0030", "LastGame");
    if (!is_plain_name(name)) name = "LastGame";
    return user_data_root(ui_L) / "replays" / profile / (name + "." + lookup_type("Replay")->extension);
}

/// RemoveProfileDirectories(profile) (exe 0x0084b9c0): the profile's folder among the
/// replays and the one among the saved games, both into the recycle bin (0x0045a7a0,
/// SHFileOperationW). profile.lua:149 calls it when a profile has been deleted and the
/// player says Yes to its files as well. Unlike the original, this says what came of it.
int l_RemoveProfileDirectories(lua_State* L) {
    const std::string profile(luaL_checkstring(L, 1), lua_strlen(L, 1));
    if (!is_plain_name(profile)) {
        spdlog::warn("RemoveProfileDirectories: '{}' is no name of a folder", profile);
        show_notice(L, "Nothing was removed: this is not the name of a profile's folder.");
        return 0;
    }
    int trashed = 0;
    std::string left;
    for (const char* folder : {"savegames", "replays"}) {
        const fs::path path = user_data_root(L) / folder / profile;
        std::error_code ec; // of the folder itself, not of what a link leads to
        if (!fs::is_directory(fs::symlink_status(path, ec))) continue;
        if (const auto other = profile_living_in(L, path); !other.empty()) {
            spdlog::warn("RemoveProfileDirectories: {} is the folder of '{}' too", path.string(), other);
            show_notice(L, "Nothing was removed: the profile " + other + " keeps its files in the "
                           "same folder.");
            return 0;
        }
        if (s_trash && s_trash(path)) {
            ++trashed;
            spdlog::info("RemoveProfileDirectories: {} is in the trash", path.string());
        } else {
            left += " " + path.string();
            spdlog::warn("RemoveProfileDirectories: {} could not be put into the trash", path.string());
        }
    }
    if (!left.empty())
        show_notice(L, "These files could not be put into the trash and are still there:" + left);
    else if (trashed == 0)
        show_notice(L, "Nothing to remove: " + profile + " has no saved games and no replays.");
    return 0;
}

/// GetSpecialFiles(type). `files` has the names without their extension, by profile. A folder
/// that is not there is no error and gives an empty list.
int l_GetSpecialFiles(lua_State* L) {
    const char* type = luaL_checkstring(L, 1);
    const SpecialFileType* t = lookup_type(type);
    if (!t) {
        return luaL_error(L, "there are no special files of the kind '%s'", type);
    }

    const std::string directory = type_directory(L, *t);

    // Sorted, for a folder has no order of its own.
    std::map<std::string, std::vector<std::string>> by_profile;

    std::error_code ec;
    const fs::path root = fs::path(directory);
    for (fs::directory_iterator it(root, ec), end; !ec && it != end;
         it.increment(ec)) {
        if (!it->is_directory(ec)) continue;
        const std::string profile = it->path().filename().string();
        std::vector<std::string> names;
        std::error_code fec;
        for (fs::directory_iterator f(it->path(), fec); !fec && f != end;
             f.increment(fec)) {
            if (f->is_directory(fec)) continue;
            if (!extension_matches(f->path(), t->extension)) continue;
            names.push_back(f->path().stem().string());
        }
        if (names.empty()) continue;
        std::sort(names.begin(), names.end());
        by_profile.emplace(profile, std::move(names));
    }

    lua_newtable(L);

    lua_pushstring(L, "directory");
    lua_pushstring(L, directory.c_str());
    lua_settable(L, -3);

    lua_pushstring(L, "extension");
    lua_pushstring(L, t->extension);
    lua_settable(L, -3);

    lua_pushstring(L, "files");
    lua_newtable(L);
    for (const auto& [profile, names] : by_profile) {
        lua_pushstring(L, profile.c_str());
        lua_newtable(L);
        int index = 1;
        for (const auto& name : names) {
            lua_pushstring(L, name.c_str());
            lua_rawseti(L, -2, index++);
        }
        lua_settable(L, -3);
    }
    lua_settable(L, -3);

    return 1;
}

/// GetSpecialFileInfo(profile, name, type). Nil for a file that is not there: the scripts ask
/// that way whether one would be overwritten.
int l_GetSpecialFileInfo(lua_State* L) {
    const char* profile = luaL_checkstring(L, 1);
    const char* basename = luaL_checkstring(L, 2);
    const char* type = luaL_checkstring(L, 3);
    const SpecialFileType* t = lookup_type(type);
    if (!t) return luaL_error(L, "there are no special files of the kind '%s'", type);

    const fs::path p = fs::path(type_directory(L, *t)) / profile /
                       (std::string(basename) + "." + t->extension);

    std::error_code ec;
    if (!fs::is_regular_file(p, ec)) {
        lua_pushnil(L);
        return 1;
    }

    const auto size = fs::file_size(p, ec);
    const auto perms = fs::status(p, ec).permissions();
    const bool read_only =
        (perms & fs::perms::owner_write) == fs::perms::none;
    const long long when = file_write_time_unix(p);

    lua_newtable(L);
    lua_pushstring(L, "IsFolder");
    lua_pushboolean(L, 0);
    lua_settable(L, -3);
    lua_pushstring(L, "ReadOnly");
    lua_pushboolean(L, read_only ? 1 : 0);
    lua_settable(L, -3);
    lua_pushstring(L, "SizeBytes");
    lua_pushnumber(L, static_cast<double>(ec ? 0 : size));
    lua_settable(L, -3);
    lua_pushstring(L, "TimeStamp");
    lua_pushstring(L, filetime_hex(when).c_str());
    lua_settable(L, -3);
    lua_pushstring(L, "WriteTime");
    push_write_time(L, when);
    lua_settable(L, -3);
    return 1;
}

/// GetSpecialFilePath(profile, name, type)
int l_GetSpecialFilePath(lua_State* L) {
    const char* profile = luaL_checkstring(L, 1);
    const char* filename = luaL_checkstring(L, 2);
    const char* type = luaL_checkstring(L, 3);
    const SpecialFileType* t = lookup_type(type);
    if (!t) return luaL_error(L, "there are no special files of the kind '%s'", type);

    std::string path = type_directory(L, *t);
    path += profile;
    path += '/';
    path += filename;
    path += '.';
    path += t->extension;
    lua_pushstring(L, path.c_str());
    return 1;
}

/// RemoveSpecialFile(profile, name, type): into the recycle bin, as the question before it says. Where
/// there is none it is deleted.
int l_RemoveSpecialFile(lua_State* L) {
    const char* profile = luaL_checkstring(L, 1);
    const char* basename = luaL_checkstring(L, 2);
    const char* type = luaL_checkstring(L, 3);
    const SpecialFileType* t = lookup_type(type);
    if (!t) return luaL_error(L, "there are no special files of the kind '%s'", type);

    if (!is_plain_name({profile, lua_strlen(L, 1)}) || !is_plain_name({basename, lua_strlen(L, 2)})) {
        spdlog::warn("RemoveSpecialFile: '{}' of '{}' is no name of a file", basename, profile);
        return 0;
    }

    const fs::path p = fs::path(type_directory(L, *t)) / profile /
                       (std::string(basename) + "." + t->extension);
    if (s_trash) {
        if (!s_trash(p)) show_notice(L, "This file could not be put into the trash and is still there: " + p.string());
        return 0;
    }
    std::error_code ec;
    const bool removed = fs::remove(p, ec);
    if (!removed || ec) {
        spdlog::warn("RemoveSpecialFile: could not remove {} ({})",
                     p.string(), ec ? ec.message() : "not found");
    }
    return 0;
}

/// InternalSaveGame(filename, friendlyname, oncompletion): saving is not there yet, so it
/// always answers that it failed. The scripts show the reason to the player.
int l_InternalSaveGame(lua_State* L) {
    const char* filename = luaL_checkstring(L, 1);
    spdlog::info("InternalSaveGame({}): session serialization is not "
                 "implemented; reporting failure to the script",
                 filename);
    const bool mission = std::string_view(filename).ends_with(lookup_type("CampaignSave")->extension);
    fire_save_completion(L, 3, false,
                         mission ? "OpenSupcom cannot save in the middle of a mission yet. The missions that you "
                                   "have finished are kept."
                                 : "OpenSupcom cannot save a match yet.");
    return 0;
}

/// LaunchReplaySession(filename) -> bool (exe 0x0087c9d0). The frame loop starts it, as every match. For
/// a file that cannot be played the original says no, and the script then shows a dialog without a reason
/// (replay.lua:66). Here the player reads the reason, and the error ends the click, so that the script
/// does not put its dialog on top of that and the list stays.
int l_LaunchReplaySession(lua_State* L) {
    luaL_checkstring(L, 1);
    bool played = false;
    if (s_open_replay) {
        const std::string why_not = s_open_replay(lua_tostring(L, 1));
        played = why_not.empty();
        if (!played) {
            show_notice(L, why_not);
            lua_pushstring(L, ("LaunchReplaySession: " + why_not).c_str());
        }
    }
    if (s_open_replay && !played) return lua_error(L); // here, where no C++ object is left
    lua_pushboolean(L, played);
    return 1;
}

std::string save_current_replay(lua_State* L, const std::string& profile, const std::string& name) {
    const auto* sim = get_sim(L);
    const auto* recorder = sim ? sim->recorder() : nullptr;
    if (!recorder) return "There is no replay of this match, so nothing was saved.";
    const fs::path file = user_data_root(L) / "replays" / profile / (name + "." + lookup_type("Replay")->extension);
    std::error_code ec;
    // The scripts mean to forbid the name of the last match, but compare it in small letters with one that
    // has a capital (replay.lua:84).
    if (fs::equivalent(file, last_replay_file(L), ec))
        return "The next match is written over " + name + ". Save this one under another name.";
    if (!is_plain_name(profile) || !is_plain_name(name) || !recorder->copy_to(file))
        return "The replay could not be saved as " + name + ".";
    return {};
}

/// CopyCurrentReplay(profile, name): the match on the screen under a name of the player's (exe
/// 0x0084bd50). The original takes the file of the last match. That is another one when this match is
/// not written down, so ours asks the recorder.
int l_CopyCurrentReplay(lua_State* L) {
    luaL_checkstring(L, 1);
    luaL_checkstring(L, 2);
    const std::string profile(lua_tostring(L, 1), lua_strlen(L, 1)), name(lua_tostring(L, 2), lua_strlen(L, 2));
    if (const auto refused = save_current_replay(L, profile, name); !refused.empty()) show_notice(L, refused);
    return 0;
}

/// LoadSavedGame(filename) -> worked, error, detail. The errors are names that saveload.lua
/// knows.
int l_LoadSavedGame(lua_State* L) {
    const char* filename = luaL_checkstring(L, 1);
    std::error_code ec;
    const bool present = fs::is_regular_file(fs::path(filename), ec);

    lua_pushboolean(L, 0);
    if (!present) {
        lua_pushstring(L, "CantOpen");
        lua_pushstring(L, "");
    } else {
        lua_pushstring(L, "InternalError");
        lua_pushstring(L, "loading a saved session is not implemented in "
                          "this build");
    }
    spdlog::info("LoadSavedGame({}): not implemented ({})", filename,
                 present ? "file present" : "no such file");
    return 3;
}

/// StopAllSounds(): at the end of a match.
int l_StopAllSounds(lua_State* L) {
    if (auto* mgr = get_sound_mgr(L)) {
        const size_t stopped = mgr->stop_all();
        spdlog::debug("StopAllSounds: stopped {} sound(s)", stopped);
    }
    return 0;
}

} // namespace osc::lua
