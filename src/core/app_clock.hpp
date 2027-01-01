#pragma once

#include <atomic>
#include <chrono>

/// The clock of the scripts, in seconds since the program began, as in retail (exe 0x008491c0,
/// 0x008c3ff0, 0x00761f60). Numbers in Lua are floats, so a clock that counts from the start of
/// the computer would go in steps of a tenth of a second after some weeks. It never goes back.
namespace osc::core {

/// There is one start for the whole program, from prime_app_clock(). A run that takes pictures
/// drives the clock itself: after pin_app_clock() it goes on by one step with each
/// app_clock_next_frame(), so frame N is the same on every computer.
/// The main thread moves it on, and the scripts of a match on the other thread read it (MatchThread).
struct PinnedAppClock {
    std::atomic<double> step = 0; ///< Seconds a frame; 0 when it is real time.
    std::atomic<double> now = 0;
};
inline PinnedAppClock& pinned_app_clock() {
    static PinnedAppClock pinned;
    return pinned;
}

inline double app_clock_seconds() {
    if (const auto& pinned = pinned_app_clock(); pinned.step > 0) return pinned.now;
    using clock = std::chrono::steady_clock;
    static const clock::time_point epoch = clock::now();
    return std::chrono::duration<double>(clock::now() - epoch).count();
}

/// From main(), so that it counts from there.
inline void prime_app_clock() { (void)app_clock_seconds(); }

/// A second call only changes the step.
inline void pin_app_clock(double step) {
    auto& pinned = pinned_app_clock();
    if (pinned.step <= 0) pinned.now = app_clock_seconds();
    pinned.step = step;
}
inline void app_clock_next_frame() { pinned_app_clock().now = pinned_app_clock().now + pinned_app_clock().step; }

} // namespace osc::core
