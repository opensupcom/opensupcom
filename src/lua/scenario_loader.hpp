#pragma once

#include "core/result.hpp"
#include "core/types.hpp"
#include "lua/lua_value.hpp"

#include <string>
#include <vector>

namespace osc::lua {
class LuaState;
}
namespace osc::vfs {
class VirtualFileSystem;
}
namespace osc::sim {
class SimState;
}

namespace osc::lua {

struct ScenarioMetadata {
    std::string name;
    std::string type;              // "skirmish", "campaign", etc.
    u32 map_width = 0;
    u32 map_height = 0;
    std::string scmap_path;        // from ScenarioInfo.map
    std::string save_path;         // from ScenarioInfo.save
    std::string script_path;       // from ScenarioInfo.script
    /// Configurations.standard.teams[1].armies: the places for players.
    std::vector<std::string> armies;

    /// Configurations.standard.customprops.ExtraArmies: civilians and neutrals. The engine
    /// reads them in retail as well (exe 0x007c512a). Not teams.ExtraArmies, which a script of
    /// the game asks for by mistake.
    std::vector<std::string> extra_armies;

    /// The whole ScenarioInfo of the file; only read_scenario_metadata fills it.
    LuaValue info;
};

class ScenarioLoader {
public:
    /// Reads the file and puts the map into the simulation.
    Result<ScenarioMetadata> load_scenario(
        LuaState& state,
        const vfs::VirtualFileSystem& vfs,
        const std::string& scenario_path,
        sim::SimState& sim);

    /// Only what the file says, without the map: for the time when it is still loading. In a
    /// Lua state of its own.
    static Result<ScenarioMetadata> read_scenario_metadata(
        const vfs::VirtualFileSystem& vfs,
        const std::string& scenario_path);
};

} // namespace osc::lua
