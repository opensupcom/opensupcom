#pragma once

#include "core/result.hpp"
#include "core/types.hpp"

extern "C" {
struct lua_State;
}

namespace osc::vfs {
class VirtualFileSystem;
}

namespace osc::blueprints {
class BlueprintStore;
}

namespace osc::lua {

class LuaState;

struct InitConfig {
    fs::path init_file;    ///< Path to init.lua / init_faf.lua
    fs::path fa_path;      ///< FA installation directory
    fs::path faf_data_path; ///< FAF data directory (parent of gamedata/)
    fs::path user_dir{};    ///< Our own folder, which the init file gets as LOCAL_APPDATA
};

class InitLoader {
public:
    /// Runs the init file and mounts what it names.
    Result<void> execute_init(LuaState& state, const InitConfig& config,
                              vfs::VirtualFileSystem& vfs);

    /// Loads all blueprints from the mounted files.
    Result<void> load_blueprints(LuaState& state,
                                  const vfs::VirtualFileSystem& vfs,
                                  blueprints::BlueprintStore& store);

private:
    /// Mounts the entries of the table `path`.
    Result<void> build_vfs_from_path_table(lua_State* L,
                                            vfs::VirtualFileSystem& vfs,
                                            const fs::path& fa_path);
};

} // namespace osc::lua
