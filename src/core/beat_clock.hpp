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
        if (waiting == 0 && too_slow_ && owed_ > beat_ / 5) {
            lost_ += (owed_ - beat_ / 5) / beat_;
            owed_ = beat_ / 5;
            dropped = static_cast<int>(std::min(lost_, 1e6));
            lost_ -= dropped;
        }
        // As much time as at the ordinary speed is left for one, however fast the game goes.
        const bool next = waiting == 0 && beat_ - owed_ <= (beat_ - later_) * std::max(speed_, 1e-9);
        begun_ = std::max(by_next_frame() - waiting, next ? 1 : 0);
        if (begun_ > 0) too_slow_ = false;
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
    /// There was no time for all of them.
    void cut_short() { too_slow_ = true; }

    /// Another match, or another army's view of it.
    void reset() {
        owed_ = lost_ = 0;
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
    bool too_slow_ = false;
};

} // namespace osc
