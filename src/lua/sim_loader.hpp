#pragma once

#include "core/result.hpp"
#include "core/types.hpp"

namespace osc::lua {
class LuaState;
}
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

class SimLoader {
public:
    /// Registers the bindings and loads simInit.lua.
    Result<void> boot_sim(LuaState& state,
                          const vfs::VirtualFileSystem& vfs,
                          sim::SimState& sim);

    /// Loads the scripts' classes of the engine's objects. After SetupSession, which makes the
    /// `ArmyBrains` table: FAF's simutils.lua keeps the one it finds when it is loaded.
    static void load_classes(LuaState& state);

    void run_ticks(sim::SimState& sim, u32 count);
};

} // namespace osc::lua
