#include <catch2/catch_test_macros.hpp>
#include "vfs/virtual_file_system.hpp"
#include "vfs/directory_mount.hpp"

#include <array>
#include <fstream>
#include <memory>
#include <string>
#include <thread>

using namespace osc::vfs;

TEST_CASE("VFS path normalization", "[vfs]") {
    CHECK(VirtualFileSystem::normalize("/foo/bar") == "/foo/bar");
    CHECK(VirtualFileSystem::normalize("/foo//bar") == "/foo/bar");
    CHECK(VirtualFileSystem::normalize("/foo/./bar") == "/foo/bar");
    CHECK(VirtualFileSystem::normalize("/foo/../bar") == "/bar");
    CHECK(VirtualFileSystem::normalize("\\foo\\bar") == "/foo/bar");
    CHECK(VirtualFileSystem::normalize("/FOO/BAR") == "/foo/bar");
    CHECK(VirtualFileSystem::normalize("foo/bar") == "/foo/bar");
    CHECK(VirtualFileSystem::normalize("/") == "/");
}

TEST_CASE("VFS mount and read", "[vfs]") {
    // Without anything mounted.
    VirtualFileSystem vfs;
    CHECK(vfs.mount_count() == 0);
    CHECK_FALSE(vfs.file_exists("/nonexistent"));
    CHECK_FALSE(vfs.read_file("/nonexistent").has_value());
}

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <minizip/zip.h>
#include "vfs/zip_mount.hpp"
#include "lua/lua_state.hpp"
#include "lua/engine_bindings.hpp"

extern "C" {
#include <lua.h>
}

namespace {

class MemoryMount final : public MountPoint {
public:
    void add(std::string path, std::string data) {
        files_[VirtualFileSystem::normalize(path)] = std::move(data);
    }
    std::optional<std::vector<char>> read_file(
        std::string_view relative_path) const override {
        auto p = VirtualFileSystem::normalize(relative_path);
        auto it = files_.find(p);
        if (it == files_.end()) return std::nullopt;
        return std::vector<char>(it->second.begin(), it->second.end());
    }
    bool file_exists(std::string_view relative_path) const override {
        return files_.contains(VirtualFileSystem::normalize(relative_path));
    }
    std::vector<std::string> find_files(std::string_view,
                                        std::string_view) const override {
        return {};
    }
    std::optional<FileInfo> get_file_info(
        std::string_view relative_path) const override {
        auto p = VirtualFileSystem::normalize(relative_path);
        auto it = files_.find(p);
        if (it == files_.end()) return std::nullopt;
        FileInfo info;
        info.size_bytes = static_cast<osc::u64>(it->second.size());
        return info;
    }
private:
    std::unordered_map<std::string, std::string> files_;

    std::string provider_id() const override {
        return "test:memory";
    }
};

} // namespace

TEST_CASE("ZipMount lookup is case-insensitive (NTFS semantics)", "[vfs]") {
    namespace fs = std::filesystem;
    auto tmp = fs::temp_directory_path() / "osc_vfs_case_test.zip";
    fs::remove(tmp);
    {
        zipFile zf = zipOpen(tmp.string().c_str(), APPEND_STATUS_CREATE);
        REQUIRE(zf != nullptr);
        zip_fileinfo zi{};
        REQUIRE(zipOpenNewFileInZip(zf, "effects/Emitters/Mixed_Case_File.bp",
                                    &zi, nullptr, 0, nullptr, 0, nullptr,
                                    Z_DEFLATED, Z_DEFAULT_COMPRESSION)
                == ZIP_OK);
        const char* content = "return { ok = 42 }";
        zipWriteInFileInZip(zf, content,
                            static_cast<unsigned>(std::strlen(content)));
        zipCloseFileInZip(zf);
        zipClose(zf, nullptr);
    }

    {
    ZipMount zm(tmp);
    // The scripts write small letters, and the archives have both.
    CHECK(zm.file_exists("/effects/emitters/mixed_case_file.bp"));
    CHECK(zm.file_exists("/Effects/EMITTERS/Mixed_Case_File.bp"));
    CHECK(zm.file_exists("effects/emitters/mixed_case_file.bp"));
    auto data = zm.read_file("effects/emitters/mixed_case_file.bp");
    REQUIRE(data.has_value());
    CHECK(std::string(data->begin(), data->end()) == "return { ok = 42 }");
    CHECK_FALSE(zm.file_exists("/effects/emitters/other.bp"));
    // From the archive's list, and the same for a file that is read for it.
    MemoryMount other;
    other.add("/mixed_case_file.bp", "return { ok = 42 }");
    REQUIRE(zm.checksum("/effects/emitters/mixed_case_file.bp").has_value());
    CHECK(zm.checksum("/effects/emitters/mixed_case_file.bp") == other.checksum("/mixed_case_file.bp"));
    CHECK_FALSE(zm.checksum("/effects/emitters/other.bp").has_value());
    } // Windows removes no file that is open

    fs::remove(tmp);
}

TEST_CASE("ZipMount reads the RIGHT file after the O(1) directory seek",
          "[vfs]") {
    // An archive's entries are read by the position that was found when it was opened. Many of
    // them, all different and in a mixed order, because a wrong position would give another
    // file without an error.
    namespace fs = std::filesystem;
    auto tmp = fs::temp_directory_path() / "osc_vfs_seek_test.zip";
    fs::remove(tmp);

    constexpr int kCount = 64;
    {
        zipFile zf = zipOpen(tmp.string().c_str(), APPEND_STATUS_CREATE);
        REQUIRE(zf != nullptr);
        for (int i = 0; i < kCount; ++i) {
            zip_fileinfo zi{};
            const std::string name = "units/UNIT" + std::to_string(i) + ".bp";
            REQUIRE(zipOpenNewFileInZip(zf, name.c_str(), &zi, nullptr, 0,
                                        nullptr, 0, nullptr, Z_DEFLATED,
                                        Z_DEFAULT_COMPRESSION) == ZIP_OK);
            // They differ in length as well.
            const std::string body =
                "return { id = " + std::to_string(i) + ", pad = '" +
                std::string(static_cast<size_t>(i) + 1, 'x') + "' }";
            zipWriteInFileInZip(zf, body.data(),
                                static_cast<unsigned>(body.size()));
            zipCloseFileInZip(zf);
        }
        zipClose(zf, nullptr);
    }

    {
    ZipMount zm(tmp);

    auto expect = [&](int i) {
        return "return { id = " + std::to_string(i) + ", pad = '" +
               std::string(static_cast<size_t>(i) + 1, 'x') + "' }";
    };

    // 0, 63, 1, 62, and so on.
    for (int step = 0; step < kCount; ++step) {
        const int i = (step % 2 == 0) ? step / 2 : kCount - 1 - step / 2;
        const std::string path =
            "/units/unit" + std::to_string(i) + ".bp";  // lowercase on purpose
        auto data = zm.read_file(path);
        REQUIRE(data.has_value());
        CHECK(std::string(data->begin(), data->end()) == expect(i));
    }

    // The same one again and again, because the archive has one place for reading.
    for (int rep = 0; rep < 5; ++rep) {
        auto a = zm.read_file("/units/unit7.bp");
        auto b = zm.read_file("/units/unit40.bp");
        REQUIRE(a.has_value());
        REQUIRE(b.has_value());
        CHECK(std::string(a->begin(), a->end()) == expect(7));
        CHECK(std::string(b->begin(), b->end()) == expect(40));
    }

    CHECK_FALSE(zm.read_file("/units/unit999.bp").has_value());
    }

    fs::remove(tmp);
}

TEST_CASE("Files are found in what is mounted below the directory", "[vfs]") {
    const auto dir = std::filesystem::path(OSC_TEST_TMP_DIR) / "vfs-below";
    std::filesystem::create_directories(dir / "deeper");
    std::ofstream(dir / "mod_info.lua") << "uid = 'one'";
    std::ofstream(dir / "deeper" / "other_info.lua") << "uid = 'two'";
    // FAF's init file gives each of the player's mods and maps such a place.
    osc::vfs::VirtualFileSystem vfs;
    vfs.mount("/mods/Some Mod", std::make_unique<osc::vfs::DirectoryMount>(dir));
    using Files = std::vector<std::string>;
    CHECK(vfs.find_files("/mods", "*mod_info.lua") == Files{"/mods/some mod/mod_info.lua"});
    CHECK(vfs.find_files("/", "*mod_info.lua").size() == 1);
    CHECK(vfs.find_files("/mods", "*_info.lua").size() == 2);
    CHECK(vfs.find_files("/mods/some mod", "*mod_info.lua").size() == 1);
    CHECK(vfs.find_files("/mod", "*mod_info.lua").empty());
    CHECK(vfs.find_files("/maps", "*mod_info.lua").empty());
}

TEST_CASE("dofile loads from the VFS, not the real filesystem", "[vfs][lua]") {
    VirtualFileSystem vfs;
    auto mem = std::make_unique<MemoryMount>();
    mem->add("/Test/MixedCase.lua", "return { answer = 42 }\n");
    vfs.mount("/", std::move(mem));

    osc::lua::LuaState state;
    osc::lua::register_blueprint_bindings(state);
    state.set_vfs(&vfs);

    // In small letters. The ordinary dofile would not find it.
    auto r = state.do_string(
        "local t = dofile('/test/mixedcase.lua')\n"
        "dofile_result = t.answer");
    if (!r) INFO(r.error().message);
    REQUIRE(r.ok());

    lua_State* L = state.raw();
    lua_getglobal(L, "dofile_result");
    REQUIRE(lua_tonumber(L, -1) == 42.0);
    lua_pop(L, 1);
}

TEST_CASE("a mounted archive can be replaced, and what is mounted stays the old one", "[vfs][zip]") {
    namespace fs = std::filesystem;
    // As FAF's client updates one while we are open. From this process, because Windows asks what
    // each opening of a file allows, and not whose it is.
    const fs::path dir = fs::path(OSC_TEST_TMP_DIR) / "vfs-replaced";
    fs::remove_all(dir);
    fs::create_directories(dir);
    const auto archive = [&dir](const char* name, char letter) {
        const fs::path path = dir / name;
        zipFile zf = zipOpen(path.string().c_str(), APPEND_STATUS_CREATE);
        REQUIRE(zf);
        zip_fileinfo info{};
        // Stored, and larger than any buffer. The new one has it at another place.
        const std::string before(letter == 'n' ? 5000 : 0, '-'), text(200000, letter);
        for (const auto& [file, data] : {std::pair("first.txt", &before), std::pair("lua/version.lua", &text)}) {
            REQUIRE(zipOpenNewFileInZip(zf, file, &info, nullptr, 0, nullptr, 0, nullptr, 0, 0) == ZIP_OK);
            zipWriteInFileInZip(zf, data->data(), static_cast<unsigned>(data->size()));
            zipCloseFileInZip(zf);
        }
        zipClose(zf, nullptr);
        return path;
    };
    const auto letter_in = [](const ZipMount& mount) {
        const auto data = mount.read_file("lua/version.lua");
        if (!data || data->size() != 200000) return '?';
        return std::count(data->begin(), data->end(), data->front()) == 200000 ? data->front() : '?';
    };
    const fs::path fresh = archive("new.nx2", 'n'), used = archive("lua.nx2", 'o');
    const ZipMount mounted(used);
    REQUIRE(letter_in(mounted) == 'o');

#ifdef _WIN32
    // Into the file itself: refused here, and nowhere else.
    std::error_code ec;
    CHECK_FALSE(fs::copy_file(fresh, used, fs::copy_options::overwrite_existing, ec));
    CHECK_FALSE(std::ofstream(used, std::ios::binary | std::ios::in | std::ios::out).is_open());
    CHECK(letter_in(mounted) == 'o');
#endif

    SECTION("deleted, and the new one copied") {
        // Not fs::remove(), which asks Windows for more than FAF's client does.
        CHECK(std::remove(used.string().c_str()) == 0);
    }
    SECTION("moved away, and the new one copied") {
        CHECK(std::rename(used.string().c_str(), (dir / "cached").string().c_str()) == 0);
    }
    std::error_code copied;
    CHECK(fs::copy_file(fresh, used, copied));
    CHECK(letter_in(mounted) == 'o');
    CHECK(letter_in(ZipMount(used)) == 'n');
}

TEST_CASE("two threads may ask for files at the same time", "[vfs]") {
    VirtualFileSystem vfs;
    std::array<int, 2> found{};
    const auto ask = [&](size_t who) { // each for its own and for the other's, which nobody has asked for before
        for (int i = 0; i < 20000; ++i)
            found[who] += vfs.get_file_info("/lua/" + std::to_string(i % 2 == 0 ? i : i * 2 + static_cast<int>(who))).has_value();
    };
    std::thread other(ask, 1);
    ask(0);
    other.join();
    CHECK((found[0] == 0 && found[1] == 0));
}
