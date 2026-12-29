/// The log of what was loaded (--loader-manifest). A small case for each thing that it says:
/// one line for one load, hooks with the file they belong to, who has asked for it, and which
/// mounts had it.
#include <catch2/catch_test_macros.hpp>

#include "lua/engine_bindings.hpp"
#include "lua/deprecated_bindings.hpp"
#include "lua/loader_trace.hpp"
#include "lua/lua_state.hpp"
#include "vfs/mount_point.hpp"
#include "vfs/virtual_file_system.hpp"

#include <algorithm>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

using osc::lua::LoadRole;
using osc::lua::LuaState;

namespace {

class MemoryMount final : public osc::vfs::MountPoint {
public:
    explicit MemoryMount(std::string id) : id_(std::move(id)) {}

    void add(const std::string& path, const std::string& text) {
        files_[osc::vfs::VirtualFileSystem::normalize(path)] =
            std::vector<char>(text.begin(), text.end());
    }

    std::optional<std::vector<char>> read_file(
        std::string_view p) const override {
        auto it = files_.find(osc::vfs::VirtualFileSystem::normalize(p));
        if (it == files_.end()) return std::nullopt;
        return it->second;
    }
    bool file_exists(std::string_view p) const override {
        return files_.count(osc::vfs::VirtualFileSystem::normalize(p)) > 0;
    }
    std::vector<std::string> find_files(std::string_view,
                                        std::string_view) const override {
        return {};
    }
    std::optional<osc::vfs::FileInfo> get_file_info(
        std::string_view p) const override {
        auto it = files_.find(osc::vfs::VirtualFileSystem::normalize(p));
        if (it == files_.end()) return std::nullopt;
        osc::vfs::FileInfo i;
        i.size_bytes = static_cast<osc::u64>(it->second.size());
        return i;
    }
    std::string provider_id() const override { return id_; }

private:
    std::string id_;
    std::map<std::string, std::vector<char>> files_;
};

/// A state with a few files. The log is one for the whole process, so each test begins it anew.
struct Fixture {
    LuaState state;
    osc::vfs::VirtualFileSystem vfs;
    MemoryMount* mount = nullptr;

    explicit Fixture(const char* vm = "sim", const char* instance = "sim#1") {
        auto m = std::make_unique<MemoryMount>("mem:primary");
        mount = m.get();
        vfs.mount("/", std::move(m));
        state.set_vfs(&vfs);
        // Here is doscript.
        osc::lua::register_blueprint_bindings(state);
        osc::lua::set_vm_name(state.raw(), vm);
        osc::lua::set_vm_instance(state.raw(), instance);
    }

    void add(const std::string& p, const std::string& src) { mount->add(p, src); }

    void run(const std::string& lua) {
        auto r = state.do_string(lua);
        if (!r.ok()) UNSCOPED_INFO("lua: " << r.error().message);
    }
};

/// The whole path, because /schook/lua/base.lua contains /lua/base.lua.
std::vector<osc::lua::LoadSpan> spans_for(const std::string& path) {
    const auto want = osc::vfs::VirtualFileSystem::normalize(path);
    std::vector<osc::lua::LoadSpan> out;
    for (const auto& s : osc::lua::loader_spans())
        if (s.resolved == want) out.push_back(s);
    return out;
}

void start_trace() { osc::lua::set_loader_trace(true, "fixture", "retail"); }
void stop_trace() { osc::lua::set_loader_trace(false, "fixture", "retail"); }

} // namespace

TEST_CASE("a load attempt produces exactly one span with one outcome",
          "[loader-trace]") {
    // One line for one load, whether it fails or not.
    start_trace();
    Fixture f;

    SECTION("success") {
        f.add("/lua/ok.lua", "x = 1\n");
        f.run("doscript('/lua/ok.lua')");
        auto s = spans_for("/lua/ok.lua");
        REQUIRE(s.size() == 1);
        CHECK(s[0].outcome == "success");
    }

    SECTION("a missing file is a read-error, not silence") {
        f.run("pcall(doscript, '/lua/nope.lua')");
        auto s = spans_for("/lua/nope.lua");
        REQUIRE(s.size() == 1);
        CHECK(s[0].outcome == "read-error");
    }

    SECTION("a compile failure is recorded") {
        f.add("/lua/bad.lua", "this is not lua ((( \n");
        f.run("pcall(doscript, '/lua/bad.lua')");
        auto s = spans_for("/lua/bad.lua");
        REQUIRE(s.size() == 1);
        CHECK(s[0].outcome == "compile-error");
    }

    SECTION("a runtime failure is recorded, and is NOT a success") {
        f.add("/lua/raise.lua", "error('boom')\n");
        f.run("pcall(doscript, '/lua/raise.lua')");
        auto s = spans_for("/lua/raise.lua");
        REQUIRE(s.size() == 1);
        CHECK(s[0].outcome == "runtime-error");
        CHECK(s[0].error.find("boom") != std::string::npos);
    }
    stop_trace();
}

TEST_CASE("nested loads carry parent ids", "[loader-trace]") {
    start_trace();
    Fixture f;
    f.add("/lua/parent.lua", "doscript('/lua/child.lua')\n");
    f.add("/lua/child.lua", "y = 1\n");
    f.run("doscript('/lua/parent.lua')");

    auto p = spans_for("/lua/parent.lua");
    auto c = spans_for("/lua/child.lua");
    REQUIRE(p.size() == 1);
    REQUIRE(c.size() == 1);
    CHECK(c[0].parent_id == p[0].id);
    CHECK(p[0].parent_id == 0);
    stop_trace();
}

TEST_CASE("a hook is a child of its BASE chunk, not of the base's last child",
          "[loader-trace]") {
    // The hook belongs to its own file and not to one that was loaded in between.
    start_trace();
    Fixture f;
    f.add("/lua/base.lua", "doscript('/lua/nested.lua')\n");
    f.add("/lua/nested.lua", "z = 1\n");
    f.add("/schook/lua/base.lua", "hooked = true\n");
    f.run("doscript('/lua/base.lua')");

    auto base = spans_for("/lua/base.lua");
    auto nested = spans_for("/lua/nested.lua");
    auto hook = spans_for("/schook/lua/base.lua");
    REQUIRE(base.size() == 1);
    REQUIRE(nested.size() == 1);
    REQUIRE(hook.size() == 1);

    CHECK(hook[0].parent_id == base[0].id);
    CHECK(hook[0].parent_id != nested[0].id);
    CHECK(hook[0].loader == "hook");
    CHECK(hook[0].outcome == "success");
    stop_trace();
}

TEST_CASE("a failing hook is recorded as a failure, not as a missing hook",
          "[loader-trace]") {
    // More than one hook.
    start_trace();
    Fixture f;
    f.add("/lua/base2.lua", "q = 1\n");
    f.add("/schook/lua/base2.lua", "error('hook blew up')\n");
    f.run("pcall(doscript, '/lua/base2.lua')");

    auto hook = spans_for("/schook/lua/base2.lua");
    REQUIRE(hook.size() == 1);
    CHECK(hook[0].outcome == "runtime-error");
    stop_trace();
}

TEST_CASE("native origin does not imply root", "[loader-trace]") {
    // That the engine has asked for it is one thing, and what it is for another, which has to
    // be said.
    start_trace();
    Fixture f;

    SECTION("an undeclared native load stays other-native") {
        (void)f.state.do_buffer("a = 1\n", 6, "@/lua/undeclared.lua");
        auto s = spans_for("/lua/undeclared.lua");
        REQUIRE(s.size() == 1);
        CHECK(s[0].caller_kind == "native");
        CHECK(s[0].role == LoadRole::OtherNative);
        CHECK(s[0].root_id.empty());
    }

    SECTION("a declared root is a root, and carries its manifest id") {
        osc::lua::set_next_load_role(LoadRole::Root, "/lua/SimInit.lua");
        (void)f.state.do_buffer("b = 1\n", 6, "@/lua/siminit.lua");
        auto s = spans_for("/lua/siminit.lua");
        REQUIRE(s.size() == 1);
        CHECK(s[0].role == LoadRole::Root);
        CHECK(s[0].root_id == "/lua/SimInit.lua");
    }

    SECTION("a declaration applies to ONE load and does not leak") {
        osc::lua::set_next_load_role(LoadRole::Root, "/lua/SimInit.lua");
        (void)f.state.do_buffer("c = 1\n", 6, "@/lua/first.lua");
        (void)f.state.do_buffer("d = 1\n", 6, "@/lua/second.lua");
        auto first = spans_for("/lua/first.lua");
        auto second = spans_for("/lua/second.lua");
        REQUIRE(first.size() == 1);
        REQUIRE(second.size() == 1);
        CHECK(first[0].role == LoadRole::Root);
        // For one load only.
        CHECK(second[0].role == LoadRole::OtherNative);
    }
    stop_trace();
}

TEST_CASE("two VM instances are distinguishable", "[loader-trace]") {
    // Two states, and each imports for itself.
    start_trace();
    {
        Fixture a("sim", "sim#1");
        a.add("/lua/shared.lua", "s = 1\n");
        a.run("doscript('/lua/shared.lua')");

        Fixture b("sim", "sim#reload");
        b.add("/lua/shared.lua", "s = 2\n");
        b.run("doscript('/lua/shared.lua')");
    }
    auto s = spans_for("/lua/shared.lua");
    REQUIRE(s.size() == 2);
    CHECK(s[0].vm_instance == "sim#1");
    CHECK(s[1].vm_instance == "sim#reload");
    CHECK(s[0].vm_instance != s[1].vm_instance);
    // Other bytes, another checksum.
    CHECK(s[0].content_sha != s[1].content_sha);
    stop_trace();
}

TEST_CASE("provider competition counts DISTINCT providers, not mount entries",
          "[loader-trace]") {
    // One archive that is mounted twice is one place.
    start_trace();
    LuaState state;
    osc::vfs::VirtualFileSystem vfs;
    for (int i = 0; i < 3; ++i) {
        auto m = std::make_unique<MemoryMount>("mem:same-archive");
        m->add("/lua/dup.lua", "k = 1\n");
        vfs.mount("/", std::move(m));
    }
    state.set_vfs(&vfs);
    osc::lua::register_blueprint_bindings(state);
    (void)state.do_string("doscript('/lua/dup.lua')");

    auto s = spans_for("/lua/dup.lua");
    REQUIRE(s.size() == 1);
    CHECK(s[0].candidate_mount_instances == 3);   // three mount entries...
    CHECK(s[0].candidates.size() == 1);           // ...but ONE provider
    stop_trace();
}

TEST_CASE("tracing off produces no spans", "[loader-trace]") {
    // It can be switched off.
    stop_trace();
    const std::size_t before = osc::lua::loader_spans().size();
    Fixture f;
    f.add("/lua/quiet.lua", "n = 1\n");
    f.run("doscript('/lua/quiet.lua')");
    CHECK(osc::lua::loader_spans().size() == before);
}
