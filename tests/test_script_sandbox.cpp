// What a map or mod script can reach. The states those scripts run in open
// retail's Base library set, which has no `io` and no `os`; only the init
// file's own state has them. See StandardLibraries in lua/lua_state.hpp.
#include <catch2/catch_test_macros.hpp>

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "lua/bindings/moho_internal.hpp"
#include "lua/engine_bindings.hpp"
#include "lua/lua_state.hpp"
#include "lua/moho_bindings.hpp"
#include "vfs/directory_mount.hpp"
#include "vfs/virtual_file_system.hpp"

extern "C" {
#include <lua.h>
}

using osc::lua::LuaState;
using osc::lua::StandardLibraries;

namespace {

namespace fs = std::filesystem;

struct TempDir {
    fs::path path;
    TempDir() {
        path = fs::temp_directory_path() /
               ("osc_sandbox_" + std::to_string(reinterpret_cast<uintptr_t>(this)));
        fs::create_directories(path);
    }
    ~TempDir() {
        std::error_code ec;
        fs::remove_all(path, ec);
    }
};

/// The chunk's first result as a string; "ERR:" and the message if it raised.
std::string eval(LuaState& state, const std::string& chunk) {
    lua_State* L = state.raw();
    auto r = state.do_string(chunk);
    if (!r) return "ERR:" + r.error().message;
    std::string out;
    if (lua_gettop(L) > 0 && lua_isstring(L, -1)) out = lua_tostring(L, -1);
    lua_settop(L, 0);
    return out;
}

} // namespace

TEST_CASE("a game state opens no host libraries", "[sandbox]") {
    LuaState game;
    osc::lua::register_blueprint_bindings(game);
    CHECK(eval(game, "return type(rawget(_G, 'io'))") == "nil");
    CHECK(eval(game, "return type(rawget(_G, 'os'))") == "nil");
    CHECK(eval(game, "return type(rawget(_G, 'loadfile'))") == "nil");
    // Still there: what scripts do use.
    CHECK(eval(game, "return type(loadstring)") == "function");
    CHECK(eval(game, "return type(debug.getinfo)") == "function");
    CHECK(eval(game, "return type(LOG)") == "function");

    LuaState init(StandardLibraries::OsIo);
    osc::lua::register_init_bindings(init);
    CHECK(eval(init, "return type(io.open)") == "function");
    CHECK(eval(init, "return type(io.dir)") == "function");
    CHECK(eval(init, "return type(os.remove)") == "function");
}

TEST_CASE("require can be read but loads nothing from the host",
          "[sandbox]") {
    TempDir dir;
    { std::ofstream(dir.path / "host.lua") << "reached = 1\n"; }
    LuaState game;
    game.set_global_string("HOSTFILE", (dir.path / "host.lua").string().c_str());
    // FAF's dkson.lua does exactly this under config.lua's strict globals.
    CHECK(eval(game, "local r = require return type(r)") == "function");
    CHECK(eval(game, "return tostring(pcall(require, HOSTFILE))") == "false");
    CHECK(eval(game, "return type(rawget(_G, 'reached'))") == "nil");
    // Before the VFS version is registered there is no dofile at all.
    CHECK(eval(game, "return type(rawget(_G, 'dofile'))") == "nil");
}

TEST_CASE("precompiled chunks are refused on every load path",
          "[sandbox]") {
    TempDir dir;
    LuaState game;
    osc::vfs::VirtualFileSystem vfs;
    vfs.mount("/maps/probe",
              std::make_unique<osc::vfs::DirectoryMount>(dir.path));
    game.set_vfs(&vfs);
    osc::lua::register_blueprint_bindings(game);

    lua_State* L = game.raw();
    REQUIRE(game.do_string("return string.dump(function() ran = 1 end)"));
    const std::string code(lua_tostring(L, -1), lua_strlen(L, -1));
    lua_settop(L, 0);
    REQUIRE(code.size() > 8);
    REQUIRE(code[0] == '\x1b');
    {
        std::ofstream out(dir.path / "bad.lua", std::ios::binary);
        out.write(code.data(), static_cast<std::streamsize>(code.size()));
    }

    for (const char* call : {"doscript('/maps/probe/bad.lua')",
                             "dofile('/maps/probe/bad.lua')"}) {
        const std::string got = eval(game, call);
        INFO(call << " -> " << got);
        CHECK(got.find("precompiled") != std::string::npos);
    }
    CHECK(eval(game, "local f, m = loadstring(string.dump(function() end)) "
                     "return m or 'loaded'")
              .find("precompiled") != std::string::npos);
    auto r = game.do_buffer(code.data(), code.size(), "@/maps/probe/bad.lua");
    CHECK_FALSE(r);
    CHECK(eval(game, "return type(rawget(_G, 'ran'))") == "nil");
}

TEST_CASE("OpenURL opens web addresses and nothing else on the computer", "[sandbox]") {
    static std::vector<std::string> opened;
    opened.clear();
    const auto before =
        osc::lua::set_browser_opener([](const char* url) { opened.emplace_back(url); });
    LuaState ui;
    lua_register(ui.raw(), "OpenURL", osc::lua::l_OpenURL);

    const std::vector<std::string> web = {
        "http://example.org", "https://example.org/a/b?c=1&d=%20#e", "HTTPS://Example.org:8080/",
        "https://\xc3\xa5.example.org/"};
    for (const auto& url : web) {
        INFO(url);
        CHECK(eval(ui, "OpenURL([[" + url + "]])").empty());
    }
    CHECK(opened == web);

    opened.clear();
    for (const char* call :
         {"''", "'/bin/sh'", "'sh'", "'Calculator.app'", "'./x.command'", "'file:///bin/sh'",
          "'smb://example.org/x'", "'javascript:x'", "'x-apple.systempreferences:'", "'-a'",
          "'mailto:x'", "'http:'", "'http://'", "'http:/x'", "'https:///bin/sh'", "'httpx://a'",
          "' https://a'", "'https://a b'", "'https://a\\n/bin/sh'", "'https://a\\000/bin/sh'",
          "'https://a\"b'", "'https://a\\\\b'", "'file://https://a'"}) {
        INFO(call);
        CHECK(eval(ui, std::string("OpenURL(") + call + ")").empty());
    }
    CHECK(opened.empty());
    osc::lua::set_browser_opener(before);
}
