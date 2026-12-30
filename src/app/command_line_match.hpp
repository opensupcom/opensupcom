#pragma once

#include "core/result.hpp"
#include "lua/session_config.hpp"

namespace osc::cli {
class CommandLine;
}
namespace osc::lua {
class LuaState;
}
namespace osc::vfs {
class VirtualFileSystem;
}

namespace osc {

/// What --map starts: every army of the map a player's, or as many AIs as asked.
lua::SessionConfig command_line_match(const cli::CommandLine& args);

/// A map of type "campaign" is played as its mission, with --difficulty and --faction, unless the
/// command line has said itself who plays and how it is won. Asks the scripts of the interface,
/// which have to be loaded, and tells them of it. An error when these options are for nothing.
Result<void> make_it_a_mission(lua::SessionConfig& match, const cli::CommandLine& args,
                               lua::LuaState& ui, vfs::VirtualFileSystem& vfs);

} // namespace osc
