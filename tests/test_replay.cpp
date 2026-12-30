// A match in a file: whole, cut and damaged, and a match that is written down and played again. A real one, with the
// game's scripts and interface, is in tools/check_replay.py.

#include "alloc_probe.hpp"
#include "hostile_bytes.hpp"
#include "sample_inputs.hpp"

#include "app/replay.hpp"
#include "sim/army_brain.hpp"
#include "sim/manipulator.hpp"
#include "sim/shield.hpp"
#include "sim/sim_state.hpp"
#include "sim/unit.hpp"

#include <catch2/catch_test_macros.hpp>

extern "C" {
#include <lua.h>
}

#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <limits>
#include <memory>
#include <vector>

using namespace osc;
using namespace osc::sim;
using namespace osc::test;

namespace {

struct LuaGuard {
    lua_State* L = lua_open();
    ~LuaGuard() { lua_close(L); }
};

ReplayHead a_head() {
    ReplayHead head{.version = "0.1.1", .commit = "c0ffee", .faf = true, .game = "FAF 3836", .scripts = 1,
                    .map = 2, .seed = 0xfedcba98, .players = 2, .ticks_between_collections = 300, .config = {}};
    auto& config = head.config;
    config.scenario = "/maps/x/x_scenario.lua";
    config.mission = a_table();
    config.options.configured = true;
    config.options.set_string("Victory", "sandbox");
    config.options.set_number("UnitCap", 500.5);
    config.options.set_bool("Ranked", true);
    config.options.set_table("RandomPositionGroups", a_table());
    config.options.restricted_categories = {"T3", "NUKE"};
    config.slots.push_back({.configured = true, .human = false, .faction = 4, .team = 3, .slot = 2,
                            .player_color = 5, .army_color = -1, .handicap = 20, .ai_personality = "rush",
                            .player_name = "One", .army_name = "ARMY_9", .others = a_table()});
    config.slots.push_back({});
    config.ai_armies = {1, 3};
    config.ai_personality = "turtle";
    config.max_armies = 2;
    return head;
}

void append(std::vector<u8>& to, const std::vector<u8>& more) { to.insert(to.end(), more.begin(), more.end()); }

/// Two checksums, all kinds of input between them and behind them, and an end at tick 13.
std::vector<u8> a_file() {
    auto b = replay_head(a_head());
    append(b, replay_checksum(0, 100));
    for (const auto& input : all_kinds()) append(b, replay_input(4, input));
    append(b, replay_checksum(10, 110));
    append(b, replay_input(12, an_order()));
    append(b, replay_end(13, Replay::End::GameOver));
    return b;
}

template <typename T>
void poke(std::vector<u8>& bytes, size_t at, T value) {
    REQUIRE(at + sizeof(value) <= bytes.size());
    std::memcpy(bytes.data() + at, &value, sizeof(value));
}

} // namespace

TEST_CASE("A replay is read as it was written", "[replay]") {
    const auto read = read_replay(a_file(), "x");
    REQUIRE(read);
    const Replay& replay = read.value();
    CHECK(replay.head == a_head());
    REQUIRE(replay.inputs.size() == all_kinds().size() + 1);
    for (size_t i = 0; i < all_kinds().size(); ++i) {
        CHECK(replay.inputs[i].tick == 4);
        CHECK(bytes_of(replay.inputs[i].input) == bytes_of(all_kinds()[i]));
    }
    CHECK(replay.inputs.back().tick == 12);
    CHECK(replay.checksums == std::vector<u32>{100, 110});
    CHECK(replay.last_tick == 13);
    CHECK(replay.end == Replay::End::GameOver);
}

TEST_CASE("A replay that is cut off is good up to there", "[replay][hostile]") {
    const auto whole = a_file();
    const size_t head = replay_head(a_head()).size();
    const size_t inputs = all_kinds().size();
    size_t most = 0;
    for (size_t length = 0; length < whole.size(); ++length) {
        CAPTURE(length);
        const std::vector<u8> cut(whole.begin(), whole.begin() + static_cast<long>(length));
        AllocProbe probe;
        const auto read = read_replay(cut, "x");
        CHECK(probe.largest() < 65536);
        CHECK(read.ok() == (length >= head));
        if (!read) continue;
        CHECK(read.value().end == Replay::End::BrokeOff);
        CHECK(read.value().inputs.size() >= most);
        most = read.value().inputs.size();
        CHECK(read.value().last_tick == (most > inputs                            ? 12u
                                         : read.value().checksums.size() == 2 ? 10u
                                         : most > 0                           ? 4u
                                                                              : 0u));
    }
    CHECK(most == inputs + 1);
}

TEST_CASE("A replay whose numbers are not true is good up to there", "[replay][hostile]") {
    auto bytes = a_file();
    const size_t order = replay_head(a_head()).size() + 13 + 9; // behind a checksum and its own nine bytes
    const size_t next = order + bytes_of(an_order()).size();
    size_t inputs = 0;
    SECTION("the length of a record") { poke<u32>(bytes, order - 4, 0xffffffff); }
    SECTION("a record that is longer than what is in it") { poke<u32>(bytes, order - 4, static_cast<u32>(next - order + 1)); }
    SECTION("an unknown record") { poke<u8>(bytes, order - 9, 9); }
    SECTION("a tick that another checksum comes before") { poke<u32>(bytes, order - 8, 10); }
    SECTION("the number of units") { poke<u32>(bytes, order + 4, 0xffffffff); }
    SECTION("an unknown kind of input") { poke<u8>(bytes, order + 8 + 12, 5); }
    SECTION("an unknown order") { poke<u8>(bytes, order + 8 + 12 + 2, 200); }
    SECTION("a place that is no number") {
        poke<f32>(bytes, order + 8 + 12 + 3, std::numeric_limits<f32>::quiet_NaN());
    }
    SECTION("more at once than anybody orders") { poke<u32>(bytes, order + 8 + 12 + 3 + 12 + 8, 100000); }
    SECTION("an earlier tick than the last") {
        poke<u32>(bytes, next + 1, 3);
        inputs = 1;
    }
    AllocProbe probe;
    const auto read = read_replay(bytes, "x");
    CHECK(probe.largest() < 65536);
    REQUIRE(read);
    CHECK(read.value().inputs.size() == inputs);
    CHECK(read.value().checksums.size() == 1);
    CHECK(read.value().end == Replay::End::BrokeOff);
}

TEST_CASE("What is no replay, or one of another format, is refused with a sentence", "[replay][hostile]") {
    auto bytes = a_file();
    std::string says;
    SECTION("something else") {
        bytes[0] = 'X';
        says = "game.OSCReplay is no replay of OpenSupcom";
    }
    SECTION("a later format") {
        poke<u32>(bytes, 4, kReplayFormat + 1);
        says = "is a replay of format 4, and this version of OpenSupcom knows format 3";
    }
    SECTION("the length of the head") {
        poke<u32>(bytes, 8, 0xffffffff);
        says = "how the match begins cannot be read";
    }
    SECTION("no distance between two collections") {
        auto head = a_head();
        head.ticks_between_collections = 0;
        bytes = replay_head(head);
        says = "how the match begins cannot be read";
    }
    const auto read = read_replay(bytes, "game.OSCReplay");
    REQUIRE_FALSE(read);
    CHECK(read.error().message.find(says) != std::string::npos);
}

// -- A match --

namespace {

namespace fs = std::filesystem;

/// Three units of two players, alike in each.
struct Match {
    LuaGuard lua;
    SimState sim{lua.L, nullptr};
    std::vector<u32> ids;

    Match() {
        sim.add_army("ARMY_1", "ARMY_1");
        sim.add_army("ARMY_2", "ARMY_2").set_command_sources(1 << 1);
        for (int i = 0; i < 3; ++i) {
            auto u = std::make_unique<Unit>();
            u->set_army(i % 2);
            u->set_max_speed(6.0f);
            u->set_motion_type("RULEUMT_Land");
            u->set_position({static_cast<f32>(i * 20), 0.0f, 0.0f});
            ids.push_back(sim.entity_registry().register_entity(std::move(u)));
        }
    }
    void go(u32 player, size_t unit, f32 x, f32 z) {
        UnitCommand c;
        c.type = CommandType::Move;
        c.target_pos = {x, 0.0f, z};
        sim.take_input({player, {ids[unit]}, SimInput::Order{c, true}});
    }
};

fs::path a_place(const std::string& name) {
    const auto dir = fs::path(OSC_TEST_TMP_DIR) / "replay";
    std::error_code ec;
    fs::remove_all(dir / name, ec);
    return dir / name / "LastGame.OSCReplay";
}

std::vector<u8> bytes_in(const fs::path& file) {
    std::ifstream in(file, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

/// Orders of both players, also before the first tick, and 47 ticks.
fs::path recorded(const std::string& name) {
    const auto file = a_place(name);
    Match match;
    match.sim.set_recorder(std::make_unique<ReplayRecorder>(file, a_head(), match.sim));
    match.go(0, 0, 300, 0);
    for (u32 tick = 1; tick <= 47; ++tick) {
        match.sim.tick();
        if (tick == 20) match.go(1, 1, 0, 300);
        if (tick == 20) match.go(0, 1, 9, 9); // not theirs: refused, and yet in the file
        if (tick == 33) match.go(0, 2, -200, 50);
    }
    return file;
}

} // namespace

TEST_CASE("A match that is played from its file is the same", "[replay][sync]") {
    const auto read = read_replay(bytes_in(recorded("same")), "x");
    REQUIRE(read);
    const Replay& replay = read.value();
    CHECK(replay.head == a_head());
    REQUIRE(replay.inputs.size() == 4);
    CHECK(replay.checksums.size() == 5);
    CHECK(replay.last_tick == 47);
    CHECK(replay.end == Replay::End::Left);

    Match again;
    ReplayPlayer player(replay);
    u32 ticks = 0;
    for (; !player.over(again.sim); ++ticks) player.tick(again.sim);
    CHECK(ticks == 47);
    CHECK_FALSE(player.parted());
    // They have moved, so that it says something.
    for (const u32 id : again.ids) {
        const auto& at = again.sim.entity_registry().find(id)->position();
        CHECK(std::abs(at.x) + std::abs(at.z) > 0);
    }
}

TEST_CASE("A replay that becomes another match says from which tick on", "[replay][sync]") {
    auto read = read_replay(bytes_in(recorded("other")), "x");
    REQUIRE(read);
    Replay& replay = read.value();
    REQUIRE(replay.inputs.size() == 4);
    SECTION("an order goes elsewhere") {
        std::get<SimInput::Order>(replay.inputs[1].input.what).command.target_pos.z = 299;
        std::get<SimInput::Order>(replay.inputs[1].input.what).command.target_pos.x = 1;
    }
    SECTION("an order comes later") { replay.inputs[1].tick = 24; }
    Match again;
    ReplayPlayer player(replay);
    while (!player.over(again.sim) && !player.parted()) player.tick(again.sim);
    CHECK(player.parted() == 30);

    // Another start, before the first tick.
    Match third;
    third.sim.next_command_id();
    ReplayPlayer at_once(replay);
    at_once.tick(third.sim);
    CHECK(at_once.parted() == 0);
}

TEST_CASE("A match is in its file while it is played, up to the last checksum", "[replay]") {
    const auto file = a_place("crash");
    Match match;
    match.sim.set_recorder(std::make_unique<ReplayRecorder>(file, a_head(), match.sim));
    for (int i = 0; i < 25; ++i) match.sim.tick();
    match.go(0, 0, 300, 0);
    // As it is when the program is killed now.
    const auto read = read_replay(bytes_in(file), "x");
    REQUIRE(read);
    CHECK(read.value().end == Replay::End::BrokeOff);
    CHECK(read.value().last_tick == 25);
    CHECK(read.value().inputs.size() == 1);
}

TEST_CASE("A match is saved under another name while it goes on", "[replay]") {
    const auto file = a_place("copy"), copy = file.parent_path() / "new" / "Mine.OSCReplay";
    Match match;
    match.sim.set_recorder(std::make_unique<ReplayRecorder>(file, a_head(), match.sim));
    match.go(0, 0, 300, 0);
    for (int i = 0; i < 25; ++i) match.sim.tick();
    CHECK_FALSE(match.sim.recorder()->copy_to(file)); // not over itself
    REQUIRE(match.sim.recorder()->copy_to(copy));
    const auto then = read_replay(bytes_in(copy), "x");
    REQUIRE(then);
    CHECK(then.value().end == Replay::End::Left);
    CHECK(then.value().last_tick == 25);
    CHECK(then.value().inputs.size() == 1);

    // The match is written on, and saved once more over the first one.
    for (int i = 0; i < 25; ++i) match.sim.tick();
    match.sim.set_game_ended(true);
    match.sim.tick();
    REQUIRE(match.sim.recorder()->copy_to(copy));
    match.sim.set_recorder(nullptr);
    CHECK(bytes_in(copy) == bytes_in(file));
    const auto later = read_replay(bytes_in(copy), "x");
    REQUIRE(later);
    CHECK(later.value().last_tick == 51);
    CHECK(later.value().end == Replay::End::GameOver);
}

TEST_CASE("What scripts do when the player has left is not in the file", "[replay]") {
    const auto file = a_place("left");
    Match match;
    match.sim.set_recorder(std::make_unique<ReplayRecorder>(file, a_head(), match.sim));
    for (int i = 0; i < 25; ++i) match.sim.tick();
    match.sim.leave();
    CHECK(match.sim.game_ended());
    match.go(0, 0, 300, 0);
    for (int i = 0; i < 5; ++i) match.sim.tick();
    match.sim.set_recorder(nullptr);
    const auto read = read_replay(bytes_in(file), "x");
    REQUIRE(read);
    CHECK(read.value().last_tick == 25);
    CHECK(read.value().inputs.empty());
    CHECK(read.value().end == Replay::End::Left);
}

TEST_CASE("A match goes on when its file cannot be written, and the log says so once", "[replay]") {
    const auto taken = a_place("taken");
    fs::create_directories(taken); // a folder, where the file is to be
    LogLines log;
    Match match;
    match.sim.set_recorder(std::make_unique<ReplayRecorder>(taken, a_head(), match.sim));
    match.go(0, 0, 300, 0);
    for (int i = 0; i < 25; ++i) match.sim.tick();
    match.sim.set_recorder(nullptr);
    CHECK(match.sim.tick_count() == 25);
    CHECK(log.naming("it cannot be written down") == 1);
    CHECK(log.all().size() == 1);
}

TEST_CASE("A replay says what is different here", "[replay]") {
    auto here = a_head();
    CHECK(what_is_different(a_head(), here).empty());
    here.commit = "decaf";
    CHECK(what_is_different(a_head(), here) ==
          " It was recorded with OpenSupcom 0.1.1 (c0ffee), and this is OpenSupcom 0.1.1 (decaf).");
    here = a_head();
    here.scripts = here.map = 9;
    CHECK(what_is_different(a_head(), here) ==
          " Scripts or blueprints of FAF 3836 are not the same here. The map is not the same here.");
    here.game = "FAF 3840";
    CHECK(what_is_different(a_head(), here).find("It was played with FAF 3836, and this is FAF 3840.") !=
          std::string::npos);
}
