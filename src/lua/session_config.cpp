#include "lua/session_config.hpp"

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
        lua_pushstring(L, "PlayerName");
        lua_rawget(L, entry);
        if (lua_type(L, -1) == LUA_TSTRING) army.player_name = lua_tostring(L, -1);
        lua_pop(L, 1);
        if (!army.human) {
            lua_pushstring(L, "AIPersonality");
            lua_rawget(L, entry);
            if (lua_type(L, -1) == LUA_TSTRING) army.ai_personality = lua_tostring(L, -1);
            lua_pop(L, 1);
        }
        army.faction = field(L, entry, "Faction", 1);
        army.team = field(L, entry, "Team", slot);
        army.player_color = field(L, entry, "PlayerColor", -1);
        army.army_color = field(L, entry, "ArmyColor", -1);
        army.handicap = field(L, entry, "Handicap", 0);
    }
    for (auto& [slot, army] : by_slot) {
        const int index = static_cast<int>(config.slots.size());
        if (army.human) {
            config.human_army = index;
        } else {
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

    lua_pushstring(L, "GameOptions");
    lua_rawget(L, table);
    if (lua_istable(L, -1)) config.options = read_game_options(L, lua_gettop(L));

    lua_pushstring(L, "PlayerOptions");
    lua_rawget(L, table);
    if (lua_istable(L, -1)) read_players(L, lua_gettop(L), config);
    lua_settop(L, top);
    config.max_armies = static_cast<int>(config.slots.size());
    return config;
}

int army_of_player(const SessionConfig& config, int place) {
    for (size_t i = 0; i < config.slots.size(); ++i)
        if (config.slots[i].configured && config.slots[i].human && place-- == 0)
            return static_cast<int>(i);
    return config.human_army;
}

SessionManager make_session(const SessionConfig& config) {
    SessionManager session;
    if (!config.slots.empty()) session.set_army_slot_configs(config.slots);
    if (config.options.configured) session.set_game_options(config.options);
    session.set_ai_armies(config.ai_armies);
    session.set_ai_personality(config.ai_personality);
    session.set_max_armies(config.max_armies);
    return session;
}

} // namespace osc::lua
