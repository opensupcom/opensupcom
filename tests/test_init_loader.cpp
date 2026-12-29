// The init file against folders that a test makes: what it mounts, and what the
// player's own fa_path.lua can and cannot change about it. No game is needed.
#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <fstream>
#include <string>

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
    fs::path root = fs::path(OSC_TEST_TMP_DIR) / "init-loader";
    fs::path game = root / "game", other = root / "other game", faf = root / "FAF Bj\xc3\xb6rn";
    fs::path vault = faf / "user/My Games/Gas Powered Games/Supreme Commander Forged Alliance";
    osc::vfs::VirtualFileSystem vfs;

    Folders() {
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
        osc::lua::LuaState init(osc::lua::StandardLibraries::OsIo);
        const auto done = osc::lua::InitLoader().execute_init(
            init, {faf / "bin" / "init_faf.lua", game, faf}, vfs);
        INFO((done ? std::string() : done.error().message));
        REQUIRE(done);
    }
};

} // namespace

TEST_CASE("folders of another computer in fa_path.lua do not count", "[init][vfs]") {
    // The FAF folder is copied from a Windows computer, and its client's file with it.
    Folders f;
    write(f.vault / "map.txt", "x");
    f.start("fa_path = \"C:\\\\Games\\\\Forged Alliance\"\n"
            "custom_vault_path = \"D:\\\\Vault\"\n");
    CHECK(f.vfs.file_exists("/ours.txt"));
    CHECK(f.vfs.file_exists("/vault/map.txt"));
}

TEST_CASE("without a vault there is none, whatever fa_path.lua says", "[init][vfs]") {
    Folders f;
    f.start("custom_vault_path = \"D:\\\\Vault\"\n");
    CHECK(f.vfs.file_exists("/ours.txt"));
    CHECK_FALSE(f.vfs.file_exists("/vault/map.txt"));
}

TEST_CASE("folders in fa_path.lua that are here do count", "[init][vfs]") {
    Folders f;
    write(f.vault / "map.txt", "x");
    write(f.root / "maps" / "mine.txt", "x");
    f.start("fa_path = '" + f.other.generic_string() + "'\ncustom_vault_path = '" +
            (f.root / "maps").generic_string() + "'\n");
    CHECK(f.vfs.file_exists("/other.txt"));
    CHECK_FALSE(f.vfs.file_exists("/ours.txt"));
    CHECK(f.vfs.file_exists("/vault/mine.txt"));
    CHECK_FALSE(f.vfs.file_exists("/vault/map.txt"));
}
