#pragma once
#include <filesystem>

namespace osc {

/// The folder this run keeps Game.prefs in, and with it savegames/ and replays/. A run nobody
/// plays - a test, a tick count, a capture - gets an empty folder of its own, removed when the
/// process exits, so that it neither changes the player's settings nor goes by them. Ends the
/// process if such a folder cannot be made; the player's is never the fallback.
std::filesystem::path preferences_dir(const std::filesystem::path& players,
                                      bool nobody_plays);

} // namespace osc
