
#include "ui/console_command.hpp"

#include "core/frame_meter.hpp"
#include "core/game_state.hpp"
#include "ui/command_mode.hpp"
#include "ui/console_var.hpp"
#include "ui/lua_call.hpp"
#include "ui/world_view.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <set>
#include <sstream>
#include <string>

extern "C" {
#include <lua.h>
#include <lauxlib.h>
}

namespace osc::ui {
namespace {

std::string lower(const std::string& s) {
    std::string o = s;
    std::transform(o.begin(), o.end(), o.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    return o;
}

/// The key of ui_globals_orders.cpp, written again because osc::ui cannot include osc::lua.
GameStateManager* game_state_mgr(lua_State* L) {
    lua_pushstring(L, "__osc_game_state_mgr");
    lua_rawget(L, LUA_REGISTRYINDEX);
    auto* mgr = static_cast<GameStateManager*>(lua_touserdata(L, -1));
    lua_pop(L, 1);
    return mgr;
}

/// Once for each message, since a key that is held comes every frame.
bool first_time(const std::string& key) {
    static std::set<std::string> seen;
    return seen.insert(key).second;
}

using R = ConsoleRoute;

ShowArmy s_show_army = nullptr;

} // namespace

void set_show_army(ShowArmy show) { s_show_army = show; }

const std::vector<ConsoleVerb>& console_verbs() {
    // The commands that the games' scripts and keys use. Variables are in
    // console_var_table.inc, and no name is in both.
    static const std::vector<ConsoleVerb> kVerbs = {
        {"UI_Lua", R::UI, true,
         "64 actions. Runs the rest of the string in the UI Lua state."},
        {"WLD_GameSpeed", R::Session, true,
         "Bound to no key; the console and gamemain.lua use it."},
        // uimain.lua uses these; no key does.
        {"WLD_IncreaseSimRate", R::Session, true,
         "Reached only through uimain.lua IncreaseGameSpeed (NumPlus)."},
        {"WLD_DecreaseSimRate", R::Session, true,
         "Reached only through uimain.lua DecreaseGameSpeed (NumMinus)."},
        // These go to selection.lua, as in retail.
        {"UI_ApplySelectionSet", R::UI, true,
         "10 actions. -> /lua/ui/game/selection.lua ApplySelectionSet"},
        {"UI_MakeSelectionSet", R::UI, true,
         "10 actions. -> /lua/ui/game/selection.lua AddCurrentSelectionSet"},

        {"StartCommandMode", R::UI, true,
         "22 actions. -> /lua/ui/game/commandmode.lua StartCommandMode(type, "
         "{name}), when the selection has that command cap."},
        {"UI_SelectByCategory", R::UI, true,
         "16 actions. [+add] [+nearest] [+idle] [+inview] [+goto] "
         "[+excludeengineers] categoryExpression"},
        {"IssueCommand", R::UI, true,
         "2 actions. Vanilla's S: an order for the selected units, which reaches "
         "the sim at a tick like any other of the interface's."},
        {"UI_ExpandCurrentSelection", R::UI, true, "1 action, Ctrl-Z."},
        {"UI_TrackUnit", R::UI, true,
         "3 actions. The camera follows the units selected (WorldCamera / MiniMap / "
         "CameraHead2)."},
        {"UI_RotateLayout", R::UI, true, "2 actions. RotateLayout +/-"},
        {"UI_RotateSkin", R::UI, true,
         "2 actions. RotateSkin +/-; the neighbouring UI_SetSkin routes to "
         "uiutil.lua SetCurrentSkin."},
        {"UI_ShowRenameDialog", R::UI, true, "1 action, Ctrl-N."},
        {"UI_ToggleGamePanels", R::UI, false,
         "1 action. -> HideGameUI. A screenshot/playtest convenience worth "
         "having."},
        {"UI_DumpControls", R::UI, false, "1 action, debug."},
        {"UI_DumpControlsUnderCursor", R::UI, false, "1 action, debug."},
        {"CON_ExecuteLastCommand", R::UI, false, "1 action, debug."},
        {"CopySelectedUnitsToClipboard", R::UI, false, "1 action, debug."},
        {"PopupCreateUnitMenu", R::UI, false, "1 action, debug."},
        {"SC_CreateEntityDialog", R::UI, false,
         "1 action. A Windows-only dialog; not worth porting."},
        {"SC_LuaDebugger", R::UI, false,
         "1 action. A Windows-only dialog; not worth porting."},
        {"WIN_ToggleLogDialog", R::UI, false,
         "1 action. A Windows-only dialog; not worth porting."},
        {"EFX_CreateEmitterWindow", R::UI, false,
         "1 action. A Windows-only dialog; not worth porting."},

        // Commands that scripts call and no key is bound to.
        {"cam_SetLOD", R::Render, true,
         "<camera> <scale>. FAF's option Level Of Detail (exe 0x007b5550)."},
        {"ren_MipSkipLevels", R::Render, true,
         "0, 1 or 2: options.lua Texture Detail (exe 0x0043d360)."},
        {"SC_AntiAliasingSamples", R::Engine, true,
         "options.lua Anti-Aliasing: samples << 5, 0 for none (exe 0x0042f820)."},
        {"SC_CameraScaleLOD", R::Engine, true,
         "0, 1 or 2: options.lua Level Of Detail (exe 0x00912500)."},
        {"SC_PrimaryAdapter", R::Engine, false,
         "options.lua resolution + FAF lobby.lua windowed-mode switch. We are "
         "always in a window, which macOS can make fill the screen."},
        {"SC_SecondaryAdapter", R::Engine, true,
         "options.lua, whenever it shows or sets Primary Adapter: false or true."},
        {"SC_ToggleCursorClip", R::Engine, true,
         "options.lua cursor clip: 0 or 1, in full screen (exe 0x00912e40)."},
        {"SC_VerticalSync", R::Engine, true, "options.lua: 1 is on (exe 0x00912870)."},
        {"SetFocusArmy", R::Session, true,
         "<army, from 0, or -1>: a click on a line of the score panel (score.lua) and "
         "createunit.lua. The Lua function of that name counts from 1 (exe 0x0083aa7f)."},
        {"CreateProp", R::Sim, false,
         "FAF createprop.lua debug dialog. Creates an entity, so tick-stamped."},

        // Pictures only
        {"Dump_Frame", R::Render, false,
         "1 action. We have --capture-frames, which is better."},
        {"Ren_Showskeletons", R::Render, false, "1 action."},
        {"ShowStats", R::Render, true,
         "2 actions. [frame]: the performance overlay, with `frame` its chart. Any other "
         "word -> /lua/debug/EngineStats.lua"},
        {"ShowArmyStats", R::Render, false,
         "1 action. [army] [section] -> Show of /lua/debug/ArmyStats.lua, which needs "
         "ExecLuaInSim, SetArmyStatsSyncArmy and Sync.__ArmyStats (EXE 0x83ad00)."},
        {"dbg", R::Render, false,
         "4 actions: navpath, weapons, grid, Collision. We have --profile and "
         "the overlay renderer."},

        // How fast the match runs
        {"WLD_ResetSimRate", R::Session, true, "1 action, Num*."},
        {"WLD_SingleStep", R::Session, false,
         "1 action. A genuine engine debugging tool and worth having."},

        // These change the match, so they must come with a tick and are not run here.
        {"ScenarioMethod", R::Sim, false,
         "11 actions. DoSimCommand ScenarioMethod: campaign hooks we do not "
         "run."},
        {"TeleportSelectedUnits", R::Sim, false, "1 action, debug."},
        {"DestroySelectedUnits", R::Sim, false, "1 action, debug."},
        {"ExecutePasteBuffer", R::Sim, false, "1 action, debug: creates units."},
        {"AI_RunOpponentAI", R::Sim, false, "1 action, debug."},
        {"Nodamage", R::Sim, false, "1 action, cheat (DoSimCommand)."},
        {"BlingBling", R::Sim, false, "1 action, cheat (DoSimCommand)."},
        {"SallyShears", R::Sim, false, "1 action, cheat (DoSimCommand)."},
    };
    return kVerbs;
}

const ConsoleVerb* find_console_verb(const std::string& verb) {
    const std::string want = lower(verb);
    for (const auto& v : console_verbs()) {
        if (lower(v.name) == want) return &v;
    }
    return nullptr;
}

ConsoleResult console_run_ui_lua(lua_State* L, const std::string& chunk) {
    if (chunk.empty()) {
        spdlog::warn("ConExecute: UI_Lua with an empty chunk");
        return ConsoleResult::Empty;
    }
    // In the global environment, where `import` and `LOC` are.
    if (luaL_loadbuffer(L, chunk.c_str(), chunk.size(), "UI_Lua") != 0) {
        spdlog::warn("ConExecute: UI_Lua compile error in '{}': {}", chunk,
                     lua_isstring(L, -1) ? lua_tostring(L, -1) : "?");
        lua_pop(L, 1);
        return ConsoleResult::LuaError;
    }
    if (!call_lua(L, 0, 0, "UI_Lua", chunk.c_str()))
        return ConsoleResult::LuaError;
    return ConsoleResult::Ran;
}

SelectByCategoryWords parse_select_by_category(const std::string& args) {
    SelectByCategoryWords out;
    std::istringstream words(args);
    for (std::string word; words >> word;) {
        if (word[0] != '+') {
            if (!out.expression.empty()) out.expression += ' ';
            out.expression += word;
            continue;
        }
        const std::string w = lower(word);
        if (w == "+add")                   out.add = true;
        else if (w == "+nearest")          out.nearest = true;
        else if (w == "+idle")             out.idle = true;
        else if (w == "+inview")           out.in_view = true;
        else if (w == "+goto")             out.go_to = true;
        else if (w == "+excludeengineers") out.exclude_engineers = true;
        else out.unknown.push_back(word);
    }
    return out;
}

void change_game_speed(lua_State* L, int steps) {
    auto* mgr = game_state_mgr(L);
    if (!mgr || !mgr->ask_game_speed(steps)) return;
    // UI_NoteGameSpeedChanged (exe 0x8431c0): who asked, counted from 1.
    if (!osc::core::push_module_fn(L, "/lua/ui/uimain.lua", "NoteGameSpeedChanged")) return;
    lua_pushnumber(L, 1);
    lua_pushnumber(L, mgr->game_speed());
    call_lua(L, 2, 0, "NoteGameSpeedChanged", "/lua/ui/uimain.lua");
}

ConsoleResult console_execute(lua_State* L, const std::string& command) {
    std::size_t b = command.find_first_not_of(" \t");
    if (b == std::string::npos) return ConsoleResult::Empty;
    std::size_t e = command.find_first_of(" \t", b);
    const std::string verb = command.substr(b, e == std::string::npos
                                                   ? std::string::npos : e - b);
    std::string rest;
    if (e != std::string::npos) {
        std::size_t r = command.find_first_not_of(" \t", e);
        if (r != std::string::npos) rest = command.substr(r);
    }

    const ConsoleVerb* v = find_console_verb(verb);
    if (!v) {
        // No command: a variable then.
        if (const ConsoleVarDef* cv = find_console_var(verb)) {
            if (cv->route == ConsoleRoute::Sim) {
                // These change what happens within a tick, so in a network match everybody
                // would have to do it at the same one.
                if (first_time("simvar:" + lower(verb))) {
                    spdlog::warn("ConExecute: '{}' is a SIM console variable "
                                 "and there is no tick-stamped console channel "
                                 "yet, so it is REFUSED rather than applied at "
                                 "frame rate", cv->name);
                }
                return ConsoleResult::SimRefused;
            }
            return console_var_apply(*cv, rest);
        }
        // Neither a command nor a variable: a mod's, or a misspelt one. Retail says the same
        // (exe 0x00e50154).
        if (first_time("unknown:" + lower(verb))) {
            spdlog::warn("ConExecute: unknown console command '{}' (full: '{}')",
                         verb, command);
        }
        return ConsoleResult::Unknown;
    }

    // The only place that decides this: what changes the match does not run from here.
    if (v->route == ConsoleRoute::Sim) {
        if (first_time("sim:" + lower(verb))) {
            spdlog::warn("ConExecute: '{}' mutates the sim and there is no "
                         "tick-stamped console channel yet, so it is REFUSED "
                         "rather than run at frame rate ({})",
                         v->name, v->note);
        }
        return ConsoleResult::SimRefused;
    }

    if (lower(v->name) == "ui_lua") return console_run_ui_lua(L, rest);

    if (lower(v->name) == "setfocusarmy") {
        if (rest.empty()) return ConsoleResult::Empty;
        if (!s_show_army) return ConsoleResult::NotImplemented;
        s_show_army(L, std::atoi(rest.c_str()));
        return ConsoleResult::Ran;
    }

    // The four speed commands (exe 0x892dd0, 0x892e40, 0x892ea0, 0x893d70).
    if (v->route == ConsoleRoute::Session && v->implemented) {
        const auto* mgr = game_state_mgr(L);
        if (!mgr) return ConsoleResult::NotImplemented;
        const std::string name = lower(v->name);
        int steps = mgr->game_speed();
        if (name == "wld_increasesimrate") ++steps;
        else if (name == "wld_decreasesimrate") --steps;
        else if (name == "wld_resetsimrate") steps = 0;
        else if (rest.empty()) return ConsoleResult::Empty;
        else steps = std::atoi(rest.c_str());
        steps = std::clamp(steps, -10, GameStateManager::fastest());
        if (steps != mgr->game_speed() || name == "wld_gamespeed") change_game_speed(L, steps);
        return ConsoleResult::Ran;
    }

    // To selection.lua, with the name as text: its tables have text keys.
    if (lower(v->name) == "ui_applyselectionset" ||
        lower(v->name) == "ui_makeselectionset") {
        const char* fn = lower(v->name) == "ui_applyselectionset"
                             ? "ApplySelectionSet" : "AddCurrentSelectionSet";
        if (osc::core::push_module_fn(L, "/lua/ui/game/selection.lua", fn)) {
            lua_pushstring(L, rest.c_str());
            call_lua(L, 1, 0, "ConExecute", fn);
            return ConsoleResult::Ran;
        }
        // It should always be there.
        spdlog::warn("ConExecute: '{}' needs /lua/ui/game/selection.lua '{}', "
                     "which is not loaded in this UI state", v->name, fn);
        return ConsoleResult::LuaError;
    }

    // `StartCommandMode <mode> <RULEUCC_*>`; nothing without both words (exe 0x00839440).
    if (lower(v->name) == "startcommandmode") {
        std::istringstream words(rest);
        std::string mode, name;
        if (!(words >> mode >> name)) return ConsoleResult::Empty;
        return start_command_mode(L, mode, name) ? ConsoleResult::Ran
                                                 : ConsoleResult::LuaError;
    }

    // `IssueCommand <Stop|Pause|Dive|SiloBuildTactical|SiloBuildNuke>`, one word (EXE 0x839190).
    if (lower(v->name) == "issuecommand") {
        std::istringstream words(rest);
        std::string word;
        if (!(words >> word)) return ConsoleResult::Empty;
        return issue_command(L, word) ? ConsoleResult::Ran : ConsoleResult::NotImplemented;
    }

    // `ShowStats [section]`. The original lists its engine statistics (exe 0x0083ab30), for few
    // of which we have numbers. Ours are in an overlay of our own, for the two forms that have
    // a key.
    if (lower(v->name) == "showstats") {
        const std::string section = lower(rest);
        if (section.empty() || section == "frame") {
            FrameMeter::instance().toggle(section.empty() ? FrameMeter::Show::Figures
                                                          : FrameMeter::Show::Chart);
            return ConsoleResult::Ran;
        }
        constexpr const char* kModule = "/lua/debug/EngineStats.lua";
        const int top = lua_gettop(L);
        lua_getglobal(L, "import");
        lua_pushstring(L, kModule);
        bool ran = call_lua(L, 1, 1, "import", kModule) && lua_istable(L, -1);
        if (ran) {
            lua_pushstring(L, "Toggle");
            lua_gettable(L, -2);
            lua_pushstring(L, section.c_str());
            ran = call_lua(L, 1, 0, "ConExecute", "Toggle");
        }
        lua_settop(L, top);
        return ran ? ConsoleResult::Ran : ConsoleResult::LuaError;
    }

    if (lower(v->name) == "ui_expandcurrentselection") {
        expand_selection(L);
        return ConsoleResult::Ran;
    }
    if (lower(v->name) == "ui_trackunit") {
        std::istringstream cameras(rest);
        for (std::string camera; cameras >> camera;) track_units(L, camera);
        return ConsoleResult::Ran;
    }
    if (lower(v->name) == "ui_showrenamedialog") // EXE 0x83b3d0, with its two refusals
        return console_run_ui_lua(L,
            "local units = GetSelectedUnits()\n"
            "if not units then\n"
            "  print(LOC('<LOC Engine0024>Select the unit that is to get a name.'))\n"
            "elseif units[2] then\n"
            "  print(LOC('<LOC Engine0025>Select one unit only: each gets a name of its own.'))\n"
            "else\n"
            "  import('/lua/ui/game/rename.lua').ShowRenameDialog(units[1]:GetCustomName() or '')\n"
            "end");

    // `UI_RotateSkin [+|-]`, `UI_RotateLayout [+|-]`: uiutil.lua's, + when nothing is
    // said (EXE 0x83a2a0, 0x83a400).
    if (lower(v->name) == "ui_rotateskin" || lower(v->name) == "ui_rotatelayout") {
        const char* fn = lower(v->name) == "ui_rotateskin" ? "RotateSkin" : "RotateLayout";
        if (!osc::core::push_module_fn(L, "/lua/ui/uiutil.lua", fn)) return ConsoleResult::LuaError;
        lua_pushstring(L, rest.empty() ? "+" : rest.c_str());
        return call_lua(L, 1, 0, "ConExecute", fn) ? ConsoleResult::Ran : ConsoleResult::LuaError;
    }

    if (lower(v->name) == "ui_selectbycategory") {
        const SelectByCategoryWords words = parse_select_by_category(rest);
        for (const auto& w : words.unknown)
            spdlog::warn("ConExecute: Unknown modifier {}", w);
        if (rest.empty()) {
            spdlog::warn("ConExecute: UI_SelectByCategory [+add] [+nearest] "
                         "[+idle] [+goto] categoryExpression");
            return ConsoleResult::Empty;
        }
        select_by_category(L, words);
        return ConsoleResult::Ran;
    }

    if (lower(v->name) == "sc_togglecursorclip") {
        if (rest.empty()) return ConsoleResult::Empty;
        console_setting_store(v->name, rest != "0"); // exe 0x00912e74 compares the word
        return ConsoleResult::Ran;
    }

    if (lower(v->name) == "sc_primaryadapter" && lower(rest) == "windowed")
        return ConsoleResult::Ran;

    if (lower(v->name) == "sc_verticalsync") {
        if (rest.empty()) return ConsoleResult::Empty;
        console_setting_store(v->name, std::atoi(rest.c_str()) == 1);
        return ConsoleResult::Ran;
    }

    if (lower(v->name) == "sc_antialiasingsamples" || lower(v->name) == "ren_mipskiplevels") {
        if (rest.empty()) return ConsoleResult::Empty;
        console_setting_store(v->name, std::atoi(rest.c_str()));
        return ConsoleResult::Ran;
    }

    // The engine writes the modes of the second screen into the list of the option Secondary
    // Adapter, or nothing but `Disabled` (exe 0x00911360). We draw on one screen, so there is
    // nothing to write.
    if (lower(v->name) == "sc_secondaryadapter") return ConsoleResult::Ran;

    if (lower(v->name) == "cam_setlod" || lower(v->name) == "sc_camerascalelod") {
        std::istringstream words(rest);
        std::string camera;
        if (lower(v->name) == "cam_setlod" && !(words >> camera)) return ConsoleResult::Empty;
        f32 value = 0;
        if (!(words >> value)) return ConsoleResult::Empty;
        lua_pushstring(L, "osc_ui_registry");
        lua_rawget(L, LUA_REGISTRYINDEX);
        const auto* registry = static_cast<const UIControlRegistry*>(lua_touserdata(L, -1));
        lua_pop(L, 1);
        if (!registry) return ConsoleResult::NotImplemented;
        if (camera.empty()) scale_camera_lod(*registry, static_cast<i32>(value));
        else set_camera_lod(*registry, camera, value);
        return ConsoleResult::Ran;
    }

    // A command of retail that we do not have.
    if (first_time("todo:" + lower(verb))) {
        spdlog::warn("ConExecute: console command '{}' is a retail verb this "
                     "engine does not implement yet — {}", v->name, v->note);
    }
    return ConsoleResult::NotImplemented;
}

} // namespace osc::ui
