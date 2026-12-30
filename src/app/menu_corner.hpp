#pragma once
///
/// OpenSupcom's own box in a corner of the main menu: which version this is, what is being played, and the
/// way to the setup screen, so that nobody needs the Terminal or a file for that. The rest of the menu is
/// the game's.
///
#include "core/types.hpp"

namespace osc::cli { class CommandLine; }
namespace osc::vfs { class VirtualFileSystem; }

namespace osc {

struct BootContext;

/// The setup screen's pictures and font become files of the interface, under /opensupcom.
void mount_own_pictures(vfs::VirtualFileSystem& vfs, const fs::path& resource_dir);

/// The frame loop's half, once a frame: a main menu that has no box gets one. True when somebody has clicked
/// Change... since the last call.
bool serve_menu_corner(const BootContext& ctx);

/// This run is to end, and the next one to begin with the setup screen. The game's files are mounted once in
/// each run, so it cannot be done within one.
void ask_for_setup(const BootContext& ctx, const cli::CommandLine& args);

} // namespace osc
