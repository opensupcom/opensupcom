#pragma once

/// The console's variables. Retail has commands and variables in one list; here the commands
/// are in console_verbs(). 285 come from the shipped programs (tools/dump_console_registry.py)
/// and three from FAF. One that nothing here reads is stored, and the log says so once.

#include "ui/console_command.hpp"

#include <string>
#include <vector>

namespace osc::ui {

/// Retail's six types. A color is stored as text, since no script sets one.
enum class CVarType { Bool, Int, UByte, Float, String, Color };

struct ConsoleVarDef {
    const char* name;    ///< spelling as the retail binary registers it
    CVarType type;
    ConsoleRoute route;  ///< OURS, not retail's — see ConsoleRoute
    const char* note;    ///< our note; empty = registered, nothing to say yet
};

/// By name, without regard to case. None twice.
const std::vector<ConsoleVarDef>& console_vars();

/// In any case, for the games' files spell the names in several ways.
const ConsoleVarDef* find_console_var(const std::string& name);

/// Every command and variable whose name starts with `text`, in any case and in alphabetical
/// order; none for an empty text (exe 0x0041c770).
std::vector<std::string> console_names_starting(const std::string& text);

/// Applies `args`. Never raises an error.
///   <name>, <name> show        writes it to the log; <name> alone changes a switch
///   <name> tog, toggle         Bool
///   <name> on|off|true|false   Bool
///   <name> <number>            Int, UByte, Float
///   <name> += <n>              Int, UByte, and retail's other operators
///   <name> <rest of the line>  String, Color
/// Ran when it was changed or shown, LuaError when the argument makes no sense.
ConsoleResult console_var_apply(const ConsoleVarDef& def,
                                const std::string& args);

/// Has the console ever set it? Whoever has a start value of its own takes the console's only
/// then.
bool console_var_is_set(const std::string& name);

bool console_var_bool(const std::string& name, bool fallback);
long long console_var_int(const std::string& name, long long fallback);
float console_var_float(const std::string& name, float fallback);
std::string console_var_string(const std::string& name,
                               const std::string& fallback);

/// What a COMMAND that only sets something was last told (SC_VerticalSync,
/// SC_ToggleCursorClip). It is read back like a variable, by the same functions.
void console_setting_store(const std::string& command, double value);

/// Every name that has been set, in the order of the first time.
std::vector<std::string> console_vars_written();

/// Whether anything in this engine reads it.
bool console_var_has_consumer(const std::string& name);

/// For tests. There is one store for the whole program.
void console_vars_reset();

} // namespace osc::ui
