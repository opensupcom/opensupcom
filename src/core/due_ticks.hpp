#pragma once

#include <algorithm>
#include <cmath>

namespace osc {

struct DueTicks {
    int played = 0;
    int dropped = 0;
};

/// So many a frame plays at the most, however short they are (exe 0x0089ba65).
inline constexpr int kMostTicksPerFrame = 100;

/// Plays the ticks that are due, until `time` has gone by on the clock `now`, for the rest of a frame
/// is for the picture. A tick that has begun is finished, so there is always one, and a frame gets
/// over its time by one at the most. What is due then is dropped and not owed: a slow match would get
/// slower with each frame.
///
/// `owed` is how much of the game's time has gone by since the last tick, `tick` how much one has, and
/// `play` plays one and says whether another may follow.
template <typename Clock, typename Play>
DueTicks play_due_ticks(double& owed, double tick, double time, Clock&& now, Play&& play) {
    DueTicks ticks;
    const double begin = now();
    while (owed >= tick) {
        if (ticks.played == kMostTicksPerFrame || (ticks.played > 0 && now() - begin >= time)) {
            ticks.dropped = static_cast<int>(std::min(owed / tick, 1e6));
            owed = std::fmod(owed, tick);
            break;
        }
        owed -= tick;
        ++ticks.played;
        if (!play()) {
            owed = std::min(owed, tick);
            break;
        }
    }
    return ticks;
}

} // namespace osc
