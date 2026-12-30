#include "lua/session_config.hpp"

#include "scripts/embedded_script.hpp"
#include "scripts/game.hpp"

#include <algorithm>
#include <initializer_list>
#include <map>
#include <utility>

extern "C" {
#include <lua.h>
}

namespace osc::lua {
namespace {

int field(lua_State* L, int table, const char* key, int otherwise) {
    lua_pushstring(L, key);
    lua_rawget(L, table);
    const int value = lua_isnumber(L, -1) ? static_cast<int>(lua_tonumber(L, -1)) : otherwise;
    lua_pop(L, 1);
    return value;
}

std::string text(lua_State* L, int table, const char* key) {
    lua_pushstring(L, key);
    lua_rawget(L, table);
    std::string value = lua_type(L, -1) == LUA_TSTRING ? lua_tostring(L, -1) : "";
    lua_pop(L, 1);
    return value;
}

/// What the table says beside `known`, in one order.
LuaValue all_but(lua_State* L, int table, std::initializer_list<const char*> known) {
    LuaValue all = sorted(read_lua_value(L, table).value_or(LuaValue{}));
    if (auto* fields = std::get_if<LuaValue::Table>(&all.value))
        std::erase_if(*fields, [&](const LuaPair& field) {
            const auto* key = field.key.as_string();
            return key && std::find(known.begin(), known.end(), *key) != known.end();
        });
    return all;
}

/// {[1] = {Human = true, ...}, [4] = {Human = false, AIPersonality = 'rush', ...}}
/// by its keys, in their order: the shipped lobby's random start places leave
/// holes, and a slot nobody has is no army. The k-th player is the k-th army, by
/// the name of their slot (CLobby's launch, exe 0x007c4ce8..0x007c4f01).
void read_players(lua_State* L, int players, SessionConfig& config) {
    std::map<int, ArmySlotConfig> by_slot;
    for (lua_pushnil(L); lua_next(L, players) != 0; lua_pop(L, 1)) {
        if (!lua_isnumber(L, -2) || !lua_istable(L, -1)) continue;
        const int slot = static_cast<int>(lua_tonumber(L, -2));
        if (slot < 1) continue;
        const int entry = lua_gettop(L);
        ArmySlotConfig& army = by_slot[slot];
        army.configured = true;
        army.slot = slot;

        lua_pushstring(L, "Human");
        lua_rawget(L, entry);
        army.human = lua_toboolean(L, -1) != 0;
        lua_pop(L, 1);
        army.player_name = text(L, entry, "PlayerName");
        if (!army.human) army.ai_personality = text(L, entry, "AIPersonality");
        if (config.mission) army.army_name = text(L, entry, "ArmyName");
        army.faction = field(L, entry, "Faction", 1);
        army.team = field(L, entry, "Team", slot);
        army.player_color = field(L, entry, "PlayerColor", -1);
        army.army_color = field(L, entry, "ArmyColor", -1);
        army.handicap = field(L, entry, "Handicap", 0);
        army.others = all_but(L, entry, {"ArmyIndex", "ArmyName", "PlayerName", "Nickname", "Human",
                                         "Civilian", "Faction", "Team", "AIPersonality", "PlayerColor",
                                         "ArmyColor", "Handicap"});
    }
    for (auto& [slot, army] : by_slot) {
        const int index = static_cast<int>(config.slots.size());
        if (!army.human) {
            config.ai_armies.push_back(index);
            if (!army.ai_personality.empty()) config.ai_personality = army.ai_personality;
        }
        config.slots.push_back(std::move(army));
    }
}

} // namespace

SessionConfig read_session_config(lua_State* L, int index) {
    SessionConfig config;
    const int top = lua_gettop(L);
    const int table = index < 0 ? top + index + 1 : index;
    if (!lua_istable(L, table)) return config;
    const auto part = [&](int of, const char* key) {
        lua_pushstring(L, key);
        lua_rawget(L, of);
        return lua_istable(L, -1) ? lua_gettop(L) : 0;
    };

    const char* players = "PlayerOptions";
    if (const int info = part(table, "scenarioInfo")) {
        config.scenario = text(L, info, "file");
        config.mission = all_but(L, info, {"Options"});
        config.ai_personality.clear(); // a mission's scripts play its armies
        if (const int options = part(info, "Options")) config.options = read_game_options(L, options);
        players = "teamInfo";
    } else {
        if (const int options = part(table, "GameOptions")) {
            config.scenario = text(L, options, "ScenarioFile");
            config.options = read_game_options(L, options);
        }
        if (config.scenario.empty()) config.scenario = text(L, table, "ScenarioFile");
    }
    if (const int list = part(table, players)) read_players(L, list, config);
    lua_settop(L, top);
    config.max_armies = static_cast<int>(config.slots.size());
    return config;
}

Result<SessionConfig> mission_session(lua_State* ui, const std::string& scenario, int difficulty,
                                      int faction) {
    const int top = lua_gettop(ui);
    const auto error = scripts::call(ui, scripts::game::mission_session, 1, scenario, difficulty, faction);
    if (error) return Error("the mission " + scenario + " has no session: " + *error);
    auto config = read_session_config(ui, -1);
    lua_settop(ui, top);
    if (!config.mission || config.slots.empty())
        return Error("the mission " + scenario + " has no armies");
    return config;
}

int army_of_player(const SessionConfig& config, int place) {
    int first = 0;
    for (size_t i = config.slots.size(); i-- > 0;)
        if (config.slots[i].configured && config.slots[i].human) first = static_cast<int>(i);
    for (size_t i = 0; i < config.slots.size(); ++i)
        if (config.slots[i].configured && config.slots[i].human && place-- == 0)
            return static_cast<int>(i);
    return first;
}

SessionManager make_session(const SessionConfig& config) {
    SessionManager session;
    if (config.mission) session.set_mission(*config.mission);
    if (!config.slots.empty()) session.set_army_slot_configs(config.slots);
    if (config.options.configured) session.set_game_options(config.options);
    session.set_ai_armies(config.ai_armies);
    session.set_ai_personality(config.ai_personality);
    session.set_max_armies(config.max_armies);
    return session;
}

} // namespace osc::lua
