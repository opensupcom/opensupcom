#include "lua/session_manager.hpp"
#include "lua/game_colors.hpp"
#include "lua/lua_state.hpp"
#include "lua/lua_value.hpp"
#include "lua/moho_bindings.hpp"
#include "lua/sim_bindings.hpp"
#include "lua/sim_loader.hpp"
#include "map/terrain.hpp"
#include "sim/army_brain.hpp"
#include "sim/entity.hpp"
#include "sim/platoon.hpp"
#include "sim/sim_state.hpp"
#include "vfs/virtual_file_system.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <optional>

extern "C" {
#include <lua.h>
#include <lauxlib.h>
}

namespace osc::lua {

namespace {

void apply_config_to_brain(const ArmySlotConfig* cfg, sim::ArmyBrain* brain) {
    if (!cfg || !brain) return;
    brain->set_faction(cfg->faction);
    if (cfg->handicap > 0) brain->set_handicap(cfg->handicap / 100.0);
}

/// The colours of army `i`: a civilian's, those of its numbers in the lobby, or, without a
/// lobby, that of its own number, as SinglePlayerLaunch.lua:270 gives them out.
Result<void> paint(sim::ArmyBrain& brain, const sim::GameColors& colors, const ArmySlotConfig* cfg, size_t i) {
    if (brain.is_civilian()) {
        if (const auto color = sim::army_color(colors.civilian)) brain.set_color(*color);
        return {};
    }
    const bool given = cfg && cfg->player_color != -1;
    if (!given && colors.player.empty()) return {};
    const i32 number = given ? cfg->player_color : static_cast<i32>(i % colors.player.size()) + 1;
    const auto color = sim::army_color(colors.player, number);
    if (!color)
        return Error(brain.name() + " has the colour " + std::to_string(number) +
                     ", which gameColors.lua has not");
    brain.set_color(*color);
    // Vanilla's lobby leaves ArmyColor at 1 for everybody it adds, and nothing is painted with it.
    if (cfg)
        if (const auto icon = sim::army_color(colors.army, cfg->army_color)) brain.set_icon_color(*icon);
    return {};
}

// Lobbies pass numbers also as text. "Off" and the like are 0.
double option_as_number(const GameOptionValue& value) {
    if (value.type == GameOptionValue::Type::Number) return value.number_value;
    if (value.type == GameOptionValue::Type::String) {
        try {
            return std::stod(value.string_value);
        } catch (...) {
            return 0.0;
        }
    }
    return 0.0;
}

bool option_as_bool(const GameOptionValue& value) {
    if (value.type == GameOptionValue::Type::Boolean) return value.bool_value;
    if (value.type == GameOptionValue::Type::Number)
        return value.number_value != 0.0;
    if (value.type == GameOptionValue::Type::String) {
        const auto& v = value.string_value;
        return v == "true" || v == "True" || v == "TRUE" || v == "on" ||
               v == "On" || v == "enabled" || v == "1";
    }
    return false;
}

void apply_game_options_to_brain(const GameOptionsConfig& options,
                                 sim::ArmyBrain* brain) {
    if (!options.configured || !brain) return;

    // Both games' lobbies give it as text, and the original reads it as such: 500 for what is
    // no number (exe 0x00705d90).
    for (const auto& [key, value] : options.values) {
        if (key != "UnitCap") continue;
        const auto cap = static_cast<i32>(option_as_number(value));
        brain->set_unit_cap(cap != 0 ? cap : 500);
    }

    for (const auto& category : options.restricted_categories) {
        brain->add_build_restriction(category);
    }
}

/// Turns the map's props into entities.
void create_map_props(lua_State* L, sim::SimState& sim) {
    auto* terrain = sim.terrain();
    // A map without props is fine, a missing map is not.
    if (!terrain) {
        spdlog::warn("  Map props: no terrain — the map never loaded");
        return;
    }
    if (terrain->map_props().empty()) {
        spdlog::info("  Map props: 0 created, 0 mass / 0 energy reclaimable "
                     "(the map declares no props)");
        return;
    }

    u32 created = 0, failed = 0;
    f64 total_mass = 0.0, total_energy = 0.0;
    for (const auto& sp : terrain->map_props()) {
        u32 id = create_prop(L, sim, sp.blueprint_path.c_str(),
                             sp.px, sp.py, sp.pz,
                             sim::rot_matrix_to_quat(sp.rot),
                             sp.sx, sp.sy, sp.sz);
        if (id != 0) {
            created++;
            // What the scripts made of them: 0 would mean that their OnCreate has not run.
            for (auto [field, acc] : {std::pair{"MaxMassReclaim", &total_mass},
                                      std::pair{"MaxEnergyReclaim", &total_energy}}) {
                lua_pushstring(L, field);
                lua_gettable(L, -2);
                if (lua_isnumber(L, -1)) *acc += lua_tonumber(L, -1);
                lua_pop(L, 1);
            }
        } else {
            failed++;
        }
        lua_pop(L, 1); // create_prop leaves the prop table (or nil)
    }
    spdlog::info("  Map props: {} created{}, {:.0f} mass / {:.0f} energy "
                 "reclaimable", created,
                 failed ? fmt::format(" ({} failed)", failed) : std::string(),
                 total_mass, total_energy);
}

void apply_game_options_to_sim(const GameOptionsConfig& options,
                               sim::SimState& sim) {
    if (!options.configured) return;
    double no_rush_minutes = 0.0;
    for (const auto& [key, value] : options.values) {
        if (key == "Victory" && value.type == GameOptionValue::Type::String) {
            sim.set_victory_condition(value.string_value);
        } else if (key == "Share" && value.type == GameOptionValue::Type::String) {
            sim.set_share_condition(value.string_value);
        } else if (key == "FogOfWar" && value.type == GameOptionValue::Type::String) {
            sim.set_fog_of_war(value.string_value);
        } else if (key == "CheatsEnabled") {
            sim.set_cheats_enabled(option_as_bool(value));
        } else if (key == "NoRushOption") {
            no_rush_minutes = option_as_number(value);
        }
    }
    if (no_rush_minutes > 0.0)
        sim.set_no_rush(static_cast<float>(no_rush_minutes * 60.0));
}

void push_game_option(lua_State* L, int table_idx, const std::string& key,
                      const GameOptionValue& value) {
    lua_pushstring(L, key.c_str());
    switch (value.type) {
    case GameOptionValue::Type::String:
        lua_pushstring(L, value.string_value.c_str());
        break;
    case GameOptionValue::Type::Number:
        lua_pushnumber(L, value.number_value);
        break;
    case GameOptionValue::Type::Boolean:
        lua_pushboolean(L, value.bool_value ? 1 : 0);
        break;
    case GameOptionValue::Type::Table:
        push_lua_value(L, value.table_value);
        break;
    }
    lua_rawset(L, table_idx);
}

/// For a skirmish, what the lobby leaves out, or --map, which has no lobby. The original has no
/// such list. A mission may not get it: with a Victory, victory.lua would count out every army of
/// it that has no commander.
void add_own_options(lua_State* L, int options, double cheat_mult, double build_mult) {
    auto set_opt_str = [L, options](const char* key, const char* val) {
        lua_pushstring(L, key);
        lua_pushstring(L, val);
        lua_rawset(L, options);
    };
    auto set_opt_num = [L, options](const char* key, f64 val) {
        lua_pushstring(L, key);
        lua_pushnumber(L, val);
        lua_rawset(L, options);
    };

    set_opt_str("Share", "ShareUntilDeath");
    set_opt_str("TeamSpawn", "fixed");
    set_opt_str("TeamLock", "locked");
    set_opt_str("Victory", "demoralization");
    set_opt_num("Timeouts", 3);
    set_opt_num("UnitCap", 1000);
    set_opt_num("GameSpeed", 0);         // normal
    set_opt_str("FogOfWar", "explored");
    set_opt_str("CheatsEnabled", "false");
    set_opt_str("PrebuiltUnits", "Off");
    set_opt_str("CivilianAlliance", "enemy");
    set_opt_str("RevealCivilians", "Yes");
    set_opt_str("NoRushOption", "Off");
    set_opt_num("Score", 1);
    set_opt_str("ShareUnitCap", "none");
    set_opt_str("TeamShareOverflow", "none");
    set_opt_str("CommonArmy", "Off");

    // For AIs whose key ends in "cheat".
    set_opt_num("CheatMult", cheat_mult);
    set_opt_num("BuildMult", build_mult);
    set_opt_str("OmniCheat", "off");

    lua_pushstring(L, "RestrictedCategories");
    lua_newtable(L);
    lua_rawset(L, options);
}

} // anonymous namespace

void read_no_rush_ground(lua_State* L, sim::SimState& sim) {
    const int top = lua_gettop(L);
    lua_pushstring(L, "ScenarioInfo");
    lua_rawget(L, LUA_GLOBALSINDEX);
    if (lua_istable(L, -1)) {
        const auto number = [&](const std::string& name) -> std::optional<f32> {
            lua_pushstring(L, name.c_str());
            lua_gettable(L, top + 1);
            std::optional<f32> value;
            if (lua_isnumber(L, -1)) value = static_cast<f32>(lua_tonumber(L, -1));
            lua_pop(L, 1);
            return value;
        };
        if (const auto radius = number("norushradius"))
            sim.set_no_rush(sim.no_rush_seconds(), *radius);
        for (size_t i = 0; i < sim.army_count(); ++i) {
            auto* army = sim.army_at(i);
            const auto x = number("norushoffsetX_" + army->name());
            const auto z = number("norushoffsetY_" + army->name());
            // One alone counts for nothing (0x706078, 0x706088).
            if (x && z) army->set_no_rush_offset(*x, *z);
        }
    }
    lua_settop(L, top);
}

GameOptionsConfig read_game_options(lua_State* L, int table_idx) {
    GameOptionsConfig options;
    if (!lua_istable(L, table_idx)) return options;
    if (table_idx < 0) table_idx = lua_gettop(L) + table_idx + 1;
    options.configured = true;

    lua_pushnil(L);
    while (lua_next(L, table_idx) != 0) {
        if (lua_type(L, -2) == LUA_TSTRING) {
            std::string key = lua_tostring(L, -2);
            if (key == "ScenarioFile") {
                lua_pop(L, 1);
                continue;
            }

            if (key == "RestrictedCategories" && lua_istable(L, -1)) {
                int categories_idx = lua_gettop(L);
                for (int i = 1;; ++i) {
                    lua_rawgeti(L, categories_idx, i);
                    if (lua_isnil(L, -1)) {
                        lua_pop(L, 1);
                        break;
                    }
                    if (lua_type(L, -1) == LUA_TSTRING) {
                        options.restricted_categories.emplace_back(lua_tostring(L, -1));
                    }
                    lua_pop(L, 1);
                }
            } else if (lua_type(L, -1) == LUA_TSTRING) {
                options.set_string(key, lua_tostring(L, -1));
            } else if (lua_type(L, -1) == LUA_TNUMBER) {
                options.set_number(key, lua_tonumber(L, -1));
            } else if (lua_type(L, -1) == LUA_TBOOLEAN) {
                options.set_bool(key, lua_toboolean(L, -1) != 0);
            } else if (auto table = lua_istable(L, -1) ? read_lua_value(L, -1) : std::nullopt) {
                options.set_table(key, sorted(std::move(*table)));
            }
        }
        lua_pop(L, 1);
    }
    std::sort(options.values.begin(), options.values.end(),
              [](const auto& a, const auto& b) { return a.first < b.first; });

    return options;
}

void write_game_options(lua_State* L, int table_idx, const GameOptionsConfig& options) {
    if (table_idx < 0) table_idx = lua_gettop(L) + table_idx + 1;
    for (const auto& [key, value] : options.values) push_game_option(L, table_idx, key, value);
    if (options.restricted_categories.empty()) return;
    lua_pushstring(L, "RestrictedCategories");
    lua_newtable(L);
    int index = 1;
    for (const auto& category : options.restricted_categories) {
        lua_pushstring(L, category.c_str());
        lua_rawseti(L, -2, index++);
    }
    lua_rawset(L, table_idx);
}

Result<void> SessionManager::start_session(LuaState& state,
                                            const vfs::VirtualFileSystem&,
                                            sim::SimState& sim,
                                            const ScenarioMetadata& meta) {
    spdlog::info("Starting session...");
    lua_State* L = state.raw();
    seed_session(sim);
    if (auto colors = read_game_colors(LuaState::get_vfs(L))) sim.set_game_colors(std::move(colors.value()));
    else spdlog::warn("The armies stay white: {}", colors.error().message);

    // Only the armies that somebody plays, as in retail; the scripts would give every other one
    // a commander, too. 0 means all of the map's.
    size_t army_limit = meta.armies.size();
    if (max_armies_ > 0) {
        army_limit = std::min(meta.armies.size(),
                              static_cast<size_t>(max_armies_));
        if (sim.army_count() > army_limit) {
            spdlog::info("  Truncating {} scenario armies to {} session "
                         "armies", sim.army_count(), army_limit);
            sim.truncate_armies(army_limit);
        }
    }

    // The map's civilians come behind the players and do not count towards max_armies_ (exe
    // 0x007c5129).
    const auto session_armies = resolve_session_armies(meta);
    for (size_t i = sim.army_count(); i < session_armies.size(); ++i) {
        const auto& a = session_armies[i];
        sim.add_army(a.name, a.nickname, a.civilian);
    }
    if (session_armies.size() > army_limit) {
        spdlog::info("  + {} extra (civilian) armies from "
                     "customprops.ExtraArmies: {} of {} declared",
                     session_armies.size() - army_limit,
                     session_armies.size() - army_limit,
                     meta.extra_armies.size());
    }

    setup_army_info(L, session_armies);
    apply_game_options_to_sim(game_options_, sim);
    read_no_rush_ground(L, sim);

    spdlog::info("  Calling SetupSession()...");
    auto setup_result = call_setup_session(L);
    if (!setup_result) {
        spdlog::warn("  SetupSession() failed: {} (continuing anyway)",
                      setup_result.error().message);
    }

    SimLoader::load_classes(state);

    // Between SetupSession and BeginSession, as in retail: Prop.lua has to be there, and FAF's
    // writes into a table that SetupSession makes.
    create_map_props(L, sim);

    bool has_ai = !ai_army_indices_.empty();
    for (size_t i = 0; i < army_slot_configs_.size() && !has_ai; ++i) {
        has_ai = is_ai_army(static_cast<int>(i));
    }

    // FAF's BeginSession loads the AI's files only then. SetupSession has set it to false, but
    // for a mission.
    if (has_ai && !mission_) {
        lua_getglobal(L, "ScenarioInfo");
        if (lua_istable(L, -1)) {
            lua_pushstring(L, "GameHasAIs");
            lua_pushboolean(L, 1);
            lua_rawset(L, -3);
        }
        lua_pop(L, 1);
    }

    extract_start_positions(L, sim);

    // Now the brains.
    spdlog::info("  Creating army brains ({} player + {} civilian of {} "
                 "map armies)...", army_limit,
                 session_armies.size() - army_limit, meta.armies.size());
    sim.set_players(players_);
    u32 persons = 0;
    i32 brains_created = 0;
    for (size_t i = 0; i < session_armies.size(); i++) {
        // Before the scripts see the brain, because the AI chooses its plan by the faction.
        // Civilians have no place in the lobby, so they take nothing from one.
        auto* brain = sim.get_army(static_cast<i32>(i));
        const auto* cfg = session_armies[i].civilian ? nullptr : slot_config_for_army(static_cast<int>(i));
        apply_config_to_brain(cfg, brain);
        if (brain) {
            brain->set_human(!session_armies[i].civilian && !is_ai_army(static_cast<int>(i)));
            // Everybody commands their own army, and nobody a computer's (the lobby's launch, exe
            // 0x007c53a2). The player of a mission commands all of its armies (0x008917c0).
            const u32 player = mission_ ? 0 : brain->is_human() ? persons++ : players_;
            brain->set_command_sources(0);
            if (player < players_) brain->set_obeys(player, true);
        }
        if (brain)
            if (auto painted = paint(*brain, sim.game_colors(), cfg, i); !painted) return painted;
        // An army is made with 500, unless the option says otherwise (exe 0x00705d90).
        if (brain && mission_) brain->set_unit_cap(500);
        apply_game_options_to_brain(game_options_, brain);
        if (brain && !session_armies[i].civilian && is_ai_army(static_cast<int>(i)))
            brain->set_ai_personality(ai_personality_of(static_cast<int>(i)));
        if (auto result = create_army_brain(L, sim, static_cast<i32>(i),
                                            session_armies[i].name,
                                            session_armies[i].nickname))
            brains_created++;
        else
            spdlog::warn("  Failed to create brain for {}: {}",
                         session_armies[i].name, result.error().message);
    }

    for (size_t i = 0; i < army_limit; i++) {
        const auto* left = slot_config_for_army(static_cast<int>(i));
        if (!left || left->team < 2) continue;
        for (size_t j = i + 1; j < army_limit; j++) {
            const auto* right = slot_config_for_army(static_cast<int>(j));
            if (right && right->team == left->team) {
                sim.set_alliance(static_cast<i32>(i), static_cast<i32>(j),
                                 sim::Alliance::Ally);
            }
        }
    }

    if (brains_created == 0 && !meta.armies.empty()) {
        return Error("All army brain creations failed");
    }

    spdlog::info("  Calling BeginSession()...");
    auto begin_result = call_begin_session(L);
    if (!begin_result) {
        spdlog::warn("  BeginSession() failed: {} (continuing anyway)",
                      begin_result.error().message);
    }

    // The scripts may have failed to make the commander, so it is made here. In a mission an army
    // without units is one that the scripts will give some later.
    for (size_t i = 0; i < army_limit && !mission_; i++) {
        auto* brain = sim.get_army(static_cast<i32>(i));
        if (!brain || brain->is_civilian()) continue;
        if (brain->live_unit_count(sim.entity_registry()) > 0) continue;

        const char* acu_bp = "uel0001"; // UEF default
        int faction = brain->faction();
        if (faction == 2) acu_bp = "ual0001"; // Aeon
        else if (faction == 3) acu_bp = "url0001"; // Cybran
        else if (faction == 4) acu_bp = "xsl0001"; // Seraphim

        const auto& pos = brain->start_position();
        spdlog::info("  Army {} has no units — spawning ACU {} at ({:.0f}, {:.0f})",
                     session_armies[i].name, acu_bp, pos.x, pos.z);

        // CreateUnit(blueprint, army from 1, x, y, z)
        lua_getglobal(L, "CreateUnit");
        if (lua_isfunction(L, -1)) {
            lua_pushstring(L, acu_bp);
            lua_pushnumber(L, static_cast<int>(i) + 1); // 1-based
            lua_pushnumber(L, pos.x);
            lua_pushnumber(L, pos.y);
            lua_pushnumber(L, pos.z);
            int status = lua_pcall(L, 5, 1, 0);
            if (status != 0) {
                spdlog::warn("  CreateUnit ACU failed: {}",
                             lua_tostring(L, -1) ? lua_tostring(L, -1) : "unknown");
            }
            lua_pop(L, 1); // the unit, or the error
        } else {
            lua_pop(L, 1);
        }
    }

    session_active_ = true;

    lua_pushstring(L, "osc_session_active");
    lua_pushboolean(L, 1);
    lua_rawset(L, LUA_REGISTRYINDEX);

    spdlog::info("Session started.");
    return {};
}

std::vector<SessionManager::SessionArmy>
SessionManager::resolve_session_armies(const ScenarioMetadata& meta) const {
    std::vector<SessionArmy> out;

    size_t player_limit = meta.armies.size();
    if (max_armies_ > 0) {
        player_limit = std::min(player_limit,
                                static_cast<size_t>(max_armies_));
    }
    out.reserve(player_limit + meta.extra_armies.size());
    for (size_t i = 0; i < player_limit; ++i) {
        const auto* cfg = slot_config_for_army(static_cast<int>(i));
        const size_t place = cfg && cfg->slot > 0 ? static_cast<size_t>(cfg->slot) - 1 : i;
        const auto& name = cfg && !cfg->army_name.empty()
                               ? cfg->army_name
                               : meta.armies.at(std::min(place, meta.armies.size() - 1));
        out.push_back({name, cfg && !cfg->player_name.empty() ? cfg->player_name : name, false});
    }

    // A mission's table has all its armies.
    if (mission_) return out;

    // No civilians when the option is missing, empty or "none", as in retail (exe 0x007c50ed).
    // The lobby's own 'removed' still makes the armies and gives them no units.
    std::string civ_alliance = "enemy"; // setup_army_info's default below
    if (game_options_.configured) {
        // The last entry for a key counts.
        for (const auto& [key, value] : game_options_.values) {
            if (key == "CivilianAlliance" &&
                value.type == GameOptionValue::Type::String) {
                civ_alliance = value.string_value;
            }
        }
    }
    if (!civ_alliance.empty() && civ_alliance != "none") {
        for (const auto& name : meta.extra_armies) {
            // "civilian" is the name of each of them (exe 0x007c51f3).
            out.push_back({name, "civilian", true});
        }
    }
    return out;
}

void SessionManager::setup_army_info(
    lua_State* L, const std::vector<SessionArmy>& session_armies) {
    lua_getglobal(L, "ScenarioInfo");
    if (!lua_istable(L, -1)) {
        lua_pop(L, 1);
        return;
    }
    int si_idx = lua_gettop(L);
    if (mission_ && mission_->as_table())
        for (const auto& [key, value] : *mission_->as_table()) {
            push_lua_value(L, key);
            push_lua_value(L, value);
            lua_rawset(L, si_idx);
        }

    // SetupSession expects it.
    lua_pushstring(L, "Options");
    lua_newtable(L);
    int opts_idx = lua_gettop(L);

    if (!mission_) add_own_options(L, opts_idx, cheat_mult_, build_mult_);
    write_game_options(L, opts_idx, game_options_);

    lua_rawset(L, si_idx); // ScenarioInfo.Options = opts table

    lua_pushstring(L, "ArmySetup");
    lua_newtable(L);
    int setup_idx = lua_gettop(L);

    for (size_t i = 0; i < session_armies.size(); i++) {
        const auto& army_name = session_armies[i].name;
        lua_pushstring(L, army_name.c_str());
        lua_newtable(L);

        // From the list of armies, never from the name. The scripts give civilians no
        // commander.
        const bool is_civilian = session_armies[i].civilian;
        lua_pushstring(L, "Civilian");
        lua_pushboolean(L, is_civilian ? 1 : 0);
        lua_rawset(L, -3);

        // Everybody else is human unless listed as an AI.
        bool is_ai = !is_civilian && is_ai_army(static_cast<int>(i));
        lua_pushstring(L, "Human");
        lua_pushboolean(L, (is_civilian || is_ai) ? 0 : 1);
        lua_rawset(L, -3);

        lua_pushstring(L, "ArmyName");
        lua_pushstring(L, army_name.c_str());
        lua_rawset(L, -3);

        lua_pushstring(L, "Nickname");
        lua_pushstring(L, session_armies[i].nickname.c_str());
        lua_rawset(L, -3);

        // The brain's nickname comes from it (exe 0x0070531d).
        lua_pushstring(L, "PlayerName");
        lua_pushstring(L, session_armies[i].nickname.c_str());
        lua_rawset(L, -3);

        // From 1.
        lua_pushstring(L, "ArmyIndex");
        lua_pushnumber(L, static_cast<int>(i) + 1);
        lua_rawset(L, -3);

        // Civilians have none.
        const auto* cfg = is_civilian
                              ? nullptr
                              : slot_config_for_army(static_cast<int>(i));

        lua_pushstring(L, "Faction");
        lua_pushnumber(L, cfg ? cfg->faction : 1);
        lua_rawset(L, -3);

        // Each army is a team of its own by default. 1 means none, which is what civilians
        // have.
        lua_pushstring(L, "Team");
        lua_pushnumber(L, cfg      ? cfg->team
                        : is_civilian ? 1
                                      : static_cast<int>(i) + 1);
        lua_rawset(L, -3);

        // Empty for humans and civilians.
        lua_pushstring(L, "AIPersonality");
        lua_pushstring(L, is_ai ? ai_personality_of(static_cast<int>(i)).c_str() : "");
        lua_rawset(L, -3);

        // Only the lobby's scripts read it.
        lua_pushstring(L, "StartSpot");
        lua_pushnumber(L, cfg && cfg->slot > 0 ? cfg->slot
                          : is_civilian        ? 1
                                               : static_cast<int>(i) + 1);
        lua_rawset(L, -3);

        if (cfg) {
            const auto color = [&](const char* key, int number) {
                if (number == -1) return;
                lua_pushstring(L, key);
                lua_pushnumber(L, number);
                lua_rawset(L, -3);
            };
            color("PlayerColor", cfg->player_color);
            color("ArmyColor", cfg->army_color);
            if (const auto* others = cfg->others.as_table())
                for (const auto& [key, value] : *others) {
                    push_lua_value(L, key);
                    push_lua_value(L, value);
                    lua_rawset(L, -3);
                }
        }

        lua_rawset(L, setup_idx); // ArmySetup[army_name] = entry
    }

    lua_rawset(L, si_idx); // ScenarioInfo.ArmySetup = setup table
    lua_pop(L, 1);         // pop ScenarioInfo
}

Result<void> SessionManager::call_setup_session(lua_State* L) {
    lua_getglobal(L, "SetupSession");
    if (!lua_isfunction(L, -1)) {
        lua_pop(L, 1);
        return Error("SetupSession is not defined");
    }

    int status = lua_pcall(L, 0, 0, 0);
    if (status != 0) {
        std::string err = lua_tostring(L, -1) ? lua_tostring(L, -1)
                                               : "unknown error";
        lua_pop(L, 1);
        return Error("SetupSession() error: " + err);
    }
    return {};
}

void SessionManager::extract_start_positions(lua_State* L,
                                              sim::SimState& sim) {
    lua_getglobal(L, "Scenario");
    if (!lua_istable(L, -1)) { lua_pop(L, 1); return; }
    int scenario_idx = lua_gettop(L);

    lua_pushstring(L, "MasterChain");
    lua_gettable(L, scenario_idx);
    if (!lua_istable(L, -1)) { lua_pop(L, 2); return; }
    int mc_idx = lua_gettop(L);

    lua_pushstring(L, "_MASTERCHAIN_");
    lua_gettable(L, mc_idx);
    if (!lua_istable(L, -1)) { lua_pop(L, 3); return; }
    int chain_idx = lua_gettop(L);

    lua_pushstring(L, "Markers");
    lua_gettable(L, chain_idx);
    if (!lua_istable(L, -1)) { lua_pop(L, 4); return; }
    int markers_idx = lua_gettop(L);

    // Each army starts at the marker of its own name; civilians have none.
    const auto coordinate = [L](int position, int index) {
        lua_rawgeti(L, position, index);
        const f32 value = static_cast<f32>(lua_tonumber(L, -1));
        lua_pop(L, 1);
        return value;
    };
    for (size_t i = 0; i < sim.army_count(); ++i) {
        auto* brain = sim.army_at(i);
        if (!brain || brain->is_civilian()) continue;
        lua_pushstring(L, brain->name().c_str());
        lua_gettable(L, markers_idx);
        if (lua_istable(L, -1)) {
            lua_pushstring(L, "position");
            lua_gettable(L, -2);
            if (lua_istable(L, -1)) {
                const int at = lua_gettop(L);
                const sim::Vector3 pos{coordinate(at, 1), coordinate(at, 2), coordinate(at, 3)};
                brain->set_start_position(pos);
                spdlog::debug("  {} starts at ({:.0f}, {:.1f}, {:.0f})", brain->name(),
                              pos.x, pos.y, pos.z);
            }
        }
        lua_settop(L, markers_idx);
    }

    lua_pop(L, 4); // markers, chain, masterchain, Scenario
}

Result<void> SessionManager::create_army_brain(lua_State* L,
                                                sim::SimState& sim,
                                                i32 index,
                                                const std::string& name,
                                                const std::string& nickname) {
    auto* brain = sim.get_army(index);
    if (!brain) {
        return Error("Army index out of range: " + std::to_string(index));
    }

    lua_newtable(L);
    int brain_tbl = lua_gettop(L);

    lua_pushstring(L, "_c_object");
    lua_pushlightuserdata(L, brain);
    lua_rawset(L, brain_tbl);

    // To recognise a handle from an earlier match.
    lua_pushstring(L, "_c_sim_gen");
    lua_pushnumber(L, static_cast<f64>(sim::SimState::sim_generation()));
    lua_rawset(L, brain_tbl);

    // The class that globalInit.lua has made of it.
    lua_getglobal(L, "moho");
    if (lua_istable(L, -1)) {
        lua_pushstring(L, "aibrain_methods");
        lua_rawget(L, -2);
        if (lua_istable(L, -1)) {
            lua_setmetatable(L, brain_tbl);
        } else {
            lua_pop(L, 1);
        }
    }
    lua_pop(L, 1); // pop moho

    lua_pushstring(L, "Name");
    lua_pushstring(L, name.c_str());
    lua_rawset(L, brain_tbl);

    lua_pushstring(L, "Nickname");
    lua_pushstring(L, nickname.c_str());
    lua_rawset(L, brain_tbl);

    // OnBeginSession is not set here, for a field would hide the class's method.

    lua_pushvalue(L, brain_tbl);
    int ref = luaL_ref(L, LUA_REGISTRYINDEX);
    brain->set_lua_table_ref(ref);

    // Every brain has this platoon from the start, and the scripts rely on it.
    {
        auto* pool = brain->create_platoon("");
        // A unique name keeps it from being ended when it is empty.
        pool->set_uniquely_named("ArmyPool");
        lua_newtable(L);
        int ptbl = lua_gettop(L);

        lua_pushstring(L, "_c_object");
        lua_pushlightuserdata(L, pool);
        lua_rawset(L, ptbl);

        lua_pushstring(L, "PlanName");
        lua_pushstring(L, "");
        lua_rawset(L, ptbl);

        // With the scripts' platoon class if it is loaded.
        osc::lua::set_instance_metatable(L, ptbl, "platoon_methods",
                                         "__platoon_class");

        lua_pushvalue(L, ptbl);
        int pool_ref = luaL_ref(L, LUA_REGISTRYINDEX);
        pool->set_lua_table_ref(pool_ref);

        lua_pushstring(L, "OnCreate");
        lua_gettable(L, ptbl);
        if (lua_isfunction(L, -1)) {
            lua_pushvalue(L, ptbl);  // self
            lua_pushstring(L, "");   // plan (empty for ArmyPool)
            if (lua_pcall(L, 2, 0, 0) != 0) {
                spdlog::warn("ArmyPool OnCreate error: {}",
                              lua_tostring(L, -1));
                lua_pop(L, 1);
            }
        } else {
            lua_pop(L, 1);
        }

        lua_pop(L, 1); // pop platoon table
    }

    lua_getglobal(L, "OnCreateArmyBrain");
    if (lua_isfunction(L, -1)) {
        lua_pushnumber(L, index + 1);  // 1-based index for Lua
        lua_pushvalue(L, brain_tbl);    // brain table
        lua_pushstring(L, name.c_str());
        lua_pushstring(L, nickname.c_str());

        int status = lua_pcall(L, 4, 0, 0);
        if (status != 0) {
            const char* err = lua_tostring(L, -1);
            spdlog::warn("  OnCreateArmyBrain({}) error: {}", name,
                          err ? err : "unknown");
            lua_pop(L, 1);
        }
    } else {
        lua_pop(L, 1); // pop non-function
    }

    lua_pop(L, 1); // pop brain table
    return {};
}

Result<void> SessionManager::call_begin_session(lua_State* L) {
    lua_getglobal(L, "BeginSession");
    if (!lua_isfunction(L, -1)) {
        lua_pop(L, 1);
        return Error("BeginSession is not defined");
    }

    int status = lua_pcall(L, 0, 0, 0);
    if (status != 0) {
        std::string err = lua_tostring(L, -1) ? lua_tostring(L, -1)
                                               : "unknown error";
        lua_pop(L, 1);
        return Error("BeginSession() error: " + err);
    }
    return {};
}

} // namespace osc::lua
