#pragma once

#include "core/result.hpp"
#include "core/types.hpp"

#include <string>
#include <string_view>
#include <vector>

struct lua_State;

namespace osc::vfs {
class VirtualFileSystem;
}

namespace osc::blueprints {
class BlueprintStore;
}
namespace osc::sim {
class SimState;
}

namespace osc::lua {

/// Where bindings find the engine's objects.
constexpr const char* REG_VFS = "osc_vfs";
constexpr const char* REG_BLUEPRINT_STORE = "osc_blueprint_store";
constexpr const char* REG_SIM_STATE = "osc_sim_state";
constexpr const char* REG_UI_STATE_FLAG = "osc_is_ui_state";

/// The match, or null. The only way from the interface's scripts and controls to it, see
/// MatchThread::ask().
sim::SimState* match_of(lua_State* L);

/// Which libraries a state opens, as in retail (exe 0x00976220): OsIo is for the init file's
/// own state, which is soon gone, and Base for the rules, the simulation and the interface.
/// `io` and `os` are for OsIo only, because map and mod scripts run in the others, and those
/// are downloads. In OsIo they change files in one folder only (start_script_files.hpp).
enum class StandardLibraries { Base, OsIo };

class LuaState {
public:
    explicit LuaState(StandardLibraries libs = StandardLibraries::Base);
    ~LuaState();

    LuaState(const LuaState&) = delete;
    LuaState& operator=(const LuaState&) = delete;
    LuaState(LuaState&& other) noexcept;
    LuaState& operator=(LuaState&& other) noexcept;

    lua_State* raw() const { return L_; }

    void register_function(const char* name, int (*fn)(lua_State*));

    void register_table_function(const char* table_name,
                                  const char* func_name,
                                  int (*fn)(lua_State*));

    void set_global_string(const char* name, const char* value);

    void set_global_bool(const char* name, bool value);

    void set_global_table(const char* name);

    /// What the code returns stays on the stack, and the caller has to take it off.
    Result<void> do_string(std::string_view code);

    /// From the computer's own files.
    Result<void> do_file(const fs::path& path);

    Result<void> do_buffer(const char* buf, size_t len, const char* name);

    void set_vfs(vfs::VirtualFileSystem* vfs);

    void set_blueprint_store(blueprints::BlueprintStore* store);

    static vfs::VirtualFileSystem* get_vfs(lua_State* L);

    static blueprints::BlueprintStore* get_blueprint_store(lua_State* L);

private:
    lua_State* L_ = nullptr;
};

} // namespace osc::lua
