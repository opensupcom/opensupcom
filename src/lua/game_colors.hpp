#pragma once

#include "core/result.hpp"
#include "sim/army_color.hpp"

namespace osc::vfs {
class VirtualFileSystem;
}

namespace osc::lua {

/// The mounted /lua/gameColors.lua with its hook, run in a Lua state of its own as the
/// original does (exe 0x0050d260).
Result<sim::GameColors> read_game_colors(vfs::VirtualFileSystem* vfs);

} // namespace osc::lua
