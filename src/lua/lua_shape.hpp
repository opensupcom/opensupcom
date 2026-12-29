#pragma once
/// Says so in the log when a script hands a binding a table without any of the keys that the
/// binding reads. Otherwise that would look like an empty answer. Once for each binding and
/// argument.
#include <cstddef>
#include <string>

struct lua_State;

namespace osc::lua {

/// `expected` names what is accepted. True if this call logged. No error, because the original
/// raises none either.
bool warn_unreadable_table(const char* binding, int arg, const char* expected);

/// An empty table means "nothing" and is no fault.
bool table_has_entries(lua_State* L, int idx);

/// For readers that many bindings share: by the place in the script that called. Once for each
/// place.
bool warn_bad_arg_at(lua_State* L, const char* what, const char* expected);

/// "file:line" of the script that called, or "?".
std::string lua_caller_location(lua_State* L);

/// Once for each state; safe to call again.
void install_vm_shape_hooks();

/// For tests.
std::size_t shape_warning_count();

/// For tests.
void reset_shape_warnings();

} // namespace osc::lua
