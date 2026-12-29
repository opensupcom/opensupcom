/// `--start-test`: a player's first minutes, from the menu into a match.
///
/// Everything is done with the mouse and the keyboard on the shipped screens, by a
/// player whose settings are empty, so that a question which is only asked once, or a
/// button that leads nowhere, is met here first.
///
///   1  the menu, and a profile with a name of one's own
///   2  the first click on Skirmish: the tutorial is offered and taken
///   3  every button of the menu, in and out again
///   4  the lobby: Launch alone, a computer player, Launch, the match, and back

#include "diagnostics/gate_tools.hpp"
#include "diagnostics/gates.hpp"

#include <filesystem>
#include <fstream>
#include <functional>
#include <initializer_list>
#include <memory>
#include <random>
#include <set>
#include <string>
#include <vector>

namespace osc::diagnostics {
namespace {

using Gate = UiGate;

// A blank, and letters of two bytes.
constexpr const char* kName = "J\xc3\xb6rg \xc3\x85kesson";

struct Newcomer {
    Gate& g;
    const osc::BootContext& ctx;
    osc::renderer::InputHandler input;

    std::string lua(const std::string& chunk) { return eval(g, ctx.ui_lua_state, chunk); }
    /// The same with `control`, the one of this name on the screen; "" without one.
    std::string on(const std::string& name, const std::string& chunk) {
        for (const auto& c : ctx.ui_registry.all()) {
            if (!c || c->destroyed() || c->lua_table_ref() < 0 || c->name() != name) continue;
            lua_State* L = ctx.ui_lua_state.raw();
            lua_rawgeti(L, LUA_REGISTRYINDEX, c->lua_table_ref());
            lua_setglobal(L, "osc_control");
            return lua("local control = rawget(_G, 'osc_control') rawset(_G, 'osc_control', nil) " +
                       chunk);
        }
        return {};
    }
    /// A label in the player's language.
    std::string words(const std::string& loc) { return lua("return LOC('" + loc + "')"); }

    /// Frames in real time, which the menu's animations wait for, and what the frame loop
    /// does behind them. True when `done` came true within `seconds`.
    bool wait(double seconds, const std::function<bool()>& done = [] { return false; }) {
        bool yes = false;
        pump_ui_frames_realtime(ctx.ui_lua_state, ctx.ui_thread_manager, ctx.ui_registry, seconds,
                                ctx.ui_frame_count, [&] {
                                    osc::serve_launch_request(ctx, {.input = &input});
                                    return yes = done();
                                });
        return yes;
    }
    /// Press the button with this label once the mouse can reach it.
    bool press(const std::string& loc, double seconds = 10) {
        const std::string label = words(loc);
        if (wait(seconds, [&] { return click_label(ctx, label); })) return true;
        if (seconds > 5) spdlog::info("[start] NOTE: no '{}' to press among: {}", label, screen());
        return false;
    }
    /// The labels on the screen, those out of the mouse's reach in brackets.
    std::string screen() {
        std::set<std::string> seen;
        std::string out;
        for (const auto& c : ctx.ui_registry.all()) {
            if (!c || c->destroyed() || c->hidden() || c->text_content().empty() ||
                c->text_content().size() > 40 || !seen.insert(c->text_content()).second)
                continue;
            const bool there = click_label(ctx, c->text_content(), false);
            out += (there ? " " : " (") + c->text_content() + (there ? "," : "),");
        }
        out += " on:"; // what they stand on, by name
        for (const auto& c : ctx.ui_registry.all())
            if (c && !c->destroyed() && !c->hidden() && c->parent() && !c->parent()->parent())
                out += " '" + c->name() + "' (" + std::to_string(c->children().size()) + ")";
        return out;
    }
    bool can_press(const std::string& loc) { return click_label(ctx, words(loc), false); }

    void key(osc::i32 code) {
        osc::ui::UIDispatch keys;
        keys.set_frame_context(1600, 900, nullptr);
        for (const osc::i32 action : {GLFW_PRESS, GLFW_RELEASE}) {
            keys.on_key(code, action, 0);
            keys.dispatch_events(ctx.ui_lua_state.raw(), ctx.ui_registry);
        }
    }
    void type(std::initializer_list<osc::u32> letters) {
        osc::ui::UIDispatch keys;
        for (const osc::u32 letter : letters) keys.on_char(letter);
        keys.dispatch_events(ctx.ui_lua_state.raw(), ctx.ui_registry);
    }
    /// Whether a text on the screen has `part` in it; dialogs break theirs into lines.
    bool reads(const std::string& part) const {
        for (const auto& c : ctx.ui_registry.all())
            if (c && !c->destroyed() && !c->hidden() &&
                c->text_content().find(part) != std::string::npos)
                return true;
        return false;
    }
    /// The same for a screen to stay: the menu slides in and out, and its buttons take
    /// no click meanwhile (main.lua, animation_active).
    bool settles(double seconds, const std::function<bool()>& done) {
        for (int i = 0; i < 4; ++i) {
            if (!wait(seconds, done)) return false;
            wait(1.5);
            if (done()) return true;
        }
        return false;
    }
    bool in_menu(double seconds = 12) {
        return settles(seconds, [&] { return can_press("<LOC _Skirmish>"); });
    }
    /// A button for something that is not there: a sentence with `word` in it, and
    /// the menu.
    void check_refused(const char* loc, const std::string& word, const std::string& what,
                       bool from_menu = true) {
        g.check(!reads(word) && press(loc) && wait(10, [&] { return reads(word); }),
                what + ": says that there is none");
        g.check(press("<LOC _Ok>") && wait(2, [&] { return !reads(word); }),
                what + ": which can be closed");
        if (from_menu) g.check(in_menu(), what + ": and the menu is there");
    }
};

/// Leave a screen: with Escape, and if that does nothing by a button of its own.
/// Returns what it took, "" when nothing did.
std::string leave(Newcomer& p, const std::function<bool()>& back) {
    for (int i = 0; i < 3; ++i) { // a mission's page, the list of them, the menu
        p.key(GLFW_KEY_ESCAPE);
        if (p.settles(3, back)) return "Escape";
    }
    for (const char* loc : {"<LOC _Cancel>", "<LOC _Back>", "<LOC _Ok>", "<LOC _OK>", "<LOC _Close>",
                            "<LOC _No>"})
        if (p.press(loc, 1) && p.settles(8, back)) return p.words(loc);
    return {};
}

void check_profile(Newcomer& p) {
    auto& g = p.g;
    g.check(p.in_menu(), "1: the menu is there, for a player without settings");
    g.check(!p.reads("LAN Game"), "1: without our own LAN button, which needs --lan");
    if (!g.check(p.press("<LOC _Change_Profile>Change Profile"), "1: Change Profile")) return;
    // One that goes again, and its saved games too, of which there are none.
    g.check(p.press("<LOC PROFILE_0004>Create"), "1: Create");
    p.wait(0.5);
    p.type({'G', 'o', 'n', 'e'});
    g.check(p.press("<LOC PROFILE_0007>OK"), "1: OK, with a first name typed");
    p.wait(0.5);
    g.check(p.press("<LOC PROFILE_0006>Delete") && p.press("<LOC _Yes>"), "1: Delete, and Yes");
    p.wait(0.5);
    p.check_refused("<LOC _Yes>", "Nothing", "1: Yes to its files", false);
    g.check(!p.can_press("<LOC _Yes>"), "1: and no question is left");

    g.check(p.press("<LOC PROFILE_0004>Create"), "1: Create");
    p.wait(0.5);
    p.type({'J', 0xf6, 'r', 'g', ' ', 0xc5, 'k', 'e', 's', 's', 'o', 'n'});
    g.check(p.press("<LOC PROFILE_0007>OK"), "1: OK, with a name typed");
    p.wait(0.5);
    g.check(p.press("<LOC PROFILE_0007>OK"), "1: OK, and out of the profiles");
    g.check(p.in_menu(), "1: back in the menu");
    const std::string name =
        p.lua("return import('/lua/user/prefs.lua').GetFromCurrentProfile('Name')");
    g.check(name == kName, "1: the profile has the name that was typed: " + name);
    g.check(p.reads(kName), "1: and the menu shows it");
}

/// A new profile is asked once whether it wants the tutorial. Neither Yes nor Enter may take
/// the menu away for nothing.
void check_tutorial(Newcomer& p) {
    auto& g = p.g;
    if (!g.check(p.press("<LOC _Skirmish>") && p.wait(5, [&] { return p.can_press("<LOC _Yes>"); }),
                 "2: the first click on Skirmish offers the tutorial")) return;
    p.check_refused("<LOC _Yes>", "missions", "2: Yes");
}

/// One button of the menu: what it opens replaces the menu, and lets go of the player.
void check_button(Newcomer& p, const char* loc, const char* home) {
    auto& g = p.g;
    const std::string label = p.words(loc);
    const auto back = [&] { return p.can_press(home); };
    if (!g.check(p.press(loc), "3: " + label)) return;
    const bool opened = p.settles(6, [&] { return !p.can_press(home); });
    g.check(opened, "3: " + label + ": something opens");
    p.wait(2); // whatever it builds, plays and forks
    const std::string way = opened ? leave(p, back) : "nothing to leave";
    if (!g.check(back(), "3: " + label + ": and back again, by: " + way)) {
        spdlog::info("[start] NOTE: on the screen:{}", p.screen());
        // The next button is to be judged on its own.
        osc::begin_user_session(p.ctx.ui_lua_state.raw());
        osc::end_session(p.ctx, nullptr, &p.input);
        p.in_menu();
    }
}

void check_menu(Newcomer& p) {
    constexpr const char* kSkirmish = "<LOC _Skirmish>";
    int pressed = 0;
    for (const char* loc : {"<LOC _Campaign>", "<LOC _Options>", "<LOC _Exit>"}) {
        p.in_menu();
        check_button(p, loc, kSkirmish);
        ++pressed;
    }
    // FAF has these two here, vanilla under Extras.
    std::vector<const char*> extras;
    for (const char* loc : {"<LOC _Replay>", "<LOC _Mod_Manager>"}) {
        if (!p.in_menu() || !p.can_press(loc)) {
            extras.push_back(loc);
            continue;
        }
        check_button(p, loc, kSkirmish);
        ++pressed;
    }

    // A screen that is gone, with nothing after it: a script can die in between, and
    // FAF's do, at the first click on Campaign.
    p.on("Main Menu ScreenGroup", "control:Destroy()");
    p.g.check(p.wait(10, [&] { return p.reads("empty"); }) && p.press("<LOC _Ok>") && p.in_menu(),
              "3: an empty screen: the menu comes back and says so");

    // There is no multiplayer: ours is not offered, in a menu that has come back either,
    // and the games' own say so. The second one asks Steam, in vanilla. The word is not
    // in their tooltips.
    p.g.check(!p.reads("LAN Game"), "3: our own LAN button is not there");
    p.check_refused("<LOC main_menu_0001>Multiplayer LAN", "OpenSupcom", "3: Multiplayer LAN");
    ++pressed;
    if (p.can_press("<LOC MAINMENU_STEAM_0001>Matchmaking")) {
        p.check_refused("<LOC MAINMENU_STEAM_0001>Matchmaking", "OpenSupcom", "3: Matchmaking");
        ++pressed;
    }

    constexpr const char* kEula = "<LOC OPTIONS_0086>EULA";
    if (!p.g.check(p.press("<LOC tooltipui0355>Extras") &&
                       p.settles(12, [&] { return p.can_press(kEula); }), "3: Extras")) return;
    for (const char* loc : extras) check_button(p, loc, kEula);
    check_button(p, kEula, kEula);
    pressed += 3 + static_cast<int>(extras.size()); // Extras, EULA, and the credits below
    // The credits come back to the menu's first page: with a key, or when their film is
    // over, which it is at once in an installation without the films.
    p.g.check(p.press("<LOC OPTIONS_0073>Credits") && p.wait(6, [&] { return !p.can_press(kEula); }),
              "3: Credits");
    p.wait(3);
    if (!p.can_press(kSkirmish)) p.key(GLFW_KEY_ESCAPE);
    p.g.check(p.in_menu(), "3: Credits: and back again");
    spdlog::info("[start] NOTE: {} buttons of the menu pressed, besides Skirmish and Change Profile",
                 pressed);
}

/// A map with a name that is not UTF-8, as the older ones have, for the lobby to begin with:
/// one file of our own, and the rest is the map it was made from. FAF saves what was played at
/// Launch, and such a name must not end the program there.
std::string offer_old_map(Newcomer& p) {
    const std::string from = "/maps/SCMP_009/SCMP_009_scenario.lua";
    const auto file = p.ctx.vfs.read_file(from);
    if (!file) return {};
    std::string text(file->begin(), file->end());
    const auto name = text.find("name = \"");
    if (name == std::string::npos) return {};
    text.insert(name + 8, "K\xf6nigsberg ");
    const auto folder = std::filesystem::temp_directory_path() /
                        ("osc-start-gate-" + std::to_string(std::random_device{}()));
    std::filesystem::create_directories(folder);
    std::ofstream(folder / "start_gate_scenario.lua", std::ios::binary) << text;
    p.ctx.vfs.mount("/maps/start_gate", std::make_unique<osc::vfs::DirectoryMount>(folder));
    p.lua("import('/lua/user/prefs.lua').SetToCurrentProfile('LastScenario', "
          "'/maps/start_gate/start_gate_scenario.lua')");
    return folder.string();
}

void check_match(Newcomer& p) {
    auto& g = p.g;
    const auto& ctx = p.ctx;
    const std::string old_map = offer_old_map(p);
    g.check(!old_map.empty(), "4: a map with a name in Latin-1");
    if (!g.check(p.press("<LOC _Skirmish>"), "4: Skirmish")) return;
    const bool faf = p.lua("return rawget(_G, 'HostUtils') ~= nil or "
                           "exists('/lua/sim/NavUtils.lua')") == "true";
    const std::string launch = faf ? "<LOC tooltipui0173>Launch Game" : "<LOC lobui_0212>Launch";
    bool lobby = p.wait(20, [&] { return p.can_press(launch); });
    // FAF puts its news in front of the first lobby.
    if (!lobby && p.press("<LOC _Close>", 2)) lobby = p.wait(5, [&] { return p.can_press(launch); });
    if (!lobby) {
        p.key(GLFW_KEY_ESCAPE);
        lobby = p.wait(5, [&] { return p.can_press(launch); });
        spdlog::info("[start] NOTE: Escape was needed to reach Launch");
    }
    if (!g.check(lobby, "4: the lobby is there, and Launch can be pressed")) return;

    if (!faf) { // FAF plays alone, as a sandbox
        g.check(p.press(launch), "4: Launch, alone");
        p.wait(3);
        g.check(!ctx.sim_state && p.can_press(launch), "4: nothing starts, and the lobby stays");
    }
    // The menu of the second place, by the entry a click would choose.
    const std::string ai = p.on("CreateLobby ScreenGroup", R"(
        local place = control.slots[2].name
        for i, key in place.slotKeys or {} do
            if key ~= 'open' and key ~= 'close' and key ~= 'occupy' then
                place:OnClick(i, key)
                return key
            end
        end
        return 'no computer player')");
    p.wait(2);
    g.check(p.press(launch), "4: Launch, against '" + ai + "'");
    if (!g.check(p.wait(120, [&] { return ctx.sim_state != nullptr; }), "4: the match starts")) return;

    const auto sim = [&](const std::string& chunk) { return eval(g, *ctx.sim_lua_state, chunk); };
    g.check(ctx.scenario_meta.name.rfind("K\xf6nigsberg", 0) == 0,
            "4: it is played on that map");
    const std::string army = p.lua("return GetFocusArmy()");
    const std::string brains =
        sim("local s = '' for _, b in ArmyBrains do s = s .. tostring(b.BrainType) .. ' ' end return s");
    g.check(brains.find("Human") != std::string::npos && brains.find("AI") != std::string::npos,
            "4: a player and a computer: " + brains);
    const std::string called =
        p.lua("return GetArmiesTable().armiesTable[GetFocusArmy()].nickname");
    g.check(called == kName, "4: the player has the name of the profile: " + called);
    // The lobby gives each player a PlayerColor of their own. Vanilla's leaves ArmyColor, the
    // colour of a field that nobody reads, at 1 for whoever it adds.
    const std::string colors = p.lua(
        "local s, seen, n = '', {}, 0 for _, a in GetArmiesTable().armiesTable do "
        "if not a.civilian then n = n + 1 if seen[a.color] then n = -9 end seen[a.color] = true "
        "s = s .. ' ' .. tostring(a.name) .. '=' .. a.color end end return n .. s");
    g.check(colors.rfind("2 ", 0) == 0, "4: the two of them have two colours: " + colors);
    for (int i = 0; i < 150; ++i) { // the commanders arrive, and all are asked to begin
        ctx.sim_state->tick();
        osc::lua::sync_beat(ctx.sim_lua_state->raw(), ctx.ui_lua_state.raw());
        pump_ui_frames_with_controls(ctx.ui_lua_state, ctx.ui_thread_manager, ctx.ui_registry, 2,
                                     ctx.ui_frame_count);
    }
    // The first building: a power plant beside the commander, until it stands.
    const std::string site = sim(
        "local brain = ArmyBrains[" + army + "] "
        "local commander = brain:GetListOfUnits(categories.COMMAND, false)[1] "
        "if not commander then return 'no commander' end "
        "local id = EntityCategoryGetUnitList(categories.STRUCTURE * categories.TECH1 * "
        "categories.ENERGYPRODUCTION * categories[brain:GetFactionIndex() == 1 and 'UEF' or "
        "brain:GetFactionIndex() == 2 and 'AEON' or brain:GetFactionIndex() == 3 and 'CYBRAN' or "
        "'SERAPHIM']) "
        "local p = commander:GetPosition() "
        "for _, blueprint in id do for dx = 6, 20, 2 do "
        "  if commander:CanBuild(blueprint) and brain:CanBuildStructureAt(blueprint, {p[1] + dx, p[2], p[3]}) then "
        "    brain:BuildStructure(commander, blueprint, {p[1] + dx, p[3], 0}, false) return blueprint end "
        "end end return 'no place'");
    bool built = false;
    for (int i = 0; i < 1200 && !built; ++i) {
        ctx.sim_state->tick();
        if (i % 20 == 0)
            built = sim("for _, u in ArmyBrains[" + army + "]:GetListOfUnits(categories.STRUCTURE, "
                        "false) do if not u:IsBeingBuilt() then return true end end return false") ==
                    "true";
    }
    g.check(built, "4: the first building stands: " + site);

    p.lua("ExitGame()");
    g.check(osc::serve_exit_request(ctx, nullptr, &p.input) && p.in_menu(),
            "4: and out again, into the menu");
    p.lua("SavePreferences()");
    std::error_code ec;
    std::filesystem::remove_all(old_map, ec);
}

} // namespace

int run_start_gate(const osc::BootContext& ctx) {
    if (!ctx.map_path.empty()) {
        spdlog::error("--start-test runs from the no-map front-end boot; omit --map");
        return 1;
    }
    Gate g{.name = "start"};
    Newcomer player{g, ctx, {}};
    check_profile(player);
    check_tutorial(player);
    check_menu(player);
    check_match(player);
    spdlog::info("[start] RESULT: {} passed, {} failed", g.pass, g.fail);
    return g.fail == 0 ? 0 : 1;
}

} // namespace osc::diagnostics
