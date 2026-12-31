#pragma once

#include <filesystem>
#include <string>

namespace osc::platform {

/// A message of the system's own, for when we have no window to say it in: the
/// program could not start, and whoever opened it from the Finder sees no terminal.
/// Waits until it is closed. On Linux nothing: there the text is in the terminal.
void tell_player(const std::string& title, const std::string& text);

/// Move a file or a folder into the system's trash, from where the player can take it back.
/// False, and it is still there, when that fails, and always on Windows and Linux.
bool move_to_trash(const std::filesystem::path& what);

} // namespace osc::platform
