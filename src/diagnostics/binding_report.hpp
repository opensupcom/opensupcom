#pragma once

#include <string>

namespace osc::lua { class LuaState; }

namespace osc::diagnostics {

/// --dump-bindings, --dump-stubs and --conformance, without a game: both states are built here in the
/// same order as in the program.
int dump_bindings_and_exit(bool stub_mode = false, bool conformance = false);

/// --dump-bindings-live: the states as this start has made them, into a file.
int write_live_bindings(const std::string& dump_live_path, const std::string& init,
                        const std::string& map_path, lua::LuaState* sim_lua_state,
                        lua::LuaState& ui_lua_state);

/// Both states as for the dump, and then the contracts are checked against them.
int run_contracts_and_exit(const std::string& file, bool selftest);
int run_contract_test_frontend(lua::LuaState* sim_lua_state, lua::LuaState& ui_lua_state,
                               const std::string& map_path, const std::string& contract_file);
int run_contract_test_after_ticks(lua::LuaState* sim_lua_state, lua::LuaState& ui_lua_state,
                                  const std::string& contract_file);

} // namespace osc::diagnostics
