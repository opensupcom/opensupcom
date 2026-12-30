#pragma once

#include "core/result.hpp"
#include "core/types.hpp"
#include "lua/lua_value.hpp"
#include "lua/scenario_loader.hpp"

#include <algorithm>
#include <optional>
#include <string>
#include <utility>
#include <vector>

struct lua_State;

namespace osc::lua {
class LuaState;
}
namespace osc::vfs {
class VirtualFileSystem;
}
namespace osc::sim {
class SimState;
}

namespace osc::lua {

/// Where No Rush holds each army: ScenarioInfo.norushradius, and norushoffsetX_ and
/// norushoffsetY_ with the army's name, as an army of the original's reads them when it
/// is made (EXE 0x705f28 to 0x7060c3). The armies have to be there.
void read_no_rush_ground(lua_State* L, sim::SimState& sim);

struct ArmySlotConfig {
    bool configured = false;
    bool human = true;
    int faction = 1;
    int team = 1;
    /// The place on the map, from 1, and with it the army's name and its start.
    /// 0: the same as in the list.
    int slot = 0;
    int player_color = -1;
    int army_color = -1;
    int handicap = 0; // percent income reduction (0 = none)
    std::string ai_personality;
    /// The lobby's PlayerName, a computer player's too. Empty: the army's name.
    std::string player_name;
    /// A mission's table names its armies itself. Empty: by `slot`.
    std::string army_name;
    /// What else the player's table has. The scripts find all of it in ArmySetup, as in the
    /// original (exe 0x0074b606).
    LuaValue others;

    bool operator==(const ArmySlotConfig&) const = default;
};

struct GameOptionValue {
    enum class Type {
        String,
        Number,
        Boolean,
        Table,
    };

    Type type = Type::String;
    std::string string_value;
    double number_value = 0.0;
    bool bool_value = false;
    LuaValue table_value;  // of any depth: FAF's RandomPositionGroups, Ratings, ClanTags, SpawnMex

    bool operator==(const GameOptionValue&) const = default;
};

struct GameOptionsConfig {
    bool configured = false;
    std::vector<std::pair<std::string, GameOptionValue>> values;
    std::vector<std::string> restricted_categories;

    bool operator==(const GameOptionsConfig&) const = default;

    void set_string(std::string key, std::string value) {
        GameOptionValue option;
        option.type = GameOptionValue::Type::String;
        option.string_value = std::move(value);
        values.emplace_back(std::move(key), std::move(option));
    }

    void set_number(std::string key, double value) {
        GameOptionValue option;
        option.type = GameOptionValue::Type::Number;
        option.number_value = value;
        values.emplace_back(std::move(key), option);
    }

    void set_bool(std::string key, bool value) {
        GameOptionValue option;
        option.type = GameOptionValue::Type::Boolean;
        option.bool_value = value;
        values.emplace_back(std::move(key), option);
    }

    void set_table(std::string key, LuaValue value) {
        GameOptionValue option;
        option.type = GameOptionValue::Type::Table;
        option.table_value = std::move(value);
        values.emplace_back(std::move(key), std::move(option));
    }
};

/// For the simulation's state later. In the order of their names.
GameOptionsConfig read_game_options(lua_State* L, int table_idx);

/// The other way: into the table at `table_idx`, over what is there.
void write_game_options(lua_State* L, int table_idx, const GameOptionsConfig& options);

class SessionManager {
public:
    /// The whole start of a match: ArmySetup, SetupSession(), start positions, the brains,
    /// BeginSession().
    Result<void> start_session(LuaState& state,
                               const vfs::VirtualFileSystem& vfs,
                               sim::SimState& sim,
                               const ScenarioMetadata& meta);

    bool session_active() const { return session_active_; }

    /// A mission, with the whole of its ScenarioInfo but for the options (SessionConfig::mission).
    void set_mission(LuaValue scenario_info) { mission_ = std::move(scenario_info); }

    /// By index, from 0.
    void set_ai_armies(const std::vector<int>& indices) {
        ai_army_indices_ = indices;
    }

    /// Without civilians; 0 = all.
    void set_max_armies(int n) { max_armies_ = n; }

    /// How many machines a person plays at. The first one has the first person's army, and so on.
    void set_players(u32 n) { players_ = n; }

    /// The key of an AI, such as "adaptive", "rush", "turtle", "tech" or "adaptivecheat".
    void set_ai_personality(const std::string& p) { ai_personality_ = p; }

    void set_army_slot_configs(const std::vector<ArmySlotConfig>& configs) {
        army_slot_configs_ = configs;
    }

    void set_game_options(const GameOptionsConfig& options) {
        game_options_ = options;
        if (options.configured) {
            for (const auto& [key, value] : options.values) {
                if (key == "CheatMult" && value.type == GameOptionValue::Type::Number) {
                    cheat_mult_ = value.number_value;
                } else if (key == "BuildMult" &&
                           value.type == GameOptionValue::Type::Number) {
                    build_mult_ = value.number_value;
                }
            }
        }
    }

    const ArmySlotConfig* slot_config_for_army(int index) const {
        if (index < 0 ||
            index >= static_cast<int>(army_slot_configs_.size()) ||
            !army_slot_configs_[static_cast<size_t>(index)].configured) {
            return nullptr;
        }
        return &army_slot_configs_[static_cast<size_t>(index)];
    }

    /// For keys that end in "cheat".
    void set_cheat_mult(double m) { cheat_mult_ = m; }
    void set_build_mult(double m) { build_mult_ = m; }

    bool is_ai_army(int index) const {
        bool listed = std::find(ai_army_indices_.begin(),
                                ai_army_indices_.end(),
                                index) != ai_army_indices_.end();
        if (const auto* cfg = slot_config_for_army(index)) {
            // Either says it, since `human` is true by default.
            return !cfg->human || listed;
        }
        return listed;
    }

    /// The key of the AI that plays the army, if one does.
    const std::string& ai_personality_of(int index) const {
        const auto* cfg = slot_config_for_army(index);
        return cfg && !cfg->ai_personality.empty() ? cfg->ai_personality : ai_personality_;
    }

    /// The players and then the map's civilians, in that order (exe 0x007c51e0).
    struct SessionArmy {
        std::string name;      ///< ArmyName — the key into Scenario.Armies
        std::string nickname;  ///< PlayerName (exe 0x0070531d); "civilian" for an extra army
        bool civilian = false;  // the setup table's `Civilian`
    };

    /// In the order of their index.
    std::vector<SessionArmy> resolve_session_armies(
        const ScenarioMetadata& meta) const;

private:
    void setup_army_info(lua_State* L,
                         const std::vector<SessionArmy>& armies);
    Result<void> call_setup_session(lua_State* L);
    void extract_start_positions(lua_State* L, sim::SimState& sim);
    Result<void> create_army_brain(lua_State* L, sim::SimState& sim,
                                   i32 index, const std::string& name,
                                   const std::string& nickname);
    Result<void> call_begin_session(lua_State* L);

    bool session_active_ = false;
    std::optional<LuaValue> mission_;
    std::vector<int> ai_army_indices_;
    std::vector<ArmySlotConfig> army_slot_configs_;
    GameOptionsConfig game_options_;
    int max_armies_ = 0; // 0 = no limit
    u32 players_ = 1;
    std::string ai_personality_ = "adaptive";
    double cheat_mult_ = 2.0;
    double build_mult_ = 2.0;
};

} // namespace osc::lua
