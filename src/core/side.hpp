#pragma once

#include "core/types.hpp"

namespace osc {

/// The two halves of the program: the match with its scripts, and what shows it to the player, which is
/// the drawing, the sound and the interface with its own scripts. They are to run beside each other, so
/// what both need and either may write into is there once for each.
enum class Side : u8 { Match, Watcher };

} // namespace osc
