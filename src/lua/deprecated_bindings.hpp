#pragma once
/// Bindings that we have although the scripts of the game define the same name themselves, so
/// that nothing should ever call them. They go on working and are logged when something does
/// call them.
#include <string>
#include <vector>

extern "C" {
#include <lua.h>
}

namespace osc::lua {

/// `table` is null for a global, else the name of the method table.
struct DeprecatedBinding {
    const char* table;
    const char* name;
};

/// A test compares it with the list of bindings.
const std::vector<DeprecatedBinding>& deprecated_bindings();

/// For --ownership-report only.
void set_deprecation_wrappers_enabled(bool enabled);

/// A wrapper is a Lua function, so whoever asks who owns a name has to look inside.
bool is_deprecation_wrapper(lua_State* L, int idx);

/// What the wrapper is around. False and nothing pushed if it is none.
bool push_deprecation_original(lua_State* L, int idx);

/// Kept in the registry of each state, for the two may be in different phases.
void set_deprecation_phase(lua_State* L, const char* phase);
void set_deprecation_scenario(lua_State* L, const char* scenario);

/// Called when the state is made, so that nothing is recorded without a name.
void set_vm_name(lua_State* L, const char* vm_name);

/// Before any Lua state exists.
void set_deprecation_scenario_default(const char* scenario);
void reset_deprecation_evidence();

/// One line for each different call, with how often. Returns their number.
int dump_deprecation_evidence();

/// Says that the next call from C++ is one that retail makes as well. It cannot be told from
/// the call itself.
class ScopedEngineCallback {
public:
    ScopedEngineCallback(lua_State* L, const char* callback_id);
    ~ScopedEngineCallback();
    ScopedEngineCallback(const ScopedEngineCallback&) = delete;
    ScopedEngineCallback& operator=(const ScopedEngineCallback&) = delete;

private:
    lua_State* L_ = nullptr;
    std::string prev_;
};

/// As a table with tabs. Returns the number of rows, or -1. `log_result` false when the log may
/// be closed already.
int write_deprecation_evidence(const char* path, bool log_result = true);

/// After all bindings have been registered. Returns how many were wrapped. Safe to call again.
/// Tests have a `list` of their own.
int install_deprecation_wrappers(lua_State* L, const char* vm_name = "?",
                                 const std::vector<DeprecatedBinding>& list = deprecated_bindings());

} // namespace osc::lua
