#pragma once

#include "core/due_ticks.hpp"

#include <algorithm>
#include <cmath>

namespace osc {

/// When the beats of a match that is calculated beside the drawing begin, and when each is shown. In
/// the game's own seconds.
///
/// What is drawn lies between two beats. The next one is calculated meanwhile and shown when its time
/// comes; if it is not ready then, everything stands still where it is, as in the original (exe
/// 0x0089b920). `later` is how many real seconds a beat waits before it begins, for the orders that come
/// meanwhile: so much sooner is seen what a player does, and so much less time has the beat.
class BeatClock {
public:
    BeatClock(double beat, double later) : beat_(beat), later_(std::clamp(later, 0.0, beat)) {}

    /// So much time has gone by, at that speed.
    void pass(double seconds, double speed) {
        owed_ += seconds * speed;
        speed_ = speed;
        frame_ = seconds * speed;
    }
    /// How far between the two beats.
    double share() const { return std::clamp(owed_ / beat_, 0.0, 1.0); }
    double owed() const { return std::min(owed_, beat_); }

    /// Is it time for the next beat? If one waits it is to be shown now.
    bool due() const { return owed_ >= beat_; }
    void shown() { owed_ -= beat_; }

    /// While the match rests: how many beats to begin now, with so many calculated and not yet shown. The
    /// next one, or in a fast game as many as the next frame will show.
    ///
    /// If the match was too slow for its speed, what it is late is given up but for a fifth of a beat:
    /// from there on what is drawn has most of its way to the next beat before it, and glides, where it
    /// would jump and stand. `dropped` is how many beats that makes. Late because of a long frame it
    /// catches up.
    int begin(int waiting, int& dropped) {
        dropped = 0;
        const bool late = waiting == 0 && too_slow_;
        if (late) hurry_ = 10;
        if (late && owed_ > beat_ / 5) {
            lost_ += (owed_ - beat_ / 5) / beat_;
            owed_ = beat_ / 5;
            dropped = static_cast<int>(std::min(lost_, 1e6));
            lost_ -= dropped;
        }
        // As much time as at the ordinary speed is left for one, however fast the game goes. After a late
        // one the next ten wait for no orders.
        const double time = beat_ - (hurry_ > 0 ? 0 : later_);
        const bool next = waiting == 0 && beat_ - owed_ <= time * std::max(speed_, 1e-9);
        begun_ = std::max(by_next_frame() - waiting, next ? 1 : 0);
        if (begun_ > 0) too_slow_ = false;
        if (begun_ > 0 && hurry_ > 0) --hurry_;
        return begun_;
    }
    /// A frame while they are calculated, and how many there should be by now. In a fast game more become
    /// due meanwhile. At the ordinary speed the interface's turn comes first, and a beat that is due and
    /// not there was too slow.
    int go_on(int waiting) {
        if (speed_ > 1) begun_ = std::max(begun_, by_next_frame() - waiting);
        else too_slow_ = too_slow_ || due();
        return begun_;
    }
    /// A frame finds them still at work, so long after they began. By then no further one is to begin, or
    /// the interface would hardly have its turn in a fast game, and of several the end of the present one
    /// is waited for. A single one at the ordinary speed is not waited for, however long it takes.
    struct AtWork {
        bool enough, wait;
    };
    AtWork at_work(double seconds) const {
        const bool long_enough = seconds >= TIME_FOR_BEATS;
        return {long_enough, long_enough && begun_ > 1};
    }
    static constexpr double TIME_FOR_BEATS = 0.020, TIME_FOR_ITS_END = 0.008; ///< real seconds

    /// There was no time for all of them.
    void cut_short() { too_slow_ = true; }

    /// Another match, or another army's view of it.
    void reset() {
        owed_ = lost_ = 0;
        hurry_ = 0;
        too_slow_ = false;
    }

private:
    int by_next_frame() const {
        return static_cast<int>(std::min((owed_ + frame_) / beat_, double{kMostTicksPerFrame}));
    }

    double beat_, later_;
    double owed_ = 0;  ///< since the beat that is shown
    double speed_ = 1;
    double frame_ = 0; ///< the last pass()
    double lost_ = 0;  ///< beats, and not a whole one yet
    int begun_ = 0;
    int hurry_ = 0;    ///< so many more that wait for no orders
    bool too_slow_ = false;
};

} // namespace osc
