/// What the interface asks about the match and the program: time, map, speed and pause, sound,
/// settings, players.
#include "lua/bindings/moho_internal.hpp"
#include "lua/sync_channel.hpp"

#include "ui/console_command.hpp"
#include "ui/ui_control.hpp"
#include "ui/wld_ui_provider.hpp"
#include "renderer/renderer.hpp"
#include "map/terrain.hpp"
#include "sim/sim_state.hpp"
#include "sim/unit.hpp"
#include "sim/entity_registry.hpp"
#include "audio/sound_manager.hpp"
#include "core/app_clock.hpp"
#include "core/preferences.hpp"
#include "core/front_end_data.hpp"
#include "core/game_state.hpp"
#include "lua/moho_bindings.hpp"
#include "lua/lua_state.hpp"
#include "lua/lua_value.hpp"
#include "lua/scenario_loader.hpp"
#include "lua/session_config.hpp"
#include "vfs/virtual_file_system.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace osc::lua {

/// In seconds of the game.
int l_ui_GetGameTimeSeconds(lua_State* L) {
    auto* sim = get_sim(L);
    lua_pushnumber(L, sim ? sim->game_time() : 0.0);
    return 1;
}

/// GameTime(): the time of the simulation, which stands still in a pause. CurrentTime() does
/// not.
int l_ui_GameTime(lua_State* L) {
    auto* sim = get_sim(L);
    lua_pushnumber(L, sim ? sim->game_time() : 0.0);
    return 1;
}

/// FormatTime(seconds): MM:SS, and H:MM:SS from an hour on. Below zero is zero.
int l_ui_FormatTime(lua_State* L) {
    double secs = luaL_optnumber(L, 1, 0.0);
    if (!(secs > 0.0)) secs = 0.0;  // also catches NaN
    const auto total = static_cast<long long>(secs);
    const long long h = total / 3600, m = (total % 3600) / 60, s = total % 60;
    char buf[32];
    if (h > 0) std::snprintf(buf, sizeof(buf), "%lld:%02lld:%02lld", h, m, s);
    else       std::snprintf(buf, sizeof(buf), "%02lld:%02lld", m, s);
    lua_pushstring(L, buf);
    return 1;
}

/// The present tick.
int l_ui_GameTick(lua_State* L) {
    auto* sim = get_sim(L);
    lua_pushnumber(L, sim ? sim->tick_count() : 0);
    return 1;
}

/// As text, MM:SS.
int l_GetGameTime(lua_State* L) {
    auto* sim = get_sim(L);
    f64 t = sim ? sim->game_time() : 0.0;
    int minutes = static_cast<int>(t) / 60;
    int seconds = static_cast<int>(t) % 60;
    char buf[16];
    snprintf(buf, sizeof(buf), "%02d:%02d", minutes, seconds);
    lua_pushstring(L, buf);
    return 1;
}

/// GetSimRate() → number: the game speed the machines really keep, counted like
/// GetGameSpeed's. The client manager's slot +0x38 (exe 0x005451d0): the one asked
/// for, or less if a client cannot keep it. FAF's score panel shows both, and
/// gamemain.lua holds its beat functions back only while this is above 0.
int l_GetSimRate(lua_State* L) {
    const auto* mgr = get_game_state_mgr(L);
    lua_pushnumber(L, mgr ? mgr->kept_speed() : 0);
    return 1;
}

/// CurrentTime(): seconds of real time since the program began. Not since the machine began: a
/// Lua number is a 32-bit float, and large values would lose the tenths that the scripts
/// compare.
int l_CurrentTime(lua_State* L) {
    lua_pushnumber(L, osc::core::app_clock_seconds());
    return 1;
}

/// The same as CurrentTime(), as in retail (exe 0x008491c0, 0x008c3ff0).
int l_GetSystemTimeSeconds(lua_State* L) {
    lua_pushnumber(L, osc::core::app_clock_seconds());
    return 1;
}

// ====================================================================
// SessionGetScenarioInfo (M145c2)
// ====================================================================

void reset_ui_scenario_info(lua_State* L, bool forget_sim) {
    for (const char* key : {"__osc_scenario_info", "__osc_scenario_info_complete",
                            "__osc_scenario_path", "__osc_scenario_size"}) {
        lua_pushstring(L, key);
        lua_pushnil(L);
        lua_rawset(L, LUA_REGISTRYINDEX);
    }
    if (forget_sim) {
        lua_pushstring(L, "osc_sim_state");
        lua_pushnil(L);
        lua_rawset(L, LUA_REGISTRYINDEX);
    }
}

void prepare_ui_scenario_info(lua_State* L, vfs::VirtualFileSystem& vfs,
                              const SessionConfig& config) {
    const std::string& path = config.scenario;
    reset_ui_scenario_info(L, true);
    // One table for the whole match, made before the map is there and filled in later.
    lua_pushstring(L, "__osc_scenario_path");
    lua_pushstring(L, path.c_str());
    lua_rawset(L, LUA_REGISTRYINDEX);
    auto meta = ScenarioLoader::read_scenario_metadata(vfs, path);
    lua_pushstring(L, "__osc_scenario_size");
    if (meta && meta.value().map_width > 0 && meta.value().map_height > 0) {
        lua_newtable(L);
        lua_pushnumber(L, meta.value().map_width);
        lua_rawseti(L, -2, 1);
        lua_pushnumber(L, meta.value().map_height);
        lua_rawseti(L, -2, 2);
    } else {
        spdlog::warn("Launch scenario metadata unavailable: {}",
                     meta ? "no size in scenario file" : meta.error().message);
        lua_pushnil(L);
    }
    lua_rawset(L, LUA_REGISTRYINDEX);
    if (!meta || !meta.value().info.as_table()) return;

    // It is the ScenarioInfo of the scenario's file (exe 0x00891950), and the lobby puts the
    // options of the match into it (CLobby::LaunchGame, 0x007c478b): the name of the map, what
    // it says of itself, and in FAF the ratings of the players. A mission's briefing has more.
    lua_pushstring(L, "__osc_scenario_info");
    push_lua_value(L, meta.value().info);
    const int info = lua_gettop(L);
    if (config.mission && config.mission->as_table())
        for (const auto& [key, value] : *config.mission->as_table()) {
            push_lua_value(L, key);
            push_lua_value(L, value);
            lua_rawset(L, info);
        }
    if (config.options.configured) {
        lua_pushstring(L, "Options");
        lua_newtable(L);
        const int options = lua_gettop(L);
        write_game_options(L, options, config.options);
        if (!config.mission) { // the lobby has it among them
            lua_pushstring(L, "ScenarioFile");
            lua_pushstring(L, path.c_str());
            lua_rawset(L, options);
        }
        lua_rawset(L, info);
    }
    lua_rawset(L, LUA_REGISTRYINDEX);
}

/// What the match is played with, as its sim has it: for one that no lobby has begun, and
/// for what the lobby has not said.
static void add_options_of_sim(lua_State* L, int scenario_info, const sim::SimState& sim) {
    lua_pushstring(L, "Options");
    lua_rawget(L, scenario_info);
    if (!lua_istable(L, -1)) {
        lua_pop(L, 1);
        lua_newtable(L);
        lua_pushstring(L, "Options");
        lua_pushvalue(L, -2);
        lua_rawset(L, scenario_info);
    }
    const int options = lua_gettop(L);
    const auto add = [&](const LuaValue& key, const LuaValue& value) {
        push_lua_value(L, key);
        lua_rawget(L, options);
        const bool there = !lua_isnil(L, -1);
        lua_pop(L, 1);
        if (there) return;
        push_lua_value(L, key);
        push_lua_value(L, value);
        lua_rawset(L, options);
    };
    bool said = false;
    if (lua_State* theirs = sim.lua_state()) {
        lua_pushstring(theirs, "ScenarioInfo");
        lua_rawget(theirs, LUA_GLOBALSINDEX);
        if (lua_istable(theirs, -1)) {
            lua_pushstring(theirs, "Options");
            lua_rawget(theirs, -2);
            const auto played = read_lua_value(theirs, -1);
            said = played && played->as_table();
            if (said)
                for (const auto& [key, value] : *played->as_table()) add(key, value);
            lua_pop(theirs, 1);
        }
        lua_pop(theirs, 1);
    }
    if (!said) add("Share", LuaValue(sim.share_condition()));
    lua_pop(L, 1);
}

/// SessionGetScenarioInfo(): what the scenario file says, with the options of the match. Only
/// fields that we know.
int l_ui_SessionGetScenarioInfo(lua_State* L) {
    auto* sim = get_sim(L);
    auto* terrain = sim ? sim->terrain() : nullptr;

    // While the map is loading its size comes from the scenario file, because FAF asks then
    // already.
    lua_pushstring(L, "__osc_scenario_size");
    lua_rawget(L, LUA_REGISTRYINDEX);
    const bool has_stash = lua_istable(L, -1);
    lua_pop(L, 1);

    if (!sim && !has_stash) { lua_newtable(L); return 1; }

    // The same table every time (exe 0x00885890): FAF writes the playable area into it.
    lua_pushstring(L, "__osc_scenario_info");
    lua_rawget(L, LUA_REGISTRYINDEX);
    if (lua_istable(L, -1)) {
        lua_pushstring(L, "__osc_scenario_info_complete");
        lua_rawget(L, LUA_REGISTRYINDEX);
        const bool complete = lua_toboolean(L, -1);
        lua_pop(L, 1);
        if (complete || !sim) return 1;
    } else {
        lua_pop(L, 1);
        lua_newtable(L);
    }
    const int result_idx = lua_gettop(L);
    auto has_field = [&](const char* key) {
        lua_pushstring(L, key); lua_rawget(L, result_idx);
        const bool present = !lua_isnil(L, -1);
        lua_pop(L, 1);
        return present;
    };
    auto retain = [&](bool complete) {
        lua_pushstring(L, "__osc_scenario_info");
        lua_pushvalue(L, result_idx);
        lua_rawset(L, LUA_REGISTRYINDEX);
        lua_pushstring(L, "__osc_scenario_info_complete");
        lua_pushboolean(L, complete);
        lua_rawset(L, LUA_REGISTRYINDEX);
    };
    auto set_str = [&](const char* k, const char* v) {
        if (has_field(k)) return;
        lua_pushstring(L, k); lua_pushstring(L, v); lua_rawset(L, -3);
    };

    lua_pushstring(L, "__osc_scenario_path");
    lua_rawget(L, LUA_REGISTRYINDEX);
    const char* path = lua_isnil(L, -1) ? "" : lua_tostring(L, -1);
    lua_pop(L, 1);

    set_str("name", path);
    set_str("file", path);
    set_str("map", path);   // 29 reads; the scenario file's own is the .scmap

    // `size` is a table, {width, height}.
    if (terrain) {
        if (!has_field("size")) {
            lua_pushstring(L, "size");
            lua_newtable(L);
            lua_pushnumber(L, terrain->map_width());
            lua_rawseti(L, -2, 1);
            lua_pushnumber(L, terrain->map_height());
            lua_rawseti(L, -2, 2);
            lua_rawset(L, -3);
        }

        // PlayableArea = {x0, z0, x1, z1}, by number and not by name. No shipped script reads
        // it here.
        if (!has_field("PlayableArea")) {
            lua_pushstring(L, "PlayableArea");
            lua_newtable(L);
            lua_pushnumber(L, 0); lua_rawseti(L, -2, 1);
            lua_pushnumber(L, 0); lua_rawseti(L, -2, 2);
            lua_pushnumber(L, terrain->map_width()); lua_rawseti(L, -2, 3);
            lua_pushnumber(L, terrain->map_height()); lua_rawseti(L, -2, 4);
            lua_rawset(L, -3);
        }
    } else if (has_stash) {
        if (!has_field("size")) {
            lua_pushstring(L, "__osc_scenario_size");
            lua_rawget(L, LUA_REGISTRYINDEX);
            lua_pushstring(L, "size");
            lua_pushvalue(L, -2);
            lua_rawset(L, result_idx); // result.size = the stashed {w, h}
            lua_pop(L, 1);
        }
        spdlog::debug("SessionGetScenarioInfo: size answered from "
                      "launch stash (terrain not loaded yet)");
        if (!sim) {
            // Options and armies come with the simulation.
            retain(false);
            return 1;
        }
    }

    // FAF's score panel needs them.
    add_options_of_sim(L, result_idx, *sim);

    if (!has_field("Armies")) {
        lua_pushstring(L, "Armies");
        lua_newtable(L);
        for (size_t i = 0; i < sim->army_count(); ++i) {
            auto* brain = sim->army_at(i);
            if (brain) {
                lua_newtable(L);
                lua_pushstring(L, "name");
                lua_pushstring(L, brain->name().c_str());
                lua_rawset(L, -3);
                lua_rawseti(L, -2, static_cast<int>(i + 1));
            }
        }
        lua_rawset(L, -3);
    }

    retain(true);
    return 1;
}

/// SetGameSpeed(speed): whole steps, 0 is the normal speed (exe 0x00893f35)
int l_SetGameSpeed(lua_State* L) {
    osc::ui::change_game_speed(L, static_cast<int>(luaL_checknumber(L, 1)));
    return 0;
}

/// GetGameSpeed() → number, counted the same way (exe 0x00893e80)
int l_GetGameSpeed(lua_State* L) {
    const auto* mgr = get_game_state_mgr(L);
    lua_pushnumber(L, mgr ? mgr->game_speed() : 0);
    return 1;
}

/// ConExecute(command). Every key binding of the game goes through this; the commands are in
/// ui/console_command.cpp.
int l_ConExecute(lua_State* L) {
    const char* cmd = luaL_checkstring(L, 1);
    osc::ui::console_execute(L, cmd);
    return 0;
}

/// ConExecuteSave(command): the same, and it is remembered. What is typed into the console
/// comes this way.
int l_ConExecuteSave(lua_State* L) {
    const char* cmd = luaL_checkstring(L, 1);

    lua_pushstring(L, "__osc_console_stack");
    lua_rawget(L, LUA_REGISTRYINDEX);
    if (!lua_istable(L, -1)) {
        lua_pop(L, 1);
        lua_newtable(L);
        lua_pushstring(L, "__osc_console_stack");
        lua_pushvalue(L, -2);
        lua_rawset(L, LUA_REGISTRYINDEX);
    }
    const int n = luaL_getn(L, -1);   // Lua 5.0: no lua_objlen
    lua_pushstring(L, cmd);
    lua_rawseti(L, -2, n + 1);
    lua_pop(L, 1);

    return l_ConExecute(L);
}

/// The number of the player here among those who give orders, from 1; 0 for one who gives none.
static int local_source(lua_State* L) {
    const auto* sim = get_sim(L);
    if (!sim) return 1;
    return sim->local_source() == sim::kNoSource ? 0 : static_cast<int>(sim->local_source()) + 1;
}

/// gamemain.lua hears at once of what the player here has asked for (exe 0x0086f210), and of the pause
/// itself with the next beat, see lua/sync_channel.cpp. Not of the SessionResume() with which it is built, or
/// FAF's chat would begin each match with "Resumed the game".
static void tell_user_pause(lua_State* L, bool pause) {
    if (!ui::game_interface_there(L)) return;
    if (!core::push_module_fn(L, core::kGameMainModule, "OnUserPause")) return;
    lua_pushboolean(L, pause);
    if (lua_pcall(L, 1, 0, 0) != 0) {
        spdlog::warn("OnUserPause error: {}", lua_tostring(L, -1) ? lua_tostring(L, -1) : "?");
        lua_pop(L, 1);
    }
}

int l_SessionRequestPause(lua_State* L) {
    if (auto* mgr = get_game_state_mgr(L)) mgr->ask_pause(local_source(L));
    tell_user_pause(L, true);
    return 0;
}

/// Goes on.
int l_SessionResume(lua_State* L) {
    if (auto* mgr = get_game_state_mgr(L)) mgr->set_paused(false);
    tell_user_pause(L, false);
    return 0;
}

/// SessionIsPaused(), from the flag that the two above set.
int l_SessionIsPaused(lua_State* L) {
    auto* mgr = get_game_state_mgr(L);
    lua_pushboolean(L, mgr && mgr->paused());
    return 1;
}

int l_GetArmyScore(lua_State* L) {
    auto* sim = get_sim(L);
    int army_idx = static_cast<int>(luaL_checknumber(L, 1)) - 1;

    lua_newtable(L);
    if (!sim) return 1;

    auto* brain = sim->get_army(army_idx);
    if (!brain) return 1;

    auto set_num = [&](const char* k, f64 v) {
        lua_pushstring(L, k); lua_pushnumber(L, v); lua_rawset(L, -3);
    };

    lua_pushstring(L, "general");
    lua_newtable(L);

    // The statistics have retail's names: Enemies_Killed are the kills, Units_Killed the
    // losses.
    f64 units_built = brain->get_stat("Units_Built", 0.0);
    f64 enemies_killed = brain->get_stat("Enemies_Killed", 0.0);
    f64 mass_total = brain->get_stat("Economy_TotalProduced_Mass", 0.0);
    f64 score = enemies_killed * 3.0 + units_built * 2.0 + mass_total / 100.0;
    set_num("score", score);

    {
        int unit_count = 0;
        auto units = brain->get_units(sim->entity_registry());
        for (auto* e : units) {
            if (e && e->is_unit() && !e->destroyed()) unit_count++;
        }
        set_num("currentunits", unit_count);
    }
    set_num("currentcap", brain->unit_cap());
    set_num("kills", brain->get_stat("Enemies_Killed", 0.0));
    set_num("losses", brain->get_stat("Units_Killed", 0.0));
    set_num("built", brain->get_stat("Units_Built", 0.0));
    set_num("massTotal", brain->get_stat("Economy_TotalProduced_Mass", 0.0));
    set_num("energyTotal", brain->get_stat("Economy_TotalProduced_Energy", 0.0));
    lua_rawset(L, -3);

    lua_pushstring(L, "resources");
    lua_newtable(L);

    auto push_rate_table = [&](const char* name, f64 rate) {
        lua_pushstring(L, name);
        lua_newtable(L);
        lua_pushstring(L, "rate"); lua_pushnumber(L, rate); lua_rawset(L, -3);
        lua_rawset(L, -3);
    };

    auto& econ = brain->economy();
    push_rate_table("massin", econ.mass.income);
    push_rate_table("massout", econ.mass.requested);
    push_rate_table("energyin", econ.energy.income);
    push_rate_table("energyout", econ.energy.requested);

    lua_pushstring(L, "storage");
    lua_newtable(L);
    set_num("maxMass", econ.mass.max_storage);
    set_num("storedMass", econ.mass.stored);
    set_num("maxEnergy", econ.energy.max_storage);
    set_num("storedEnergy", econ.energy.stored);
    lua_rawset(L, -3); // set storage
    lua_rawset(L, -3); // set resources

    // Has it lost?
    lua_pushstring(L, "Defeated");
    lua_pushboolean(L, brain->is_out_of_game() ? 1 : 0);
    lua_rawset(L, -3);

    return 1;
}

/// True when no army is watched in particular.
int l_IsObserver(lua_State* L) {
    lua_pushboolean(L, osc::lua::focus_army(L) < 0 ? 1 : 0);
    return 1;
}

/// For PlaySound and PlayVoice, which have `prepareOnly` in different places.
static int play_sound_impl(lua_State* L, int prepare_arg) {
    auto* mgr = get_sound_mgr(L);
    if (!mgr) { lua_pushnumber(L, 0); return 1; }

    std::string bank, cue, cutoff;
    if (lua_type(L, 1) == LUA_TSTRING) {
        cue = lua_tostring(L, 1);
        bank = "Interface"; // default bank for string-only calls
    } else if (lua_istable(L, 1)) {
        if (!extract_sound_table(L, 1, bank, cue, &cutoff)) {
            lua_pushnumber(L, 0);
            return 1;
        }
    } else {
        lua_pushnumber(L, 0);
        return 1;
    }

    // True: get the sound ready and do not start it. A film starts its sound this way together
    // with its pictures.
    const bool prepare_only = lua_toboolean(L, prepare_arg) != 0;

    // Without a place. Music and ambience go on, clicks do not.
    osc::audio::SoundHandle handle;
    if (bank == "Music" || bank == "AmbientTest") {
        handle = mgr->play_loop(bank, cue, nullptr, prepare_only,
                                cutoff.empty() ? nullptr : cutoff.c_str());
    } else {
        handle = mgr->play(bank, cue, nullptr, prepare_only,
                           cutoff.empty() ? nullptr : cutoff.c_str());
    }
    lua_pushnumber(L, handle);
    return 1;
}

/// PlaySound({Cue, Bank}, prepareOnly) -> handle. Just the name of a cue will do.
int l_PlaySound(lua_State* L) {
    return play_sound_impl(L, 2);
}

/// GetCueBank(params) -> cue, bank (exe 0x004e6b10). The cue comes first.
int l_GetCueBank(lua_State* L) {
    std::string bank, cue;
    if (lua_type(L, 1) == LUA_TSTRING) {
        cue = lua_tostring(L, 1);
        bank = "Interface";
    } else if (!lua_istable(L, 1) || !extract_sound_table(L, 1, bank, cue)) {
        // Two nils and no error.
        lua_pushnil(L);
        lua_pushnil(L);
        return 2;
    }
    lua_pushstring(L, cue.c_str());
    lua_pushstring(L, bank.c_str());
    return 2;
}

/// StartSound(handle): for one that was only prepared (exe 0x008b31b0).
int l_StartSound(lua_State* L) {
    if (auto* mgr = get_sound_mgr(L)) {
        mgr->start(static_cast<osc::audio::SoundHandle>(
            static_cast<osc::u32>(luaL_checknumber(L, 1))));
    }
    return 0;
}

/// SoundIsPrepared(handle): true unless it is still being read, also for a handle that nobody
/// knows.
int l_SoundIsPrepared(lua_State* L) {
    auto* mgr = get_sound_mgr(L);
    const auto handle = static_cast<osc::audio::SoundHandle>(
        static_cast<osc::u32>(lua_tonumber(L, 1)));
    lua_pushboolean(L, (!mgr || mgr->is_prepared(handle)) ? 1 : 0);
    return 1;
}

int l_StopSound(lua_State* L) {
    if (lua_isnil(L, 1)) return 0; // none to be stopped, and no fault (exe 0x008b33df)
    auto* mgr = get_sound_mgr(L);
    if (mgr) {
        auto handle = static_cast<osc::audio::SoundHandle>(
            static_cast<osc::u32>(luaL_checknumber(L, 1)));
        mgr->stop(handle);
    }
    return 0;
}

/// PlayVoice(params, duck, prepareOnly) (exe 0x008b3bb0). `duck`: the noise of the fight steps
/// back meanwhile.
int l_PlayVoice(lua_State* L) {
    const bool duck = lua_toboolean(L, 2) != 0;
    const int results = play_sound_impl(L, 3);
    if (auto* mgr = get_sound_mgr(L); mgr && duck)
        mgr->duck_while(static_cast<osc::audio::SoundHandle>(lua_tonumber(L, -1)));
    return results;
}

/// The volumes as the scripts know them, in the registry, because there may be no sound at all.
/// SetVolume writes both.
static void volume_table(lua_State* L) {
    lua_pushstring(L, "__osc_volumes");
    lua_rawget(L, LUA_REGISTRYINDEX);
    if (lua_istable(L, -1)) return;
    lua_pop(L, 1);
    lua_newtable(L);
    lua_pushstring(L, "__osc_volumes");
    lua_pushvalue(L, -2);
    lua_rawset(L, LUA_REGISTRYINDEX);
}

/// SetVolume(category, gain), 0 to 1.
int l_SetVolume(lua_State* L) {
    const char* category = luaL_checkstring(L, 1);
    double gain = luaL_checknumber(L, 2);
    if (!(gain >= 0.0)) gain = 0.0;   // also catches NaN
    if (gain > 1.0) gain = 1.0;

    volume_table(L);
    lua_pushstring(L, category);
    lua_pushnumber(L, gain);
    lua_rawset(L, -3);
    lua_pop(L, 1);

    if (auto* mgr = get_sound_mgr(L))
        mgr->set_category_volume(category, static_cast<f32>(gain));
    return 0;
}

/// GetVolume(category), 0 to 1.
int l_GetVolume(lua_State* L) {
    const char* category = luaL_checkstring(L, 1);
    volume_table(L);
    lua_pushstring(L, category);
    lua_rawget(L, -2);
    const double gain = lua_isnumber(L, -1) ? lua_tonumber(L, -1) : 1.0;
    lua_pop(L, 2);
    lua_pushnumber(L, gain);
    return 1;
}

/// GetAntiAliasingOptions(): 0 for "Off" and `count << 5` for each number of samples that the
/// graphics chip can do (exe 0x008cf2c0). Without a picture {0} and not an empty list: the
/// presets of the options stop without a last entry.
int l_GetAntiAliasingOptions(lua_State* L) {
    lua_newtable(L);
    lua_pushnumber(L, 0);
    lua_rawseti(L, -2, 1);
    lua_pushstring(L, "osc_sample_counts");
    lua_rawget(L, LUA_REGISTRYINDEX);
    const auto counts = static_cast<u32>(lua_tonumber(L, -1));
    lua_pop(L, 1);
    for (u32 count = 2, at = 2; count <= counts; count *= 2) {
        if (!(counts & count)) continue;
        lua_pushnumber(L, count << 5);
        lua_rawseti(L, -2, static_cast<int>(at++));
    }
    return 1;
}

/// AudioSetLanguage(name): the folder under sounds/voice where spoken lines are looked for.
int l_AudioSetLanguage(lua_State* L) {
    const char* name = lua_tostring(L, 1);
    if (!name || !*name) return 0;
    if (auto* mgr = get_sound_mgr(L)) mgr->set_language(name);
    return 0;
}

/// HasLocalizedVO(language): is there such a folder?
int l_HasLocalizedVO(lua_State* L) {
    const char* lang = lua_tostring(L, 1);
    auto* mgr = get_sound_mgr(L);
    lua_pushboolean(L, (mgr && lang && mgr->has_localized_vo(lang)) ? 1 : 0);
    return 1;
}

/// PauseSound(category, pause): stops a category and lets it go on from the same place.
int l_PauseSound(lua_State* L) {
    const char* category = lua_tostring(L, 1);
    if (!category || !*category) return 0;
    if (auto* mgr = get_sound_mgr(L))
        mgr->set_category_paused(category, lua_toboolean(L, 2) != 0);
    return 0;
}

/// PauseVoice(category, pause): the same for speech.
int l_PauseVoice(lua_State* L) {
    const char* category = lua_tostring(L, 1);
    if (!category || !*category) return 0;
    if (auto* mgr = get_sound_mgr(L))
        mgr->set_category_paused(category, lua_toboolean(L, 2) != 0);
    return 0;
}

/// EnableWorldSounds(), without an argument (exe 0x008b38e0).
int l_EnableWorldSounds(lua_State* L) {
    if (auto* mgr = get_sound_mgr(L)) mgr->set_world_sounds_enabled(true);
    return 0;
}

/// DisableWorldSounds(): so that the fight is not heard behind the score.
int l_DisableWorldSounds(lua_State* L) {
    if (auto* mgr = get_sound_mgr(L)) mgr->set_world_sounds_enabled(false);
    return 0;
}

int l_GetFrontEndData(lua_State* L) {
    const char* key = luaL_checkstring(L, 1);
    auto* fed = get_front_end_data(L);
    if (fed) {
        fed->get(L, key);
    } else {
        lua_pushnil(L);
    }
    return 1;
}

int l_SetFrontEndData(lua_State* L) {
    const char* key = luaL_checkstring(L, 1);
    auto* fed = get_front_end_data(L);
    if (fed) fed->set(L, key, 2);
    return 0;
}

int l_HasCommandLineArg(lua_State* L) {
    const char* arg = luaL_checkstring(L, 1);
    lua_pushstring(L, "__osc_cmdline_args");
    lua_rawget(L, LUA_REGISTRYINDEX);
    auto* args = static_cast<std::set<std::string>*>(lua_touserdata(L, -1));
    lua_pop(L, 1);
    lua_pushboolean(L, args && args->count(arg) > 0 ? 1 : 0);
    return 1;
}

int l_GetFromCurrentProfile(lua_State* L) {
    int nargs = lua_gettop(L);
    const char* key = luaL_checkstring(L, 1);
    std::string full_key = std::string("profile.") + key;

    lua_pushstring(L, "GetPreference");
    lua_rawget(L, LUA_GLOBALSINDEX);
    if (lua_isfunction(L, -1)) {
        lua_pushstring(L, full_key.c_str());
        if (nargs >= 2) {
            lua_pushvalue(L, 2);
        } else {
            lua_pushnil(L);
        }
        if (lua_pcall(L, 2, 1, 0) == 0) return 1;
        lua_pop(L, 1);
    } else {
        lua_pop(L, 1);
    }
    lua_pushnil(L);
    return 1;
}

int l_SetToCurrentProfile(lua_State* L) {
    const char* key = luaL_checkstring(L, 1);
    std::string full_key = std::string("profile.") + key;

    lua_pushstring(L, "SetPreference");
    lua_rawget(L, LUA_GLOBALSINDEX);
    if (lua_isfunction(L, -1)) {
        lua_pushstring(L, full_key.c_str());
        lua_pushvalue(L, 2);
        if (lua_pcall(L, 2, 0, 0) != 0) {
            lua_pop(L, 1);
        }
    } else {
        lua_pop(L, 1);
    }
    return 0;
}

/// The scenario that can be started again, or nothing. Only a match for one player that was started
/// here can: a lobby's (exe 0x007c4f31) and a replay's (0x0087c7ba) never get what this needs.
static std::string scenario_to_restart(lua_State* L) {
    if (const auto* sim = get_sim(L); sim && (sim->replay() || sim->multiplayer())) return {};
    lua_pushstring(L, "__osc_scenario_path");
    lua_rawget(L, LUA_REGISTRYINDEX);
    std::string scenario = lua_isstring(L, -1) ? lua_tostring(L, -1) : "";
    lua_pop(L, 1);
    return scenario;
}

/// SessionCanRestart(): would RestartSession do something (exe 0x0089dfd5, 0x00844fa9)?
int l_SessionCanRestart(lua_State* L) {
    if (!get_sim(L)) return luaL_error(L, "SessionCanRestart: there is no match");
    lua_pushboolean(L, !scenario_to_restart(L).empty());
    return 1;
}

/// RestartSession(): starts the present scenario again, by the way of an ordinary start.
int l_RestartSession(lua_State* L) {
    const std::string scenario = scenario_to_restart(L);
    if (scenario.empty()) {
        spdlog::warn("RestartSession: no active scenario to restart");
        return 0;
    }

    lua_pushstring(L, "__osc_launch_scenario");
    lua_pushstring(L, scenario.c_str());
    lua_rawset(L, LUA_REGISTRYINDEX);
    lua_pushstring(L, "__osc_launch_requested");
    lua_pushboolean(L, 1);
    lua_rawset(L, LUA_REGISTRYINDEX);
    spdlog::info("RestartSession: restarting {}", scenario);
    return 0;
}

/// ExitGame(): back to the menu (exe 0x00844e00). It only says so, because the button that
/// asked is about to be destroyed; the frame loop does it (app/session_runtime.hpp).
int l_ExitGame(lua_State* L) {
    if (!get_sim(L)) return 0;
    lua_pushstring(L, "__osc_exit_game_requested");
    lua_pushboolean(L, 1);
    lua_rawset(L, LUA_REGISTRYINDEX);
    return 0;
}

int l_ExitApplication(lua_State* L) {
    lua_pushstring(L, "__osc_exit_requested");
    lua_pushboolean(L, 1);
    lua_rawset(L, LUA_REGISTRYINDEX);
    return 0;
}

/// An army by its number, from 1, or by its name, and an error for any other (exe 0x008bf6d0).
/// So for one, that the focus army is -1, with which FAF's scripts reckon.
static i32 army_argument(lua_State* L, int arg, const sim::SimState& sim) {
    const auto count = static_cast<i32>(sim.army_count());
    if (lua_type(L, arg) == LUA_TSTRING) {
        const std::string_view wanted = lua_tostring(L, arg);
        const auto same = [](unsigned char a, unsigned char b) { return std::tolower(a) == std::tolower(b); };
        for (i32 i = 0; i < count; ++i)
            if (const auto* brain = sim.army_at(static_cast<size_t>(i));
                brain && std::ranges::equal(brain->name(), wanted, same))
                return i;
        return luaL_error(L, "there is no army '%s'", lua_tostring(L, arg));
    }
    const auto army = static_cast<i32>(luaL_checknumber(L, arg));
    if (army < 1 || army > count) return luaL_error(L, "there is no army %d", army);
    return army - 1;
}

/// IsAlly, IsEnemy, IsNeutral(army1, army2) (exe 0x008c42c0, 0x008c4400, 0x008c4540): the
/// interface has the three as the sim has.
static int push_relation(lua_State* L, bool (sim::SimState::*relation)(i32, i32) const) {
    const auto* sim = get_sim(L);
    lua_pushboolean(L, sim && (sim->*relation)(army_argument(L, 1, *sim), army_argument(L, 2, *sim)));
    return 1;
}
int l_ui_IsAlly(lua_State* L) { return push_relation(L, &sim::SimState::is_ally); }
int l_ui_IsEnemy(lua_State* L) { return push_relation(L, &sim::SimState::is_enemy); }
int l_ui_IsNeutral(lua_State* L) { return push_relation(L, &sim::SimState::is_neutral); }

/// GetArmiesTable() -> {armiesTable, focusArmy, numArmies}. An army has ten fields, no more
/// (exe 0x008496e4).
int l_GetArmiesTable(lua_State* L) {
    lua_pushstring(L, "osc_sim_state");
    lua_rawget(L, LUA_REGISTRYINDEX);
    auto* sim = static_cast<sim::SimState*>(lua_touserdata(L, -1));
    lua_pop(L, 1);

    lua_newtable(L); // result table

    lua_pushstring(L, "armiesTable");
    lua_newtable(L); // armiesTable array

    if (sim) {
        for (size_t i = 0; i < sim->army_count(); ++i) {
            auto* brain = sim->army_at(i);
            if (!brain) continue;

            lua_newtable(L); // per-army entry

            lua_pushstring(L, "name");
            lua_pushstring(L, brain->name().c_str());
            lua_rawset(L, -3);

            lua_pushstring(L, "nickname");
            lua_pushstring(L, brain->nickname().c_str());
            lua_rawset(L, -3);

            lua_pushstring(L, "human");
            lua_pushboolean(L, brain->is_human() ? 1 : 0);
            lua_rawset(L, -3);

            lua_pushstring(L, "civilian");
            lua_pushboolean(L, brain->is_civilian() ? 1 : 0);
            lua_rawset(L, -3);

            lua_pushstring(L, "outOfGame");
            lua_pushboolean(L, brain->is_out_of_game() ? 1 : 0);
            lua_rawset(L, -3);

            lua_pushstring(L, "faction");
            // From 0 here, though from 1 in the simulation, as in retail.
            lua_pushnumber(L, brain->faction() - 1);
            lua_rawset(L, -3);

            const auto color = [&](const char* field, const sim::ArmyColor& c) {
                char text[16]; // "%08x", exe 0x004b9980
                std::snprintf(text, sizeof(text), "ff%02x%02x%02x", c[0], c[1], c[2]);
                lua_pushstring(L, field);
                lua_pushstring(L, text);
                lua_rawset(L, -3);
            };
            color("color", brain->color());
            color("iconColor", brain->icon_color());

            lua_pushstring(L, "showScore");
            lua_pushboolean(L, brain->shows_score() ? 1 : 0);
            lua_rawset(L, -3);

            // Who may give this army orders, if only an empty table: the scripts go through it.
            lua_pushstring(L, "authorizedCommandSources");
            lua_newtable(L);
            for (u32 source = 0, n = 0; source < 32; ++source) {
                if (!brain->obeys(source)) continue;
                lua_pushnumber(L, source + 1);
                lua_rawseti(L, -2, static_cast<int>(++n));
            }
            lua_rawset(L, -3);

            lua_rawseti(L, -2, static_cast<int>(i + 1));
        }
    }

    lua_rawset(L, -3); // result.armiesTable = array

    lua_pushstring(L, "focusArmy");
    const int focus = osc::lua::focus_army(L);
    lua_pushnumber(L, focus + 1); // 1-based for Lua
    lua_rawset(L, -3);

    lua_pushstring(L, "numArmies");
    lua_pushnumber(L, sim ? static_cast<int>(sim->army_count()) : 0);
    lua_rawset(L, -3);

    return 1;
}

std::string local_client_name(lua_State* L) {
    auto* sim = get_sim(L);
    if (!sim) return "Player";
    if (sim->replay()) return game_text(L, "Engine0031", "Local"); // exe 0x0087c855

    const int focus = osc::lua::focus_army(L);

    if (focus >= 0) {
        auto* brain = sim->get_army(focus);
        if (brain && !brain->nickname().empty()) return brain->nickname();
    }
    for (size_t i = 0; i < sim->army_count(); ++i) {
        auto* brain = sim->army_at(i);
        if (brain && brain->is_human() && !brain->nickname().empty())
            return brain->nickname();
    }
    return "Player";
}

/// GetSessionClients(): the players at their machines: {authorizedCommandSources, connected,
/// ejectedBy, local, name, ping, quiet, uid}.
int l_GetSessionClients(lua_State* L) {
    const std::string name = local_client_name(L);

    lua_newtable(L);
    lua_newtable(L); // client 1

    lua_pushstring(L, "authorizedCommandSources");
    lua_newtable(L);
    if (const int source = local_source(L)) {
        lua_pushnumber(L, source);
        lua_rawseti(L, -2, 1);
    }
    lua_rawset(L, -3);

    lua_pushstring(L, "connected"); lua_pushboolean(L, 1); lua_rawset(L, -3);

    // Empty and not missing: the scripts go through it.
    lua_pushstring(L, "ejectedBy"); lua_newtable(L); lua_rawset(L, -3);

    lua_pushstring(L, "local"); lua_pushboolean(L, 1); lua_rawset(L, -3);
    lua_pushstring(L, "name"); lua_pushstring(L, name.c_str()); lua_rawset(L, -3);

    // One's own machine has no delay.
    lua_pushstring(L, "ping"); lua_pushnumber(L, 0); lua_rawset(L, -3);
    lua_pushstring(L, "quiet"); lua_pushnumber(L, 0); lua_rawset(L, -3);
    lua_pushstring(L, "uid"); lua_pushnumber(L, 0); lua_rawset(L, -3);

    lua_rawseti(L, -2, 1);
    return 1;
}

/// SessionGetLocalCommandSource(): the number of the local player among those who give orders,
/// by which the scripts tell whether a pause is their own.
int l_SessionGetLocalCommandSource(lua_State* L) {
    lua_pushnumber(L, local_source(L));
    return 1;
}

/// SessionGetCommandSourceNames() -> {[source] = name}. Must agree with GetSessionClients.
int l_SessionGetCommandSourceNames(lua_State* L) {
    const std::string name = local_client_name(L);
    lua_newtable(L);
    if (const int source = local_source(L)) {
        lua_pushstring(L, name.c_str());
        lua_rawseti(L, -2, source);
    }
    return 1;
}

bool global_is_defined(lua_State* L, const char* name) {
    lua_pushstring(L, name);
    lua_rawget(L, LUA_GLOBALSINDEX);
    const bool defined = !lua_isnil(L, -1);
    lua_pop(L, 1);
    return defined;
}

// SessionIsMultiplayer(): a network match is attached.
int l_ui_SessionIsMultiplayer(lua_State* L) {
    auto* sim = get_sim(L);
    lua_pushboolean(L, sim && sim->multiplayer() ? 1 : 0);
    return 1;
}

// SessionIsReplay()
int l_ui_SessionIsReplay(lua_State* L) {
    const auto* sim = get_sim(L);
    lua_pushboolean(L, sim && sim->replay());
    return 1;
}

// SessionEndGame(): the player leaves the match, and it stands still from then on, but its scripts see
// that it is over (exe 0x0089e2d8, 0x007524c0): FAF's score screen waits for what they say then.
int l_ui_SessionEndGame(lua_State* L) {
    if (auto* mgr = get_game_state_mgr(L)) mgr->ask_to_end();
    return 0;
}

// GetOptions(key): from the options of the present profile, or nil.
int l_ui_GetOptions(lua_State* L) {
    const char* key = luaL_checkstring(L, 1);
    lua_pushstring(L, "GetPreference");
    lua_rawget(L, LUA_GLOBALSINDEX);
    if (!lua_isfunction(L, -1)) {
        lua_pop(L, 1);
        lua_pushnil(L);
        return 1;
    }
    lua_pushstring(L, "profile.current");
    if (lua_pcall(L, 1, 1, 0) != 0) {
        lua_pop(L, 1);
        lua_pushnil(L);
        return 1;
    }
    const char* current = lua_tostring(L, -1);
    if (!current) {
        lua_pop(L, 1);
        lua_pushnil(L);
        return 1;
    }
    std::string full_key = std::string("profile.profiles.") + current +
                           ".options." + key;
    lua_pop(L, 1); // current value
    lua_pushstring(L, "GetPreference");
    lua_rawget(L, LUA_GLOBALSINDEX);
    lua_pushstring(L, full_key.c_str());
    lua_pushnil(L); // no caller default
    if (lua_pcall(L, 2, 1, 0) != 0) {
        lua_pop(L, 1);
        lua_pushnil(L);
        return 1;
    }
    return 1;
}

// PrefetchSession(map, mods, hipri): would load the map ahead of time. Does nothing: it is
// loaded when the match starts.
int l_ui_PrefetchSession(lua_State* L) {
    return 0;
}

// GpgNetSend(cmd, args...) — tells the FAF client, which starts the game with /gpgnet,
// what happens in the lobby and the match. Without a client the original sends nothing
// and says nothing (FAF EXE 0x7ba22d), and no client starts us. What it does not take,
// anything but numbers, strings and booleans, raises there, and passes here.
int l_ui_GpgNetSend(lua_State*) {
    return 0;
}

} // namespace osc::lua
