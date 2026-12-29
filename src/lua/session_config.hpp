#pragma once

#include "lua/session_manager.hpp"

#include <string>
#include <vector>

struct lua_State;

namespace osc::lua {

/// What a match is made of: from the lobby's tables, or from the command line.
struct SessionConfig {
    std::vector<ArmySlotConfig> slots; // one for each army, in their order
    GameOptionsConfig options;
    std::vector<int> ai_armies;        // from 0
    std::string ai_personality = "adaptive";
    /// How many play. 0: all of the map's.
    int max_armies = 0;
    int human_army = 0;                // the local player's, from 0
};

/// From the table that the lobby gives LaunchSinglePlayerSession.
SessionConfig read_session_config(lua_State* L, int index);

/// The army of the `place`th player, from 0: on a LAN every machine has the same
/// table, and the host comes first. `human_army` if there are fewer.
int army_of_player(const SessionConfig& config, int place);

/// A session of these armies, options and AIs.
SessionManager make_session(const SessionConfig& config);

} // namespace osc::lua
