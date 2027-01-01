#include "app/match_start.hpp"

#include "app/replay.hpp"
#include "app/session_runtime.hpp"
#include "audio/sound_manager.hpp"
#include "boot_context.hpp"
#include "core/app_clock.hpp"
#include "core/front_end_data.hpp"
#include "core/game_profile.hpp"
#include "lua/deprecated_bindings.hpp" // set_vm_name
#include "lua/lan_lobby.hpp"
#include "lua/loader_trace.hpp"        // set_vm_instance
#include "lua/moho_bindings.hpp"
#include "lua/mp_net_state.hpp"
#include "lua/sim_bindings.hpp"
#include "lua/sim_loader.hpp"
#include "lua/sync_channel.hpp"
#include "ui/input_handler.hpp"
#include "renderer/renderer.hpp"
#include "sim/anim_cache.hpp"
#include "sim/bone_cache.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <optional>
#include <random>
#include <utility>

extern "C" {
#include <lua.h>
}

namespace osc {
namespace {

void set_pointer(lua_State* L, const char* key, void* value) {
    lua_pushstring(L, key);
    lua_pushlightuserdata(L, value);
    lua_rawset(L, LUA_REGISTRYINDEX);
}

template <typename T> T* get_pointer(lua_State* L, const char* key) {
    lua_pushstring(L, key);
    lua_rawget(L, LUA_REGISTRYINDEX);
    auto* value = static_cast<T*>(lua_touserdata(L, -1));
    lua_pop(L, 1);
    return value;
}

void progress(const MatchView& view) {
    if (view.progress) view.progress();
}

/// Two players and nothing else, the same on both sides of a LAN; whose army is
/// whose, launch_match decides by who hosts. The path came over the network, so it
/// goes in as a value and never as text of a script.
void ask_for_lan_match(lua_State* L, const std::string& scenario) {
    const int top = lua_gettop(L);
    lua_pushstring(L, "LaunchSinglePlayerSession");
    lua_rawget(L, LUA_GLOBALSINDEX);
    lua_newtable(L);
    const int config = lua_gettop(L);
    const auto set_scenario = [&](int table) {
        lua_pushstring(L, "ScenarioFile");
        lua_pushstring(L, scenario.c_str());
        lua_rawset(L, table);
    };
    set_scenario(config);
    lua_pushstring(L, "GameOptions");
    lua_newtable(L);
    set_scenario(lua_gettop(L));
    lua_rawset(L, config);
    lua_pushstring(L, "PlayerOptions");
    lua_newtable(L);
    const int players = lua_gettop(L);
    for (int slot = 1; slot <= 2; ++slot) {
        lua_newtable(L);
        const int player = lua_gettop(L);
        lua_pushstring(L, "Human");
        lua_pushboolean(L, 1);
        lua_rawset(L, player);
        lua_pushstring(L, "PlayerName");
        lua_pushstring(L, slot == 1 ? "Host" : "Client");
        lua_rawset(L, player);
        for (const char* key : {"Faction", "Team", "StartSpot"}) {
            lua_pushstring(L, key);
            lua_pushnumber(L, slot);
            lua_rawset(L, player);
        }
        lua_rawseti(L, players, slot);
    }
    lua_rawset(L, config);
    if (lua_pcall(L, 1, 0, 0) != 0)
        spdlog::warn("[lan] LaunchSinglePlayerSession error: {}",
                     lua_isstring(L, -1) ? lua_tostring(L, -1) : "(unknown)");
    lua_settop(L, top);
}

/// What a script has asked for, what this match's --map was started with, or, for a
/// test that has neither, a player against an AI. All on this map.
lua::SessionConfig config_of_launch(const BootContext& ctx, const std::string& scenario) {
    lua_State* L = ctx.ui_lua_state.raw();
    lua::SessionConfig config;
    bool asked = false;
    if (auto* data = get_pointer<FrontEndData>(L, "__osc_front_end_data")) {
        data->get(L, "sessionConfig");
        asked = lua_istable(L, -1);
        config = lua::read_session_config(L, -1);
        lua_pop(L, 1);
    }
    if (!asked && ctx.command_line_match) config = *ctx.command_line_match;
    else if (config.slots.empty()) config.ai_armies = {1}; // of a table without players, too
    config.scenario = scenario;
    return config;
}

/// Whose eyes this machine sees the match with.
int local_army(const lua::SessionConfig& config) {
    const auto& lan = lua::mp_net_state();
    return lua::army_of_player(config, lan.transport_ready ? static_cast<int>(lan.local_source) : 0);
}

/// The mods the player has switched on in the game's own mod manager and that are
/// there, by name, "a, b"; "" for none.
std::string mods_switched_on(lua::LuaState& ui) {
    lua_State* L = ui.raw();
    const int top = lua_gettop(L);
    const auto asked = ui.do_string(R"(
        local Mods = import('/lua/mods.lua')
        local names, all = {}, Mods.AllMods()
        for uid, on in Mods.GetSelectedMods() do
            if on and all[uid] then table.insert(names, LOC(all[uid].name)) end
        end
        table.sort(names)
        return table.concat(names, ', ')
    )");
    if (!asked) spdlog::warn("The mods cannot be listed: {}", asked.error().message);
    const std::string names =
        asked && lua_isstring(L, -1) ? lua_tostring(L, -1) : "";
    lua_settop(L, top);
    return names;
}

/// A mod is chosen in the lobby and nothing comes of it: say so, once for each choice, in the
/// game's own dialog.
void tell_about_mods(lua::LuaState& ui) {
    const std::string names = mods_switched_on(ui);
    static std::string told;
    if (names.empty() || names == told) return;
    told = names;
    spdlog::warn("Mods are not supported yet; the match is played without {}", names);
    lua::show_notice(ui.raw(), "This version of OpenSupcom does not support mods yet. "
                               "You play this match without: " + names);
}

/// The scripts have asked for the tutorial, or for other players, and most have left their
/// menu for it. Back there, with the reason. False when they have not.
bool refuse_unsupported(const BootContext& ctx, const MatchView& view) {
    lua_State* L = ctx.ui_lua_state.raw();
    lua_pushstring(L, "__osc_unsupported");
    lua_rawget(L, LUA_REGISTRYINDEX);
    const std::string what = lua_isstring(L, -1) ? lua_tostring(L, -1) : "";
    lua_pop(L, 1);
    if (what.empty()) return false;
    lua_pushstring(L, "__osc_unsupported");
    lua_pushnil(L);
    lua_rawset(L, LUA_REGISTRYINDEX);
    const bool multiplayer = what == "multiplayer";
    if (multiplayer && ctx.lan) return false;
    // Fresh modules, as after a match: the menu and what it opened hold on to controls
    // that go now.
    begin_user_session(L);
    end_session(ctx, view.renderer, view.input);
    lua::show_notice(L, std::string(multiplayer ? "OpenSupcom has no multiplayer yet."
                                                : "OpenSupcom does not have the tutorial yet.") +
                            " Choose Skirmish to play against the computer.");
    return true;
}

/// Whether there is something of `control` on the screen. A group itself is not: the
/// scripts keep one that is empty (effecthelpers.lua).
bool shows_something(const ui::UIControl& control) {
    if (control.destroyed() || control.hidden()) return false;
    if (control.control_type() != ui::UIControl::ControlType::Generic ||
        !control.texture_path().empty() || !control.text_content().empty() ||
        !control.movie_filename().empty() || control.has_solid_color() ||
        control.has_border_solid_color())
        return true;
    const auto& parts = control.children();
    return std::any_of(parts.begin(), parts.end(),
                       [](const auto* part) { return part && shows_something(*part); });
}

/// Whether the menus have nothing on the screen at all.
bool screen_is_empty(const BootContext& ctx) {
    if (ctx.game_state_mgr.current() != GameState::FRONT_END) return false;
    lua_State* L = ctx.ui_lua_state.raw();
    lua_pushstring(L, "__osc_root_frame");
    lua_rawget(L, LUA_REGISTRYINDEX);
    const ui::UIControl* root = nullptr;
    if (lua_istable(L, -1)) {
        lua_pushstring(L, "_c_object");
        lua_rawget(L, -2);
        root = static_cast<const ui::UIControl*>(lua_touserdata(L, -1));
        lua_pop(L, 1);
    }
    lua_pop(L, 1);
    if (!root) return false;
    for (const auto* child : root->children())
        if (child && shows_something(*child)) return false;
    return true;
}

// -- The game's own missions with FAF's files --
// They do not start: FAF has switched the button Launch in their briefing off, and at a profile's
// first click on Campaign its script dies on the way there (operationbriefing.lua). Nothing says so.
constexpr const char* kMissionsOfFaf = "FAF's files have these missions switched off. To play them, press Change... in "
                                       "the OpenSupcom box of the main menu, and choose Forged Alliance only.";

/// Whether a script has opened such a briefing since the menus were built. FAF's lobby has one for
/// FAF's own missions, but not the list to choose from.
bool opened_a_briefing_of_faf(const BootContext& ctx) {
    if (game_profile() != GameProfile::FafExe || ctx.game_state_mgr.current() != GameState::FRONT_END) return false;
    lua_State* L = ctx.ui_lua_state.raw();
    const int top = lua_gettop(L);
    lua_pushstring(L, "__modules");
    lua_rawget(L, LUA_GLOBALSINDEX);
    bool opened = lua_istable(L, -1);
    for (const char* module : {"/lua/ui/campaign/selectcampaign.lua", "/lua/ui/campaign/operationbriefing.lua"}) {
        if (!opened) break;
        lua_pushstring(L, module);
        lua_rawget(L, top + 1);
        opened = lua_istable(L, -1);
    }
    lua_settop(L, top);
    return opened;
}

/// Tells the player at the briefing. True as long as the screen has been empty since one was
/// opened: then leave_empty_screen has to tell it.
bool missions_of_faf_died(const BootContext& ctx) {
    static bool opened = false, died = false, told = false;
    const bool before = std::exchange(opened, opened_a_briefing_of_faf(ctx));
    if (!opened) return died = told = false;
    died = (died || !before) && screen_is_empty(ctx);
    lua_State* L = ctx.ui_lua_state.raw();
    const int top = lua_gettop(L);
    const auto label = ctx.ui_lua_state.do_string("return LOC('<LOC opbrief_0003>Launch')");
    const std::string launch = label && lua_isstring(L, -1) ? lua_tostring(L, -1) : "";
    lua_settop(L, top);
    const auto& all = ctx.ui_registry.all();
    const bool briefing = std::any_of(all.begin(), all.end(), [&](const auto& c) {
        return c && !c->destroyed() && !c->hidden() && !launch.empty() && c->text_content() == launch;
    });
    if (briefing && !told) lua::show_notice(L, kMissionsOfFaf);
    told = briefing;
    return died;
}

/// A script has taken its screen away and died before it put up the next, as FAF's do at a
/// profile's first click on Campaign: black, and nothing to click. After three seconds of it,
/// the main menu.
bool leave_empty_screen(const BootContext& ctx, const MatchView& view) {
    static std::optional<double> since;
    static bool tried = false; // once: a menu that cannot be built is not built for ever
    const bool missions = missions_of_faf_died(ctx);
    if (!screen_is_empty(ctx)) {
        since.reset();
        tried = false;
        return false;
    }
    const double now = core::app_clock_seconds();
    if (!since) since = now;
    if (tried || now - *since < 3) return false;
    tried = true;
    spdlog::error("The menus have had nothing on the screen for three seconds. Back to the first one.");
    begin_user_session(ctx.ui_lua_state.raw());
    end_session(ctx, view.renderer, view.input);
    lua::show_notice(ctx.ui_lua_state.raw(),
                     missions ? kMissionsOfFaf
                              : "The game's scripts ended in an error and left the screen empty. This is the "
                                "main menu again; what went wrong is in the log.");
    return true;
}

} // namespace

Result<void> start_sim(const BootContext& ctx, const lua::SessionConfig& config,
                       const MatchView& view, const Replay* replay) {
    const std::string& scenario = config.scenario;
    if (replay)
        if (const auto missing = what_is_missing(ctx, replay->head); !missing.empty())
            return Error("the recording cannot be played: " + missing);
    auto& state = *ctx.sim_lua_state;
    auto& sim = ctx.sim_state;
    lua_State* L = state.raw();
    sim = std::make_unique<sim::SimState>(L, &ctx.store);
    const auto& lan = lua::mp_net_state();
    if (replay) {
        sim->set_replay(true);
        sim->set_seed(replay->head.seed);
        sim->set_ticks_between_collections(replay->head.ticks_between_collections);
        sim->set_local_source(sim::kNoSource);
        sim->set_focus_army(-1); // who watches begins with all of them (exe 0x0087c79a, 0x00899264)
    } else {
        if (ctx.seed) sim->set_seed(*ctx.seed);
        if (lan.transport_ready) sim->set_local_source(lan.local_source);
    }
    lua::seed_session(*sim); // simInit.lua may draw already
    sim->set_fog_presentation_enabled(ctx.fog_on);

    // The process's one mixer belongs to the user state; this one only says what is to be heard.
    auto* sound = get_pointer<audio::SoundManager>(ctx.ui_lua_state.raw(), "osc_sound_manager");
    sim->set_listener(sound && !sound->is_headless());
    sim->set_bone_cache(std::make_unique<sim::BoneCache>(&ctx.vfs, &ctx.store));
    sim->set_anim_cache(std::make_unique<sim::AnimCache>(&ctx.vfs));
    set_pointer(L, "__osc_game_state_mgr", &ctx.game_state_mgr);
    if (view.input) set_pointer(L, "__osc_input_handler", view.input);
    progress(view);

    lua::ScenarioLoader loader;
    auto meta = loader.load_scenario(state, ctx.vfs, scenario, *sim);
    if (!meta) return Error("the map " + scenario + " does not load: " + meta.error().message);
    ctx.scenario_meta = meta.value();
    // Retail's lobby gets LaunchFailed("StartSpots") for it (exe 0x007c4e47).
    const size_t places = ctx.scenario_meta.armies.size();
    for (const auto& army : config.slots)
        if (config.slots.size() > places || (army.slot > 0 && static_cast<size_t>(army.slot) > places))
            return Error("the map " + scenario + " has only " + std::to_string(places) + " places");
    // The session's armies and no more: simInit.lua asks how many there are, and
    // for a brain for each. start_session adds the map's civilians.
    auto session = lua::make_session(config);
    const u32 players = replay ? replay->head.players
                        : lan.transport_ready ? static_cast<u32>(lan.all_sources.size()) : 1;
    session.set_players(players);
    for (const auto& army : session.resolve_session_armies(ctx.scenario_meta))
        if (!army.civilian) sim->add_army(army.name, army.nickname);
    if (sim->army_count() == 0) sim->add_army("ARMY_1", "Player");

    if (auto booted = lua::SimLoader().boot_sim(state, ctx.vfs, *sim); !booted)
        return Error("the sim does not boot: " + booted.error().message);
    progress(view);
    if (auto begun = session.start_session(state, ctx.vfs, *sim, ctx.scenario_meta);
        !begun)
        return Error("the session does not start: " + begun.error().message);
    sim->collect_garbage(); // what loading has left, while there is no picture yet
    // HostGame or JoinGame made the transport in the lobby. Without one, nothing.
    lua::mp_attach_session(*sim);
    if (!replay) record_match(ctx, config, players);
    if (view.sim_ready) view.sim_ready(state);
    progress(view);
    return {};
}

void show_match(const BootContext& ctx, const lua::SessionConfig& config,
                const MatchView& view) {
    lua_State* L = ctx.ui_lua_state.raw();
    set_pointer(L, "osc_sim_state", ctx.sim_state.get());
    lua_pushstring(L, "__osc_scenario_path");
    lua_pushstring(L, config.scenario.c_str());
    lua_rawset(L, LUA_REGISTRYINDEX);
    lua_pushstring(L, "__osc_hover_entity_id");
    lua_pushnumber(L, 0);
    lua_rawset(L, LUA_REGISTRYINDEX);

    // The player is not always ARMY_1: what can be picked, whose fog is drawn and
    // whose interface it is go by the same army.
    const bool replay = ctx.sim_state->replay();
    const int army = replay ? lua::focus_army(L) : local_army(config);
    lua::set_focus_army(L, army);
    if (view.input) view.input->set_player_army(army);
    if (view.renderer) {
        view.renderer->set_player_army(army);
        view.renderer->build_scene(std::make_unique<picture::PictureSource>(*ctx.sim_state), &ctx.vfs, L, &ctx.ui_store);
    }
    spdlog::info("Focus army: {} (0-based)", army);

    ctx.game_state_mgr.set_game_over(false);
    ctx.game_state_mgr.set_paused(false);
    // With the user state: SetupUI, which chooses the skin. Once is enough.
    if (ctx.game_state_mgr.current() != GameState::LOADING)
        ctx.game_state_mgr.transition_to(GameState::LOADING, L);
    ctx.game_state_mgr.transition_to(GameState::GAME, nullptr);
    ctx.game_state_mgr.transition_to(GameState::GAME, L); // tells the user state, no more
    // A replay goes as fast as whoever watches likes, whatever its players had agreed on.
    for (const auto& [key, option] : config.options.values)
        if (key == "GameSpeed" && !replay) ctx.game_state_mgr.set_speed_option(option.string_value);
    // The lobby's number of pauses counts between several players only (exe 0x007c4f83).
    int timeouts = -1;
    if (ctx.sim_state->multiplayer())
        for (const auto& [key, option] : config.options.values)
            if (key == "Timeouts")
                timeouts = option.string_value.empty() ? static_cast<int>(option.number_value)
                                                       : std::atoi(option.string_value.c_str());
    ctx.game_state_mgr.set_timeouts(timeouts);

    // uiutil.lua sets the world's border when the skin is chosen, but only if a
    // session is active, and it was not. Retail's launch broadcast asks again.
    if (auto r = ctx.ui_lua_state.do_string(
            "import('/lua/ui/uiutil.lua').UpdateWorldBorderState()");
        !r)
        spdlog::warn("World-border state update failed: {}", r.error().message);

    // Whoever has shown a loading screen has the provider already; a second one
    // would leave the first one's film running over the game.
    lua_pushstring(L, "__osc_wld_ui_provider_table");
    lua_rawget(L, LUA_REGISTRYINDEX);
    const bool provider = lua_istable(L, -1);
    lua_pop(L, 1);
    if (!provider) core::call_start_game_ui(L);
    spdlog::info("=== The match has started ===");
}

Result<void> launch_match(const BootContext& ctx, const std::string& scenario,
                          const MatchView& view) {
    return launch_match(ctx, config_of_launch(ctx, scenario), view);
}

Result<void> launch_match(const BootContext& ctx, const lua::SessionConfig& config,
                          const MatchView& view, const Replay* replay) {
    lua_State* ui = ctx.ui_lua_state.raw();
    // Who hosted a LAN game and then plays another waits for nobody.
    if (const auto* lan = lua::mp_lobby(); lan && !lan->launch_ready()) lua::mp_teardown();
    spdlog::info("Launch: {}, {} slots, {} AI armies ({})", config.scenario, config.slots.size(),
                 config.ai_armies.size(), config.ai_personality);
    release_match(ctx.sim_lua_state, ctx.sim_state, ctx.store, ui, view.renderer, view.input);
    begin_user_session(ui);
    progress(view);

    // A new state each time. The init file is not run again: what it mounts, the
    // process has.
    static int states = 1; // the start made sim#1
    ctx.sim_lua_state = std::make_unique<lua::LuaState>();
    auto& state = *ctx.sim_lua_state;
    lua::set_vm_name(state.raw(), "sim");
    lua::set_vm_instance(state.raw(), ("sim#" + std::to_string(++states)).c_str());
    state.set_vfs(&ctx.vfs);
    state.set_blueprint_store(&ctx.store);
    ctx.store.rebind(state.raw());
    if (auto loaded = ctx.loader.load_blueprints(state, ctx.vfs, ctx.store); !loaded)
        return Error("the blueprints do not load: " + loaded.error().message);
    if (auto started = start_sim(ctx, config, view, replay); !started) return started;
    show_match(ctx, config, view);
    return {};
}

void serve_lan_lobby(const BootContext& ctx) {
    auto& lan = lua::mp_net_state();
    auto* lobby = lua::mp_lobby();
    if (!lobby || lan.active() || lan.launched) return;
    const bool host = lobby->role() == lua::LanLobby::Role::Host;
    if (host && !lobby->has_config()) {
        // A new stream for each match, sent with the map.
        std::random_device draw;
        const u64 seed = ctx.seed ? *ctx.seed : (static_cast<u64>(draw()) << 32) | draw();
        lobby->set_host_config({"/maps/SCMP_009/SCMP_009_scenario.lua", seed});
    }
    lua::mp_pump();
    lobby->poll();
    if (host && lobby->state() == lua::LanLobby::State::Ready) lobby->request_launch();
    if (!lobby->launch_ready()) return;
    lan.launched = true;
    lan.seed = lobby->config().seed;
    ask_for_lan_match(ctx.ui_lua_state.raw(), lobby->config().scenario);
}

bool serve_launch_request(const BootContext& ctx, const MatchView& view) {
    lua_State* L = ctx.ui_lua_state.raw();
    if (refuse_unsupported(ctx, view) || leave_empty_screen(ctx, view)) return true;
    if (ctx.replays && ctx.replays->asked) {
        Replay replay = std::move(*std::exchange(ctx.replays->asked, std::nullopt));
        if (enter_match(ctx, replay.head.config, view, &replay))
            ctx.replays->player = std::make_unique<ReplayPlayer>(std::move(replay));
        return true;
    }
    lua_pushstring(L, "__osc_launch_requested");
    lua_rawget(L, LUA_REGISTRYINDEX);
    lua_pushstring(L, "__osc_launch_scenario");
    lua_rawget(L, LUA_REGISTRYINDEX);
    const bool asked = lua_toboolean(L, -2) != 0;
    const std::string scenario = lua_isstring(L, -1) ? lua_tostring(L, -1) : "";
    lua_pop(L, 2);
    if (!asked) return false;
    lua_pushstring(L, "__osc_launch_requested");
    lua_pushnil(L);
    lua_rawset(L, LUA_REGISTRYINDEX);
    if (scenario.empty()) return false;

    spdlog::info("Launch requested: {}", scenario);
    enter_match(ctx, config_of_launch(ctx, scenario), view);
    return true;
}

bool enter_match(const BootContext& ctx, const lua::SessionConfig& config, const MatchView& view,
                 const Replay* replay) {
    lua_State* L = ctx.ui_lua_state.raw();
    // Retail tears the previous match down before anything of the next one exists.
    // From the lobby there is none, and what goes is the menu.
    teardown_match(ctx, view.renderer, view.input);
    lua::prepare_ui_scenario_info(L, ctx.vfs, config);
    begin_user_session(L);
    ctx.game_state_mgr.transition_to(GameState::LOADING, L);
    ctx.wld_provider.start_session_ui(L); // UserSync, StartGameUI, the loading film
    progress(view);

    if (auto started = launch_match(ctx, config, view, replay); !started) {
        spdlog::error("The match did not start: {}", started.error().message);
        end_session(ctx, view.renderer, view.input);
        lua::show_notice(L, "The game could not be started: " + started.error().message);
        return false;
    }
    // The first Sync comes before the interface is built (exe 0x00892117, 0x008921dd): its
    // one-shot OnFrame reads what the scenario has put there.
    lua::sync_beat(ctx.sim_lua_state->raw(), L);
    ctx.wld_provider.create_game_interface(L, replay != nullptr); // ends the loading film too
    if (!replay) tell_about_mods(ctx.ui_lua_state);
    return true;
}

} // namespace osc
