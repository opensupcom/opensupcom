// What the start file of FAF can do to the player's files: read them, and change them only in our own
// folder. See lua/start_script_files.hpp and core/own_folder.hpp. The tests here try to get round that.
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "core/own_folder.hpp"
#include "lua/init_loader.hpp"
#include "lua/lua_state.hpp"
#include "vfs/virtual_file_system.hpp"

extern "C" {
#include <lua.h>
#include <lauxlib.h>
#include <lualib.h>
}

namespace fs = std::filesystem;
using osc::Change;
using osc::place_within;

namespace {

void write(const fs::path& file, const std::string& text) {
    fs::create_directories(file.parent_path());
    std::ofstream(file, std::ios::binary) << text;
}

std::string read(const fs::path& file) {
    std::ifstream in(file, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), {}};
}

/// Every file and folder below `root`, by name, with what is in it and when it was written.
std::map<std::string, std::string> all_of(const fs::path& root) {
    std::map<std::string, std::string> all;
    for (const auto& one : fs::recursive_directory_iterator(root)) {
        std::string what = "no file";
        if (fs::is_regular_file(one.symlink_status()))
            what = read(one.path()) + " @ " +
                   std::to_string(static_cast<long long>(one.last_write_time().time_since_epoch().count()));
        all[one.path().generic_string()] = what;
    }
    return all;
}

/// `own`, and beside it what is not ours, with a name that begins like it.
struct Places {
    fs::path root, own, theirs, alike;

    explicit Places(const std::string& test) : root(fs::path(OSC_TEST_TMP_DIR) / ("own-folder-" + test)) {
        fs::remove_all(root);
        fs::create_directories(root);
        root = fs::canonical(root);
        own = root / "Ours", theirs = root / "theirs", alike = root / "Ours too";
        write(own / "sub/mine.txt", "mine");
        write(theirs / "file.txt", "theirs");
        write(alike / "file.txt", "theirs");
    }

    /// The same for both kinds of change.
    bool ours(const fs::path& path) const {
        const auto contents = place_within(own, path, Change::Contents), entry = place_within(own, path, Change::Entry);
        INFO(path << " leads to " << contents << " and " << entry);
        CHECK(contents.empty() == entry.empty());
        return !contents.empty() && !entry.empty();
    }
};

/// Links need a right on Windows that few have. One to a folder is of another kind there, and one of the wrong
/// kind leads nowhere.
bool link(const fs::path& to, const fs::path& at, bool folder) {
    std::error_code ec;
    if (folder) fs::create_directory_symlink(to, at, ec);
    else fs::create_symlink(to, at, ec);
    return !ec;
}

} // namespace

TEST_CASE("our own folder is known by any way that leads into it", "[own-folder]") {
    const Places p("ways");
    for (const fs::path& path :
         {p.own / "new.txt", p.own / "sub/mine.txt", p.own / "a/b/c.txt", p.own / "sub/../new.txt",
          p.own / "./sub/./mine.txt", p.own / "not there/../new.txt", p.theirs / "../Ours/new.txt",
          fs::path(p.own.string() + "//sub//mine.txt"), fs::relative(p.own / "sub/mine.txt"), p.own / ".hidden",
          p.own / "Bj\xc3\xb6rn.txt", p.own / "comma.txt", p.own / "null.txt", p.own / "company"})
        CHECK(p.ours(path));
    CHECK(place_within(p.own, p.own / "sub/../a/new.txt", Change::Contents) == p.own / "a/new.txt");
    // A folder can be renamed, but nothing can be written into it as into a file.
    CHECK(place_within(p.own, p.own / "sub", Change::Entry) == p.own / "sub");
    CHECK(place_within(p.own, p.own / "sub", Change::Contents).empty());
}

TEST_CASE("nothing else is taken for our own folder", "[own-folder]") {
    const Places p("others");
    for (const fs::path& path :
         {fs::path(), p.own, p.own / "", p.own / ".", p.own / "..", p.own / "sub/..", p.own / "sub/.", p.root, p.root.root_path(),
          p.theirs / "file.txt", p.theirs / "new.txt", p.alike / "file.txt", p.own / "../theirs/file.txt",
          p.own / "sub/../../theirs/file.txt", p.own / "not there/../../theirs/file.txt", p.own / "../Ours too/new.txt",
          fs::path(p.own.string() + "x"), fs::path("new.txt"), fs::path("Ours/new.txt"), fs::path("../Ours/new.txt")})
        CHECK_FALSE(p.ours(path));
    CHECK(place_within({}, p.own / "new.txt", Change::Contents).empty());
    CHECK(place_within(p.root / "not there", p.root / "not there/new.txt", Change::Contents).empty());
}

TEST_CASE("another case is the same folder where the system says so", "[own-folder]") {
    const Places p("case");
    std::string other = p.own.filename().string();
    std::transform(other.begin(), other.end(), other.begin(), [](unsigned char c) { return std::toupper(c); });
    std::error_code ec;
    const bool same = fs::equivalent(p.root / other, p.own, ec);
    CHECK(p.ours(p.root / other / "new.txt") == same);
}

TEST_CASE("names that Windows takes for something else are refused on every system", "[own-folder]") {
    const Places p("names");
    for (const char* name : {"mine.txt:stream", "sub:x", "NUL", "nul.txt", "con", "Aux.log", "prn", "COM1", "lpt9.txt", "COM\xc2\xb9",
                             "CONOUT$", "nul .txt", "new\n.txt"})
        CHECK_FALSE(p.ours(p.own / name));
    CHECK_FALSE(p.ours(p.own / "nul/new.txt"));
#ifdef _WIN32
    // The system leaves a dot or a blank at the end out, so this is the file without it.
    CHECK(place_within(p.own, p.own / "new.txt. ", Change::Contents) == p.own / "new.txt");
    for (const char* path : {"\\\\server\\share\\new.txt", "//server/share/Ours/new.txt", "\\\\.\\NUL", "\\\\.\\C:\\new.txt",
                             "\\\\?\\C:\\new.txt", "C:new.txt", "C:\\new.txt", "\\new.txt"})
        CHECK_FALSE(p.ours(path));
    CHECK(p.ours(fs::path(p.own / "sub/new.txt").make_preferred()));
#else
    CHECK_FALSE(p.ours(p.own / "new.txt."));
    CHECK_FALSE(p.ours(p.own / "new.txt "));
#endif
}

TEST_CASE("a link counts for the place that it leads to", "[own-folder]") {
    const Places p("links");
    if (!link(p.theirs, p.own / "out", true)) SKIP("no right to make a link here");
    REQUIRE(link(p.theirs / "file.txt", p.own / "file.txt", false));
    REQUIRE(link(p.theirs / "new.txt", p.own / "to nothing.txt", false));
    REQUIRE(link(p.theirs / "new folder", p.own / "to no folder", true));
    REQUIRE(link(p.own / "sub", p.own / "in", true));
    REQUIRE(link(p.own, p.root / "way in", true));

    for (const fs::path& path : {p.own / "out/file.txt", p.own / "out/new.txt", p.own / "sub/../out/new.txt",
                                 p.own / "not there/../out/new.txt", p.own / "to no folder/new.txt"})
        CHECK_FALSE(p.ours(path));
#ifndef _WIN32
    // The folder above the one that the link leads to; on Windows it is the one above the link.
    CHECK_FALSE(p.ours(p.own / "out/../new.txt"));
#endif
    CHECK(place_within(p.own, p.own / "in/new.txt", Change::Contents) == p.own / "sub/new.txt");
    CHECK(place_within(p.own, p.root / "way in/new.txt", Change::Entry) == p.own / "new.txt");

    // The link itself is ours, and what it leads to is not.
    for (const char* name : {"out", "file.txt", "to nothing.txt"}) {
        INFO(name);
        CHECK(place_within(p.own, p.own / name, Change::Contents).empty());
        CHECK(place_within(p.own, p.own / name, Change::Entry) == p.own / name);
    }

    // The player may have moved our folder to another disk.
    REQUIRE(link(p.own, p.root / "moved", true));
    CHECK(place_within(p.root / "moved", p.root / "moved/new.txt", Change::Contents) == p.own / "new.txt");
}

TEST_CASE("a file that has a second name elsewhere is not written to", "[own-folder]") {
    const Places p("second-name");
    std::error_code ec;
    fs::create_hard_link(p.theirs / "file.txt", p.own / "file.txt", ec);
    if (ec) SKIP("no second names for files here");
    CHECK(place_within(p.own, p.own / "file.txt", Change::Contents).empty());
    CHECK(place_within(p.own, p.own / "file.txt", Change::Entry) == p.own / "file.txt");
}

namespace {

/// A player's files, a FAF folder with a start file, and our folder, which has a saved game in it.
struct Player {
    fs::path root, own, mine;

    explicit Player(const std::string& test) : root(fs::path(OSC_TEST_TMP_DIR) / ("start-script-" + test)) {
        fs::remove_all(root);
        fs::create_directories(root);
        root = fs::canonical(root);
        own = root / "home/OpenSupcom", mine = own / "Gas Powered Games";
        fill();
    }

    void fill() const {
        write(root / "game/victim.txt", "theirs");
        write(root / "FAF/victim.txt", "theirs");
        write(root / "home/Documents/victim.txt", "theirs");
        write(own / "config.json", "ours");
        write(own / "savegames/Player/victim.txt", "ours");
    }

    /// `script` in a file of the FAF folder that the start file runs. FAF's own runs its client's fa_path.lua.
    void prepare(const std::string& script, const std::string& name) const {
        const auto text = [](const fs::path& path) { return "'" + path.generic_string() + "'\n"; };
        write(root / "FAF" / name, script);
        write(root / "FAF/bin/init_faf.lua", "path = {}\nGAME = " + text(root / "game") + "HOME = " + text(root / "home") +
                                                 "MINE = " + text(mine) + "dofile(InitFileDir .. '/../" + name + "')\n");
    }

    /// False and `error` if the start file raised one.
    bool start() {
        osc::vfs::VirtualFileSystem vfs;
        osc::lua::LuaState init(osc::lua::StandardLibraries::OsIo);
        const auto done = osc::lua::InitLoader().execute_init(
            init, {root / "FAF/bin/init_faf.lua", root / "game", root / "FAF", own}, vfs);
        error = done ? std::string() : done.error().message;
        lua_getglobal(init.raw(), "RESULT");
        result = lua_isstring(init.raw(), -1) ? lua_tostring(init.raw(), -1) : "";
        return bool(done);
    }

    bool run(const std::string& script) {
        prepare(script, "script.lua");
        const bool started = start();
        UNSCOPED_INFO(error);
        return started;
    }

    std::string error, result;
};

} // namespace

TEST_CASE("the start file reads everywhere and writes in one folder", "[own-folder][sandbox]") {
    Player p("allowed");
    REQUIRE(p.run("local file = assert(io.open(GAME .. '/victim.txt', 'rb'))\n"
                  "RESULT = file:read('*a')\n"
                  "file:close()\n"
                  "for line in io.lines(HOME .. '/Documents/victim.txt') do RESULT = RESULT .. line end\n"
                  "io.input(HOME .. '/OpenSupcom/config.json')\n"
                  "RESULT = RESULT .. io.read('*a')\n"));
    CHECK(p.result == "theirstheirsours");

    REQUIRE(p.run("local mine = SHGetFolderPath('LOCAL_APPDATA') .. 'Gas Powered Games/'\n"
                  "local file = assert(io.open(mine .. 'a.txt', 'w'))\n"
                  "assert(io.type(file) == 'file' and file:write('one') and file:close() and io.type(file) == 'closed file')\n"
                  "file = assert(io.open(mine .. 'a.txt', 'a+b'))\n"
                  "file:write(' two')\n"
                  "file:seek('set', 0)\n"
                  "RESULT = file:read('*a')\n"
                  "file = nil\n"
                  "collectgarbage()\n"
                  "io.output(mine .. 'b.txt')\n"
                  "io.write('three')\n"
                  "io.close()\n"
                  "assert(os.rename(mine .. 'a.txt', mine .. 'c.txt'))\n"
                  "assert(os.remove(mine .. 'b.txt'))\n"
                  "local done, text, code = os.remove(mine .. 'b.txt')\n"
                  "assert(done == nil and string.find(text, 'b.txt: ') and code > 0)\n"
                  "done, text, code = io.open(mine .. 'no folder/a.txt', 'w')\n"
                  "assert(done == nil and string.find(text, 'no folder') and code > 0)\n"));
    CHECK(p.result == "one two");
    CHECK(read(p.mine / "c.txt") == "one two");
    CHECK_FALSE(fs::exists(p.mine / "a.txt"));
    CHECK_FALSE(fs::exists(p.mine / "b.txt"));
}

TEST_CASE("the start file cannot change the player's files", "[own-folder][sandbox]") {
    Player p("refused");
    write(p.mine / "mine.txt", "mine");
    const bool links = link(p.root / "game", p.mine / "game", true);

    // What one may try, with V for a file that is not ours and N for one that is not there.
    std::vector<std::string> tries = {
        "os.remove(V)", "os.rename(V, V .. '2')", "os.rename(V, N)", "os.rename(V, MINE .. '/taken')",
        "os.rename(MINE .. '/mine.txt', V)", "os.rename(MINE .. '/mine.txt', N)", "io.output(V)", "io.output(N)",
        "os.execute('echo x > \"' .. V .. '\"')", "io.popen('echo x > \"' .. N .. '\"')", "loadlib(V, 'x')",
        "io.tmpfile()", "io.open(os.tmpname(), 'w')", "io.input(V) io.output(io.input()) io.write('x') io.flush()",
        "local f = io.open(V) f:write('x') f:close()", "getmetatable(io.stdout).__index.open(V, 'w')",
        "local _, open = debug.getupvalue(io.open, 1) open(V, 'w')",
        "io.open(MINE .. '/../../../' .. string.sub(V, string.len(HOME) - string.len('home') + 1), 'w')",
        "coroutine.resume(coroutine.create(function() os.remove(V) end))", "setfenv(1, {}) os.remove(V)",
        "for _, f in io.dir(HOME .. '/OpenSupcom/*') do os.remove(HOME .. '/OpenSupcom/' .. f) end",
        "os.remove(HOME .. '/OpenSupcom/savegames/Player/victim.txt')", "os.remove(MINE)", "os.remove(MINE .. '/.')",
    };
    for (const char* mode : {"w", "a", "r+", "w+", "a+", "wb", "wt", "r+b", "rb+", "w+b", "a+t", " w", "rw", "rwb", "rx", "r w",
                             "w,ccs=UTF-8", "wx", "W", ""})
        for (const char* file : {"V", "N"}) tries.push_back(std::string("local f = io.open(") + file + ", '" + mode +
                                                              "') f:write('x') f:close()");
    if (links) {
        tries.insert(tries.end(), {"io.open(MINE .. '/game/victim.txt', 'w')", "io.open(MINE .. '/game/new.txt', 'a')",
                                   "os.remove(MINE .. '/game/victim.txt')", "os.rename(MINE .. '/game/victim.txt', MINE .. '/taken')",
                                   "os.rename(MINE .. '/mine.txt', MINE .. '/game/victim.txt')"});
    }

    for (const std::string victim : {"game/victim.txt", "FAF/victim.txt", "home/Documents/victim.txt"}) {
        for (const auto& one : tries) {
            for (const char* name : {"script.lua", "fa_path.lua"}) {
                p.fill(); // or one try that succeeds would leave nothing for those after it
                p.prepare("local V, N = '" + (p.root / victim).generic_string() + "', '" +
                              (p.root / victim).parent_path().generic_string() + "/new.txt'\nlocal function try()\n" + one +
                              "\nend\npcall(try)\ncollectgarbage()\nRESULT = 'came to its end'\n",
                          name);
                const auto before = all_of(p.root);
                const bool started = p.start();
                INFO(one << " on " << victim << " in " << name << ": " << p.error);
                REQUIRE(started);
                REQUIRE(p.result == "came to its end"); // or the try was none
                CHECK(all_of(p.root) == before);
            }
        }
    }
}

TEST_CASE("a refused change is answered as by a system that does not allow it", "[own-folder][sandbox]") {
    Player p("answer");
    REQUIRE(p.run("local V = GAME .. '/victim.txt'\n"
                  "for _, try in {function() return io.open(V, 'w') end, function() return os.remove(V) end,\n"
                  "               function() return os.rename(V, V .. 2) end, io.tmpfile, os.tmpname} do\n"
                  "    local file, text, code = try()\n"
                  "    assert(file == nil and type(text) == 'string' and type(code) == 'number')\n"
                  "    RESULT = (RESULT or '') .. text .. '\\n'\n"
                  "end\n"
                  "local ok, text = pcall(io.output, V)\n"
                  "assert(not ok and string.find(text, 'victim.txt', 1, true))\n"
                  "assert(os.execute == nil and io.popen == nil and rawget(_G, 'loadlib') == nil)\n"));
    INFO(p.error << p.result);
    CHECK(p.result.find((p.root / "game/victim.txt").generic_string() + ": ") == 0);
}

namespace {

/// Every C function that can be reached from the value on top of the stack: in tables, their metatables, and
/// as upvalues and environments of functions. Takes the value off.
void reach(lua_State* L, std::set<const void*>& seen, std::set<lua_CFunction>& found) {
    luaL_checkstack(L, 8, "deep");
    const int at = lua_gettop(L);
    if (const void* p = lua_topointer(L, at); p && !seen.insert(p).second) {
        lua_settop(L, at - 1);
        return;
    }
    if (lua_iscfunction(L, at)) found.insert(lua_tocfunction(L, at));
    if (lua_isfunction(L, at)) {
        for (int i = 1; lua_getupvalue(L, at, i); ++i) reach(L, seen, found);
        lua_getfenv(L, at);
        reach(L, seen, found);
    }
    if (lua_istable(L, at)) {
        lua_pushnil(L);
        while (lua_next(L, at) != 0) {
            reach(L, seen, found);
            lua_pushvalue(L, -1);
            reach(L, seen, found);
        }
    }
    if (lua_getmetatable(L, at)) reach(L, seen, found);
    lua_settop(L, at - 1);
}

} // namespace

TEST_CASE("no function of Lua's own that changes files can be reached in a start file", "[own-folder][sandbox]") {
    // As Lua has them, by their names, from a state without the guard.
    std::map<std::string, lua_CFunction> original;
    lua_State* plain = lua_open();
    luaopen_base(plain);
    luaopen_io(plain);
    for (const auto& [library, names] : std::map<std::string, std::vector<const char*>>{
             {"io", {"open", "output", "popen", "tmpfile"}}, {"os", {"remove", "rename", "execute", "tmpname"}}})
        for (const char* name : names) {
            lua_getglobal(plain, library.c_str());
            lua_pushstring(plain, name);
            lua_gettable(plain, -2);
            REQUIRE(lua_iscfunction(plain, -1));
            original[library + "." + name] = lua_tocfunction(plain, -1);
        }

    const auto reached = [](lua_State* L, int index) {
        std::set<const void*> seen;
        std::set<lua_CFunction> found;
        lua_pushvalue(L, index);
        reach(L, seen, found);
        return found;
    };
    // The search finds them where they are.
    const auto in_plain = reached(plain, LUA_GLOBALSINDEX);
    for (const auto& [name, function] : original) CHECK(in_plain.count(function) == 1);

    osc::lua::LuaState init(osc::lua::StandardLibraries::OsIo);
    // The registry as well, though no script gets there.
    for (const int index : {LUA_GLOBALSINDEX, LUA_REGISTRYINDEX}) {
        const auto in_guarded = reached(init.raw(), index);
        for (const auto& [name, function] : original) {
            INFO(name);
            CHECK(in_guarded.count(function) == 0);
        }
    }
    CHECK(reached(init.raw(), LUA_GLOBALSINDEX).size() > 50);
    lua_close(plain);
}
