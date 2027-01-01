#include "lua/start_script_files.hpp"

#include "core/own_folder.hpp"

#include <cerrno>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <string>
#include <system_error>

#include <spdlog/spdlog.h>

extern "C" {
#include <lua.h>
#include <lauxlib.h>
#include <lualib.h>
}

namespace osc::lua {

namespace fs = std::filesystem;

namespace {

constexpr const char* kUserDir = "__osc_user_dir"; // InitLoader::execute_init
constexpr const char* kFolder = "Gas Powered Games";

/// Lua's own, which no script can reach any more.
lua_CFunction s_open = nullptr, s_output = nullptr;

/// What liolib.c has in its files.
struct FileHandle {
    std::FILE* f;
    int ispipe;
};

/// Where the path at `index` really leads, if the script may change something there, else empty.
fs::path place_of(lua_State* L, int index, Change what) noexcept {
    lua_pushstring(L, kUserDir);
    lua_rawget(L, LUA_REGISTRYINDEX);
    const char* ours = lua_tostring(L, -1);
    fs::path place;
    try {
        if (ours) {
            const fs::path folder = fs::path(ours) / kFolder;
            std::error_code ec;
            if (what == Change::Contents) fs::create_directory(folder, ec); // in the original it is there
            place = place_within(folder, lua_tostring(L, index), what);
        }
    } catch (const std::exception&) {
        place.clear(); // no text that can be a path
    }
    lua_pop(L, 1);
    return place;
}

/// nil, a text and a number, as pushresult() in liolib.c.
int failed(lua_State* L, const char* path, int error) {
    lua_pushnil(L);
    lua_pushfstring(L, "%s: %s", path, std::strerror(error));
    lua_pushnumber(L, static_cast<lua_Number>(error));
    return 3;
}

int refuse(lua_State* L, const char* path) {
    lua_pushstring(L, kUserDir);
    lua_rawget(L, LUA_REGISTRYINDEX);
    const char* ours = lua_tostring(L, -1);
    spdlog::warn("[init] The start script may not change '{}', only files in '{}/{}'", path, ours ? ours : "", kFolder);
    lua_pop(L, 1);
    return failed(L, path, EACCES);
}

int done(lua_State* L, const char* path, const std::error_code& ec) {
    if (ec) return failed(L, path, ec.default_error_condition().value());
    lua_pushboolean(L, 1);
    return 1;
}

/// Only what surely does not write is taken for reading: the C libraries differ in what they make of others.
bool only_reads(const char* mode) { return mode[0] == 'r' && mode[1 + std::strspn(mode + 1, "bt")] == '\0'; }
bool is_mode(const char* mode) {
    return mode[0] != '\0' && std::strchr("rwa", mode[0]) && mode[1 + std::strspn(mode + 1, "+bt")] == '\0';
}

std::FILE* open_file(const fs::path& place, const char* mode) {
#ifdef _WIN32
    return _wfopen(place.c_str(), std::wstring(mode, mode + std::strlen(mode)).c_str());
#else
    return std::fopen(place.c_str(), mode);
#endif
}

/// Opens the file at 1 to write in it. Leaves it on the stack, or what refuse() and failed() leave.
int open_to_write(lua_State* L, const char* mode) {
    const char* path = lua_tostring(L, 1);
    // First closed, as in liolib.c, so that no error can leave it open.
    auto* handle = static_cast<FileHandle*>(lua_newuserdata(L, sizeof(FileHandle)));
    *handle = {};
    luaL_getmetatable(L, "FILE*");
    lua_setmetatable(L, -2);
    int error = 0;
    {
        const fs::path place = is_mode(mode) ? place_of(L, 1, Change::Contents) : fs::path();
        if (place.empty()) error = -1;
        else if (!(handle->f = open_file(place, mode))) error = errno;
    }
    if (error == -1) return refuse(L, path);
    return error ? failed(L, path, error) : 1;
}

int l_open(lua_State* L) {
    luaL_checkstring(L, 1);
    const char* mode = luaL_optstring(L, 2, "r");
    return only_reads(mode) ? s_open(L) : open_to_write(L, mode);
}

int l_output(lua_State* L) {
    if (lua_isstring(L, 1)) { // and no file that is open already
        if (open_to_write(L, "w") != 1) return luaL_argerror(L, 1, lua_tostring(L, -2));
        lua_replace(L, 1);
    }
    return s_output(L);
}

int l_remove(lua_State* L) {
    const char* path = luaL_checkstring(L, 1);
    std::error_code ec;
    {
        const fs::path place = place_of(L, 1, Change::Entry);
        if (place.empty()) return refuse(L, path);
        if (!fs::remove(place, ec) && !ec) ec = std::make_error_code(std::errc::no_such_file_or_directory);
    }
    return done(L, path, ec);
}

int l_rename(lua_State* L) {
    const char* from = luaL_checkstring(L, 1);
    const char* to = luaL_checkstring(L, 2);
    std::error_code ec;
    {
        const fs::path old_place = place_of(L, 1, Change::Entry), new_place = place_of(L, 2, Change::Entry);
        if (old_place.empty()) return refuse(L, from);
        if (new_place.empty()) return refuse(L, to);
        fs::rename(old_place, new_place, ec);
    }
    return done(L, from, ec);
}

/// io.tmpfile and os.tmpname, whose files would be in a folder of the system's.
int l_temporary(lua_State* L) { return refuse(L, "(a temporary file)"); }

/// Puts `ours`, or nothing, in the place of a function of the library on top of the stack, and returns what was
/// there. With the same upvalue, which in `io` is the table that has the files for reading and writing.
lua_CFunction put(lua_State* L, const char* name, lua_CFunction ours) {
    lua_pushstring(L, name);
    lua_rawget(L, -2);
    const lua_CFunction theirs = lua_tocfunction(L, -1);
    lua_pop(L, 1);
    lua_pushstring(L, name);
    if (ours) {
        luaL_getmetatable(L, "FILE*");
        lua_pushcclosure(L, ours, 1);
    } else {
        lua_pushnil(L);
    }
    lua_rawset(L, -3);
    return theirs;
}

} // namespace

void guard_start_script_files(lua_State* L) {
    lua_getglobal(L, LUA_IOLIBNAME);
    s_open = put(L, "open", l_open);
    s_output = put(L, "output", l_output);
    put(L, "tmpfile", l_temporary);
    put(L, "popen", nullptr);
    lua_pop(L, 1);

    lua_getglobal(L, LUA_OSLIBNAME);
    put(L, "remove", l_remove);
    put(L, "rename", l_rename);
    put(L, "tmpname", l_temporary);
    put(L, "execute", nullptr);
    lua_pop(L, 1);

    lua_pushnil(L); // not opened by us, and never to be there
    lua_setglobal(L, "loadlib");
}

} // namespace osc::lua
