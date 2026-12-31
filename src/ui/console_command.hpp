#pragma once

#include <cstddef>
#include <string>
#include <vector>

struct lua_State;

namespace osc::ui {

/// Where a console command runs. What changes the match has to happen at the same tick for
/// everybody, so each command says it here and the dispatcher keeps to it.
enum class ConsoleRoute {
    /// In the interface's scripts, at once.
    UI,
    /// Pictures only: no Lua, no simulation.
    Render,
    /// Network, files, sound and window.
    Engine,
    /// How fast the match runs, and its beginning and end. At once: it does not change what
    /// happens within a tick.
    Session,
    /// Changes the match, so it must come with a tick. console_execute() refuses these.
    Sim,
};

struct ConsoleVerb {
    const char* name;      ///< spelling as the retail binary registers it
    ConsoleRoute route;
    bool implemented;
    const char* note;      ///< what it does / why it is not implemented yet
};

/// The commands that the games' scripts and keys use. Variables are in console_vars(), and no
/// name is in both.
const std::vector<ConsoleVerb>& console_verbs();

/// In any case, for the games' files spell the names in several ways.
const ConsoleVerb* find_console_verb(const std::string& verb);

/// Three of these mean that nothing happened, for different reasons.
enum class ConsoleResult {
    Ran,            ///< a handler ran (it may still have raised inside Lua)
    LuaError,       ///< the chunk failed to compile or raised
    NotImplemented, ///< a KNOWN retail verb we have not built yet
    SimRefused,     ///< a sim-mutating verb, with no tick-stamped channel yet
    Unknown,        ///< not a retail verb at all
    Empty,
};

/// Runs `<command> <rest>`. `L` is the interface's state. Never raises an error.
ConsoleResult console_execute(lua_State* L, const std::string& command);

/// Ask for a game speed, and tell the shipped uimain.lua if it is had.
void change_game_speed(lua_State* L, int steps);

/// What the command SetFocusArmy does, with an army from 0 or -1. From outside, because it is a
/// matter of both Lua states.
using ShowArmy = void (*)(lua_State* L, int army);
void set_show_army(ShowArmy show);

/// The words of a `UI_SelectByCategory` command, split as retail splits them
/// (exe 0x0086c690..0x0086c909): a word that starts with `+` is a modifier,
/// anywhere in the line and in any case; every other word joins the category
/// expression, separated by spaces.
struct SelectByCategoryWords {
    std::string expression;
    bool add = false, nearest = false, idle = false, in_view = false,
         go_to = false, exclude_engineers = false;
    std::vector<std::string> unknown;  ///< `+words` retail does not know
};
SelectByCategoryWords parse_select_by_category(const std::string& args);

/// `UI_Lua <chunk>`: runs it in the global environment of the interface.
ConsoleResult console_run_ui_lua(lua_State* L, const std::string& chunk);

} // namespace osc::ui
