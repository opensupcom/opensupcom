#include <catch2/catch_test_macros.hpp>
#include "core/front_end_data.hpp"
#include "core/log.hpp"
#include "lua/engine_bindings.hpp"
#include "lua/lua_state.hpp"
#include "lua/moho_bindings.hpp"
#include "lua/session_chat.hpp"
#include "sim/sim_state.hpp"
#include "ui/ui_control.hpp"
#include "vfs/mount_point.hpp"
#include "vfs/virtual_file_system.hpp"

#include <cstring>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

extern "C" {
#include <lua.h>
}

using namespace osc::lua;

namespace {

class MemoryMount final : public osc::vfs::MountPoint {
public:
    void add(std::string path, std::vector<char> data) {
        files_[osc::vfs::VirtualFileSystem::normalize(path)] = std::move(data);
    }

    std::optional<std::vector<char>> read_file(
        std::string_view relative_path) const override {
        auto path = osc::vfs::VirtualFileSystem::normalize(relative_path);
        auto it = files_.find(path);
        if (it == files_.end()) return std::nullopt;
        return it->second;
    }

    bool file_exists(std::string_view relative_path) const override {
        auto path = osc::vfs::VirtualFileSystem::normalize(relative_path);
        return files_.find(path) != files_.end();
    }

    std::vector<std::string> find_files(
        std::string_view, std::string_view) const override {
        return {};
    }

    std::optional<osc::vfs::FileInfo> get_file_info(
        std::string_view relative_path) const override {
        auto path = osc::vfs::VirtualFileSystem::normalize(relative_path);
        auto it = files_.find(path);
        if (it == files_.end()) return std::nullopt;
        osc::vfs::FileInfo info;
        info.size_bytes = static_cast<osc::u64>(it->second.size());
        return info;
    }

private:
    std::unordered_map<std::string, std::vector<char>> files_;

    std::string provider_id() const override {
        return "test:memory";
    }
};

bool global_bool(lua_State* L, const char* name) {
    lua_getglobal(L, name);
    const bool value = lua_toboolean(L, -1) != 0;
    lua_pop(L, 1);
    return value;
}

std::string global_string(lua_State* L, const char* name) {
    lua_getglobal(L, name);
    std::string value = lua_type(L, -1) == LUA_TSTRING ? lua_tostring(L, -1) : "";
    lua_pop(L, 1);
    return value;
}

double global_number(lua_State* L, const char* name) {
    lua_getglobal(L, name);
    double value = lua_type(L, -1) == LUA_TNUMBER ? lua_tonumber(L, -1) : 0.0;
    lua_pop(L, 1);
    return value;
}

} // namespace

TEST_CASE("LuaState creation and basic execution", "[lua]") {
    LuaState state;
    REQUIRE(state.raw() != nullptr);

    auto result = state.do_string("x = 1 + 2");
    REQUIRE(result.ok());
}

TEST_CASE("a plain table answers no name of the library", "[lua]") {
    for (const auto libs : {StandardLibraries::OsIo, StandardLibraries::Base}) {
        LuaState state(libs);
        // Every name there is, by the libraries themselves: globals and what is in `table`.
        const auto result = state.do_string(R"(
            local names, asked = {}, 0
            for name in table do names[name] = true end
            for name, value in _G do if type(value) == 'function' or type(value) == 'cfunction' then names[name] = true end end
            answered = ''
            for name in names do
                asked = asked + 1
                local t = {}
                if t[name] ~= nil then answered = answered .. ' ' .. name end
            end
            enough = asked > 25 and names.next and names.unpack and names.insert and names.getn
            -- What FAF's profiler does with the name of each function that is called.
            counted = pcall(function() local t = {} t.next = (t.next or 0) + 1 end)
            method = pcall(function() return ({ 10, 20 }):getn() end)
            text = ('abc'):upper()
            -- getmetatable gives what they all share, and it is empty.
            local shared = getmetatable({})
            same = type(shared) == 'table' and shared == getmetatable({ 1 }) and next(shared) == nil
            own = getmetatable(setmetatable({}, { __index = table })).__index == table and setmetatable({ 1, 2 }, { __index = table }):getn() == 2
        )");
        REQUIRE(result.ok());
        lua_State* L = state.raw();
        const auto global = [&](const char* name) {
            lua_getglobal(L, name);
            std::string text = lua_isboolean(L, -1) || lua_isnil(L, -1) ? (lua_toboolean(L, -1) ? "true" : "false")
                               : lua_isstring(L, -1)                      ? lua_tostring(L, -1)
                                                                         : "something";
            lua_pop(L, 1);
            return text;
        };
        CHECK(global("answered") == "");
        CHECK(global("enough") != "false");
        CHECK(global("counted") == "true");
        CHECK(global("method") == "false");
        CHECK(global("text") == "ABC");
        CHECK(global("same") == "true");
        CHECK(global("own") == "true");
    }
}

TEST_CASE("LuaState register and call C function", "[lua]") {
    LuaState state;

    static int called = 0;
    state.register_function("test_fn", [](lua_State* L) -> int {
        called++;
        lua_pushnumber(L, 42);
        return 1;
    });

    called = 0;
    auto result = state.do_string("result = test_fn()");
    REQUIRE(result.ok());
    CHECK(called == 1);
}

TEST_CASE("LuaState != operator (LuaPlus patch)", "[lua]") {
    LuaState state;

    auto result = state.do_string(R"(
        x = 5
        if x != 3 then
            result = true
        else
            result = false
        end
    )");
    REQUIRE(result.ok());

    lua_getglobal(state.raw(), "result");
    CHECK(lua_toboolean(state.raw(), -1) == 1);
    lua_pop(state.raw(), 1);
}

TEST_CASE("LuaState continue statement (LuaPlus patch)", "[lua]") {
    LuaState state;

    auto result = state.do_string(R"(
        sum = 0
        for i = 1, 10 do
            if i == 5 then continue end
            sum = sum + i
        end
    )");
    REQUIRE(result.ok());

    lua_getglobal(state.raw(), "sum");
    // Sum of 1..10 minus 5 = 55 - 5 = 50
    CHECK(lua_tonumber(state.raw(), -1) == 50);
    lua_pop(state.raw(), 1);
}

TEST_CASE("LuaState hex literals (LuaPlus patch)", "[lua]") {
    LuaState state;

    auto result = state.do_string("x = 0xFF");
    REQUIRE(result.ok());

    lua_getglobal(state.raw(), "x");
    CHECK(lua_tonumber(state.raw(), -1) == 255);
    lua_pop(state.raw(), 1);
}

TEST_CASE("LuaState GPG bitwise operators (SupCom dialect)", "[lua]") {
    LuaState state;

    // | & << >> work on whole numbers of 32 bits without a sign, and ^ is exclusive or. The first four bind tighter than + and *, and ^ still tighter, from the right.
    auto run = [&](const char* code, const char* name, double expect) {
        INFO(std::string(name) + ": " + code);
        auto result = state.do_string(code);
        REQUIRE(result.ok());
        lua_getglobal(state.raw(), name);
        // The result is a float again, so it is rounded.
        CHECK(lua_tonumber(state.raw(), -1) ==
              static_cast<lua_Number>(expect));
        lua_pop(state.raw(), 1);
    };

    run("bor = 5 | 3", "bor", 7);          // 0b101 | 0b011
    run("band = 5 & 3", "band", 1);        // 0b101 & 0b011
    run("xorv = 5 ^ 3", "xorv", 6);        // xor, not pow
    run("shl = 1 << 4", "shl", 16);
    run("shr = 256 >> 4", "shr", 16);
    // tighter than + and *
    run("prec1 = 2 + 1 << 3", "prec1", 10);   // 2 + (1<<3)
    run("prec2 = 1 << 2 | 3", "prec2", 7);    // (1<<2) | 3, left assoc
    run("prec3 = 8 >> 1 + 1", "prec3", 5);    // (8>>1) + 1
    run("prec4 = 2 * 3 & 4", "prec4", 0);     // 2 * (3&4) — bitwise binds tighter than *
    // from the right
    run("rassoc = 2 ^ 3 ^ 2", "rassoc", 3);   // 2 ^ (3 ^ 2)
    // without a sign
    run("neg = -1 >> 1", "neg", 2147483647.0); // 0xFFFFFFFF >> 1
    // no power; that is math.pow
    run("notpow = 2 ^ 3", "notpow", 1);       // xor: 1 (pow would be 8)
    run("realpow = math.pow(2, 3)", "realpow", 8);
    // comments with #, and {&a&h}
    {
        auto result = state.do_string("hint = {&1&1 n=5} # trailing comment");
        INFO("constructor hints + # comment");
        REQUIRE(result.ok());
        lua_getglobal(state.raw(), "hint");
        lua_pushstring(state.raw(), "n");
        lua_rawget(state.raw(), -2);
        CHECK(lua_tonumber(state.raw(), -1) == 5);
        lua_pop(state.raw(), 2);
    }
}

TEST_CASE("LuaState GPG bitwise operators reject non-numbers", "[lua]") {
    LuaState state;

    // Anything but a number is an error.
    auto result = state.do_string("x = {} | 2");
    CHECK(!result.ok());
}

TEST_CASE("LuaState per-type metatables (LuaPlus patch)", "[lua]") {
    LuaState state;

    // A table, also for nil.
    auto result = state.do_string(R"(
        local mt = getmetatable(nil)
        mt_type = type(mt)
    )");
    REQUIRE(result.ok());

    lua_getglobal(state.raw(), "mt_type");
    CHECK(std::string(lua_tostring(state.raw(), -1)) == "table");
    lua_pop(state.raw(), 1);

    // What config.lua does with them: each gets a metatable of its own that
    // refuses new fields.
    result = state.do_string(R"(
        local refuse = {
            __newindex = function(_, field)
                error('no field ' .. tostring(field) .. ' on a basic type', 2)
            end,
        }
        setmetatable(getmetatable(nil), refuse)
        for _, sample in {false, 0, ''} do
            setmetatable(getmetatable(sample), refuse)
        end
        cleanup_ok = true
    )");
    REQUIRE(result.ok());

    lua_getglobal(state.raw(), "cleanup_ok");
    CHECK(lua_toboolean(state.raw(), -1) == 1);
    lua_pop(state.raw(), 1);
}

TEST_CASE("LuaState table iteration without pairs()", "[lua]") {
    LuaState state;

    auto result = state.do_string(R"(
        t = {a = 1, b = 2, c = 3}
        sum = 0
        for k, v in t do
            sum = sum + v
        end
    )");
    REQUIRE(result.ok());

    lua_getglobal(state.raw(), "sum");
    CHECK(lua_tonumber(state.raw(), -1) == 6);
    lua_pop(state.raw(), 1);
}

TEST_CASE("MapPreview texture state survives lobby clear and replacement", "[lua][ui]") {
    LuaState state;
    osc::sim::SimState sim(state.raw(), nullptr);
    osc::ui::UIControlRegistry ui_registry;
    osc::vfs::VirtualFileSystem vfs;
    auto mount = std::make_unique<MemoryMount>();
    // The bytes say what they are, not the name: one grey pixel each.
    std::vector<char> pixel(19);
    pixel[2] = 3, pixel[12] = 1, pixel[14] = 1, pixel[16] = 8;
    mount->add("/maps/alpha/lobby/preview.dds", pixel);
    mount->add("/maps/bravo/lobby/preview.dds", pixel);
    vfs.mount("/", std::move(mount));
    state.set_vfs(&vfs);

    register_moho_bindings(state, sim);
    register_ui_bindings(state, ui_registry);

    auto result = state.do_string(R"(
        local preview = moho.ui_map_preview_methods
        local parent, first, second = {}, {}, {}
        InternalCreateGroup(parent)

        InternalCreateMapPreview(first, parent)
        alpha_loaded = preview.SetTexture(first, '/maps/alpha/lobby/preview.dds')
        preview.ClearTexture(first)

        InternalCreateMapPreview(second, parent)
        bravo_loaded = preview.SetTexture(second, '/maps/bravo/lobby/preview.dds')
    )");
    if (!result.ok()) {
        UNSCOPED_INFO(result.error().message);
    }
    REQUIRE(result.ok());

    lua_State* L = state.raw();
    CHECK(global_bool(L, "alpha_loaded"));
    CHECK(global_bool(L, "bravo_loaded"));
    REQUIRE(ui_registry.count() == 4);
    CHECK(ui_registry.all()[2]->texture_path().empty());
    CHECK(ui_registry.all()[3]->texture_path() == "/maps/bravo/lobby/preview.dds");
}

TEST_CASE("Lobby peer methods maintain single-process peer state", "[lua][ui]") {
    LuaState state;
    osc::sim::SimState sim(state.raw(), nullptr);
    osc::ui::UIControlRegistry ui_registry;

    register_moho_bindings(state, sim);
    register_ui_bindings(state, ui_registry);

    auto result = state.do_string(R"(
        LobbyClass = {}
        for k, v in moho.lobby_methods do LobbyClass[k] = v end
        lobby = InternalCreateLobby(LobbyClass, 'UDP', 6112, 16, 'Host')

        connected = lobby:ConnectToPeer('2', 'RemotePlayer', 6113)
        peers_after_connect = lobby:GetPeers()
        peer_after_connect = lobby:GetPeer('2')
        peer_name_after_connect = peer_after_connect and peer_after_connect.Name
        peer_quiet_after_connect = peer_after_connect and peer_after_connect.quiet

        disconnected = lobby:DisconnectFromPeer('2')
        peer_after_disconnect = lobby:GetPeer('2')

        lobby:ConnectToPeer('3', 'EjectedPlayer', 6114)
        ejected = lobby:EjectPeer('3')
        peer_after_eject = lobby:GetPeer('3')
    )");
    if (!result.ok()) {
        UNSCOPED_INFO(result.error().message);
    }
    REQUIRE(result.ok());

    lua_State* L = state.raw();
    CHECK(global_bool(L, "connected"));
    CHECK(global_string(L, "peer_name_after_connect") == "RemotePlayer");
    CHECK(global_number(L, "peer_quiet_after_connect") == 0.0);
    CHECK(global_bool(L, "disconnected"));
    CHECK(global_bool(L, "ejected"));

    lua_getglobal(L, "peer_after_disconnect");
    CHECK(lua_isnil(L, -1));
    lua_pop(L, 1);
    lua_getglobal(L, "peer_after_eject");
    CHECK(lua_isnil(L, -1));
    lua_pop(L, 1);
}

TEST_CASE("a lobby calls the player by the name it was created with", "[lua][ui]") {
    LuaState state;
    osc::sim::SimState sim(state.raw(), nullptr);
    osc::ui::UIControlRegistry ui_registry;
    register_moho_bindings(state, sim);
    register_ui_bindings(state, ui_registry);
    auto result = state.do_string(R"(
        LobbyClass = {}
        for k, v in moho.lobby_methods do LobbyClass[k] = v end
        named = InternalCreateLobby(LobbyClass, 'None', 0, 16, 'Newcomer', nil, nil):GetLocalPlayerName()
        other = InternalCreateLobby(LobbyClass, 'None', 0, 16, 'Somebody'):GetLocalPlayerName()
        nameless = InternalCreateLobby(LobbyClass, 'None', 0, 16):GetLocalPlayerName()
    )");
    REQUIRE(result.ok());
    CHECK(global_string(state.raw(), "named") == "Newcomer");
    CHECK(global_string(state.raw(), "other") == "Somebody");
    CHECK(global_string(state.raw(), "nameless") == "Player");
}

TEST_CASE("Lobby LaunchGame preserves lobby config for skirmish launch", "[lua][ui]") {
    LuaState state;
    osc::sim::SimState sim(state.raw(), nullptr);
    osc::ui::UIControlRegistry ui_registry;
    osc::FrontEndData front_end_data;

    register_moho_bindings(state, sim);
    register_ui_bindings(state, ui_registry);

    lua_State* L = state.raw();
    lua_pushstring(L, "__osc_front_end_data");
    lua_pushlightuserdata(L, &front_end_data);
    lua_rawset(L, LUA_REGISTRYINDEX);

    auto result = state.do_string(R"(
        LobbyClass = {}
        for k, v in moho.lobby_methods do LobbyClass[k] = v end
        lobby = InternalCreateLobby(LobbyClass, 'UDP', 6112, 16, 'Host')

        lobby:LaunchGame({
            GameOptions = {
                ScenarioFile = '/maps/SCMP_009/SCMP_009_scenario.lua',
                Victory = 'sandbox',
                UnitCap = 750,
            },
            PlayerOptions = {
                [1] = {
                    Human = true,
                    PlayerName = 'Player',
                    Faction = 1,
                    Team = 1,
                    StartSpot = 1,
                },
                [2] = {
                    Human = false,
                    PlayerName = 'AI: Turtle',
                    AIPersonality = 'turtle',
                    Faction = 2,
                    Team = 2,
                    StartSpot = 2,
                },
            },
        })

        launch_requested = false
        saved_scenario = nil
        normalized_scenario = nil
        saved_ai_personality = nil

        saved_config = GetFrontEndData('sessionConfig')
        if saved_config then
            normalized_scenario = saved_config.ScenarioFile
            if saved_config.PlayerOptions and saved_config.PlayerOptions[2] then
                saved_ai_personality = saved_config.PlayerOptions[2].AIPersonality
            end
        end
    )");
    if (!result.ok()) {
        UNSCOPED_INFO(result.error().message);
    }
    REQUIRE(result.ok());

    lua_pushstring(L, "__osc_launch_requested");
    lua_rawget(L, LUA_REGISTRYINDEX);
    CHECK(lua_toboolean(L, -1) != 0);
    lua_pop(L, 1);

    lua_pushstring(L, "__osc_launch_scenario");
    lua_rawget(L, LUA_REGISTRYINDEX);
    std::string launch_scenario = lua_type(L, -1) == LUA_TSTRING ? lua_tostring(L, -1) : "";
    lua_pop(L, 1);

    CHECK(launch_scenario == "/maps/SCMP_009/SCMP_009_scenario.lua");
    CHECK(global_string(L, "normalized_scenario") == "/maps/SCMP_009/SCMP_009_scenario.lua");
    CHECK(global_string(L, "saved_ai_personality") == "turtle");

    front_end_data.clear(L);
}

TEST_CASE("The search for games finds none", "[lua][ui]") {
    LuaState state;
    osc::sim::SimState sim(state.raw(), nullptr);
    osc::ui::UIControlRegistry ui_registry;

    register_moho_bindings(state, sim);
    register_ui_bindings(state, ui_registry);

    auto result = state.do_string(R"(
        DiscoveryClass = {}
        for k, v in moho.discovery_service_methods do DiscoveryClass[k] = v end
        discovery = InternalCreateDiscoveryService(DiscoveryClass)
        discovery:Reset()
        assert(discovery:GetGameCount() == 0)
        discovery:Destroy()
    )");
    INFO((result.ok() ? std::string() : result.error().message));
    REQUIRE(result.ok());
}

// What the interface keeps of its skin and layout is up to the game's own uiutil.lua, so it is
// tested with the files.
TEST_CASE("Front-end key binding overrides persist", "[lua][ui]") {
    LuaState state;
    osc::sim::SimState sim(state.raw(), nullptr);
    osc::ui::UIControlRegistry ui_registry;

    register_moho_bindings(state, sim);
    register_ui_bindings(state, ui_registry);

    auto result = state.do_string(R"(
        -- The engine makes no global UIUtil, or it would hide the game's own module.
        uiutil_global_absent = (rawget(_G, 'UIUtil') == nil)

        -- Without an error. There is no way to read it back, as in retail.
        IN_AddKeyMapTable({ Q = 'attack' })
    )");
    if (!result.ok()) {
        UNSCOPED_INFO(result.error().message);
    }
    REQUIRE(result.ok());

    lua_State* L = state.raw();
    lua_getglobal(L, "uiutil_global_absent");
    CHECK(lua_toboolean(L, -1) != 0);
    lua_pop(L, 1);
}

// -- The chat --
namespace {

/// The interface without the game's files: ReceiveChat is a global one and notes what comes.
struct ChatFixture {
    LuaState state;
    osc::sim::SimState sim{state.raw(), nullptr};
    osc::ui::UIControlRegistry controls;

    ChatFixture() {
        register_moho_bindings(state, sim);
        register_ui_bindings(state, controls);
        run("heard = {} function ReceiveChat(sender, data) table.insert(heard, {sender, data}) end");
    }

    void run(const char* source) {
        auto result = state.do_string(source);
        INFO(source);
        INFO((result.ok() ? std::string() : result.error().message));
        REQUIRE(result.ok());
    }

    void frame() { deliver_chat(state.raw()); }

    bool raises(const char* source) { return !state.do_string(source).ok(); }

    std::string text(const char* expression) {
        run((std::string("answer = tostring(") + expression + ")").c_str());
        lua_State* L = state.raw();
        lua_getglobal(L, "answer");
        const std::string out = lua_tostring(L, -1);
        lua_pop(L, 1);
        return out;
    }
};

} // namespace

TEST_CASE("A chat message comes back to the player with the next frame, as a copy", "[lua][ui]") {
    ChatFixture chat;
    chat.run(R"(
        local message = {Chat = true, to = 'all', text = 'hello', deep = {1, {yes = false}}}
        SessionSendChatMessage(message)
        message.text = 'changed'
        message.deep[2].yes = true
        SessionSendChatMessage(1, {text = 'to client 1'})
        SessionSendChatMessage({1}, {text = 'to a list'})
        SessionSendChatMessage({}, {text = 'to nobody'})
    )");
    CHECK(chat.text("table.getn(heard)") == "0");
    chat.frame();
    REQUIRE(chat.text("table.getn(heard)") == "3");
    CHECK(chat.text("heard[1][1]") == "Player");
    CHECK(chat.text("heard[1][2].text") == "hello");
    CHECK(chat.text("heard[1][2].deep[2].yes") == "false");
    CHECK(chat.text("heard[2][2].text") == "to client 1");
    CHECK(chat.text("heard[3][2].text") == "to a list");
    chat.frame();
    CHECK(chat.text("table.getn(heard)") == "3");
}

TEST_CASE("An answer to a chat message waits for the frame after", "[lua][ui]") {
    ChatFixture chat;
    chat.run(R"(
        function ReceiveChat(sender, data)
            table.insert(heard, data.text)
            if data.text == 'ping' then SessionSendChatMessage({text = 'pong'}) end
            if data.text == 'bad' then error('a fault in a script') end
        end
        SessionSendChatMessage({text = 'bad'})
        SessionSendChatMessage({text = 'ping'})
    )");
    chat.frame();
    CHECK(chat.text("table.concat(heard, ' ')") == "bad ping");
    chat.frame();
    CHECK(chat.text("table.concat(heard, ' ')") == "bad ping pong");
}

TEST_CASE("What is no chat message raises, and nothing is sent", "[lua][ui]") {
    ChatFixture chat;
    CHECK(chat.raises("SessionSendChatMessage()"));
    CHECK(chat.raises("SessionSendChatMessage(1, {}, 3)"));
    CHECK(chat.raises("SessionSendChatMessage(0, {})"));
    CHECK(chat.raises("SessionSendChatMessage(2, {})"));
    CHECK(chat.raises("SessionSendChatMessage({1, 2}, {})"));
    CHECK(chat.raises("SessionSendChatMessage('all', {})"));
    CHECK(chat.raises("SessionSendChatMessage({'x'}, {})"));
    CHECK(chat.raises("SessionSendChatMessage({text = function() end})"));
    CHECK(chat.raises("local t = {} t.t = t SessionSendChatMessage(t)"));
    // One byte for the kind and one for the end of the text.
    CHECK_FALSE(chat.raises("SessionSendChatMessage(string.rep('x', 1022))"));
    CHECK(chat.raises("SessionSendChatMessage(string.rep('x', 1023))"));
    chat.frame();
    CHECK(chat.text("table.getn(heard)") == "1");
}

TEST_CASE("A new start of the interface forgets the chat of the last", "[lua][ui]") {
    ChatFixture chat;
    chat.run("SessionSendChatMessage({text = 'old'})");
    register_ui_bindings(chat.state, chat.controls);
    chat.frame();
    CHECK(chat.text("table.getn(heard)") == "0");
}

// -- Hooks --
// SupComDataPath.lua says hook = { '/schook' }: when the engine loads P it loads /schook..P
// right after it, in the same environment.
TEST_CASE("schook overlay runs after the base file in the same env",
          "[lua][schook]") {
    LuaState state;
    osc::vfs::VirtualFileSystem vfs;
    auto mount = std::make_unique<MemoryMount>();

    auto to_vec = [](const char* s) {
        return std::vector<char>(s, s + std::strlen(s));
    };

    // The file: an empty table, and marks for the order.
    mount->add("/lua/probe.lua", to_vec(
        "trace = 'base'\n"
        "styles = {}\n"
        "styles.fromBase = true\n"
        "baseValue = 41\n"));
    // Its hook, which finds them.
    mount->add("/schook/lua/probe.lua", to_vec(
        "trace = trace .. '+hook'\n"   // reads base's global => ran 2nd, same env
        "styles.fromHook = true\n"     // patches the SAME table the base created
        "baseValue = baseValue + 1\n"  // reads base's 41 => 42
        "hookOnly = 'configButton'\n")); // hook-only key (cf. styles.configButton)
    // One without a file. It must never be loaded.
    mount->add("/schook/lua/orphan.lua", to_vec("orphanLoaded = true\n"));

    vfs.mount("/", std::move(mount));
    state.set_vfs(&vfs);
    register_blueprint_bindings(state); // registers doscript (calls run_schook_hooks)

    lua_State* L = state.raw();

    SECTION("doscript(name, env) applies the overlay in the module env") {
        // As import.lua loads a module.
        auto r = state.do_string(R"(
            module = setmetatable({}, { __index = _G })
            doscript('/lua/probe.lua', module)
            r_trace    = module.trace
            r_fromBase = module.styles.fromBase
            r_fromHook = module.styles.fromHook
            r_value    = module.baseValue
            r_hookOnly = module.hookOnly
            g_leak     = rawget(_G, 'hookOnly')
        )");
        if (!r.ok()) UNSCOPED_INFO(r.error().message);
        REQUIRE(r.ok());
        // First the file and then the hook, in one environment.
        CHECK(global_string(L, "r_trace") == "base+hook");
        CHECK(global_bool(L, "r_fromBase"));
        CHECK(global_bool(L, "r_fromHook"));           // hook patched base's table
        CHECK(global_number(L, "r_value") == 42.0);    // hook read+overwrote base's value
        CHECK(global_string(L, "r_hookOnly") == "configButton"); // hook-only proof
        lua_getglobal(L, "g_leak"); // module env did not leak into globals
        CHECK(lua_isnil(L, -1));
        lua_pop(L, 1);
    }

    SECTION("overlay shares the global env when no module env is given") {
        // And in the global one, as when the game starts.
        auto r = state.do_string("doscript('/lua/probe.lua')");
        if (!r.ok()) UNSCOPED_INFO(r.error().message);
        REQUIRE(r.ok());
        CHECK(global_string(L, "trace") == "base+hook");
        CHECK(global_string(L, "hookOnly") == "configButton");
        CHECK(global_number(L, "baseValue") == 42.0);
    }

    SECTION("hook-only files never load without a matching base path") {
        // Only the hook that belongs to the file.
        auto r = state.do_string(
            "module = setmetatable({}, { __index = _G })\n"
            "doscript('/lua/probe.lua', module)");
        REQUIRE(r.ok());
        lua_getglobal(L, "orphanLoaded");
        CHECK(lua_isnil(L, -1));
        lua_pop(L, 1);

        // And it does not make up for a file that is not there.
        auto r2 = state.do_string("doscript('/lua/orphan.lua')");
        CHECK_FALSE(r2.ok());
    }
}

TEST_CASE("for-in over nil is an empty loop, as in retail", "[lua][dialect]") {
    // A loop over nil does nothing, as in retail and not as in ordinary Lua. FAF's
    // enhancementqueue.lua needs it whenever something is selected that cannot build.
    LuaState state;

    SECTION("a nil iterator runs the body zero times and does not raise") {
        auto r = state.do_string(
            "count = 0 for k, v in nil do count = count + 1 end done = true");
        REQUIRE(r.ok());
        lua_State* L = state.raw();
        lua_getglobal(L, "count");
        CHECK(lua_tonumber(L, -1) == 0);
        lua_pop(L, 1);
        lua_getglobal(L, "done");
        CHECK(lua_toboolean(L, -1) != 0);   // execution continued past the loop
        lua_pop(L, 1);
    }

    SECTION("the shipped-Lua shape that motivated this") {
        auto r = state.do_string(R"(
            bp = { Economy = { BuildCostMass = 75 } }   -- no BuildableCategory
            cats = 0
            for i, category in bp.Economy.BuildableCategory do
                cats = cats + 1
            end
            survived = true
        )");
        REQUIRE(r.ok());
        lua_State* L = state.raw();
        lua_getglobal(L, "survived");
        CHECK(lua_toboolean(L, -1) != 0);
        lua_pop(L, 1);
    }

    SECTION("a real table still iterates") {
        // An ordinary one still works.
        auto r = state.do_string(
            "n = 0 for k, v in {'a','b','c'} do n = n + 1 end");
        REQUIRE(r.ok());
        lua_State* L = state.raw();
        lua_getglobal(L, "n");
        CHECK(lua_tonumber(L, -1) == 3);
        lua_pop(L, 1);
    }

    SECTION("a non-nil, non-table, non-function iterator still raises") {
        // A number is an error.
        auto r = state.do_string("for k, v in 42 do end");
        CHECK_FALSE(r.ok());
    }
}

TEST_CASE("print is for the player's screen, LOG for the log alone", "[lua][console]") {
    osc::lua::LuaState state;
    osc::lua::register_init_bindings(state);
    REQUIRE(state.do_string(R"(
        shown = ''
        AddConsoleOutputReciever(function(text) shown = shown .. '<' .. text .. '>' end)
        LOG('for the log')
        SPEW('for the log')
        print('for', 'the player', 3)
    )").ok());
    lua_getglobal(state.raw(), "shown");
    CHECK(std::string(lua_tostring(state.raw(), -1)) == "<for\tthe player\t3>");
    lua_pop(state.raw(), 1);
}

TEST_CASE("GetVersion is the version of this program, three numbers as retail's", "[lua][version]") {
    osc::lua::LuaState state;
    osc::lua::register_blueprint_bindings(state);
    REQUIRE(state.do_string(R"(
        version = GetVersion()
        shaped = string.find(version, '^%d+%.%d+%.%d+$')
    )").ok());
    lua_getglobal(state.raw(), "version");
    CHECK(std::string(lua_tostring(state.raw(), -1)) == osc::log::version());
    lua_getglobal(state.raw(), "shaped");
    CHECK(lua_isnumber(state.raw(), -1));
    lua_pop(state.raw(), 2);
}

namespace {
/// How many of it are alive, and whether one was destroyed twice.
struct Counted {
    static inline int alive = 0;
    static inline int twice = 0;
    std::string text; // on the heap, so that a second destruction does harm
    bool here = true;
    explicit Counted(const char* t) : text(t) { ++alive; }
    Counted(const Counted&) = delete;
    Counted& operator=(const Counted&) = delete;
    ~Counted() {
        if (!here) ++twice;
        here = false;
        --alive;
    }
};

int l_raises_beside_an_object(lua_State* L) {
    const Counted name("a text that is too long to be kept inside the string itself");
    lua_pushnumber(L, static_cast<lua_Number>(name.text.size()));
    return lua_error(L);
}
} // namespace

TEST_CASE("An error of Lua leaves a function that has an object, and breaks nothing", "[lua][unwind]") {
    osc::lua::LuaState state;
    state.register_function("raises", l_raises_beside_an_object);
    Counted::alive = Counted::twice = 0;
    REQUIRE(state.do_string("for i = 1, 100 do assert(not pcall(raises)) end").ok());
    CHECK(Counted::twice == 0);
#ifdef _MSC_VER
    // Only here does longjmp destroy them, and only with /EHs, see CMakeLists.txt.
    CHECK(Counted::alive == 0);
#endif
}
