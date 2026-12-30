/// `--mission-test`: a mission starts from its briefing, and the match is the one that was asked for.
///
///   1  by the menu: Campaign, the film before it, the first mission's briefing, Launch; the match,
///      Restart, and out again
///   2  every mission of the campaign, each with another difficulty and faction, and the tutorial, as
///      --map starts them
///   3  two missions go on: the first until its first objective is fulfilled by shooting at what it
///      marks, the third until the enemy's bombers are begun and shot down
///
/// What a match has to be is read from the game: the table that SinglePlayerLaunch.lua makes for it,
/// and the mission's own *_scenario.lua and *_save.lua.

#include "diagnostics/gates.hpp"
#include "diagnostics/menu_player.hpp"

#include "core/front_end_data.hpp"
#include "lua/lua_value.hpp"
#include "lua/session_config.hpp"
#include "scripts/game.hpp"

#include <spdlog/sinks/base_sink.h>

#include <algorithm>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

namespace osc::diagnostics {
namespace {

using lua::LuaValue;

/// What the missions still ask the engine for in vain. `says` is in the message that comes of it,
/// and `missing` is true, in the state that it is asked in, as long as it is so. The list may only
/// get shorter. Whoever mends one takes it out here: the test fails for one that is mended, and for
/// a message that no entry has.
struct KnownFault {
    const char* what;
    const char* says;
    const char* missing;
    bool in_interface = false;
};
constexpr KnownFault kKnownFaults[] = {
    {"the clocks of the camera", "/lua/usercamera.lua:15:",
     "return rawget(moho.camera_methods, 'UseGameClock') == nil", true},
};

/// What the scripts have raised, in either state.
class Raised final : public spdlog::sinks::base_sink<std::mutex> {
public:
    std::vector<std::string> take() {
        const std::lock_guard<std::mutex> lock(mutex_);
        return std::exchange(said_, {});
    }

protected:
    void sink_it_(const spdlog::details::log_msg& msg) override {
        if (msg.level < spdlog::level::warn) return;
        std::string text(msg.payload.data(), msg.payload.size());
        // What does nothing on purpose has a test of its own.
        if (text.find(".lua:") != std::string::npos && !text.starts_with("[mission]") && !text.starts_with("[stub]"))
            said_.push_back(std::move(text));
    }
    void flush_() override {}

private:
    std::vector<std::string> said_;
};

/// A global of the state, or a field of a field of one.
LuaValue value_at(lua_State* L, std::initializer_list<const char*> path) {
    const int top = lua_gettop(L);
    lua_pushvalue(L, LUA_GLOBALSINDEX);
    for (const char* key : path) {
        if (!lua_istable(L, -1)) break;
        lua_pushstring(L, key);
        lua_rawget(L, -2);
    }
    const bool there = lua_gettop(L) == top + 1 + static_cast<int>(path.size());
    auto value = there ? lua::read_lua_value(L, -1) : std::nullopt;
    lua_settop(L, top);
    return lua::sorted(value.value_or(LuaValue{}));
}

/// The fields of `asked` that `has` has not, or has otherwise.
std::string missing(const LuaValue& asked, const LuaValue& has) {
    if (!asked.as_table()) return "everything ";
    std::string out;
    for (const auto& [key, value] : *asked.as_table()) {
        const auto* name = key.as_string();
        const auto* there = name ? has.find(*name) : nullptr;
        if (!there || !(*there == value)) out += (name ? *name : "?") + " ";
    }
    return out;
}

std::string but(const std::string& wrong) { return wrong.empty() ? "" : ", but: " + wrong; }

struct Missions {
    UiGate& g;
    const osc::BootContext& ctx;
    std::shared_ptr<Raised> raised;
    sim::SimCallbackQueue sent; ///< what the interface has for the simulation, as in windowed_session.cpp

    std::string sim(const std::string& chunk) { return eval(g, *ctx.sim_lua_state, chunk); }

    /// The match against `asked`, the table that a script gave LaunchSinglePlayerSession.
    void check(const LuaValue& asked, const std::string& mission) {
        const auto say = [&](const std::string& what) { return mission + ": " + what; };
        const auto* info = asked.find("scenarioInfo");
        const auto* teams = asked.find("teamInfo");
        if (!g.check(info && info->find("Options") && teams && teams->as_table() && ctx.sim_state,
                     say("it was asked for and is there")))
            return;
        lua_State* L = ctx.sim_lua_state->raw();
        LuaValue has;
        for (const auto& [key, value] : *info->as_table())
            if (const auto* name = key.as_string())
                has.set(*name, value_at(L, {"ScenarioInfo", name->c_str()}));
        std::string other = missing(*info, has);
        g.check(other.empty(), say("ScenarioInfo has all that was asked" + but(other)));
        other = missing(*has.find("Options"), *info->find("Options"));
        g.check(other.empty(), say("and no option that nobody asked for" + but(other)));

        // The interface asks for the same table, and finds the campaign in it.
        lua_State* ui = ctx.ui_lua_state.raw();
        lua_pushstring(ui, "SessionGetScenarioInfo");
        lua_rawget(ui, LUA_GLOBALSINDEX);
        LuaValue shows;
        if (lua_pcall(ui, 0, 1, 0) == 0) shows = lua::sorted(lua::read_lua_value(ui, -1).value_or(LuaValue{}));
        lua_pop(ui, 1);
        other = missing(*info, shows);
        g.check(other.empty(), say("SessionGetScenarioInfo() has the same" + but(other)));

        // The armies: those of the mission's file, in its order, as the table describes them.
        std::string names, wrong, people;
        for (const auto& [place, team] : *teams->as_table()) {
            const std::string& name = *team.find("ArmyName")->as_string();
            const auto setup = value_at(L, {"ScenarioInfo", "ArmySetup", name.c_str()});
            for (const auto& field : pieces(missing(team, setup), ' ')) wrong += name + "." + field + " ";
            const auto* index = setup.find("ArmyIndex");
            if (!index || !(*index == place)) wrong += name + ".ArmyIndex ";
            names += name + " ";
            people += name + (*team.find("Human")->as_bool() ? "=person " : "=computer ");
        }
        g.check(sim("local s = '' for _, name in ListArmies() do s = s .. name .. ' ' end return s") == names &&
                    sim("local s = '' for _, name in ScenarioInfo.Configurations.standard.teams[1].armies do "
                        "s = s .. name .. ' ' end return s") == names,
                say("it has the armies of its file: " + names));
        g.check(wrong.empty(), say("ArmySetup has all that was asked" + but(wrong)));
        const std::string shown = eval(g, ctx.ui_lua_state, script::gate_mission_armies);
        const std::string brains = sim("local s = '' for i, b in ArmyBrains do s = s .. b.Name .. "
                                       "(b.BrainType == 'Human' and '=person ' or '=computer ') end return s");
        g.check(shown == people && brains == people, say("the player is the only person: " + shown));
        g.check(eval(g, ctx.ui_lua_state, "return GetFocusArmy()") == "1", say("and sees it as the first army"));

        // No option for it, and no mission's script sets the player's.
        g.check(ctx.sim_state->army_at(0)->unit_cap() == 500, // exe 0x00705d90
                say(fmt::format("the player may have {} units", ctx.sim_state->army_at(0)->unit_cap())));

        const auto said = raised->take();
        const Answer alliances = ask(L, script::gate_mission_alliances, true);
        g.check(alliances && !alliances.text(0).empty() && alliances.text(1).empty() &&
                    (!said.empty() || alliances.text(0) == names),
                say("the alliances are those of its save file, for " + alliances.text(0) +
                    but(alliances.text(1) + alliances.error)));

        no_commander_of_ours(mission + ", at the start");
        for (int i = 0; i < 100; ++i) beat();
        no_commander_of_ours(mission + ", after ten seconds");
        faults(said, mission);
        faults(raised->take(), mission);
    }

    /// A tick, and the frames of the interface that belong to it. The films go on without a
    /// renderer, whose work that is: the talk waits for their end.
    void beat() {
        ctx.sim_state->tick();
        osc::lua::sync_beat(ctx.sim_lua_state->raw(), ctx.ui_lua_state.raw());
        for (const auto& c : ctx.ui_registry.all())
            if (c && !c->destroyed() && c->movie_playing() && c->video_decoder())
                c->video_decoder()->advance(sim::SimState::SECONDS_PER_TICK);
        pump_ui_frames_with_controls(ctx.ui_lua_state, ctx.ui_thread_manager, ctx.ui_registry, 6,
                                     ctx.ui_frame_count);
        osc::lua::drain_sim_callbacks(sent, *ctx.sim_state, ctx.sim_lua_state->raw());
    }

    /// The first mission asks for the player's faction when its film is over, and waits: a click on
    /// the UEF's sign. Its button has no words, so it is known by its sound.
    void choose_faction() {
        lua_State* L = ctx.ui_lua_state.raw();
        for (const auto& c : ctx.ui_registry.all()) {
            if (!c || c->destroyed() || c->lua_table_ref() < 0) continue;
            lua_rawgeti(L, LUA_REGISTRYINDEX, c->lua_table_ref());
            lua_pushstring(L, "cue");
            lua_rawget(L, -2);
            const bool it = lua_type(L, -1) == LUA_TSTRING && std::string(lua_tostring(L, -1)) == "UI_UEF_Rollover";
            lua_pop(L, 1);
            if (it) {
                lua_setglobal(L, "osc_button");
                eval(g, ctx.ui_lua_state, "local button = rawget(_G, 'osc_button') rawset(_G, 'osc_button', nil) "
                                          "button:OnClick({})");
                return;
            }
            lua_pop(L, 1);
        }
    }

    /// The match goes on, with its films and its talk, until this is so in the simulation. Once a
    /// second it is asked, and somebody does `meanwhile`.
    bool play_until(const std::string& so, int ticks, const std::function<void()>& meanwhile = [] {}) {
        for (int i = 0; i < ticks; ++i) {
            if (i % 10 == 0) {
                if (sim("return (" + so + ") and true or false") == "true") return true;
                choose_faction();
                meanwhile();
            }
            beat();
        }
        return false;
    }

    /// Shoots at what the objective marks until it is fulfilled.
    void fulfil(const std::string& mission, const std::string& objective) {
        const std::string it = "ScenarioInfo." + objective;
        int most = 0;
        const bool over = play_until("not " + it + ".Active", 300, [&] {
            most = std::max(most, ask(ctx.sim_lua_state->raw(), script::gate_mission_shoot, objective).whole());
        });
        g.check(most > 0 && over && sim("return " + it + ".Complete") == "true",
                fmt::format("{}: {} is fulfilled when the {} that it marks have been shot", mission, objective, most));
    }

    /// The player's commander comes from the mission's script. In the first one that waits for the
    /// choice of the faction, which nobody makes here, and the player has nothing until then.
    void no_commander_of_ours(const std::string& when) {
        g.check(sim("for _, unit in ArmyBrains[1]:GetListOfUnits(categories.ALLUNITS, false) do "
                    "if ScenarioInfo.name == 'X1CA_001' or EntityCategoryContains(categories.COMMAND, unit) and "
                    "unit ~= ScenarioInfo.PlayerCDR then return unit:GetUnitId() end end return 'none'") == "none",
                when + ": no unit of the player that the mission has not made");
    }

    void faults(const std::vector<std::string>& said, const std::string& mission) {
        for (const auto& text : said) {
            const auto* known = std::find_if(std::begin(kKnownFaults), std::end(kKnownFaults), [&](const auto& f) {
                return text.find(f.says) != std::string::npos;
            });
            if (known != std::end(kKnownFaults))
                spdlog::info("[{}] NOTE: {}: {}: {}", g.name, mission, known->what, text);
            else
                g.check(false, mission + ": a script raised what is not in the list: " + text);
        }
    }
};

/// What the last LaunchSinglePlayerSession was given.
LuaValue asked_last(const osc::BootContext& ctx) {
    lua_State* L = ctx.ui_lua_state.raw();
    lua_pushstring(L, "__osc_front_end_data");
    lua_rawget(L, LUA_REGISTRYINDEX);
    auto* data = static_cast<osc::FrontEndData*>(lua_touserdata(L, -1));
    lua_pop(L, 1);
    if (!data) return {};
    data->get(L, "sessionConfig");
    auto value = lua::read_lua_value(L, -1);
    lua_pop(L, 1);
    return lua::sorted(value.value_or(LuaValue{}));
}

lua::SessionConfig described(const osc::BootContext& ctx, const LuaValue& asked) {
    lua_State* L = ctx.ui_lua_state.raw();
    lua::push_lua_value(L, asked);
    auto config = lua::read_session_config(L, -1);
    lua_pop(L, 1);
    return config;
}

void check_menu_way(Missions& m, MenuPlayer& p) {
    auto& g = m.g;
    const auto& ctx = m.ctx;
    constexpr const char* kLaunch = "<LOC opbrief_0003>Launch";
    if (!g.check(p.in_menu() && p.press("<LOC _Campaign>"), "menu: Campaign")) return;
    // The first time a film comes first, and then the briefing of the first mission at once.
    const bool briefing = p.wait(20, [&] {
        if (p.can_press(kLaunch)) return true;
        p.key(GLFW_KEY_ESCAPE);
        return false;
    });
    if (!g.check(briefing, "menu: the briefing of the first mission")) return;
    p.wait(2); // its film begins, and the text beside it
    m.raised->take();
    if (!g.check(p.press(kLaunch) && p.wait(120, [&] { return ctx.sim_state != nullptr; }),
                 "menu: Launch, and the match starts"))
        return;
    const auto asked = asked_last(ctx);
    m.check(asked, "from the briefing");

    // --map gives the same, so that what is found with it holds for the player.
    const auto config = described(ctx, asked);
    const auto by_map = lua::mission_session(ctx.ui_lua_state.raw(), config.scenario, 2, 1);
    g.check(by_map && by_map.value() == config && ctx.scenario_meta.name == "X1CA_001",
            "menu: --map starts the same as the briefing");

    // As the button after a defeat.
    p.lua("RestartSession()");
    g.check(osc::serve_launch_request(ctx, {.input = &p.input}) && ctx.sim_state->tick_count() < 20,
            "menu: Restart");
    m.check(asked, "restarted");
    p.lua("ExitGame()");
    g.check(osc::serve_exit_request(ctx, nullptr, &p.input) && p.in_menu(), "menu: and back into it");
}

/// The mission as --map starts it. `asked` is the table that it was asked for with.
bool start(Missions& m, MenuPlayer& p, const std::string& mission, int difficulty, int faction, LuaValue& asked) {
    lua_State* L = m.ctx.ui_lua_state.raw();
    const std::string file = "/maps/" + mission + "/" + mission + "_scenario.lua";
    if (const auto error = scripts::call(L, scripts::game::mission_session, 1, file, difficulty, faction))
        return m.g.check(false, mission + ": " + *error);
    asked = lua::sorted(lua::read_lua_value(L, -1).value_or(LuaValue{}));
    lua_pop(L, 1);
    m.raised->take();
    return m.g.check(osc::enter_match(m.ctx, described(m.ctx, asked), {.input = &p.input}), mission + ": it starts");
}

void check_all(Missions& m, MenuPlayer& p) {
    auto missions = pieces(p.lua("return table.concat(import('/lua/ui/campaign/campaignmanager.lua')"
                                       ".GetCampaignSequence('uef'), ' ')"), ' ');
    m.g.check(missions.size() == 6, "all: the campaign has six missions");
    missions.push_back("X1CA_TUT"); // the menu does not start it yet, but --map does
    for (size_t i = 0; i < missions.size(); ++i) {
        // The first has the faction fixed.
        const int difficulty = static_cast<int>(i % 3) + 1, faction = i == 0 ? 1 : static_cast<int>(i % 3) + 1;
        LuaValue asked;
        if (start(m, p, missions[i], difficulty, faction, asked)) m.check(asked, missions[i]);
    }
    for (const auto& fault : kKnownFaults) {
        const bool missing = eval(m.g, fault.in_interface ? m.ctx.ui_lua_state : *m.ctx.sim_lua_state,
                                  fault.missing) == "true";
        m.g.check(missing, std::string("the list: ") + fault.what +
                               (missing ? ": still missing" : ": is there now, so take it out of the list"));
    }
}

/// Two missions, played on from their start.
void check_played(Missions& m, MenuPlayer& p) {
    constexpr int kFilm = 3000; // ticks, longer than any opening film with its talk
    lua_State* L = m.ctx.ui_lua_state.raw();
    const auto let_send = [L](sim::SimCallbackQueue* queue) {
        lua_pushstring(L, "__osc_sim_callback_queue");
        queue ? lua_pushlightuserdata(L, queue) : lua_pushnil(L);
        lua_rawset(L, LUA_REGISTRYINDEX);
    };
    let_send(&m.sent);
    // Goes away with the last entry of kKnownFaults.
    ask(L, script::gate_mission_camera).logged("mission");
    LuaValue asked;
    if (start(m, p, "X1CA_001", 2, 1, asked)) {
        const std::string on = "X1CA_001, played on";
        if (m.g.check(m.play_until("ScenarioInfo.M1P1", kFilm), on + ": the first objective is given"))
            m.fulfil(on, "M1P1");
        m.faults(m.raised->take(), on);
    }
    if (start(m, p, "X1CA_003", 2, 1, asked)) {
        const std::string on = "X1CA_003, played on";
        if (m.g.check(m.play_until("ScenarioInfo.M1P1", kFilm), on + ": the first objective is given"))
            m.fulfil(on, "M1P1");
        if (m.g.check(m.play_until("ScenarioInfo.M2P1", kFilm), on + ": the second part begins")) {
            const Answer bombers = ask(m.ctx.sim_lua_state->raw(), script::gate_mission_bombers);
            m.g.check(bombers.whole(0) > 0 && bombers.whole(1) == bombers.whole(0),
                      fmt::format("{}: {} engineers have begun {} bombers{}", on, bombers.text(0), bombers.text(1),
                                  but(bombers.error)));
            m.fulfil(on, "M2P1");
        }
        m.faults(m.raised->take(), on);
    }
    p.lua("ExitGame()");
    m.g.check(osc::serve_exit_request(m.ctx, nullptr, &p.input) && p.in_menu(), "played on: and back into the menu");
    let_send(nullptr);
}

} // namespace

int run_mission_gate(const osc::BootContext& ctx) {
    UiGate g{.name = "mission"};
    auto raised = std::make_shared<Raised>();
    spdlog::default_logger()->sinks().push_back(raised);
    Missions missions{g, ctx, raised, {}};
    MenuPlayer player{g, ctx, {}};
    check_menu_way(missions, player);
    check_all(missions, player);
    check_played(missions, player);
    std::erase(spdlog::default_logger()->sinks(), raised);
    spdlog::info("[mission] RESULT: {} passed, {} failed", g.pass, g.fail);
    return g.fail == 0 ? 0 : 1;
}

} // namespace osc::diagnostics
