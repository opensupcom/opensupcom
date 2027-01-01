// The init file against folders that a test makes: what it mounts, what the fa_path.lua of
// FAF's client can and cannot change about it, and what it cannot do to the player's files. No
// game is needed.
#include <catch2/catch_test_macros.hpp>

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>

#include "scoped_env.hpp"
#include "lua/init_loader.hpp"
#include "lua/lua_state.hpp"
#include "vfs/virtual_file_system.hpp"

namespace fs = std::filesystem;

namespace {

void write(const fs::path& file, const std::string& text) {
    fs::create_directories(file.parent_path());
    std::ofstream(file, std::ios::binary) << text;
}

/// A copy of the game, another one, and a FAF folder whose init file does what the
/// shipped one does: run ../fa_path.lua, then mount what is named by then.
struct Folders {
    fs::path root;
    fs::path game = root / "game", other = root / "other game", faf = root / "FAF Bj\xc3\xb6rn";
    fs::path ours = root / "OpenSupcom";
    fs::path vault = faf / "user/My Games/Gas Powered Games/Supreme Commander Forged Alliance";
    osc::vfs::VirtualFileSystem vfs;

    /// `test` is a name of its own for each, since they run side by side.
    explicit Folders(const std::string& test) : root(fs::path(OSC_TEST_TMP_DIR) / ("init-loader-" + test)) {
        fs::remove_all(root);
        write(game / "ours.txt", "x");
        write(other / "other.txt", "x");
        write(faf / "bin" / "init_faf.lua",
              "dofile(InitFileDir .. '/../fa_path.lua')\n"
              "path = { { dir = fa_path, mountpoint = '/' } }\n"
              "if custom_vault_path then\n"
              "    path[2] = { dir = custom_vault_path, mountpoint = '/vault' }\n"
              "end\n"
              "if GameType != 'faf' then error('the rest of the file did not run') end\n");
    }

    void start(const std::string& fa_path_lua) {
        write(faf / "fa_path.lua", fa_path_lua + "GameType = 'faf'\n");
        run();
    }

    void run() {
        osc::lua::LuaState init(osc::lua::StandardLibraries::OsIo);
        const auto done = osc::lua::InitLoader().execute_init(
            init, {faf / "bin" / "init_faf.lua", game, faf, ours}, vfs);
        INFO((done ? std::string() : done.error().message));
        REQUIRE(done);
    }
};

} // namespace

TEST_CASE("folders of another computer in fa_path.lua do not count", "[init][vfs]") {
    // The FAF folder is copied from a Windows computer, and its client's file with it.
    Folders f("other-computer");
    write(f.vault / "map.txt", "x");
    f.start("fa_path = \"C:\\\\Games\\\\Forged Alliance\"\n"
            "custom_vault_path = \"D:\\\\Vault\"\n");
    CHECK(f.vfs.file_exists("/ours.txt"));
    CHECK(f.vfs.file_exists("/vault/map.txt"));
}

TEST_CASE("without a vault there is none, whatever fa_path.lua says", "[init][vfs]") {
    Folders f("no-vault");
    f.start("custom_vault_path = \"D:\\\\Vault\"\n");
    CHECK(f.vfs.file_exists("/ours.txt"));
    CHECK_FALSE(f.vfs.file_exists("/vault/map.txt"));
}

TEST_CASE("the game is where our settings say, and the maps where FAF's client has them", "[init][vfs]") {
    Folders f("named-here");
    write(f.vault / "map.txt", "x");
    write(f.root / "maps" / "mine.txt", "x");
    f.start("fa_path = '" + f.other.generic_string() + "'\ncustom_vault_path = '" +
            (f.root / "maps").generic_string() + "'\n");
    CHECK(f.vfs.file_exists("/ours.txt"));
    CHECK_FALSE(f.vfs.file_exists("/other.txt"));
    CHECK(f.vfs.file_exists("/vault/mine.txt"));
    CHECK_FALSE(f.vfs.file_exists("/vault/map.txt"));
}

TEST_CASE("without fa_path.lua, or with half of it, FAF starts and nobody writes that file", "[init][vfs]") {
    Folders f("no-client");
    write(f.vault / "map.txt", "x");
    // The rest of the init file asks for GameType, which the engine has set as well.
    for (const std::string half : {"", "fa_path = \"C:\\\\Games\\\\Forg"}) {
        fs::remove(f.faf / "fa_path.lua");
        if (!half.empty()) write(f.faf / "fa_path.lua", half);
        f.vfs = {};
        f.run();
        CHECK(f.vfs.file_exists("/ours.txt"));
        CHECK(f.vfs.file_exists("/vault/map.txt"));
        CHECK(fs::exists(f.faf / "fa_path.lua") == !half.empty());
    }
}

TEST_CASE("an init file that empties a folder in LOCAL_APPDATA empties ours", "[init][sandbox]") {
    // FAF's does so with the cache of the original game, which is the player's. The home folder
    // is made up. Windows does not go by it, so the name in it is one that no program has.
    Folders f("local-appdata");
    const fs::path home = f.root / "home", cache = "Gas Powered Games/OpenSupcom test/cache";
#ifdef _WIN32
    const osc::test::ScopedEnv system("LOCALAPPDATA", home.string().c_str());
    const fs::path theirs = home / cache;
#else
    const osc::test::ScopedEnv system("HOME", home.string().c_str());
    const fs::path theirs = home / ".local/share" / cache;
#endif
    write(theirs / "mesh.1.5.3841", "x");
    write(f.ours / cache / "mesh.1.5.3841", "x");
    const std::string empty_it =
        "local cache = SHGetFolderPath('LOCAL_APPDATA') .. '" + cache.generic_string() + "'\n"
        "for _, file in io.dir(cache .. '/*') do\n"
        "    if file != '.' and file != '..' then os.remove(cache .. '/' .. file) end\n"
        "end\n";
    f.start(empty_it);
    CHECK(fs::exists(theirs / "mesh.1.5.3841"));
    CHECK_FALSE(fs::exists(f.ours / cache / "mesh.1.5.3841"));

    // A folder that is not there is made, and one in it that is not there is empty.
    fs::remove_all(f.ours);
    f.start(empty_it);
    CHECK(fs::is_directory(f.ours));
    CHECK(fs::exists(theirs / "mesh.1.5.3841"));
}

TEST_CASE("folders and files have names in any letters", "[init][vfs]") {
    // Jörg is in the code page of a Western Windows, the other two are not. What a script
    // sees, what the environment says and what the disk has must be the same name.
    const std::string name = "J\xc3\xb6rg \xc5\x81ukasz \xe6\x97\xa5\xe6\x9c\xac";
    const fs::path exact = u8"J\u00f6rg \u0141ukasz \u65e5\u672c";
    REQUIRE(fs::path(name) == exact);
    CHECK(exact.string() == name);

    Folders f("letters");
    const fs::path home = f.root / exact;
    write(home / "maps" / exact / "map.txt", "a map");
    // The one folder in which the init file may delete something.
    const fs::path gone = f.ours / "Gas Powered Games" / exact;
    write(gone, "x");
    const osc::test::ScopedEnv environment("OSC_TEST_HOME", home.string().c_str());
    CHECK(fs::path(std::getenv("OSC_TEST_HOME")) == home);

    // As FAF's client writes it, and what FAF's init file does with it.
    f.start("custom_vault_path = '" + home.generic_string() + "/maps'\n"
            "local found = io.dir(custom_vault_path .. '/*')\n"
            "if found[1] != '" + name + "' or found[2] then error('io.dir') end\n"
            "local file = io.open(custom_vault_path .. '/' .. found[1] .. '/map.txt', 'rb')\n"
            "if not file or file:read('*a') != 'a map' then error('io.open') end\n"
            "file:close()\n"
            "if not os.remove(SHGetFolderPath('LOCAL_APPDATA') .. 'Gas Powered Games/" + name + "') then error('os.remove') end\n");
    CHECK_FALSE(fs::exists(gone));
    CHECK(f.vfs.file_exists("/vault/" + name + "/map.txt"));
    const auto map = f.vfs.read_file("/vault/" + name + "/map.txt");
    CHECK((map && std::string(map->begin(), map->end()) == "a map"));
}
