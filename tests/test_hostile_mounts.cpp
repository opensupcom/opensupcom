// Archives and folders from strangers. A map or a mod is a folder or a zip that somebody else
// made, so its names, sizes and links are theirs too.

#include "alloc_probe.hpp"
#include "hostile_bytes.hpp"

#include "lua/init_loader.hpp"
#include "lua/lua_state.hpp"
#include "ui/font_metrics_provider.hpp"
#include "vfs/directory_mount.hpp"
#include "vfs/virtual_file_system.hpp"
#include "vfs/zip_mount.hpp"

#include <catch2/catch_test_macros.hpp>

#include <zlib.h>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iterator>

using namespace osc;
using osc::test::AllocProbe;
using osc::test::Bytes;
using osc::test::LogLines;

namespace {

fs::path fresh_dir(const std::string& name) {
    const fs::path dir = fs::path(OSC_TEST_TMP_DIR) / "hostile-mounts" / name;
    fs::remove_all(dir);
    fs::create_directories(dir);
    return dir;
}

void write(const fs::path& path, const std::string& text) {
    fs::create_directories(path.parent_path());
    std::ofstream(path, std::ios::binary) << text;
}

std::string text_of(const std::optional<std::vector<char>>& data) {
    return data ? std::string(data->begin(), data->end()) : "(nothing)";
}

struct Entry {
    std::string name;
    std::string data;          // as it lies in the archive
    u16 method = 0;            // 0 stored, 8 deflate
    u32 claimed = 0;           // uncompressed size the directory gives
    u32 claimed_packed = 0;    // 0: the true size
};

/// A zip archive, field by field, so that any of them can lie.
fs::path zip(const fs::path& path, const std::vector<Entry>& entries) {
    Bytes file, directory;
    const auto field = [](Bytes& b, auto v) { b.at(b.data.size(), v); };
    for (const auto& e : entries) {
        const u32 packed = e.claimed_packed ? e.claimed_packed
                                            : static_cast<u32>(e.data.size());
        const u32 at = static_cast<u32>(file.data.size());
        const auto common = [&](Bytes& b) {
            field(b, u16{20}); field(b, u16{0}); field(b, e.method);
            field(b, u32{0});                       // time, date
            field(b, u32{0});                       // crc: minizip reports it
            field(b, packed); field(b, e.claimed);  // only on close
            field(b, static_cast<u16>(e.name.size())); field(b, u16{0});
        };
        file.text(at, "PK\3\4");
        common(file);
        file.text(file.data.size(), e.name + e.data);
        directory.text(directory.data.size(), "PK\1\2");
        field(directory, u16{20});
        common(directory);
        field(directory, u16{0}); field(directory, u16{0}); field(directory, u16{0});
        field(directory, u32{0}); field(directory, at);
        directory.text(directory.data.size(), e.name);
    }
    const u32 start = static_cast<u32>(file.data.size());
    file.data.insert(file.data.end(), directory.data.begin(), directory.data.end());
    file.text(file.data.size(), "PK\5\6");
    field(file, u32{0});
    field(file, static_cast<u16>(entries.size())); field(file, static_cast<u16>(entries.size()));
    field(file, static_cast<u32>(directory.data.size())); field(file, start);
    field(file, u16{0});
    std::ofstream(path, std::ios::binary)
        .write(file.data.data(), static_cast<std::streamsize>(file.data.size()));
    return path;
}

Entry stored(const std::string& name, const std::string& data) {
    return {name, data, 0, static_cast<u32>(data.size())};
}

/// Raw deflate, which is what a zip holds.
Entry deflated(const std::string& name, const std::string& data) {
    z_stream z{};
    REQUIRE(deflateInit2(&z, 9, Z_DEFLATED, -15, 9, Z_DEFAULT_STRATEGY) == Z_OK);
    std::string out(deflateBound(&z, static_cast<uLong>(data.size())), '\0');
    z.next_in = reinterpret_cast<Bytef*>(const_cast<char*>(data.data()));
    z.avail_in = static_cast<uInt>(data.size());
    z.next_out = reinterpret_cast<Bytef*>(out.data());
    z.avail_out = static_cast<uInt>(out.size());
    REQUIRE(deflate(&z, Z_FINISH) == Z_STREAM_END);
    out.resize(z.total_out);
    deflateEnd(&z);
    return {name, out, 8, static_cast<u32>(data.size())};
}

} // namespace

// --- Paths ------------------------------------------------------------------

TEST_CASE("VFS: no path climbs above the root", "[hostile][vfs]") {
    using vfs::VirtualFileSystem;
    CHECK(VirtualFileSystem::normalize("../x") == "/x");
    CHECK(VirtualFileSystem::normalize("/a/../../x") == "/x");
    CHECK(VirtualFileSystem::normalize("/a/../..") == "/");
    CHECK(VirtualFileSystem::normalize("/a/b/..") == "/a");
    CHECK(VirtualFileSystem::normalize("a\\..\\..\\B") == "/b");
    CHECK(VirtualFileSystem::normalize("/a/.") == "/a");
    CHECK(VirtualFileSystem::normalize("") == "/");
    CHECK(VirtualFileSystem::normalize("/a/..b/c..") == "/a/..b/c..");
}

TEST_CASE("Folder mount: a path cannot leave the folder", "[hostile][vfs]") {
    const auto dir = fresh_dir("climb");
    write(dir / "secret.txt", "secret");
    write(dir / "map/here.txt", "here");

    vfs::VirtualFileSystem files;
    files.mount("/", std::make_unique<vfs::DirectoryMount>(dir / "map"));
    CHECK(text_of(files.read_file("/here.txt")) == "here");
    CHECK(text_of(files.read_file("/gone/../here.txt")) == "here");
    for (const char* path : {"../secret.txt", "/../secret.txt", "a/../../secret.txt",
                             "..\\secret.txt"}) {
        CAPTURE(path);
        CHECK_FALSE(files.read_file(path));
        CHECK_FALSE(files.file_exists(path));
        CHECK_FALSE(files.get_file_info(path));
    }

    // The mount does not lean on its caller to have cleaned the path.
    const vfs::DirectoryMount mount(dir / "map");
    const std::string absolute = (dir / "secret.txt").generic_string();
    for (const auto& path : {std::string("/../secret.txt"), std::string("../secret.txt"),
                             absolute, "/" + absolute, "//" + absolute}) {
        CAPTURE(path);
        CHECK_FALSE(mount.read_file(path));
        CHECK_FALSE(mount.file_exists(path));
    }
    CHECK(mount.find_files("/..", "*").empty());
}

TEST_CASE("Folder mount: links are followed, and a broken one is not there",
          "[hostile][vfs]") {
    const auto dir = fresh_dir("links");
    write(dir / "work/id.lua", "mine");
    write(dir / "map/real/a.lua", "a");
    std::error_code ec;
    fs::create_symlink(dir / "work/id.lua", dir / "map/out.lua", ec);
    if (ec) SKIP("this file system has no links");
    fs::create_directory_symlink(dir / "work", dir / "map/outdir");
    fs::create_symlink("real/a.lua", dir / "map/in.lua");
    fs::create_symlink("loop.lua", dir / "map/loop.lua");
    fs::create_symlink("nowhere.lua", dir / "map/dangling.lua");

    // As retail: a mod author links the folder they work in into the game's.
    const vfs::DirectoryMount mount(dir / "map");
    CHECK(text_of(mount.read_file("/out.lua")) == "mine");
    CHECK(text_of(mount.read_file("/outdir/id.lua")) == "mine");
    CHECK(text_of(mount.read_file("/in.lua")) == "a");

    // Neither ends the program.
    for (const char* broken : {"/loop.lua", "/dangling.lua"}) {
        CAPTURE(broken);
        CHECK_FALSE(mount.file_exists(broken));
        CHECK_FALSE(mount.read_file(broken));
        CHECK_FALSE(mount.get_file_info(broken));
    }
    CHECK(mount.find_files("/", "*.lua") ==
          std::vector<std::string>{"/in.lua", "/out.lua", "/real/a.lua"});

    fs::create_directory_symlink(dir / "map", dir / "vault");
    CHECK(text_of(vfs::DirectoryMount(dir / "vault").read_file("/real/a.lua")) == "a");
}

TEST_CASE("Folder mount: a file is found whatever its capitals", "[vfs]") {
    // As the game's maps are on the disk, and as the scripts and the virtual file system ask.
    const auto dir = fresh_dir("capitals");
    write(dir / "maps/SCMP_009/SCMP_009_Save.lua", "save");

    vfs::VirtualFileSystem files;
    files.mount("/maps", std::make_unique<vfs::DirectoryMount>(dir / "maps"));
    for (const char* path : {"/maps/SCMP_009/SCMP_009_Save.lua", "/MAPS/scmp_009/scmp_009_save.lua"}) {
        CAPTURE(path);
        CHECK(text_of(files.read_file(path)) == "save");
        CHECK(files.file_exists(path));
        CHECK(files.get_file_info(path));
    }
    CHECK(files.find_files("/maps/scmp_009", "*_save.lua") ==
          std::vector<std::string>{"/maps/scmp_009/scmp_009_save.lua"});
    CHECK_FALSE(files.file_exists("/maps/scmp_009/scmp_009.scmap"));
    CHECK_FALSE(files.file_exists("/maps/scmp_00/scmp_009_save.lua"));

    // One written after it was asked for is there at once.
    CHECK_FALSE(vfs::DirectoryMount(dir).file_exists("/maps/new/a.lua"));
    write(dir / "maps/New/A.lua", "new");
    CHECK(text_of(vfs::DirectoryMount(dir).read_file("/maps/new/a.lua")) == "new");
}

TEST_CASE("Folder mount: what cannot be read as a file is not there",
          "[hostile][vfs]") {
    const auto dir = fresh_dir("odd");
    write(dir / "folder/file.txt", "x");
    const vfs::DirectoryMount mount(dir);
    CHECK_FALSE(mount.read_file("/folder"));
    CHECK_FALSE(mount.read_file("/"));
    REQUIRE(mount.get_file_info("/folder"));
    CHECK(mount.get_file_info("/folder")->is_folder);
    // Longer than a file name can be: an error from the disk, not a "no".
    const std::string long_name = "/" + std::string(2000, 'n') + ".lua";
    CHECK_FALSE(mount.file_exists(long_name));
    CHECK_FALSE(mount.read_file(long_name));
    CHECK(mount.find_files(long_name, "*").empty());
}

TEST_CASE("Lua: a folder or a pipe is not a file to run", "[hostile][lua]") {
    const auto dir = fresh_dir("not_a_file");
    lua::LuaState state;
    CHECK_FALSE(state.do_file(dir));
    CHECK_FALSE(state.do_file(dir / "nothing.lua"));
    write(dir / "empty.lua", "");
    CHECK(state.do_file(dir / "empty.lua"));
}

// --- Fonts ------------------------------------------------------------------

TEST_CASE("Fonts come from the game's own folder and from nowhere else",
          "[hostile][vfs][font]") {
    const auto dir = fresh_dir("fonts");
    std::ifstream in(fs::path(OSC_TEST_SOURCE_DIR) /
                         "../src/bootstrap/assets/ChakraPetch-Regular.ttf",
                     std::ios::binary);
    const std::string good(std::istreambuf_iterator<char>(in), {});
    REQUIRE(good.size() > 1000);
    // A font as far as stb_truetype looks: every table lies outside the file.
    std::string bad = good;
    const int tables = (static_cast<unsigned char>(bad[4]) << 8) |
                       static_cast<unsigned char>(bad[5]);
    for (int i = 0; i < tables; i++) bad.replace(12 + 16 * i + 8, 4, "\x70\1\1\1", 4);

    write(dir / "game/fonts/arial.ttf", good);
    write(dir / "vault/evil/font.ttf", bad);
    fs::create_directories(dir / "game/gamedata");
    zip(dir / "game/gamedata/mod.scd", {stored("fonts/arial.ttf", bad),
                                        stored("fonts/fancy.ttf", bad)});
    write(dir / "init.lua", R"(
        path = {
            { dir = fa_path .. '/gamedata/mod.scd', mountpoint = '/' },
            { dir = InitFileDir .. '/vault/evil', mountpoint = '/mods/evil' },
            { dir = fa_path, mountpoint = '/' },
        })");
    lua::LuaState state;
    vfs::VirtualFileSystem files;
    lua::InitLoader loader;
    REQUIRE(loader.execute_init(state, {dir / "init.lua", dir / "game", {}}, files));
    // The mod's files are there, and first, for everybody else.
    REQUIRE((text_of(files.read_file("/fonts/arial.ttf")) == bad));
    REQUIRE((text_of(files.read_file("/mods/evil/font.ttf")) == bad));

    for (const char* family : {"Arial", "", "Fancy", "../mods/evil/font",
                               "..\\mods\\evil\\font"}) {
        CAPTURE(family);
        CHECK((text_of(ui::load_font_file(&files, family)) == good)); // no dump
    }

    // Without the game's folder there is no font, not the mod's.
    vfs::VirtualFileSystem only_mod;
    only_mod.mount("/", std::make_unique<vfs::ZipMount>(dir / "game/gamedata/mod.scd"));
    CHECK_FALSE(ui::load_font_file(&only_mod, "Arial"));
}

TEST_CASE("A map from the vault adds to /maps and takes nothing of the game's",
          "[hostile][vfs]") {
    // As FAF's init file has it: every map in a place of its own, before the game.
    // final_rush_pro has folders of the game's names in it, lua among them.
    const auto dir = fresh_dir("vault-map");
    write(dir / "vault/rush/rush_scenario.lua", "map");
    write(dir / "vault/rush/lua/ui/uiutil.lua", "map");
    write(dir / "vault/rush/lua/only_here.lua", "map");
    write(dir / "game/lua/ui/uiutil.lua", "game");
    write(dir / "init.lua", R"(
        path = {
            { dir = InitFileDir .. '/vault/rush', mountpoint = '/maps/rush' },
            { dir = fa_path, mountpoint = '/' },
        })");
    lua::LuaState state;
    vfs::VirtualFileSystem files;
    lua::InitLoader loader;
    REQUIRE(loader.execute_init(state, {dir / "init.lua", dir / "game", {}}, files));
    for (const char* name : {"/lua/ui/uiutil.lua", "/LUA/UI/UiUtil.lua", "lua\\ui\\uiutil.lua",
                             "/maps/rush/../../lua/ui/uiutil.lua"}) {
        CAPTURE(name);
        const auto file = files.read_file(name);
        CHECK((!file || text_of(file) == "game"));
    }
    CHECK((text_of(files.read_file("/lua/ui/uiutil.lua")) == "game"));
    CHECK_FALSE(files.read_file("/lua/only_here.lua"));
    CHECK(files.find_files("/lua", "*.lua").size() == 1);
    CHECK(files.find_files("/maps", "*_scenario.lua").size() == 1);
    CHECK((text_of(files.read_file("/maps/rush/lua/ui/uiutil.lua")) == "map"));
}

// --- Archives ---------------------------------------------------------------

TEST_CASE("Archive: names of any length the format allows", "[hostile][vfs]") {
    const auto dir = fresh_dir("names");
    // 512 is where the old buffer ended without a terminator.
    std::vector<Entry> entries;
    for (const size_t length : {511u, 512u, 600u, 65535u})
        entries.push_back(stored("maps/" + std::string(length - 5, 'n'),
                                 std::to_string(length)));
    const vfs::ZipMount mount(zip(dir / "names.zip", entries));
    for (const auto& e : entries) {
        CAPTURE(e.name.size());
        CHECK(text_of(mount.read_file("/" + e.name)) == e.data);
    }
    CHECK(mount.find_files("/maps", "*").size() == entries.size());
}

TEST_CASE("Archive: a name with .. in it reaches nothing", "[hostile][vfs]") {
    const auto dir = fresh_dir("dots");
    write(dir / "outside.txt", "on disk");
    vfs::VirtualFileSystem files;
    files.mount("/", std::make_unique<vfs::ZipMount>(
        zip(dir / "dots.zip", {stored("../outside.txt", "in zip"), stored("in.txt", "in")})));
    CHECK_FALSE(files.read_file("/../outside.txt"));
    CHECK_FALSE(files.read_file("/outside.txt"));
    CHECK(text_of(files.read_file("/in.txt")) == "in");
}

TEST_CASE("Archive: an entry that claims more than it can hold is refused",
          "[hostile][vfs]") {
    const auto dir = fresh_dir("sizes");
    auto big_stored = stored("a.bin", "four");
    auto big_deflated = deflated("a.bin", "four");
    auto unknown = stored("a.bin", "four");
    std::string reason;
    Entry bad;
    SECTION("stored") {
        bad = big_stored;
        bad.claimed = 0x7FFFFFFF;
        reason = "more bytes than are stored";
    }
    SECTION("deflated") {
        bad = big_deflated;
        bad.claimed = static_cast<u32>(bad.data.size()) * 1032 + 1;
        reason = "more bytes than deflate can produce";
    }
    SECTION("packed size larger than the archive") {
        bad = big_deflated;
        bad.claimed_packed = 0x7FFFFFFF;
        bad.claimed = 0x7FFFFFFF;
        reason = "larger than the archive";
    }
    SECTION("over 2 GB") {
        bad = big_deflated;
        bad.claimed = 0xFFFFFFF0;
        reason = "over 2 GB";
    }
    SECTION("a method this reader does not have") {
        bad = unknown;
        bad.method = 12;
        bad.claimed = 0x7FFFFFFF;
        reason = "unsupported compression method";
    }
    LogLines log;
    AllocProbe probe;
    const vfs::ZipMount mount(zip(dir / "sizes.zip", {bad, stored("b.txt", "fine")}));
    CHECK_FALSE(mount.read_file("/a.bin"));
    CHECK_FALSE(mount.file_exists("/a.bin"));
    CHECK(text_of(mount.read_file("/b.txt")) == "fine");
    CHECK(probe.largest() < 1u << 20);
    CHECK(log.all().size() == 1);
    CHECK(log.naming("'a.bin'", reason) == 1);
}

TEST_CASE("Archive: the most compressible file is still read",
          "[hostile][vfs]") {
    // The shipped URB0401_SpecTeam.dds is 1015 to 1; flat colour gets there.
    const auto dir = fresh_dir("flat");
    const std::string flat(16u << 20, '\0');
    const auto entry = deflated("flat.dds", flat);
    CHECK(entry.claimed / entry.data.size() > 1000);
    const vfs::ZipMount mount(zip(dir / "flat.zip", {entry}));
    CHECK(text_of(mount.read_file("/flat.dds")) == flat);
}

TEST_CASE("Archive: damaged data is refused and named once",
          "[hostile][vfs]") {
    const auto dir = fresh_dir("damage");
    auto entry = deflated("a.lua", std::string(4000, 'x') + "end");
    for (char& c : entry.data) c = static_cast<char>(~c);
    LogLines log;
    const vfs::ZipMount mount(zip(dir / "damage.zip", {entry, stored("b.txt", "fine")}));
    CHECK_FALSE(mount.read_file("/a.lua"));
    CHECK_FALSE(mount.read_file("/a.lua"));
    CHECK(text_of(mount.read_file("/b.txt")) == "fine");
    CHECK(log.naming("'a.lua'", "damaged") == 1);
}

TEST_CASE("Archive: a directory cut in the middle keeps what came before",
          "[hostile][vfs]") {
    const auto dir = fresh_dir("cut");
    const auto path = zip(dir / "cut.zip", {stored("a.txt", "a"), stored("b.txt", "b")});
    std::string bytes;
    {
        std::ifstream in(path, std::ios::binary);
        bytes.assign(std::istreambuf_iterator<char>(in), {});
    }
    bytes[bytes.rfind("PK\1\2") + 1] = '?';
    std::ofstream(path, std::ios::binary) << bytes;
    LogLines log;
    const vfs::ZipMount mount(path);
    CHECK(text_of(mount.read_file("/a.txt")) == "a");
    CHECK_FALSE(mount.read_file("/b.txt"));
    CHECK(log.naming("cut.zip", "1 of its 2 entries") == 1);
}
