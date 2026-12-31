#pragma once

#include "lua/session_manager.hpp"

#include <optional>
#include <string>
#include <vector>

struct lua_State;

namespace osc::lua {

/// How a match starts, whoever asks for it: the lobby, the briefing of a mission, a LAN host or
/// --map. The same description, seed and mounted files are the same match, so whatever else
/// changes one from its first tick on belongs in here. It is made of plain values: two can be
/// compared, and one can be written down and read again.
///
/// Not in here is what differs between those who look at one match: whose eyes they see it
/// with (army_of_player), their window, their settings.
struct SessionConfig {
    /// The map's *_scenario.lua.
    std::string scenario;
    /// A mission: ScenarioInfo as the briefing hands it over, but for its Options, which stand
    /// below. Every field is kept, known to us or not, for the original hands on the whole table
    /// (exe 0x0089284c, 0x0074b577). The match is then what this and the armies say, and the
    /// engine adds nothing of its own. Without it, a skirmish: what the map's file says is all.
    std::optional<LuaValue> mission;
    GameOptionsConfig options;
    std::vector<ArmySlotConfig> slots; // one for each army, in their order
    std::vector<int> ai_armies;        // from 0
    /// Of the computer players in a skirmish that have none of their own.
    std::string ai_personality = "adaptive";
    /// How many play. 0: all of the map's.
    int max_armies = 0;

    bool operator==(const SessionConfig&) const = default;
};

/// From the table that a script gives LaunchSinglePlayerSession: a lobby's, with GameOptions
/// and PlayerOptions, or that of SinglePlayerLaunch.lua, with scenarioInfo and teamInfo.
SessionConfig read_session_config(lua_State* L, int index);

/// The mission on this map as its briefing starts it, from the game's own
/// SinglePlayerLaunch.lua in the interface's state. Difficulty and faction count from 1.
Result<SessionConfig> mission_session(lua_State* ui, const std::string& scenario, int difficulty,
                                      int faction);

/// The army of the `place`th player, from 0: on a LAN every machine has the same
/// description, and the host comes first. The first player's if there are fewer.
int army_of_player(const SessionConfig& config, int place);

/// A session of these armies, options and AIs.
SessionManager make_session(const SessionConfig& config);

} // namespace osc::lua
