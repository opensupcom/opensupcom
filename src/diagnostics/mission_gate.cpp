/// `--mission-test`: a mission starts from its briefing, and the match is the one that was asked for.
///
///   1  by the menu: Campaign, the film before it, the first mission's briefing, Launch; the match,
///      Restart, and out again
///   2  every mission of the campaign, each with another difficulty and faction, and the tutorial, as
///      --map starts them
///   3  two missions go on: the first until its first objective is fulfilled by shooting at what it
///      marks, the third until the enemy's bombers are begun and shot down
///   4  the trucks of the first mission: nobody shoots them in the outpost that has just been saved, and
///      with the button below the objectives and a click on the ground they are sent to where they are
///      safe, and the objective is fulfilled
///
/// What a match has to be is read from the game: the table that SinglePlayerLaunch.lua makes for it,
/// and the mission's own *_scenario.lua and *_save.lua.

#include "diagnostics/gates.hpp"
#include "diagnostics/mission_player.hpp"

#include "core/front_end_data.hpp"

#include <algorithm>
#include <string>
#include <vector>

namespace osc::diagnostics {
namespace {

using lua::LuaValue;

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

struct Missions : MissionPlayer {
    using MissionPlayer::MissionPlayer;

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
        no_faults(said, mission);
        no_faults(mission);
    }

    /// The player's commander comes from the mission's script. In the first one that waits for the
    /// choice of the faction, which nobody makes here, and the player has nothing until then.
    void no_commander_of_ours(const std::string& when) {
        g.check(sim("for _, unit in ArmyBrains[1]:GetListOfUnits(categories.ALLUNITS, false) do "
                    "if ScenarioInfo.name == 'X1CA_001' or EntityCategoryContains(categories.COMMAND, unit) and "
                    "unit ~= ScenarioInfo.PlayerCDR then return unit:GetUnitId() end end return 'none'") == "none",
                when + ": no unit of the player that the mission has not made");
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

void check_menu_way(Missions& p) {
    auto& g = p.g;
    const auto& ctx = p.ctx;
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
    p.raised->take();
    if (!g.check(p.press(kLaunch) && p.wait(120, [&] { return ctx.sim_state != nullptr; }),
                 "menu: Launch, and the match starts"))
        return;
    const auto asked = asked_last(ctx);
    p.check(asked, "from the briefing");

    // --map gives the same, so that what is found with it holds for the player.
    const auto config = p.described(asked);
    const auto by_map = lua::mission_session(ctx.ui_lua_state.raw(), config.scenario, 2, 1);
    g.check(by_map && by_map.value() == config && ctx.scenario_meta.name == "X1CA_001",
            "menu: --map starts the same as the briefing");

    // As the button after a defeat.
    p.lua("RestartSession()");
    g.check(osc::serve_launch_request(ctx, {.input = &p.input}) && ctx.sim_state->tick_count() < 20,
            "menu: Restart");
    p.check(asked, "restarted");
    p.lua("ExitGame()");
    g.check(osc::serve_exit_request(ctx, nullptr, &p.input) && p.in_menu(), "menu: and back into it");
}

void check_all(Missions& p) {
    auto missions = pieces(p.lua("return table.concat(import('/lua/ui/campaign/campaignmanager.lua')"
                                 ".GetCampaignSequence('uef'), ' ')"), ' ');
    p.g.check(missions.size() == 6, "all: the campaign has six missions");
    missions.push_back("X1CA_TUT"); // the menu does not start it yet, but --map does
    for (size_t i = 0; i < missions.size(); ++i) {
        // The first has the faction fixed.
        const int difficulty = static_cast<int>(i % 3) + 1, faction = i == 0 ? 1 : static_cast<int>(i % 3) + 1;
        LuaValue asked;
        if (p.start(missions[i], difficulty, faction, asked)) p.check(asked, missions[i]);
    }
}

/// Two missions, played on from their start.
void check_played(Missions& p) {
    constexpr int kFilm = 3000; // ticks, longer than any opening film with its talk
    LuaValue asked;
    if (p.start("X1CA_001", 2, 1, asked)) {
        const std::string on = "X1CA_001, played on";
        if (p.g.check(p.play_until("ScenarioInfo.M1P1", kFilm), on + ": the first objective is given"))
            p.fulfil(on, "M1P1");
        p.no_faults(on);
    }
    if (p.start("X1CA_003", 2, 1, asked)) {
        const std::string on = "X1CA_003, played on";
        if (p.g.check(p.play_until("ScenarioInfo.M1P1", kFilm), on + ": the first objective is given"))
            p.fulfil(on, "M1P1");
        if (p.g.check(p.play_until("ScenarioInfo.M2P1", kFilm), on + ": the second part begins")) {
            const Answer bombers = ask(p.ctx.sim_lua_state->raw(), script::gate_mission_bombers);
            p.g.check(bombers.whole(0) > 0 && bombers.whole(1) == bombers.whole(0),
                      fmt::format("{}: {} engineers have begun {} bombers{}", on, bombers.text(0), bombers.text(1),
                                  but(bombers.error)));
            p.fulfil(on, "M2P1");
        }
        p.no_faults(on);
    }
}

/// What a player of the UEF does for "Evacuate the Outpost", by the mouse. That the ships are beaten and
/// the way is guarded is done for them.
void check_trucks(Missions& p) {
    constexpr int kFilm = 3000, kMinute = 600, kWay = 6000; // ticks
    const std::string on = "X1CA_001, the trucks";
    LuaValue asked;
    if (!p.start("X1CA_001", 2, 1, asked)) return;
    lua_State* sim = p.ctx.sim_lua_state->raw();
    if (!p.g.check(p.play_until("ScenarioInfo.M1P1", kFilm), on + ": the first objective is given")) return;
    p.sim("ScenarioInfo.Env.OnCtrlF4()"); // the mission's own key for its third part
    if (!p.g.check(p.play_until("ScenarioInfo.M3S1UEF", kFilm), on + ": the outpost is to be saved")) return;
    p.sim("for _, ship in ScenarioInfo.NavalTownAttack do ship:Kill() end");
    if (!p.g.check(p.play_until("ScenarioInfo.M3S2UEF", kMinute),
                   on + ": its attackers are dead, and it is to be evacuated"))
        return;

    // Where to is an area that the player sees marked.
    const auto middle = pieces(p.sim("local r = import('/lua/sim/ScenarioUtilities.lua').AreaToRect("
                                     "'M2_UEF_Secondary_Move_Area') "
                                     "return (r.x0 + r.x1) / 2 .. ' ' .. (r.y0 + r.y1) / 2"), ' ');
    if (!p.g.check(middle.size() == 2, on + ": the place to bring them to")) return;
    const f32 x = std::stof(middle[0]), z = std::stof(middle[1]);
    const auto trucks = [&] { return ask(sim, script::gate_mission_trucks, x, z).logged("mission"); };

    // Left alone for a minute they drive through the town, past its gun turrets.
    p.play_until("false", kMinute);
    const Answer left = trucks();
    p.g.check(left.whole(0) > 0 && left.whole(1) == 0 && left.whole(3) == 0,
              fmt::format("{}: a minute later {} of {} are lost", on, left.text(1), left.text(0)));

    const auto button = [&] { return ask(p.ctx.ui_lua_state.raw(), script::gate_mission_signal).logged("mission"); };
    const Answer signal = button();
    if (!p.g.check(signal.whole(0) == 1, on + ": one button to direct them, below the objectives")) return;
    p.click(signal.number(1), signal.number(2));
    p.g.check(button().text(3) == "ping", on + ": after a click on it the interface waits for the place");
    const bool clicked = p.click_ground(x, z);
    p.beat(); // the call of the interface runs with the next tick
    const Answer sent = trucks();
    p.g.check(clicked && button().text(3) == "false" && sent.whole(3) == sent.whole(0) - sent.whole(1),
              fmt::format("{}: a click on the ground sends {} of {} there", on, sent.text(3), sent.text(0)));

    int shot = 0;
    const bool over = p.play_until("not ScenarioInfo.M3S2UEF.Active", kWay,
                                   [&] { shot += std::max(ask(sim, script::gate_mission_escort).whole(), 0); });
    const Answer arrived = trucks();
    p.g.check(over && p.sim("return ScenarioInfo.M3S2UEF.Complete") == "true",
              fmt::format("{}: {} arrive, {} are lost with {} enemies shot on the way, and the objective is fulfilled",
                          on, arrived.text(2), arrived.text(1), shot));
    p.beat();
    p.g.check(button().whole(0) == 0, on + ": and the button is gone");
    p.no_faults(on);
}

} // namespace

int run_mission_gate(const osc::BootContext& ctx) {
    UiGate g{.name = "mission"};
    {
        Missions player(g, ctx);
        check_menu_way(player);
        check_all(player);
        check_played(player);
        check_trucks(player);
        player.lua("ExitGame()");
        g.check(osc::serve_exit_request(ctx, nullptr, &player.input) && player.in_menu(),
                "played on: and back into the menu");
    }
    spdlog::info("[mission] RESULT: {} passed, {} failed", g.pass, g.fail);
    return g.fail == 0 ? 0 : 1;
}

} // namespace osc::diagnostics
