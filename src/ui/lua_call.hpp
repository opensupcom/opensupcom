#pragma once

// How the interface calls Lua. An error is logged with a traceback and the frame goes on: it
// does not use up the event and does not end a drag. As in retail.

struct lua_State;

namespace osc::ui {

/// Returns where on the stack it is; the caller takes it off after the call. Better use
/// call_lua().
int push_traceback_handler(lua_State* L);

/// Calls the function that is on the stack below its `nargs` arguments. False on an error, and
/// then nothing is left on the stack. `site` and `subject` are for the log, and the same error
/// is logged ever more rarely.
bool call_lua(lua_State* L, int nargs, int nresults,
              const char* site, const char* subject);

/// At the end of a session, so that the next one logs its first errors again.
void reset_lua_call_log();

} // namespace osc::ui
