// What the lobby's tables say about a match, as every way to start one reads them.

#include <catch2/catch_test_macros.hpp>

#include "lua/lua_state.hpp"
#include "lua/session_config.hpp"
#include "sim/army_brain.hpp"
#include "sim/sim_state.hpp"
#include "vfs/directory_mount.hpp"
#include "vfs/virtual_file_system.hpp"

#include <filesystem>
#include <fstream>
#include <memory>
#include <random>

extern "C" {
#include <lua.h>
}

using osc::lua::SessionConfig;

namespace {

SessionConfig read(const char* table) {
    osc::lua::LuaState lua;
    INFO(table);
    REQUIRE(lua.do_string(std::string("config = ") + table).ok());
    lua_getglobal(lua.raw(), "config");
    const int top = lua_gettop(lua.raw());
    const auto config = osc::lua::read_session_config(lua.raw(), -1);
    CHECK(lua_gettop(lua.raw()) == top); // nothing left behind
    return config;
}

} // namespace

TEST_CASE("Session config: players, AIs and what they chose", "[session-config]") {
    const auto c = read(R"({
        GameOptions = { Victory = 'domination', UnitCap = 500 },
        PlayerOptions = {
            { Human = false, AIPersonality = 'rush', Faction = 3, Team = 2, StartSpot = 2, Handicap = 25 },
            { Human = true, Faction = 4, Team = 3, StartSpot = 1, PlayerColor = 6, ArmyColor = 7 },
        },
    })");
    REQUIRE(c.slots.size() == 2);
    CHECK(c.max_armies == 2);
    CHECK(c.human_army == 1); // the human is not always the first
    CHECK(c.ai_armies == std::vector<int>{0});
    CHECK(c.ai_personality == "rush");
    CHECK_FALSE(c.slots[0].human);
    CHECK(c.slots[0].ai_personality == "rush");
    CHECK(c.slots[0].faction == 3);
    CHECK(c.slots[0].team == 2);
    CHECK(c.slots[0].slot == 1); // its place in the table; StartSpot is the scripts' own
    CHECK(c.slots[0].handicap == 25);
    CHECK(c.slots[1].human);
    CHECK(c.slots[1].player_color == 6);
    CHECK(c.slots[1].army_color == 7);
    CHECK(c.options.configured);
    CHECK(c.options.values.size() == 2);
}

TEST_CASE("Session config: a slot nobody has is no army", "[session-config]") {
    // What the lobby's random start places leave behind.
    const auto c = read(R"({ PlayerOptions = {
        [7] = { Human = false, AIPersonality = 'turtle', PlayerName = 'QAI (AI: Turtle)' },
        [3] = { Human = true } } })");
    REQUIRE(c.slots.size() == 2);
    CHECK(c.max_armies == 2);
    CHECK(c.slots[0].slot == 3); // by slot, whatever the order in the table
    CHECK(c.slots[1].slot == 7);
    CHECK(c.human_army == 0);
    CHECK(c.ai_armies == std::vector<int>{1});
    CHECK(c.slots[1].team == 7); // each on its own unless it says otherwise
    CHECK(c.slots[1].faction == 1);

    // The army's name, and with it its start, is the slot's (exe 0x007c4d15).
    osc::lua::ScenarioMetadata map;
    for (int i = 1; i <= 8; ++i) map.armies.push_back("ARMY_" + std::to_string(i));
    map.extra_armies = {"ARMY_9"};
    const auto armies = osc::lua::make_session(c).resolve_session_armies(map);
    REQUIRE(armies.size() == 3);
    CHECK(armies[0].name == "ARMY_3");
    CHECK(armies[1].name == "ARMY_7");
    CHECK(armies[2].name == "ARMY_9");
    CHECK(armies[2].civilian);
    // Only the scripts of the interface ask who is a person.
    osc::lua::LuaState lua;
    osc::sim::SimState sim(lua.raw(), nullptr);
    REQUIRE(lua.do_string("ScenarioInfo = {}").ok());
    REQUIRE(osc::lua::make_session(c).start_session(lua, osc::vfs::VirtualFileSystem{}, sim, map).ok());
    REQUIRE(sim.army_count() == 3);
    CHECK(sim.army_at(0)->is_human());
    CHECK_FALSE(sim.army_at(1)->is_human());
    CHECK_FALSE(sim.army_at(2)->is_human());
    // Each is called what the lobby calls the player, the computer's too.
    CHECK(armies[1].nickname == "QAI (AI: Turtle)");
    CHECK(armies[0].nickname == "ARMY_3"); // a table without names
    CHECK(armies[2].nickname == "civilian");
}

TEST_CASE("Session config: on a LAN each player has an army of their own", "[session-config]") {
    const auto c = read("{ PlayerOptions = { { Human = true }, { Human = false }, [4] = { Human = true } } }");
    CHECK(osc::lua::army_of_player(c, 0) == 0);
    CHECK(osc::lua::army_of_player(c, 1) == 2);
    CHECK(osc::lua::army_of_player(c, 2) == c.human_army);
}

TEST_CASE("Session config: no table, no players", "[session-config]") {
    for (const char* nothing : {"nil", "{}", "{ PlayerOptions = 3 }", "{ PlayerOptions = { x = {}, [0] = {} } }"}) {
        const auto c = read(nothing);
        CHECK(c.slots.empty());
        CHECK(c.ai_armies.empty());
        CHECK(c.max_armies == 0); // the map's armies, all of them
        CHECK_FALSE(c.options.configured);
    }
}

TEST_CASE("Session config: an option that is a table reaches the sim as it is", "[session-config]") {
    // FAF's lobby has five: where the groups start, ratings, clans, divisions, spare mass points.
    const auto c = read(R"({ GameOptions = {
        RandomPositionGroups = { { 1, 3 }, { 2, 4, 5 } },
        Ratings = { ['Some Body'] = 1200, QAI = -3.5 },
        SpawnMex = { [2] = true, [7] = false },
        Deep = { a = { b = { c = 'd' } } },
        RestrictedCategories = { 'NUKE' },
        Empty = {},
    }, PlayerOptions = { { Human = true } } })");
    osc::lua::LuaState lua;
    osc::sim::SimState sim(lua.raw(), nullptr);
    REQUIRE(lua.do_string("ScenarioInfo = {}").ok());
    osc::lua::ScenarioMetadata meta;
    REQUIRE(osc::lua::make_session(c).start_session(lua, osc::vfs::VirtualFileSystem{}, sim, meta).ok());
    const auto same = lua.do_string(R"(
        local o = ScenarioInfo.Options
        local g = o.RandomPositionGroups
        assert(table.getn(g) == 2 and table.getn(g[1]) == 2 and table.getn(g[2]) == 3, 'groups')
        assert(g[1][1] == 1 and g[1][2] == 3 and g[2][3] == 5, 'who is in them')
        assert(o.Ratings['Some Body'] == 1200 and o.Ratings.QAI == -3.5, 'ratings')
        assert(o.SpawnMex[2] == true and o.SpawnMex[7] == false and o.SpawnMex[1] == nil, 'mass points')
        assert(o.Deep.a.b.c == 'd', 'nested')
        assert(o.RestrictedCategories[1] == 'NUKE', 'restrictions')
        assert(type(o.Empty) == 'table' and next(o.Empty) == nil, 'empty')
    )");
    INFO((same.ok() ? std::string() : same.error().message));
    CHECK(same.ok());
}

TEST_CASE("Session config: the armies have the colours of the mounted table", "[session-config]") {
    namespace fs = std::filesystem;
    const fs::path dir = fs::temp_directory_path() / ("osc-colors-" + std::to_string(std::random_device{}()));
    fs::create_directories(dir / "lua");
    fs::create_directories(dir / "schook/lua");
    std::ofstream(dir / "lua/gameColors.lua")
        << "GameColors = { CivilianArmyColor = 'BurlyWood', ArmyColors = { 'ff010203', 'ff040506' },\n"
           "PlayerColors = { 'FFe80a0a', '901427', 'DarkGreen', 'nonsense' } }\n";
    osc::vfs::VirtualFileSystem vfs;
    vfs.mount("/", std::make_unique<osc::vfs::DirectoryMount>(dir));

    using osc::sim::ArmyColor;
    osc::lua::ScenarioMetadata meta;
    meta.armies = {"ARMY_1", "ARMY_2", "ARMY_3"};
    meta.extra_armies = {"NEUTRAL_CIVILIAN"};
    std::vector<ArmyColor> colors, icons;
    const auto start = [&](const char* config) {
        osc::lua::LuaState lua;
        osc::sim::SimState sim(lua.raw(), nullptr);
        lua.set_vfs(&vfs);
        REQUIRE(lua.do_string("ScenarioInfo = {}").ok());
        const auto started = osc::lua::make_session(read(config)).start_session(lua, vfs, sim, meta);
        colors.clear();
        icons.clear();
        if (!started) return started.error().message;
        for (size_t i = 0; i < sim.army_count(); ++i) {
            colors.push_back(sim.army_at(i)->color());
            icons.push_back(sim.army_at(i)->icon_color());
        }
        return std::string();
    };
    constexpr ArmyColor RED{0xe8, 0x0a, 0x0a}, DARK_RED{0x90, 0x14, 0x27}, GREEN{0, 100, 0}, WOOD{0xde, 0xb8, 0x87};

    // By the numbers of the lobby: PlayerColor paints, ArmyColor is only the icon's.
    CHECK(start("{ PlayerOptions = { { Human = true, PlayerColor = 3, ArmyColor = 1 }, "
                "{ PlayerColor = 1, ArmyColor = 2 }, { PlayerColor = 2, ArmyColor = 2 } } }") == "");
    CHECK(colors == std::vector<ArmyColor>{GREEN, RED, DARK_RED, WOOD});
    CHECK(icons == std::vector<ArmyColor>{{1, 2, 3}, {4, 5, 6}, {4, 5, 6}, WOOD});
    // Without a lobby each by its place, as the shipped scripts for a start from the command line.
    CHECK(start("{}") == "");
    CHECK(colors == std::vector<ArmyColor>{RED, DARK_RED, GREEN, WOOD});
    // A number that the table has not, and one that is no colour: an error in the original too.
    for (const char* number : {"0", "4", "5"})
        CHECK(start((std::string("{ PlayerOptions = { { Human = true, PlayerColor = ") + number + " } } }").c_str())
                  .find("ARMY_1 has the colour " + std::string(number)) != std::string::npos);

    // A mod's hook comes after the file.
    std::ofstream(dir / "schook/lua/gameColors.lua") << "GameColors.PlayerColors[1] = 'ff0a0b0c'\n";
    CHECK(start("{}") == "");
    CHECK(colors.front() == ArmyColor{10, 11, 12});
    fs::remove_all(dir);
}
